/*
 * Copyright (C) 2024-2026 Laszlo Pere
 *
 * This file is part of Pipnode.  Pipnode is free software: you can
 * redistribute it and/or modify it under the terms of the GNU General
 * Public License version 3, with the additional permission described in
 * LICENSE.PLUGIN-EXCEPTION, as published by the Free Software Foundation.
 *
 * Pipnode is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; see the GNU General Public License for more details.  You
 * should have received a copy of the license in the file COPYING.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */


/* The connection of the WebSocket nodes, with a real server on the loopback
 * interface: messages, reconnecting, the growing delay between attempts, a
 * change of the URL, and removal of the node at any moment.  The server is
 * libsoup's, in this process and on the same main loop.
 *
 * A URL ending in /a or /b is accepted, and the two are counted apart. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include <libsoup/soup.h>

#include "pnloopback.h"
#include "pntest.h"
#include "pn-node.h"
#include "pn-ws.h"

/* ------------------------------------------------------------------ */
/*  The node: PnWebsocket is made to be derived from                   */
/* ------------------------------------------------------------------ */

#define TEST_TYPE_CLIENT (test_client_get_type ())
G_DECLARE_FINAL_TYPE (TestClient, test_client, TEST, CLIENT, PnWebsocket)

struct _TestClient
{
    PnWebsocket parent_instance;
};

G_DEFINE_TYPE (TestClient, test_client, PN_TYPE_WEBSOCKET)

/* What the node was told; not in the node, to outlive it. */
static guint    n_connected;
static guint    n_failed;
static guint    n_texts;
static GString *texts;

static void
test_client_connected (PnWebsocket *self)
{
    (void) self;
    n_connected++;
}

static void
test_client_connection_failed (PnWebsocket *self, const gchar *reason)
{
    (void) self;
    (void) reason;
    n_failed++;
}

static void
test_client_text_message (PnWebsocket *self, const gchar *text)
{
    (void) self;
    n_texts++;
    g_string_append_printf (texts, "[%s]", text);
}

static void
test_client_class_init (TestClientClass *klass)
{
    PnWebsocketClass *wc = PN_WEBSOCKET_CLASS (klass);

    wc->connected         = test_client_connected;
    wc->connection_failed = test_client_connection_failed;
    wc->text_message      = test_client_text_message;
}

static void
test_client_init (TestClient *self)
{
    (void) self;
}

/* ------------------------------------------------------------------ */
/*  The server                                                         */
/* ------------------------------------------------------------------ */

#define MAX_ATTEMPTS 16

typedef struct
{
    SoupWebsocketConnection *connection;   /* the latest one, or NULL */
    guint                    opened;
    guint                    closed;
} Endpoint;

static SoupServer *server;
static guint16     port;
static Endpoint    a;
static Endpoint    b;
static guint       n_attempts;
static gint64      attempts[MAX_ATTEMPTS];   /* when each one arrived */
static guint       n_received;
static gchar      *received;                 /* the last text of a client */

static void
on_server_text (SoupWebsocketConnection *connection,
                gint                     type,
                GBytes                  *data,
                gpointer                 user_data)
{
    (void) connection;
    (void) type;
    (void) user_data;

    g_free (received);
    received = g_strndup (g_bytes_get_data (data, NULL),
                          g_bytes_get_size (data));
    n_received++;
}

static void
on_server_closed (SoupWebsocketConnection *connection, gpointer user_data)
{
    Endpoint *endpoint = user_data;

    endpoint->closed++;
    if (endpoint->connection == connection)
        g_clear_object (&endpoint->connection);
}

static void
on_server_websocket (SoupServer              *soup_server,
                     SoupServerMessage       *message,
                     const char              *path,
                     SoupWebsocketConnection *connection,
                     gpointer                 user_data)
{
    Endpoint *endpoint = user_data;

    (void) soup_server;
    (void) message;
    (void) path;

    g_set_object (&endpoint->connection, connection);
    g_signal_connect (connection, "message",
                      G_CALLBACK (on_server_text), NULL);
    g_signal_connect (connection, "closed",
                      G_CALLBACK (on_server_closed), endpoint);
    endpoint->opened++;
}

static void
on_request_started (SoupServer        *soup_server,
                    SoupServerMessage *message,
                    gpointer           user_data)
{
    (void) soup_server;
    (void) message;
    (void) user_data;

    if (n_attempts < MAX_ATTEMPTS)
        attempts[n_attempts] = g_get_monotonic_time ();
    n_attempts++;
}

/* Without these handlers the server answers 404 to everything. */
static void
accept_connections (void)
{
    soup_server_add_websocket_handler (server, "/a", NULL, NULL,
                                       on_server_websocket, &a, NULL);
    soup_server_add_websocket_handler (server, "/b", NULL, NULL,
                                       on_server_websocket, &b, NULL);
}

static void
refuse_connections (void)
{
    soup_server_remove_handler (server, "/a");
    soup_server_remove_handler (server, "/b");
}

