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



/* The HTTPS tunnel from end to end: a sender and a receiver node connected
 * over TLS on the loopback interface, and a plain HTTPS client for what the
 * sender never sends, such as a wrong or half a login and broken bodies.
 *
 * The receiver listens on every interface, on a port that may be taken by a
 * running Pipnode.  Here it must do neither, so its .c is included with
 * another function in place of the one that opens the port. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include <libsoup/soup.h>

#include "pnloopback.h"
#include "pntest.h"
#include "pn-https-tunnel-sender.h"
#include "pn-node-factory.h"
#include "pn-vault.h"

static guint n_aborted;   /* requests that ended before they were complete */

static void
on_request_aborted (SoupServer        *server,
                    SoupServerMessage *message,
                    gpointer           user_data)
{
    (void) server;
    (void) message;
    (void) user_data;
    n_aborted++;
}

/* Listen on a free port of 127.0.0.1, whatever @port says. */
static gboolean
listen_on_loopback (SoupServer             *server,
                    guint                   port,
                    SoupServerListenOptions options,
                    GError                **error)
{
    (void) port;

    g_signal_connect (server, "request-aborted",
                      G_CALLBACK (on_request_aborted), NULL);
    return soup_server_listen_local (server, 0,
                                     options | SOUP_SERVER_LISTEN_IPV4_ONLY,
                                     error);
}

#define soup_server_listen_all listen_on_loopback
#include "pn-https-tunnel-receiver.c"
#undef soup_server_listen_all

/* ------------------------------------------------------------------ */
/*  The nodes                                                          */
/* ------------------------------------------------------------------ */

/* What the receiver sent on. */
static guint      n_messages;
static PnMessage *last;

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    (void) node;
    (void) user_data;

    g_set_object (&last, message);
    n_messages++;
}

/* A login in the vault, for "auth-profile". */
static PnProfile *
new_login (const gchar *username, const gchar *password)
{
    PnProfile *p = pn_vault_create_profile (pn_vault_get_default (),
                                            PN_NETWORK_PROFILE_HTTP_BASIC,
                                            "Login");

    pn_profile_set_field (p, "username", username);
    pn_profile_set_field (p, "password", password);
    return p;
}

static void
remove_login (PnProfile *login)
{
    gchar *id = g_strdup (pn_profile_get_id (login));

    pn_vault_delete_profile (pn_vault_get_default (), id);
    g_free (id);
}

static const gchar *
login_ref (PnProfile *login)
{
    return login != NULL ? pn_profile_get_id (login) : PN_PROFILE_REF_NONE;
}

/* A receiver that wants @login, or none with NULL. */
static PnHttpsTunnelReceiver *
make_receiver (PnProfile *login)
{
    PnHttpsTunnelReceiver *self = pn_https_tunnel_receiver_new ();

    g_object_set (self, "auth-profile", login_ref (login), NULL);
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);
    n_messages = 0;
    n_aborted  = 0;
    g_clear_object (&last);
    return self;
}

static gchar *
receiver_url (PnHttpsTunnelReceiver *self)
{
    GSList *uris = soup_server_get_uris (self->server);
    gchar  *url;

    g_assert (uris != NULL);
    url = g_uri_to_string (uris->data);
    g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
    return url;
}

static PnNode *
make_sender (PnHttpsTunnelReceiver *receiver, PnProfile *login)
{
    PnHttpsTunnelSender *self = pn_https_tunnel_sender_new ();
    gchar               *url  = receiver_url (receiver);

    g_object_set (self, "url", url, "auth-profile", login_ref (login), NULL);
    g_free (url);
    return PN_NODE (self);
}

static gboolean
is_idle (gpointer node)
{
    return !pn_node_is_processing (node);
}

/* Send one message and wait for the answer. */
static void
send_message (PnNode *sender, PnMessage *message)
{
    pn_node_receive_message (sender, message);
    PN_CHECK (pn_node_is_processing (sender));
    PN_CHECK (pn_loopback_wait (is_idle, sender));
}

