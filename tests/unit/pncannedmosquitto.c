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


#include "pncannedmosquitto.h"

#include <string.h>

struct mosquitto
{
    void  *obj;
    void (*on_connect)    (struct mosquitto *, void *, int);
    void (*on_disconnect) (struct mosquitto *, void *, int);
    void (*on_subscribe)  (struct mosquitto *, void *, int, int, const int *);
    void (*on_message)    (struct mosquitto *, void *,
                           const struct mosquitto_message *);
};

static struct mosquitto *client;                    /* created last, or NULL */
static guint             n_clients;
static void            (*at_loop_stop) (void);
static GQueue            results = G_QUEUE_INIT;    /* of GINT_TO_POINTER () */
static GString          *published;

void
pn_canned_connack (int rc)
{
    if (client != NULL && client->on_connect != NULL)
        client->on_connect (client, client->obj, rc);
}

void
pn_canned_suback (int granted_qos)
{
    if (client != NULL && client->on_subscribe != NULL)
        client->on_subscribe (client, client->obj, 1, 1, &granted_qos);
}

void
pn_canned_disconnected (int rc)
{
    if (client != NULL && client->on_disconnect != NULL)
        client->on_disconnect (client, client->obj, rc);
}

void
pn_canned_incoming (const gchar *topic, const gchar *payload)
{
    struct mosquitto_message m = { 0 };

    if (client == NULL || client->on_message == NULL)
        return;

    m.topic      = (char *) topic;
    m.payload    = (void *) payload;
    m.payloadlen = (int) strlen (payload);
    client->on_message (client, client->obj, &m);
}

void
pn_canned_at_loop_stop (void (*func) (void))
{
    at_loop_stop = func;
}

void
pn_canned_publish_result (int err)
{
    g_queue_push_tail (&results, GINT_TO_POINTER (err));
}

const gchar *
pn_canned_published (void)
{
    return published != NULL ? published->str : "";
}

guint
pn_canned_clients (void)
{
    return n_clients;
}

gboolean
pn_canned_has_client (void)
{
    return client != NULL;
}

void
pn_canned_broker_reset (void)
{
    n_clients    = 0;
    at_loop_stop = NULL;
    g_queue_clear (&results);
    if (published != NULL)
        g_string_free (published, TRUE);
    published = NULL;
}

/* ------------------------------------------------------------------ */
/*  In place of libmosquitto's                                         */
/* ------------------------------------------------------------------ */

struct mosquitto *
mosquitto_new (const char *id, bool clean_session, void *obj)
{
    (void) id;
    (void) clean_session;

    client      = g_new0 (struct mosquitto, 1);
    client->obj = obj;
    n_clients++;
    return client;
}

void
mosquitto_destroy (struct mosquitto *mosq)
{
    if (mosq == client)
        client = NULL;
    g_free (mosq);
}

void
mosquitto_connect_callback_set (struct mosquitto *mosq,
        void (*func) (struct mosquitto *, void *, int))
{
    mosq->on_connect = func;
}

void
mosquitto_disconnect_callback_set (struct mosquitto *mosq,
        void (*func) (struct mosquitto *, void *, int))
{
    mosq->on_disconnect = func;
}

void
mosquitto_subscribe_callback_set (struct mosquitto *mosq,
        void (*func) (struct mosquitto *, void *, int, int, const int *))
{
    mosq->on_subscribe = func;
}

void
mosquitto_message_callback_set (struct mosquitto *mosq,
        void (*func) (struct mosquitto *, void *,
                      const struct mosquitto_message *))
{
    mosq->on_message = func;
}

int
mosquitto_reconnect_delay_set (struct mosquitto *mosq, unsigned int delay,
                               unsigned int delay_max, bool exponential)
{
    (void) mosq;
    (void) delay;
    (void) delay_max;
    (void) exponential;
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_username_pw_set (struct mosquitto *mosq, const char *username,
                           const char *password)
{
    (void) mosq;
    (void) username;
    (void) password;
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_tls_set (struct mosquitto *mosq, const char *cafile,
                   const char *capath, const char *certfile,
                   const char *keyfile,
                   int (*pw_callback) (char *, int, int, void *))
{
    (void) mosq;
    (void) cafile;
    (void) capath;
    (void) certfile;
    (void) keyfile;
    (void) pw_callback;
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_tls_insecure_set (struct mosquitto *mosq, bool value)
{
    (void) mosq;
    (void) value;
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_connect_async (struct mosquitto *mosq, const char *host, int port,
                         int keepalive)
{
    (void) mosq;
    (void) host;
    (void) port;
    (void) keepalive;
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_loop_start (struct mosquitto *mosq)
{
    (void) mosq;
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_loop_stop (struct mosquitto *mosq, bool force)
{
    void (*func) (void) = at_loop_stop;

    (void) mosq;
    (void) force;

    at_loop_stop = NULL;
    if (func != NULL)
        func ();
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_disconnect (struct mosquitto *mosq)
{
    (void) mosq;
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_subscribe (struct mosquitto *mosq, int *mid, const char *sub,
                     int qos)
{
    (void) mosq;
    (void) mid;
    (void) sub;
    (void) qos;
    return MOSQ_ERR_SUCCESS;
}

int
mosquitto_publish (struct mosquitto *mosq, int *mid, const char *topic,
                   int payloadlen, const void *payload, int qos, bool retain)
{
    /* An empty queue gives NULL, which is MOSQ_ERR_SUCCESS. */
    int err = GPOINTER_TO_INT (g_queue_pop_head (&results));

    (void) mosq;
    (void) mid;
    (void) qos;
    (void) retain;

    if (err != MOSQ_ERR_SUCCESS)
        return err;

    if (published == NULL)
        published = g_string_new (NULL);
    if (published->len > 0)
        g_string_append_c (published, ' ');
    g_string_append_printf (published, "%s=%.*s", topic, payloadlen,
                            (const char *) payload);
    return MOSQ_ERR_SUCCESS;
}