static void
start_server (void)
{
    GError *error = NULL;
    GSList *uris;

    n_connected = n_failed = n_texts = n_attempts = n_received = 0;
    g_string_truncate (texts, 0);
    memset (&a, 0, sizeof a);
    memset (&b, 0, sizeof b);

    server = soup_server_new (NULL, NULL);
    g_signal_connect (server, "request-started",
                      G_CALLBACK (on_request_started), NULL);
    accept_connections ();
    if (!soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY,
                                   &error))
        g_error ("the WebSocket server cannot listen: %s", error->message);

    uris = soup_server_get_uris (server);
    port = (guint16) g_uri_get_port (uris->data);
    g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
}

static void
stop_server (void)
{
    soup_server_disconnect (server);
    g_clear_object (&a.connection);
    g_clear_object (&b.connection);
    g_clear_object (&server);
    g_clear_pointer (&received, g_free);
    pn_loopback_run (20);
}

/* ------------------------------------------------------------------ */
/*  Helpers                                                            */
/* ------------------------------------------------------------------ */

static PnWebsocket *
make_client (void)
{
    return g_object_new (TEST_TYPE_CLIENT, NULL);
}

static void
set_url (PnWebsocket *self, guint16 to_port, const gchar *path)
{
    gchar *url = g_strdup_printf ("ws://127.0.0.1:%u%s", to_port, path);

    g_object_set (self, "url", url, NULL);
    g_free (url);
}

static gboolean
is_gone (gpointer data)
{
    return *(gpointer *) data == NULL;
}

/* Drop the last reference, and check that the node really goes. */
static void
remove_client (PnWebsocket *self)
{
    gpointer weak = self;

    g_object_add_weak_pointer (G_OBJECT (self), &weak);
    g_object_unref (self);
    PN_CHECK (pn_loopback_wait (is_gone, &weak));
    if (weak != NULL)
        g_object_remove_weak_pointer (G_OBJECT (weak), &weak);
}

/* The seconds between the attempts @i and @i + 1. */
static gdouble
gap (guint i)
{
    return (attempts[i + 1] - attempts[i]) / 1e6;
}

/* ------------------------------------------------------------------ */
/*  Tests                                                              */
/* ------------------------------------------------------------------ */

static void
test_messages (void)
{
    PnWebsocket *self = make_client ();

    start_server ();
    set_url (self, port, "/a");
    PN_CHECK (pn_node_is_processing (PN_NODE (self)));
    PN_CHECK_FALSE (pn_ws_is_connected (self));

    PN_CHECK (pn_loopback_wait_for (&n_connected, 1));
    PN_CHECK (pn_loopback_wait_for (&a.opened, 1));
    PN_CHECK (pn_ws_is_connected (self));
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (self)));

    pn_ws_send_text (self, "h\303\251llo");
    PN_CHECK (pn_loopback_wait_for (&n_received, 1));
    PN_CHECK_CMPSTR (received, ==, "h\303\251llo");

    /* A binary message is not for the subclasses. */
    soup_websocket_connection_send_text   (a.connection, "one");
    soup_websocket_connection_send_binary (a.connection, "\001\002", 2);
    soup_websocket_connection_send_text   (a.connection, "two");
    PN_CHECK (pn_loopback_wait_for (&n_texts, 2));
    PN_CHECK_CMPSTR (texts->str, ==, "[one][two]");
    PN_CHECK_CMPINT (n_failed, ==, 0u);

    remove_client (self);
    PN_CHECK (pn_loopback_wait_for (&a.closed, 1));
    stop_server ();
}

/* More than libsoup's own limit for one message, 128 KiB. */
static void
test_large_message (void)
{
    PnWebsocket *self = make_client ();
    gchar       *big  = g_strnfill (300 * 1024, 'x');

    start_server ();
    set_url (self, port, "/a");
    PN_CHECK (pn_loopback_wait_for (&n_connected, 1));
    PN_CHECK (pn_loopback_wait_for (&a.opened, 1));

    soup_websocket_connection_send_text (a.connection, big);
    PN_CHECK (pn_loopback_wait_for (&n_texts, 1));
    PN_CHECK_CMPINT (texts->len, ==, 300u * 1024u + 2u);
    PN_CHECK (pn_ws_is_connected (self));

    g_free (big);
    remove_client (self);
    stop_server ();
}

/* The delay is 1 s, then twice as long after every failure; a connection
 * that succeeds sets it back to 1 s. */