static void
send_value (PnNode *sender, gdouble value)
{
    PnMessage *message = pn_message_new (NULL, "t");

    pn_message_set_double (message, "value", value);
    send_message (sender, message);
    g_object_unref (message);
}

static gboolean
log_has (PnNode *node, const gchar *text)
{
    GPtrArray *log = pn_node_get_log (node);
    guint      i;

    for (i = 0; log != NULL && i < log->len; i++)
    {
        const PnLogEntry *entry = g_ptr_array_index (log, i);

        if (strstr (pn_log_entry_get_message (entry), text) != NULL)
            return TRUE;
    }
    return FALSE;
}

static gboolean
error_has (PnNode *node, const gchar *text)
{
    const gchar *error = pn_node_get_error (node);

    return error != NULL && strstr (error, text) != NULL;
}

/* ------------------------------------------------------------------ */
/*  The plain client                                                   */
/* ------------------------------------------------------------------ */

typedef struct
{
    gboolean  done;
    GBytes   *bytes;
} Answer;

static void
on_answer (GObject *source, GAsyncResult *result, gpointer user_data)
{
    Answer *answer = user_data;
    GError *error  = NULL;

    answer->bytes = soup_session_send_and_read_finish (SOUP_SESSION (source),
                                                       result, &error);
    if (error != NULL)
        g_printerr ("no answer: %s\n", error->message);
    g_clear_error (&error);
    answer->done = TRUE;
}

static gboolean
is_answered (gpointer data)
{
    return ((Answer *) data)->done;
}

static gboolean
accept_any_certificate (void)
{
    return TRUE;
}

/* Send a request with the login @credentials ("user:password", or NULL for
 * none) and @body (or NULL).  Returns the status, and in @text, unless that
 * is NULL, the answer, to be freed. */
static guint
request (PnHttpsTunnelReceiver *receiver, const gchar *method,
         const gchar *credentials, const gchar *body, gchar **text)
{
    SoupSession *session = soup_session_new ();
    gchar       *url     = receiver_url (receiver);
    SoupMessage *message = soup_message_new (method, url);
    Answer       answer  = { FALSE, NULL };
    guint        status;

    g_signal_connect (message, "accept-certificate",
                      G_CALLBACK (accept_any_certificate), NULL);
    if (credentials != NULL)
    {
        gchar *code   = g_base64_encode ((const guchar *) credentials,
                                         strlen (credentials));
        gchar *header = g_strconcat ("Basic ", code, NULL);

        soup_message_headers_replace (
                soup_message_get_request_headers (message),
                "Authorization", header);
        g_free (header);
        g_free (code);
    }
    if (body != NULL)
    {
        GBytes *bytes = g_bytes_new (body, strlen (body));

        soup_message_set_request_body_from_bytes (message, "application/json",
                                                  bytes);
        g_bytes_unref (bytes);
    }

    soup_session_send_and_read_async (session, message, G_PRIORITY_DEFAULT,
                                      NULL, on_answer, &answer);
    if (!pn_loopback_wait (is_answered, &answer))
        g_error ("the receiver does not answer");
    status = soup_message_get_status (message);
    if (text != NULL)
        *text = answer.bytes == NULL ? NULL
              : g_strndup (g_bytes_get_data (answer.bytes, NULL),
                           g_bytes_get_size (answer.bytes));

    g_clear_pointer (&answer.bytes, g_bytes_unref);
    g_object_unref (message);
    g_object_unref (session);
    g_free (url);
    return status;
}

/* ------------------------------------------------------------------ */
/*  Tests                                                              */
/* ------------------------------------------------------------------ */

