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

/* Unit tests for PnInject: on activation, emit a message carrying the
 * configured text on data.output and the configured flag on
 * data.success.  An empty text is sent as an empty data.output.  With
 * at-start set, the same once when the worksheet starts. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-flow.h"
#include "pn-inject.h"
#include "pn-knob.h"

typedef struct
{
    guint      count;
    PnMessage *last;
} Capture;

static void
on_emit (PnNode *node, PnMessage *message, gpointer user_data)
{
    Capture *cap = user_data;

    (void) node;
    cap->count++;
    g_clear_object (&cap->last);
    cap->last = g_object_ref (message);
}

static PnInject *
make_node (Capture *cap)
{
    PnInject *node = pn_inject_new ();

    cap->count = 0;
    cap->last  = NULL;
    g_signal_connect (node, "message", G_CALLBACK (on_emit), cap);
    return node;
}

static void
test_fires_default_payload (void)
{
    Capture   cap;
    PnInject *node = make_node (&cap);

    /* A freshly-constructed node ships with a friendly default text and
     * success == TRUE, so it is immediately fireable. */
    pn_inject_fire (node);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_CMPSTR (pn_test_str  (cap.last, "output"), ==,
                     "Injector activated.");
    PN_CHECK        (pn_test_num  (cap.last, "value") == 0.0);
    PN_CHECK        (pn_test_bool (cap.last, "success"));

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_fires_custom_text_and_flag (void)
{
    Capture   cap;
    PnInject *node = make_node (&cap);

    g_object_set (node, "text", "boom", "value", 42.5, "success", FALSE,
                  NULL);
    pn_inject_fire (node);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_CMPSTR (pn_test_str  (cap.last, "output"), ==, "boom");
    PN_CHECK        (pn_test_num  (cap.last, "value") == 42.5);
    PN_CHECK_FALSE  (pn_test_bool (cap.last, "success"));

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_empty_text_fires_value (void)
{
    Capture   cap;
    PnInject *node = make_node (&cap);

    g_object_set (node, "text", "", "value", 21.5, NULL);
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (node)));
    pn_inject_fire (node);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "output"), ==, "");
    PN_CHECK        (pn_test_num (cap.last, "value") == 21.5);
    PN_CHECK        (pn_message_is_valid (cap.last));

    /* An unset text is the same as an empty one. */
    g_object_set (node, "text", NULL, NULL);
    pn_inject_fire (node);

    PN_CHECK_CMPINT (cap.count, ==, 2);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "output"), ==, "");

    g_clear_object (&cap.last);
    g_object_unref (node);
}

/* Runs the idles that are due, as the main loop does after a load. */
static void
run_idles (void)
{
    while (g_main_context_iteration (NULL, FALSE))
        ;
}

static void
test_at_start_off_by_default (void)
{
    Capture   cap;
    PnInject *node     = make_node (&cap);
    gboolean  at_start = TRUE;

    g_object_get (node, "at-start", &at_start, NULL);
    PN_CHECK_FALSE (at_start);

    run_idles ();
    PN_CHECK_CMPINT (cap.count, ==, 0);

    /* Too late for this start. */
    g_object_set (node, "at-start", TRUE, NULL);
    run_idles ();
    PN_CHECK_CMPINT (cap.count, ==, 0);

    g_object_unref (node);
}

static void
test_at_start_fires_once (void)
{
    Capture   cap;
    PnInject *node = make_node (&cap);

    /* Set after construction, in the order the loader does it. */
    g_object_set (node, "at-start", TRUE, "text", "go", "value", 3.0, NULL);
    PN_CHECK_CMPINT (cap.count, ==, 0);

    run_idles ();
    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "output"), ==, "go");
    PN_CHECK        (pn_test_num (cap.last, "value") == 3.0);

    run_idles ();
    PN_CHECK_CMPINT (cap.count, ==, 1);

    /* The button still works. */
    pn_inject_fire (node);
    PN_CHECK_CMPINT (cap.count, ==, 2);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_at_start_node_gone (void)
{
    Capture   cap;
    PnInject *node = make_node (&cap);

    g_object_set (node, "at-start", TRUE, NULL);
    g_object_unref (node);
    run_idles ();
    PN_CHECK_CMPINT (cap.count, ==, 0);
}

/* From a file: the message goes down the wire, with the saved values. */
static void
test_at_start_loaded (void)
{
    static const gchar json[] =
        "{\"format\":\"pipnode\",\"version\":1,\"nodes\":["
        "{\"uuid\":\"00000000-0000-4000-8000-0000000000a1\","
        "\"type\":\"PnInject\",\"position\":{\"x\":0,\"y\":0},"
        "\"properties\":{\"at-start\":true,\"value\":21.5}},"
        "{\"uuid\":\"00000000-0000-4000-8000-0000000000a2\","
        "\"type\":\"PnKnob\",\"position\":{\"x\":200,\"y\":0},"
        "\"properties\":{\"min\":0.0,\"max\":100.0,\"value\":1.0}}],"
        "\"connections\":["
        "{\"source_id\":\"00000000-0000-4000-8000-0000000000a1\","
        "\"target_id\":\"00000000-0000-4000-8000-0000000000a2\"}]}";
    PnFlow      *flow  = pn_flow_new ();
    GError      *error = NULL;
    PnNodeStore *nodes;
    guint        i;
    gboolean     seen  = FALSE;

    PN_CHECK (pn_flow_load_from_data (flow, json, &error));
    g_clear_error (&error);
    run_idles ();

    nodes = pn_flow_get_nodes (flow);
    for (i = 0; i < pn_node_store_get_length (nodes); i++)
    {
        PnNode *node = pn_node_store_get_node (nodes, i);

        if (PN_IS_KNOB (node))
        {
            gdouble value = 0.0;

            g_object_get (node, "value", &value, NULL);
            PN_CHECK_NEAR (value, 21.5, 1e-9);
            seen = TRUE;
        }
    }
    PN_CHECK (seen);

    g_object_unref (flow);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-inject");
    pn_test_add ("fires_default",          test_fires_default_payload);
    pn_test_add ("fires_custom",           test_fires_custom_text_and_flag);
    pn_test_add ("empty_text",             test_empty_text_fires_value);
    pn_test_add ("at_start_off_by_default", test_at_start_off_by_default);
    pn_test_add ("at_start_fires_once",    test_at_start_fires_once);
    pn_test_add ("at_start_node_gone",     test_at_start_node_gone);
    pn_test_add ("at_start_loaded",        test_at_start_loaded);
    return pn_test_run ();
}