static void
test_back_off (void)
{
    PnWebsocket *self = make_client ();

    start_server ();
    refuse_connections ();
    set_url (self, port, "/a");
    PN_CHECK (pn_loopback_wait_for (&n_failed, 1));
    PN_CHECK_FALSE (pn_ws_is_connected (self));
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (self)));
    PN_CHECK (pn_loopback_wait_for (&n_failed, 2));
    accept_connections ();
    PN_CHECK (pn_loopback_wait_for (&n_connected, 1));
    PN_CHECK (pn_loopback_wait_for (&a.opened, 1));
    PN_CHECK_CMPINT (n_attempts, ==, 3u);
    PN_CHECK (gap (0) > 0.9 && gap (0) < 1.9);
    PN_CHECK (gap (1) > 1.9 && gap (1) < 3.9);

    attempts[2] = g_get_monotonic_time ();
    soup_websocket_connection_close (a.connection,
                                     SOUP_WEBSOCKET_CLOSE_GOING_AWAY, NULL);
    PN_CHECK (pn_loopback_wait_for (&n_connected, 2));
    PN_CHECK_CMPINT (n_attempts, ==, 4u);
    PN_CHECK (gap (2) > 0.9 && gap (2) < 1.9);
    PN_CHECK (pn_ws_is_connected (self));

    remove_client (self);
    stop_server ();
}

/* No reconnecting once the node is gone, or has no URL. */
static void
test_stop_retrying (void)
{
    PnWebsocket *self  = make_client ();
    PnWebsocket *other = make_client ();

    start_server ();
    refuse_connections ();
    set_url (self, port, "/a");
    set_url (other, port, "/b");
    PN_CHECK (pn_loopback_wait_for (&n_failed, 2));

    remove_client (self);
    g_object_set (other, "url", "", NULL);
    pn_loopback_run (1300);
    PN_CHECK_CMPINT (n_attempts, ==, 2u);

    remove_client (other);
    stop_server ();
}

static void
test_new_url_when_connected (void)
{
    PnWebsocket *self = make_client ();

    start_server ();
    set_url (self, port, "/a");
    PN_CHECK (pn_loopback_wait_for (&n_connected, 1));
    PN_CHECK (pn_loopback_wait_for (&a.opened, 1));

    set_url (self, port, "/b");
    PN_CHECK (pn_loopback_wait_for (&a.closed, 1));
    PN_CHECK (pn_loopback_wait_for (&n_connected, 2));
    PN_CHECK (pn_loopback_wait_for (&b.opened, 1));

    /* The end of the old connection must not touch the new one: give a
     * mistaken reconnect the time to happen. */
    pn_loopback_run (1300);
    PN_CHECK (pn_ws_is_connected (self));
    PN_CHECK_CMPINT (n_attempts, ==, 2u);
    PN_CHECK_CMPINT (b.closed, ==, 0u);
    PN_CHECK_CMPINT (n_failed, ==, 0u);
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (self)));

    remove_client (self);
    stop_server ();
}

static void
test_new_url_in_handshake (void)
{
    PnSilentServer *silent = pn_silent_server_new ();
    PnWebsocket    *self   = make_client ();

    start_server ();
    set_url (self, pn_silent_server_port (silent), "/a");
    PN_CHECK (pn_loopback_wait_for (pn_silent_server_begun (silent), 1));

    set_url (self, port, "/b");
    PN_CHECK (pn_loopback_wait_for (&n_connected, 1));
    PN_CHECK (pn_loopback_wait_for (pn_silent_server_closed (silent), 1));
    pn_loopback_run (1300);
    PN_CHECK (pn_ws_is_connected (self));
    PN_CHECK_CMPINT (n_attempts, ==, 1u);
    PN_CHECK_CMPINT (n_failed, ==, 0u);
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (self)));

    remove_client (self);
    stop_server ();
    pn_silent_server_free (silent);
}

/* The server never answers, so nothing but the removal ends the handshake. */
static void
test_dispose_in_handshake (void)
{
    PnSilentServer *silent = pn_silent_server_new ();
    PnWebsocket    *self   = make_client ();

    start_server ();
    set_url (self, pn_silent_server_port (silent), "/a");
    PN_CHECK (pn_loopback_wait_for (pn_silent_server_begun (silent), 1));

    remove_client (self);
    PN_CHECK (pn_loopback_wait_for (pn_silent_server_closed (silent), 1));
    PN_CHECK_CMPINT (n_connected, ==, 0u);
    PN_CHECK_CMPINT (n_failed, ==, 0u);

    stop_server ();
    pn_silent_server_free (silent);
}

int
main (int argc, char **argv)
{
    int rc;

    pn_test_init (&argc, &argv, "pn-ws-loopback");
    texts = g_string_new (NULL);

    pn_test_add ("messages",              test_messages);
    pn_test_add ("large_message",         test_large_message);
    pn_test_add ("back_off",              test_back_off);
    pn_test_add ("stop_retrying",         test_stop_retrying);
    pn_test_add ("new_url_when_connected", test_new_url_when_connected);
    pn_test_add ("new_url_in_handshake",  test_new_url_in_handshake);
    pn_test_add ("dispose_in_handshake",  test_dispose_in_handshake);

    rc = pn_test_run ();
    g_string_free (texts, TRUE);
    return rc;
}
