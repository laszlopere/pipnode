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

#include "pncannedsoup.h"

#include <gio/gio.h>
#include <libsoup/soup.h>
#include <string.h>

typedef struct
{
    guint   status;
    GBytes *body;     /* NULL: no reply    */
    gchar  *reason;   /* error when no reply */
} Reply;

static GQueue  replies = G_QUEUE_INIT;   /* of (Reply *), owned */
static guint   last_status;
static guint   n_requests;
static gchar  *last_url;

static void
reply_free (gpointer data)
{
    Reply *r = data;

    g_clear_pointer (&r->body, g_bytes_unref);
    g_free (r->reason);
    g_free (r);
}

void
pn_canned_reply (guint status, const gchar *body, gssize len)
{
    Reply *r = g_new0 (Reply, 1);

    r->status = status;
    r->body   = g_bytes_new (body, len < 0 ? strlen (body) : (gsize) len);
    g_queue_push_tail (&replies, r);
}

void
pn_canned_failure (const gchar *reason)
{
    Reply *r = g_new0 (Reply, 1);

    r->reason = g_strdup (reason);
    g_queue_push_tail (&replies, r);
}

void
pn_canned_reset (void)
{
    g_queue_clear_full (&replies, reply_free);
    g_clear_pointer (&last_url, g_free);
    last_status = 0;
    n_requests  = 0;
}

guint
pn_canned_requests (void)
{
    return n_requests;
}

const gchar *
pn_canned_last_url (void)
{
    return last_url != NULL ? last_url : "";
}

/* ------------------------------------------------------------------ */
/*  In place of libsoup's                                              */
/* ------------------------------------------------------------------ */

GBytes *
soup_session_send_and_read (SoupSession   *session,
                            SoupMessage   *msg,
                            GCancellable  *cancellable,
                            GError       **error)
{
    Reply  *r = g_queue_pop_head (&replies);
    GBytes *body = NULL;

    (void) session;
    (void) cancellable;

    n_requests++;
    g_free (last_url);
    last_url    = g_uri_to_string (soup_message_get_uri (msg));
    last_status = 0;

    if (r != NULL && r->body != NULL)
    {
        last_status = r->status;
        body        = g_bytes_ref (r->body);
    }
    else
    {
        g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED,
                             r != NULL ? r->reason : "no canned reply");
    }
    if (r != NULL)
        reply_free (r);
    return body;
}

SoupStatus
soup_message_get_status (SoupMessage *msg)
{
    (void) msg;
    return last_status;
}
