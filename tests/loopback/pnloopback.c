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


#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <gio/gio.h>

#include "pnloopback.h"

/* ------------------------------------------------------------------ */
/*  Waiting                                                            */
/* ------------------------------------------------------------------ */

static gboolean
wait_until (PnLoopbackCond cond, gpointer data, guint ms)
{
    gint64 end = g_get_monotonic_time () + (gint64) ms * 1000;

    while (cond == NULL || !cond (data))
    {
        if (g_get_monotonic_time () >= end)
            return FALSE;
        if (!g_main_context_iteration (NULL, FALSE))
            g_usleep (1000);
    }
    return TRUE;
}

gboolean
pn_loopback_wait (PnLoopbackCond cond, gpointer data)
{
    return wait_until (cond, data, PN_LOOPBACK_PATIENCE);
}

typedef struct
{
    const guint *counter;
    guint        target;
} Counting;

static gboolean
has_reached (gpointer data)
{
    const Counting *c = data;

    return *c->counter >= c->target;
}

gboolean
pn_loopback_wait_for (const guint *counter, guint target)
{
    Counting c = { counter, target };

    return pn_loopback_wait (has_reached, &c);
}

void
pn_loopback_run (guint ms)
{
    wait_until (NULL, NULL, ms);
}

guint16
pn_loopback_free_port (void)
{
    GSocketListener *listener = g_socket_listener_new ();
    GInetAddress    *address  =
            g_inet_address_new_loopback (G_SOCKET_FAMILY_IPV4);
    GSocketAddress  *any      = g_inet_socket_address_new (address, 0);
    GSocketAddress  *bound    = NULL;
    GError          *error    = NULL;
    guint16          port;

    if (!g_socket_listener_add_address (listener, any, G_SOCKET_TYPE_STREAM,
                                        G_SOCKET_PROTOCOL_TCP, NULL,
                                        &bound, &error))
        g_error ("no free port: %s", error->message);
    port = g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (bound));

    g_socket_listener_close (listener);
    g_object_unref (bound);
    g_object_unref (any);
    g_object_unref (address);
    g_object_unref (listener);
    return port;
}

/* ------------------------------------------------------------------ */
/*  The silent server                                                  */
/* ------------------------------------------------------------------ */

struct _PnSilentServer
{
    GSocketService *service;
    GCancellable   *cancellable;
    guint           reading;     /* connections with a read under way */
    guint16         port;
    guint           begun;
    guint           closed;
};

typedef struct
{
    PnSilentServer    *server;
    GSocketConnection *connection;
    gboolean           begun;
    gchar              buffer[4096];
} Client;

static void read_more (Client *client);

static void
on_read (GObject *source, GAsyncResult *result, gpointer user_data)
{
    Client         *client = user_data;
    PnSilentServer *server = client->server;
    GError         *error  = NULL;
    gssize          n;

    n = g_input_stream_read_finish (G_INPUT_STREAM (source), result, &error);
    server->reading--;
    if (n > 0)
    {
        if (!client->begun)
            server->begun++;
        client->begun = TRUE;
        read_more (client);
        return;
    }

    if (client->begun &&
        !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        server->closed++;
    g_clear_error (&error);
    g_object_unref (client->connection);
    g_free (client);
}

static void
read_more (Client *client)
{
    GInputStream *input =
            g_io_stream_get_input_stream (G_IO_STREAM (client->connection));

    client->server->reading++;
    g_input_stream_read_async (input, client->buffer, sizeof client->buffer,
                               G_PRIORITY_DEFAULT,
                               client->server->cancellable, on_read, client);
}

static gboolean
on_incoming (GSocketService    *service,
             GSocketConnection *connection,
             GObject           *source,
             gpointer           user_data)
{
    Client *client = g_new0 (Client, 1);

    (void) service;
    (void) source;

    client->server     = user_data;
    client->connection = g_object_ref (connection);
    read_more (client);
    return TRUE;
}

PnSilentServer *
pn_silent_server_new (void)
{
    PnSilentServer *self    = g_new0 (PnSilentServer, 1);
    GInetAddress   *address =
            g_inet_address_new_loopback (G_SOCKET_FAMILY_IPV4);
    GSocketAddress *any     = g_inet_socket_address_new (address, 0);
    GSocketAddress *bound   = NULL;
    GError         *error   = NULL;

    self->cancellable = g_cancellable_new ();
    self->service     = g_socket_service_new ();
    if (!g_socket_listener_add_address (G_SOCKET_LISTENER (self->service),
                                        any, G_SOCKET_TYPE_STREAM,
                                        G_SOCKET_PROTOCOL_TCP, NULL,
                                        &bound, &error))
        g_error ("the silent server cannot listen: %s", error->message);
    self->port = g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (bound));
    g_signal_connect (self->service, "incoming",
                      G_CALLBACK (on_incoming), self);
    g_socket_service_start (self->service);

    g_object_unref (bound);
    g_object_unref (any);
    g_object_unref (address);
    return self;
}

void
pn_silent_server_free (PnSilentServer *self)
{
    g_socket_service_stop (self->service);
    g_socket_listener_close (G_SOCKET_LISTENER (self->service));
    g_signal_handlers_disconnect_by_data (self->service, self);
    g_cancellable_cancel (self->cancellable);
    while (self->reading > 0)
        g_main_context_iteration (NULL, TRUE);
    g_object_unref (self->service);
    g_object_unref (self->cancellable);
    g_free (self);
}

guint16
pn_silent_server_port (PnSilentServer *self)
{
    return self->port;
}

const guint *
pn_silent_server_begun (PnSilentServer *self)
{
    return &self->begun;
}

const guint *
pn_silent_server_closed (PnSilentServer *self)
{
    return &self->closed;
}
