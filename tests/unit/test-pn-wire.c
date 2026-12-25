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


/* Unit tests for PnWire: what a target gets of a message, which ports and
 * which ends a wire carries it between, also after it is given others, and
 * wires and nodes that go away while a message is on its way over them.  The
 * nodes are of a throwaway class that hands each message to a function of
 * the test. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "pntest.h"
#include "pn-flow.h"
#include "pn-node.h"
#include "pn-node-store.h"
#include "pn-wire.h"
#include "pn-wire-store.h"

/* --- a node that calls back ------------------------------------------ */

#define PROBE_TYPE_NODE (probe_node_get_type ())
G_DECLARE_FINAL_TYPE (ProbeNode, probe_node, PROBE, NODE, PnNode)

typedef void (*ProbeFunc) (ProbeNode *self, PnMessage *message);

struct _ProbeNode
{
    PnNode     parent_instance;
    ProbeFunc  func;        /* called on each message, may be %NULL */
    guint      received;
    gint       input;       /* what the last message came in on */
    gdouble    value;       /* data.value of it, before @func */
};

G_DEFINE_TYPE (ProbeNode, probe_node, PN_TYPE_NODE)

static void
probe_node_receive (PnNode *node, PnMessage *message)
{
    ProbeNode *self = PROBE_NODE (node);

    self->received++;
    self->input = pn_node_current_input ();
    self->value = pn_test_num (message, "value");
    if (self->func != NULL)
        self->func (self, message);
}

static void
probe_node_class_init (ProbeNodeClass *klass)
{
    PN_NODE_CLASS (klass)->class_name = "Probe Node";
    PN_NODE_CLASS (klass)->receive    = probe_node_receive;
}

static void
probe_node_init (ProbeNode *self)
{
    pn_node_set_class_name (PN_NODE (self), "Probe Node");
}

static ProbeNode *
probe_new (ProbeFunc func)
{
    ProbeNode *node = g_object_new (PROBE_TYPE_NODE, NULL);

    node->func = func;
    return node;
}

static void
send_value (ProbeNode *source, gdouble value, gint output)
{
    PnMessage *message = pn_message_new (PN_NODE (source), "topic");

    pn_message_set_double (message, "value", value);
    pn_node_emit_message_on_output (PN_NODE (source), message, output);
    g_object_unref (message);
}

/* --- a document, for the wires that are removed ----------------------- */

static PnFlow    *flow;         /* the one of the running test */
static ProbeNode *source;
static ProbeNode *first;        /* cleared when the node is freed */
static ProbeNode *second;
static PnWire    *to_first;     /* cleared when the wire is freed */
static PnWire    *to_second;

/* A node that only the document holds. */
static ProbeNode *
flow_probe (ProbeFunc func, ProbeNode **watch)
{
    ProbeNode *node = probe_new (func);

    pn_flow_add_node (flow, PN_NODE (node));
    *watch = node;
    g_object_add_weak_pointer (G_OBJECT (node), (gpointer *) watch);
    g_object_unref (node);
    return node;
}

static void
flow_wire (ProbeNode *target, PnWire **watch)
{
    PnWire *wire = pn_wire_new (PN_NODE (source), PN_NODE (target));

    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    *watch = wire;
    g_object_add_weak_pointer (G_OBJECT (wire), (gpointer *) watch);
    g_object_unref (wire);
}

/* @source with a wire to @first, whose function is @func, and then one to
 * @second. */
static void
flow_setup (ProbeFunc func)
{
    flow = pn_flow_new ();
    flow_probe (NULL, &source);
    flow_probe (func, &first);
    flow_probe (NULL, &second);
    flow_wire (first, &to_first);
    flow_wire (second, &to_second);
}

/* Nothing may be left of the document, whatever was removed on the way. */
static void
flow_teardown (void)
{
    g_clear_object (&flow);
    PN_CHECK (source == NULL);
    PN_CHECK (first == NULL);
    PN_CHECK (second == NULL);
    PN_CHECK (to_first == NULL);
    PN_CHECK (to_second == NULL);
}

/* ------------------------------------------------------------------ */

static void
change_all (ProbeNode *self, PnMessage *message)
{
    JsonObject *nested = json_node_get_object (
            pn_message_get_member (message, "nested"));

    (void) self;
    pn_message_set_double (message, "value", -1.0);
    pn_message_set_string (message, "added", "x");
    pn_message_set_id (message, "changed");
    json_object_set_int_member (nested, "deep", -1);
}

