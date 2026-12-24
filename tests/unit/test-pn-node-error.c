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

/* Headless unit test for the error state of a node: the flag and the
 * text that tells what is wrong.
 *
 * No network, no display.  Pinned here: the text and the flag move
 * together, the bare flag of older nodes still works, both fields are
 * in place when either notification arrives, nothing is notified when
 * nothing changes, and nothing of it reaches the save file. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "pntest.h"
#include "pn-flow.h"
#include "pn-inject.h"
#include "pn-node.h"

typedef struct
{
    guint n_flag;
    guint n_text;
    guint n_mismatch;   /* notifications that saw a half-set state */
    gboolean flag;      /* what the handlers expect to read */
    const gchar *text;
} Seen;

static void
on_notify (GObject *object, GParamSpec *pspec, gpointer user_data)
{
    Seen *seen = user_data;

    if (g_strcmp0 (pspec->name, "has-error") == 0)
        seen->n_flag++;
    else
        seen->n_text++;

    if (pn_node_get_has_error (PN_NODE (object)) != seen->flag ||
        g_strcmp0 (pn_node_get_error (PN_NODE (object)), seen->text) != 0)
        seen->n_mismatch++;
}

static void
watch (PnNode *node, Seen *seen)
{
    g_signal_connect (node, "notify::has-error",
                      G_CALLBACK (on_notify), seen);
    g_signal_connect (node, "notify::error-text",
                      G_CALLBACK (on_notify), seen);
}

static void
test_set_and_clear (void)
{
    PnNode *node = pn_node_new ();
    gchar  *text = NULL;

    PN_CHECK_FALSE (pn_node_get_has_error (node));
    PN_CHECK       (pn_node_get_error (node) == NULL);

    pn_node_set_error (node, "No host is set.");
    PN_CHECK        (pn_node_get_has_error (node));
    PN_CHECK_CMPSTR (pn_node_get_error (node), ==, "No host is set.");

    /* The property D-Bus clients read. */
    g_object_get (node, "error-text", &text, NULL);
    PN_CHECK_CMPSTR (text, ==, "No host is set.");
    g_free (text);

    pn_node_set_error (node, NULL);
    PN_CHECK_FALSE (pn_node_get_has_error (node));
    PN_CHECK       (pn_node_get_error (node) == NULL);

    /* An empty text is no error. */
    pn_node_set_error (node, "x");
    pn_node_set_error (node, "");
    PN_CHECK_FALSE (pn_node_get_has_error (node));
    PN_CHECK       (pn_node_get_error (node) == NULL);

    g_object_unref (node);
}

static void
test_bare_flag (void)
{
    PnNode *node = pn_node_new ();

    pn_node_set_has_error (node, TRUE);
    PN_CHECK (pn_node_get_has_error (node));
    PN_CHECK (pn_node_get_error (node) == NULL);

    /* Raising the flag again keeps the reason, dropping it drops it. */
    pn_node_set_error (node, "why");
    pn_node_set_has_error (node, TRUE);
    PN_CHECK_CMPSTR (pn_node_get_error (node), ==, "why");
    pn_node_set_has_error (node, FALSE);
    PN_CHECK_FALSE (pn_node_get_has_error (node));
    PN_CHECK       (pn_node_get_error (node) == NULL);

    g_object_unref (node);
}

static void
test_notify (void)
{
    PnNode *node = pn_node_new ();
    Seen    seen = { 0 };

    watch (node, &seen);

    seen.flag = TRUE;
    seen.text = "one";
    pn_node_set_error (node, "one");
    PN_CHECK_CMPINT (seen.n_flag, ==, 1);
    PN_CHECK_CMPINT (seen.n_text, ==, 1);

    /* The same again: silence. */
    pn_node_set_error (node, "one");
    PN_CHECK_CMPINT (seen.n_flag, ==, 1);
    PN_CHECK_CMPINT (seen.n_text, ==, 1);

    /* Another reason: only the text changed. */
    seen.text = "two";
    pn_node_set_error (node, "two");
    PN_CHECK_CMPINT (seen.n_flag, ==, 1);
    PN_CHECK_CMPINT (seen.n_text, ==, 2);

    /* Its own text handed back is not a freed string. */
    pn_node_set_error (node, pn_node_get_error (node));
    PN_CHECK_CMPSTR (pn_node_get_error (node), ==, "two");

    seen.flag = FALSE;
    seen.text = NULL;
    pn_node_set_error (node, NULL);
    PN_CHECK_CMPINT (seen.n_flag, ==, 2);
    PN_CHECK_CMPINT (seen.n_text, ==, 3);

    PN_CHECK_CMPINT (seen.n_mismatch, ==, 0);
    g_object_unref (node);
}

static void
test_not_saved (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *node = g_object_new (PN_TYPE_INJECT, NULL);
    gchar  *json;

    pn_flow_add_node (flow, node);
    pn_flow_set_modified (flow, FALSE);

    pn_node_set_error (node, "only for now");
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    json = pn_flow_to_string (flow);
    PN_CHECK (json != NULL);
    PN_CHECK (strstr (json, "only for now") == NULL);
    PN_CHECK (strstr (json, "error-text") == NULL);
    g_free (json);

    g_object_unref (node);
    g_object_unref (flow);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-node-error");
    pn_test_add ("set_and_clear", test_set_and_clear);
    pn_test_add ("bare_flag",     test_bare_flag);
    pn_test_add ("notify",        test_notify);
    pn_test_add ("not_saved",     test_not_saved);
    return pn_test_run ();
}
