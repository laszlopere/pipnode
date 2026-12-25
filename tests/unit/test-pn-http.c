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

/* Unit tests of the message that PnHttp emits, without the network: the
 * whole tick is driven only with a URL that is refused before anything is
 * sent, and a response or a failed connection is handed straight to the
 * default emit_message vfunc.  What matters is that a failure always leaves a
 * readable `output`, and that a response body is passed on untouched. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"

/* The node's translation unit, for its static helpers. */
#include "pn-http.c"

static PnMessage *g_captured;   /* last message emitted (owned) */
static guint      g_emits;

static void
on_message (PnNode *node, PnMessage *message, gpointer ud)
{
    (void) node;
    (void) ud;
    g_emits++;
    g_clear_object (&g_captured);
    g_captured = g_object_ref (message);
}

/* A node without a worker thread. */
static PnHttp *
make_http (const gchar *url)
{
    PnHttp *self = g_object_new (PN_TYPE_HTTP,
                                 "autostart", FALSE,
                                 "url",       url,
                                 NULL);

    g_emits = 0;
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);
    return self;
}

static void
free_http (PnHttp *self)
{
    g_clear_object (&g_captured);
    g_object_unref (self);
}

/* Hand one result to the default emit_message and deliver the message. */
static void
emit (PnHttp      *self,
      gboolean     ok,
      gint         http_status,
      const gchar *body,
      const gchar *error)
{
    int i;

    PN_HTTP_GET_CLASS (self)->emit_message (self, ok, http_status, body,
                                            error);
    for (i = 0; i < 1000; i++)
        if (!g_main_context_iteration (NULL, FALSE))
            break;
}

static void
check_message (gboolean success, const gchar *output, gint status)
{
    JsonObject *data;

    PN_CHECK_CMPINT (g_emits, ==, 1u);
    PN_CHECK (g_captured != NULL);
    if (g_captured == NULL)
        return;

    data = pn_message_get_data (g_captured);
    PN_CHECK (json_object_get_boolean_member (data, "success") == success);
    PN_CHECK_CMPSTR (json_object_get_string_member (data, "output"), ==,
                     output);
    if (status > 0)
        PN_CHECK_CMPINT (json_object_get_int_member (data, "status"), ==,
                         status);
    else
        PN_CHECK_FALSE (json_object_has_member (data, "status"));
}

static void
test_invalid_url (void)
{
    PnHttp *self = make_http ("not a url");

    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (self));
    check_message (FALSE, "Request failed: invalid URL", 0);
    free_http (self);
}

static void
test_refused_connection (void)
{
    PnHttp *self = make_http ("http://host.invalid/");

    emit (self, FALSE, 0, "", "Could not connect: Connection refused");
    check_message (FALSE,
                   "Request failed: Could not connect: Connection refused", 0);
    free_http (self);
}

static void
test_unknown_reason (void)
{
    PnHttp *self = make_http ("http://host.invalid/");

    emit (self, FALSE, 0, "", NULL);
    check_message (FALSE, "Request failed: unknown error", 0);
    free_http (self);
}

static void
test_response_body (void)
{
    PnHttp *self = make_http ("http://host.invalid/");

    emit (self, TRUE, 200, "{\"a\":1}", NULL);
    check_message (TRUE, "{\"a\":1}", 200);

    /* The body of an error page is passed on too. */
    g_emits = 0;
    emit (self, TRUE, 404, "no such page", NULL);
    check_message (FALSE, "no such page", 404);
    free_http (self);
}

/* What becomes of the bytes of a response: UTF-8 passes unchanged, and
 * anything else becomes a line that says so. */
static void
test_response_text (void)
{
    static const struct
    {
        const gchar *data;
        gsize        len;
        const gchar *text;
    } cases[] = {
        { NULL,                   0, "" },
        { "",                     0, "" },
        { "plain",                5, "plain" },
        { "caf\xc3\xa9 \xe2\x82\xac", 9, "caf\xc3\xa9 \xe2\x82\xac" },
        /* Only @len bytes belong to the response. */
        { "plain\xff",            5, "plain" },
        /* Latin-1, a character cut short, a zero byte. */
        { "caf\xe9",    4, "The response is not valid UTF-8 text (4 bytes)." },
        { "\xe2\x82",   2, "The response is not valid UTF-8 text (2 bytes)." },
        { "a\0b",       3, "The response is not valid UTF-8 text (3 bytes)." },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        gchar *text = response_text (cases[i].data, cases[i].len);

        PN_CHECK_CMPSTR (text, ==, cases[i].text);
        g_free (text);
    }
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-http");
    pn_test_add ("invalid_url",        test_invalid_url);
    pn_test_add ("refused_connection", test_refused_connection);
    pn_test_add ("unknown_reason",     test_unknown_reason);
    pn_test_add ("response_body",      test_response_body);
    pn_test_add ("response_text",      test_response_text);
    return pn_test_run ();
}