static void
check_unchanged (PnMessage *message)
{
    JsonNode *nested = pn_message_get_member (message, "nested");

    PN_CHECK (pn_test_num (message, "value") == 5.0);
    PN_CHECK_FALSE (pn_test_has (message, "added"));
    PN_CHECK_CMPSTR (pn_message_get_id (message), ==, "original");
    PN_CHECK_CMPINT (json_object_get_int_member (
                         json_node_get_object (nested), "deep"), ==, 7);
}

static void
expect_unchanged (ProbeNode *self, PnMessage *message)
{
    (void) self;
    check_unchanged (message);
}

/* What a target does to its message is seen neither by the next target nor
 * by the sender, also deep in the data. */
static void
test_target_changes_message (void)
{
    PnMessage  *message;
    JsonObject *nested = json_object_new ();
    JsonNode   *node   = json_node_new (JSON_NODE_OBJECT);

    flow_setup (change_all);
    second->func = expect_unchanged;

    json_object_set_int_member (nested, "deep", 7);
    json_node_take_object (node, nested);
    message = pn_message_new (PN_NODE (source), "topic");
    pn_message_set_double (message, "value", 5.0);
    pn_message_set_member (message, "nested", node);
    pn_message_set_id     (message, "original");

    pn_node_emit_message (PN_NODE (source), message);
    PN_CHECK_CMPINT (first->received, ==, 1u);
    PN_CHECK_CMPINT (second->received, ==, 1u);
    check_unchanged (message);
    check_unchanged (pn_node_get_last_output_message (PN_NODE (source)));

    g_object_unref (message);
    flow_teardown ();
}

/* A wire carries what leaves by its output, to its input. */
static void
test_ports (void)
{
    ProbeNode *from = probe_new (NULL);
    ProbeNode *to   = probe_new (NULL);
    PnWire    *wire;

    pn_node_set_n_outputs (PN_NODE (from), 3);
    pn_node_set_n_inputs  (PN_NODE (to), 3);
    wire = pn_wire_new_ports (PN_NODE (from), 1, PN_NODE (to), 2);

    send_value (from, 1.0, 0);
    send_value (from, 2.0, 2);
    PN_CHECK_CMPINT (to->received, ==, 0u);
    send_value (from, 3.0, 1);
    PN_CHECK_CMPINT (to->received, ==, 1u);
    PN_CHECK_CMPINT (to->input, ==, 2);
    PN_CHECK (to->value == 3.0);

    pn_wire_set_source_output (wire, 2);
    pn_wire_set_target_input  (wire, 1);
    send_value (from, 4.0, 1);
    PN_CHECK_CMPINT (to->received, ==, 1u);
    send_value (from, 5.0, 2);
    PN_CHECK_CMPINT (to->received, ==, 2u);
    PN_CHECK_CMPINT (to->input, ==, 1);

    g_object_unref (wire);
    g_object_unref (to);
    g_object_unref (from);
}

/* Given other ends, a wire carries messages between these only, once each,
 * and lets go of the nodes it had. */