static void
test_round_trip (void)
{
    PnHttpsTunnelReceiver *receiver = make_receiver (NULL);
    PnNode                *sender   = make_sender (receiver, NULL);
    PnMessage             *message  = pn_message_new (NULL, "home/kitchen");

    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (receiver)));

    pn_message_set_id      (message, "id-7");
    pn_message_set_created (message, "2026-01-02T03:04:05Z");
    pn_message_set_double  (message, "value", 21.5);
    pn_message_set_boolean (message, "success", FALSE);
    pn_message_set_string  (message, "output", "\"21,5 °C\"\nárvíz 🙂");
    send_message (sender, message);

    PN_CHECK_CMPINT (n_messages, ==, 1u);
    PN_CHECK (last != NULL && last != message);
    if (last != NULL)
    {
        PN_CHECK_CMPSTR (pn_message_get_topic (last), ==, "home/kitchen");
        PN_CHECK_CMPSTR (pn_message_get_id (last), ==, "id-7");
        PN_CHECK_CMPSTR (pn_message_get_created (last), ==,
                         "2026-01-02T03:04:05Z");
        PN_CHECK (pn_message_get_source (last) == PN_NODE (receiver));
        PN_CHECK (json_object_equal (pn_message_get_data (message),
                                     pn_message_get_data (last)));
    }

    /* The next ones arrive as well, and nothing was worth a log line. */
    send_value (sender, 1.0);
    send_value (sender, 2.0);
    PN_CHECK_CMPINT (n_messages, ==, 3u);
    PN_CHECK_NEAR (pn_test_num (last, "value"), 2.0, 1e-9);
    PN_CHECK_FALSE (log_has (sender, "POST"));

    g_object_unref (message);
    g_object_unref (sender);
    g_object_unref (receiver);
}

static void
test_login (void)
{
    /* A colon ends the user name, but is a character like any other in the
     * password. */
    PnProfile             *login    = new_login ("joe", "p:w é");
    PnProfile             *wrong    = new_login ("joe", "other");
    PnHttpsTunnelReceiver *receiver = make_receiver (login);
    PnNode                *sender   = make_sender (receiver, login);

    send_value (sender, 1.0);
    PN_CHECK_CMPINT (n_messages, ==, 1u);
    PN_CHECK_FALSE (log_has (sender, "POST"));

    g_object_set (sender, "auth-profile", login_ref (wrong), NULL);
    send_value (sender, 2.0);
    PN_CHECK_CMPINT (n_messages, ==, 1u);
    PN_CHECK (log_has (sender, "401"));

    pn_node_clear_log (sender);
    g_object_set (sender, "auth-profile", PN_PROFILE_REF_NONE, NULL);
    send_value (sender, 3.0);
    PN_CHECK_CMPINT (n_messages, ==, 1u);
    PN_CHECK (log_has (sender, "401"));

    g_object_unref (sender);
    g_object_unref (receiver);
    remove_login (wrong);
    remove_login (login);
}

/* Logins that the sender would not send. */
static void
test_refused_logins (void)
{
    static const gchar *const refused[] = {
        NULL, "", ":", "joe", "joe:", ":pw", "joe:p", "joe:pw2", "Joe:pw",
        "pw:joe", "joe:pw:",
    };
    PnProfile             *login    = new_login ("joe", "pw");
    PnHttpsTunnelReceiver *receiver = make_receiver (login);
    guint                  i;

    for (i = 0; i < G_N_ELEMENTS (refused); i++)
        PN_CHECK_CMPINT (request (receiver, "POST", refused[i],
                                  "{\"value\":1}", NULL), ==, 401u);
    /* The banner of the server is behind the login too. */
    PN_CHECK_CMPINT (request (receiver, "GET", NULL, NULL, NULL), ==, 401u);
    PN_CHECK_CMPINT (n_messages, ==, 0u);

    PN_CHECK_CMPINT (request (receiver, "POST", "joe:pw",
                              "{\"value\":1}", NULL), ==, 200u);
    PN_CHECK_CMPINT (n_messages, ==, 1u);

    g_object_unref (receiver);
    remove_login (login);
}

