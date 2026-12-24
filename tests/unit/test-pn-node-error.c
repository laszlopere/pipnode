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
 * nothing changes, and nothing of it reaches the save file.
 *
 * Also the loop guard: a loop of wires marks a node on it and no node
 * beside it, the node's own error does not touch that mark, and the mark
 * goes when a message gets through or the loop is cut. */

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

/* ---- the loop guard ---- */

/* Passes every message on, unless its gate is shut, and reports itself
 * healthy on each, the way many nodes do. */
#define TEST_TYPE_RELAY (test_relay_get_type ())
G_DECLARE_FINAL_TYPE (TestRelay, test_relay, TEST, RELAY, PnNode)

struct _TestRelay
{
    PnNode   parent_instance;
    gboolean shut;
    guint    n_received;
};

G_DEFINE_TYPE (TestRelay, test_relay, PN_TYPE_NODE)

static void
test_relay_receive (PnNode *node, PnMessage *message)
{
    TestRelay *self = TEST_RELAY (node);

    self->n_received++;
    if (!self->shut)
        pn_node_emit_message (node, message);
    pn_node_set_error (node, NULL);
}

static void
test_relay_class_init (TestRelayClass *klass)
{
    PN_NODE_CLASS (klass)->receive = test_relay_receive;
}

static void
test_relay_init (TestRelay *self)
{
    pn_node_set_class_name (PN_NODE (self), "Relay");
}

/* A <-> B, and Beside hanging off B. */
typedef struct
{
    PnFlow    *flow;
    TestRelay *a, *b, *beside;
    PnWire    *back;            /* B -> A, borrowed */
} Loop;

static TestRelay *
add_relay (PnFlow *flow)
{
    TestRelay *relay = g_object_new (TEST_TYPE_RELAY, NULL);

    pn_flow_add_node (flow, PN_NODE (relay));
    g_object_unref (relay);     /* the flow holds it */
    return relay;
}

static PnWire *
add_wire (PnFlow *flow, TestRelay *from, TestRelay *to)
{
    PnWire *wire = pn_wire_new (PN_NODE (from), PN_NODE (to));

    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    g_object_unref (wire);
    return wire;
}

static void
loop_init (Loop *loop)
{
    loop->flow   = pn_flow_new ();
    loop->a      = add_relay (loop->flow);
    loop->b      = add_relay (loop->flow);
    loop->beside = add_relay (loop->flow);
    add_wire (loop->flow, loop->a, loop->b);
    add_wire (loop->flow, loop->b, loop->beside);
    loop->back = add_wire (loop->flow, loop->b, loop->a);
}

static void
send (TestRelay *relay)
{
    PnMessage *message = pn_message_new (NULL, NULL);

    pn_node_receive_message (PN_NODE (relay), message);
    g_object_unref (message);
}

static gboolean
is_marked (TestRelay *relay)
{
    const gchar *text = pn_node_get_error (PN_NODE (relay));

    return pn_node_get_has_error (PN_NODE (relay)) &&
           text != NULL && strstr (text, "loop") != NULL;
}

static void
test_loop_marks_node (void)
{
    Loop loop;
    Seen seen = { 0 };

    loop_init (&loop);
    send (loop.a);

    /* 256 receives, then the guard stops the one going into A. */
    PN_CHECK_CMPINT (loop.a->n_received, ==, 128);
    PN_CHECK_CMPINT (loop.b->n_received, ==, 128);
    PN_CHECK       (is_marked (loop.a));
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (loop.b)));
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (loop.beside)));
    PN_CHECK_CMPINT (pn_node_get_log (PN_NODE (loop.a))->len, ==, 1);

    /* Around again: still marked, and quietly so. */
    watch (PN_NODE (loop.a), &seen);
    send (loop.a);
    PN_CHECK        (is_marked (loop.a));
    PN_CHECK_CMPINT (seen.n_flag, ==, 0);
    PN_CHECK_CMPINT (seen.n_text, ==, 0);
    PN_CHECK_CMPINT (pn_node_get_log (PN_NODE (loop.a))->len, ==, 1);

    g_object_unref (loop.flow);
}

static void
test_loop_and_own_error (void)
{
    Loop    loop;
    PnNode *a;

    loop_init (&loop);
    a = PN_NODE (loop.a);
    send (loop.a);

    pn_node_set_error (a, "its own");
    PN_CHECK (is_marked (loop.a));
    pn_node_set_error (a, NULL);
    PN_CHECK (is_marked (loop.a));

    /* The node's own error comes to light again after the loop. */
    pn_node_set_error (a, "its own");
    pn_node_forget_loop (a);
    PN_CHECK        (pn_node_get_has_error (a));
    PN_CHECK_CMPSTR (pn_node_get_error (a), ==, "its own");

    g_object_unref (loop.flow);
}

static void
test_loop_ends (void)
{
    Loop loop;

    loop_init (&loop);

    /* A message gets through. */
    send (loop.a);
    PN_CHECK (is_marked (loop.a));
    loop.b->shut = TRUE;
    send (loop.a);
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (loop.a)));

    /* A node on the loop is disabled. */
    loop.b->shut = FALSE;
    send (loop.a);
    PN_CHECK (is_marked (loop.a));
    pn_node_set_disabled (PN_NODE (loop.b), TRUE);
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (loop.a)));

    /* A wire of the loop is removed. */
    pn_node_set_disabled (PN_NODE (loop.b), FALSE);
    send (loop.a);
    PN_CHECK (is_marked (loop.a));
    pn_wire_store_remove (pn_flow_get_wires (loop.flow), loop.back);
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (loop.a)));

    g_object_unref (loop.flow);
}

/* No loop, only more nodes in a row than the guard lets through. */
static void
test_long_chain (void)
{
    PnFlow      *flow = pn_flow_new ();
    TestRelay   *relays[258];
    const gchar *text;
    guint        i;

    for (i = 0; i < G_N_ELEMENTS (relays); i++)
    {
        relays[i] = add_relay (flow);
        if (i > 0)
            add_wire (flow, relays[i - 1], relays[i]);
    }

    send (relays[0]);
    PN_CHECK_CMPINT (relays[255]->n_received, ==, 1);
    PN_CHECK_CMPINT (relays[256]->n_received, ==, 0);
    PN_CHECK_FALSE  (pn_node_get_has_error (PN_NODE (relays[255])));
    PN_CHECK        (pn_node_get_has_error (PN_NODE (relays[256])));
    PN_CHECK_FALSE  (pn_node_get_has_error (PN_NODE (relays[257])));

    text = pn_node_get_error (PN_NODE (relays[256]));
    PN_CHECK (text != NULL && strstr (text, "loop") == NULL);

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
    pn_test_add ("loop_marks_node",    test_loop_marks_node);
    pn_test_add ("loop_and_own_error", test_loop_and_own_error);
    pn_test_add ("loop_ends",          test_loop_ends);
    pn_test_add ("long_chain",         test_long_chain);
    return pn_test_run ();
}