static void
test_rewiring (void)
{
    ProbeNode *a = probe_new (NULL), *b = probe_new (NULL);
    ProbeNode *x = probe_new (NULL), *y = probe_new (NULL);
    PnWire    *wire = pn_wire_new (NULL, NULL);
    guint      told = 0;

    g_object_add_weak_pointer (G_OBJECT (a), (gpointer *) &a);
    g_object_add_weak_pointer (G_OBJECT (x), (gpointer *) &x);
    g_signal_connect_swapped (wire, "notify::source",
                              G_CALLBACK (g_atomic_int_inc), &told);
    g_signal_connect_swapped (wire, "notify::target",
                              G_CALLBACK (g_atomic_int_inc), &told);

    /* With one end only there is nowhere to go. */
    pn_wire_set_source (wire, PN_NODE (a));
    send_value (a, 1.0, 0);
    pn_wire_set_target (wire, PN_NODE (x));
    send_value (a, 2.0, 0);
    PN_CHECK_CMPINT (x->received, ==, 1u);
    PN_CHECK (x->value == 2.0);
    PN_CHECK_CMPINT (told, ==, 2u);

    /* The same ends again: no second subscription, no notification. */
    pn_wire_set_source (wire, PN_NODE (a));
    pn_wire_set_target (wire, PN_NODE (x));
    send_value (a, 3.0, 0);
    PN_CHECK_CMPINT (x->received, ==, 2u);
    PN_CHECK_CMPINT (told, ==, 2u);

    pn_wire_set_source (wire, PN_NODE (b));
    PN_CHECK (pn_wire_get_source (wire) == PN_NODE (b));
    send_value (a, 4.0, 0);
    PN_CHECK_CMPINT (x->received, ==, 2u);
    send_value (b, 5.0, 0);
    PN_CHECK_CMPINT (x->received, ==, 3u);

    pn_wire_set_target (wire, PN_NODE (y));
    PN_CHECK (pn_wire_get_target (wire) == PN_NODE (y));
    send_value (b, 6.0, 0);
    PN_CHECK_CMPINT (x->received, ==, 3u);
    PN_CHECK_CMPINT (y->received, ==, 1u);
    PN_CHECK_CMPINT (told, ==, 4u);

    g_object_unref (a);
    g_object_unref (x);
    PN_CHECK (a == NULL);
    PN_CHECK (x == NULL);

    /* Back to a source it had, and then to none. */
    pn_wire_disconnect (wire);
    PN_CHECK (pn_wire_get_source (wire) == NULL);
    PN_CHECK (pn_wire_get_target (wire) == NULL);
    send_value (b, 7.0, 0);
    PN_CHECK_CMPINT (y->received, ==, 1u);
    pn_wire_set_source (wire, PN_NODE (b));
    pn_wire_set_target (wire, PN_NODE (y));
    send_value (b, 8.0, 0);
    PN_CHECK_CMPINT (y->received, ==, 2u);

    /* A wire that is freed is off the source. */
    g_object_unref (wire);
    send_value (b, 9.0, 0);
    PN_CHECK_CMPINT (y->received, ==, 2u);
    PN_CHECK_CMPINT (G_OBJECT (b)->ref_count, ==, 1u);
    PN_CHECK_CMPINT (G_OBJECT (y)->ref_count, ==, 1u);

    g_object_unref (b);
    g_object_unref (y);
}

static void
on_passed (PnWire *wire, PnMessage *message, GString *log)
{
    g_string_append_printf (log, "%s%.0f ",
                            wire == to_first ? "first" : "second",
                            pn_test_num (message, "value"));
}

/* Set by the test that counts what was announced before a delivery. */
static GString *passed;
static gsize    passed_before;

static void
note_passed (ProbeNode *self, PnMessage *message)
{
    (void) self;
    (void) message;
    passed_before = passed->len;
}

/* Each crossing is announced, before the target gets the message. */
static void
test_message_passed (void)
{
    passed = g_string_new (NULL);
    flow_setup (note_passed);
    g_signal_connect (to_first,  "message-passed",
                      G_CALLBACK (on_passed), passed);
    g_signal_connect (to_second, "message-passed",
                      G_CALLBACK (on_passed), passed);

    send_value (source, 1.0, 0);
    PN_CHECK_CMPSTR (passed->str, ==, "first1 second1 ");
    PN_CHECK_CMPINT (passed_before, ==, strlen ("first1 "));

    /* Not what leaves by another output. */
    send_value (source, 2.0, 1);
    PN_CHECK_CMPSTR (passed->str, ==, "first1 second1 ");

    flow_teardown ();
    g_string_free (passed, TRUE);
    passed = NULL;
}

/* ---- removed during a delivery ---- */

static void
remove_wire (PnWire *wire)
{
    if (wire != NULL)
        pn_wire_store_remove (pn_flow_get_wires (flow), wire);
}

static void
remove_own_wire (ProbeNode *self, PnMessage *message)
{
    remove_wire (to_first);

    /* The message is still there to be read. */
    PN_CHECK (pn_test_num (message, "value") == self->value);
}

static void
test_own_wire_removed (void)
{
    flow_setup (remove_own_wire);

    send_value (source, 1.0, 0);
    PN_CHECK (to_first == NULL);
    PN_CHECK_CMPINT (first->received, ==, 1u);
    PN_CHECK_CMPINT (second->received, ==, 1u);

    send_value (source, 2.0, 0);
    PN_CHECK_CMPINT (first->received, ==, 1u);
    PN_CHECK_CMPINT (second->received, ==, 2u);

    flow_teardown ();
}

static void
remove_other_wire (ProbeNode *self, PnMessage *message)
{
    (void) self;
    (void) message;
    remove_wire (to_second);
}