/* With half a login the server is off, and it comes back with the rest. */
static void
test_partial_login (void)
{
    PnProfile             *login    = new_login ("joe", "pw");
    PnHttpsTunnelReceiver *receiver = make_receiver (login);
    PnNode                *sender   = make_sender (receiver, login);
    PnNode                *fresh;

    pn_profile_set_field (login, "password", "");
    PN_CHECK (receiver->server == NULL);
    PN_CHECK (pn_node_get_has_error (PN_NODE (receiver)));
    PN_CHECK (error_has (PN_NODE (receiver), "no password"));
    send_value (sender, 1.0);
    PN_CHECK (log_has (sender, "POST failed"));
    PN_CHECK (log_has (PN_NODE (receiver), "no password"));

    pn_profile_set_field (login, "username", "");
    pn_profile_set_field (login, "password", "pw");
    PN_CHECK (receiver->server == NULL);
    PN_CHECK (error_has (PN_NODE (receiver), "no user name"));
    PN_CHECK_CMPINT (n_messages, ==, 0u);

    pn_profile_set_field (login, "username", "joe");
    PN_CHECK (receiver->server != NULL);
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (receiver)));
    fresh = make_sender (receiver, login);
    send_value (fresh, 2.0);
    PN_CHECK_CMPINT (n_messages, ==, 1u);

    g_object_unref (fresh);
    g_object_unref (sender);
    g_object_unref (receiver);
    remove_login (login);
}

/* Post @body, which the receiver must refuse for the @reason it gives. */
static void
check_refused (PnHttpsTunnelReceiver *receiver, const gchar *body,
               const gchar *reason)
{
    gchar *text = NULL;

    PN_CHECK_CMPINT (request (receiver, "POST", NULL, body, &text), ==, 400u);
    PN_CHECK (text != NULL && strstr (text, reason) != NULL);
    g_free (text);
}

/* `{"a":[[[...]]]}` with @levels arrays. */
static gchar *
nested_body (guint levels)
{
    gchar *open   = g_strnfill (levels, '[');
    gchar *closed = g_strnfill (levels, ']');
    gchar *body   = g_strconcat ("{\"a\":", open, closed, "}", NULL);

    g_free (closed);
    g_free (open);
    return body;
}

static void
test_bad_bodies (void)
{
    static const gchar whole[] =
            "{\"topic\":\"t\",\"data\":{\"list\":[1,2],\"text\":\"abc\"}}";
    PnHttpsTunnelReceiver *receiver = make_receiver (NULL);
    gchar                 *body;
    guint                  i;

    /* Empty, with a length of 0 and without any. */
    PN_CHECK_CMPINT (request (receiver, "POST", NULL, "", NULL), ==, 400u);
    PN_CHECK_CMPINT (request (receiver, "POST", NULL, NULL, NULL), ==, 400u);
    check_refused (receiver, " \n", "JSON");

    /* Cut off at any place. */
    for (i = 1; i < sizeof whole - 1; i++)
    {
        body = g_strndup (whole, i);
        check_refused (receiver, body, "invalid JSON");
        g_free (body);
    }

    body = nested_body (128);
    check_refused (receiver, body, "too deep");
    g_free (body);
    body = nested_body (100000);
    check_refused (receiver, body, "too deep");
    g_free (body);
    PN_CHECK_CMPINT (n_messages, ==, 0u);

    /* The receiver is as good as before, also at the deepest allowed. */
    body = nested_body (127);
    PN_CHECK_CMPINT (request (receiver, "POST", NULL, body, NULL), ==, 200u);
    g_free (body);
    PN_CHECK_CMPINT (request (receiver, "POST", NULL, whole, NULL), ==, 200u);
    PN_CHECK_CMPINT (n_messages, ==, 2u);
    PN_CHECK_CMPSTR (pn_test_str (last, "text"), ==, "abc");

    g_object_unref (receiver);
}

/* ---- a connection that breaks in the middle of the body ---- */