/* The message that is on its way does not go over it any more. */
static void
test_other_wire_removed (void)
{
    flow_setup (remove_other_wire);

    send_value (source, 1.0, 0);
    PN_CHECK (to_second == NULL);
    PN_CHECK_CMPINT (first->received, ==, 1u);
    PN_CHECK_CMPINT (second->received, ==, 0u);

    flow_teardown ();
}

static void
remove_own_node (ProbeNode *self, PnMessage *message)
{
    pn_flow_remove_node (flow, PN_NODE (self));

    /* It must not be freed while it is at work. */
    PN_CHECK (first == self);
    PN_CHECK (pn_test_num (message, "value") == 1.0);
}

static void
test_target_removed (void)
{
    flow_setup (remove_own_node);

    send_value (source, 1.0, 0);
    PN_CHECK (first == NULL);
    PN_CHECK (to_first == NULL);
    PN_CHECK_CMPINT (second->received, ==, 1u);

    flow_teardown ();
}

static void
remove_source (ProbeNode *self, PnMessage *message)
{
    (void) self;
    (void) message;
    pn_flow_remove_node (flow, PN_NODE (source));
    PN_CHECK (source != NULL);
}

static void
test_source_removed (void)
{
    flow_setup (remove_source);

    send_value (source, 1.0, 0);
    PN_CHECK (source == NULL);
    PN_CHECK (to_first == NULL);
    PN_CHECK (to_second == NULL);
    PN_CHECK_CMPINT (first->received, ==, 1u);
    PN_CHECK_CMPINT (second->received, ==, 0u);

    flow_teardown ();
}

static void
on_passed_remove (PnWire *wire, PnMessage *message, gpointer data)
{
    (void) message;
    (void) data;
    remove_wire (wire);
}

/* Removed by somebody who is told of the crossing, before the delivery. */
static void
test_removed_when_passed (void)
{
    flow_setup (NULL);
    g_signal_connect (to_first, "message-passed",
                      G_CALLBACK (on_passed_remove), NULL);

    send_value (source, 1.0, 0);
    PN_CHECK (to_first == NULL);
    PN_CHECK_CMPINT (first->received, ==, 0u);
    PN_CHECK_CMPINT (second->received, ==, 1u);

    flow_teardown ();
}

static void
rewire_to_second (ProbeNode *self, PnMessage *message)
{
    (void) self;
    (void) message;
    pn_wire_set_target (to_first, PN_NODE (second));
}

/* A new target gets the next message, not the one just delivered. */
static void
test_rewired_during_delivery (void)
{
    flow_setup (rewire_to_second);

    send_value (source, 1.0, 0);
    PN_CHECK_CMPINT (first->received, ==, 1u);
    PN_CHECK_CMPINT (second->received, ==, 1u);
    send_value (source, 2.0, 0);
    PN_CHECK_CMPINT (first->received, ==, 1u);
    PN_CHECK_CMPINT (second->received, ==, 3u);

    flow_teardown ();
}

static void
test_uuid (void)
{
    PnWire *a = pn_wire_new (NULL, NULL);
    PnWire *b = pn_wire_new (NULL, NULL);
    gchar  *old = g_strdup (pn_wire_get_uuid (a));

    PN_CHECK (g_uuid_string_is_valid (old));
    PN_CHECK_CMPSTR (old, !=, pn_wire_get_uuid (b));

    pn_wire_set_uuid (a, "mine");
    PN_CHECK_CMPSTR (pn_wire_get_uuid (a), ==, "mine");
    pn_wire_set_uuid (a, "");
    PN_CHECK (g_uuid_string_is_valid (pn_wire_get_uuid (a)));
    PN_CHECK_CMPSTR (pn_wire_get_uuid (a), !=, old);

    g_free (old);
    g_object_unref (a);
    g_object_unref (b);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-wire");

    pn_test_add ("target_changes_message", test_target_changes_message);
    pn_test_add ("ports",                 test_ports);
    pn_test_add ("rewiring",              test_rewiring);
    pn_test_add ("message_passed",        test_message_passed);
    pn_test_add ("own_wire_removed",      test_own_wire_removed);
    pn_test_add ("other_wire_removed",    test_other_wire_removed);
    pn_test_add ("target_removed",        test_target_removed);
    pn_test_add ("source_removed",        test_source_removed);
    pn_test_add ("removed_when_passed",   test_removed_when_passed);
    pn_test_add ("rewired_in_delivery",   test_rewired_during_delivery);
    pn_test_add ("uuid",                  test_uuid);

    return pn_test_run ();
}