static void
on_client_event (GSocketClient *client, GSocketClientEvent event,
                 GSocketConnectable *connectable, GIOStream *connection,
                 gpointer user_data)
{
    (void) client;
    (void) connectable;
    (void) user_data;

    if (event == G_SOCKET_CLIENT_TLS_HANDSHAKING)
        g_signal_connect (connection, "accept-certificate",
                          G_CALLBACK (accept_any_certificate), NULL);
}

static void
on_connected (GObject *source, GAsyncResult *result, gpointer user_data)
{
    GSocketConnection **connection = user_data;
    GError             *error      = NULL;

    *connection = g_socket_client_connect_to_uri_finish (
            G_SOCKET_CLIENT (source), result, &error);
    if (*connection == NULL)
        g_error ("cannot connect: %s", error->message);
}

static gboolean
is_set (gpointer data)
{
    return *(gpointer *) data != NULL;
}

static void
test_broken_connection (void)
{
    /* What did arrive is a whole message: only the length tells that more
     * was to come. */
    static const char      part[] = "POST / HTTP/1.1\r\nHost: localhost\r\n"
                                    "Content-Type: application/json\r\n"
                                    "Content-Length: 100\r\n\r\n"
                                    "{\"value\":1}";
    PnHttpsTunnelReceiver *receiver   = make_receiver (NULL);
    GSocketClient         *client     = g_socket_client_new ();
    GSocketConnection     *connection = NULL;
    gchar                 *url        = receiver_url (receiver);
    GOutputStream         *output;

    g_socket_client_set_tls (client, TRUE);
    g_signal_connect (client, "event", G_CALLBACK (on_client_event), NULL);
    g_socket_client_connect_to_uri_async (client, url, 443, NULL,
                                          on_connected, &connection);
    PN_CHECK (pn_loopback_wait (is_set, &connection));

    output = g_io_stream_get_output_stream (G_IO_STREAM (connection));
    PN_CHECK (g_output_stream_write_all (output, part, sizeof part - 1,
                                         NULL, NULL, NULL));
    pn_loopback_run (100);
    PN_CHECK_CMPINT (n_messages, ==, 0u);
    PN_CHECK_CMPINT (n_aborted, ==, 0u);

    g_io_stream_close (G_IO_STREAM (connection), NULL, NULL);
    PN_CHECK (pn_loopback_wait_for (&n_aborted, 1));
    PN_CHECK_CMPINT (n_messages, ==, 0u);

    PN_CHECK_CMPINT (request (receiver, "POST", NULL, "{\"value\":2}", NULL),
                     ==, 200u);
    PN_CHECK_CMPINT (n_messages, ==, 1u);

    g_free (url);
    g_object_unref (connection);
    g_object_unref (client);
    g_object_unref (receiver);
}

int
main (int argc, char **argv)
{
    gchar *dir  = g_dir_make_tmp ("pn-https-tunnel-loopback-XXXXXX", NULL);
    gchar *cred = g_build_filename (dir, "credentials.json", NULL);
    gchar *data = g_build_filename (dir, "pipnode", NULL);
    int    rc;

    /* The certificate that the receiver makes goes there too. */
    g_setenv ("XDG_DATA_HOME", dir, TRUE);
    g_setenv ("PIPNODE_CREDENTIALS_FILE", cred, TRUE);

    pn_test_init (&argc, &argv, "pn-https-tunnel-loopback");
    pn_network_register_profile_types (pn_node_factory_get_default ());

    pn_test_add ("round_trip",        test_round_trip);
    pn_test_add ("login",             test_login);
    pn_test_add ("refused_logins",    test_refused_logins);
    pn_test_add ("partial_login",     test_partial_login);
    pn_test_add ("bad_bodies",        test_bad_bodies);
    pn_test_add ("broken_connection", test_broken_connection);
    rc = pn_test_run ();

    g_clear_object (&last);
    pn_test_remove_dir (data);
    pn_test_remove_dir (dir);
    g_free (data);
    g_free (cred);
    g_free (dir);
    return rc;
}
