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

/* Unit tests for PnHistory — the document undo/redo stack.  A restore
 * builds the nodes that changed anew, so their old pointers go stale:
 * most assertions therefore inspect the serialised document (does it
 * still mention a distinguishing value, how many nodes does it hold)
 * rather than reading a node directly.  The nodes that did not change,
 * or only moved, must stay the same objects, with what they hold.  The coalesced record→idle path needs a
 * main loop, so most tests drive the synchronous commit_now / freeze /
 * thaw entry points; one test pumps the loop to cover the idle path. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "pntest.h"
#include "pn-flow.h"
#include "pn-history.h"
#include "pn-node.h"
#include "pn-node-store.h"
#include "pn-inject.h"
#include "pn-delay.h"
#include "pn-graph.h"
#include "pn-wire.h"
#include "pn-wire-store.h"

/* TRUE iff the document's JSON currently mentions @needle.  The JSON holds
 * random UUIDs too: a needle of hexadecimal digits only may be in one. */
static gboolean
flow_has (PnFlow *flow, const gchar *needle)
{
    gchar   *json = pn_flow_to_string (flow);
    gboolean hit  = json != NULL && strstr (json, needle) != NULL;
    g_free (json);
    return hit;
}

static guint
flow_node_count (PnFlow *flow)
{
    return pn_node_store_get_length (pn_flow_get_nodes (flow));
}

/* A flow holding one PnInject node, with a clean history baselined on
 * that state and both stacks empty. */
static PnFlow *
make_history_flow (PnHistory **out_hist)
{
    PnFlow    *flow = pn_flow_new ();
    PnNode    *node = PN_NODE (pn_inject_new ());
    PnHistory *h;

    pn_flow_add_node (flow, node);
    h = pn_flow_get_history (flow);

    PN_CHECK (h != NULL);

    /* Drop the step the add scheduled and rebaseline here. */
    pn_history_clear (h);
    PN_CHECK_FALSE (pn_history_can_undo (h));
    PN_CHECK_FALSE (pn_history_can_redo (h));

    if (out_hist != NULL)
        *out_hist = h;
    return flow;
}

/* ------------------------------------------------------------------ */

/* A committed property edit can be undone and redone, and the stack
 * availability flips correctly at each end. */
static void
test_commit_undo_redo (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

    PN_CHECK_FALSE (flow_has (flow, "boom"));

    g_object_set (node, "text", "boom", NULL);
    pn_history_commit_now (h);
    PN_CHECK (pn_history_can_undo (h));
    PN_CHECK_FALSE (pn_history_can_redo (h));
    PN_CHECK (flow_has (flow, "boom"));

    pn_history_undo (h);
    PN_CHECK_FALSE (pn_history_can_undo (h));
    PN_CHECK (pn_history_can_redo (h));
    PN_CHECK_FALSE (flow_has (flow, "boom"));

    pn_history_redo (h);
    PN_CHECK (pn_history_can_undo (h));
    PN_CHECK_FALSE (pn_history_can_redo (h));
    PN_CHECK (flow_has (flow, "boom"));

    g_object_unref (flow);
}

/* Committing with nothing changed since the baseline records no step. */
static void
test_noop_commit_records_nothing (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);

    pn_history_commit_now (h);
    PN_CHECK_FALSE (pn_history_can_undo (h));

    g_object_unref (flow);
}

/* A freeze/thaw span collapses several edits into one undo step, and a
 * frozen span that changed nothing records no step at all. */
static void
test_freeze_collapses_to_one_step (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

    pn_history_freeze (h);
    g_object_set (node, "text", "first", NULL);
    g_object_set (node, "text", "second", NULL);
    g_object_set (node, "text", "third", NULL);
    pn_history_thaw (h);

    /* Exactly one step: a single undo returns to the clean baseline. */
    PN_CHECK (pn_history_can_undo (h));
    pn_history_undo (h);
    PN_CHECK_FALSE (pn_history_can_undo (h));
    PN_CHECK_FALSE (flow_has (flow, "third"));

    /* An empty frozen span (a drag that went nowhere) records nothing. */
    pn_history_redo (h);            /* back to "third" */
    PN_CHECK_FALSE (pn_history_can_redo (h));
    pn_history_freeze (h);
    pn_history_thaw (h);
    PN_CHECK_FALSE (pn_history_can_redo (h));

    g_object_unref (flow);
}

/* A burst of structural mutations followed by a single commit is one
 * undo step — the shape a multi-node delete or paste takes. */
static void
test_burst_is_one_step (void)
{
    PnHistory *h;
    PnFlow    *flow  = make_history_flow (&h);
    guint      start = flow_node_count (flow);

    pn_flow_add_node (flow, PN_NODE (pn_inject_new ()));
    pn_flow_add_node (flow, PN_NODE (pn_inject_new ()));
    pn_history_commit_now (h);
    PN_CHECK_CMPINT (flow_node_count (flow), ==, start + 2);
    PN_CHECK (pn_history_can_undo (h));

    pn_history_undo (h);
    PN_CHECK_CMPINT (flow_node_count (flow), ==, start);
    PN_CHECK_FALSE (pn_history_can_undo (h));

    g_object_unref (flow);
}

/* A fresh edit invalidates the redo stack. */
static void
test_new_edit_clears_redo (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

    g_object_set (node, "text", "one", NULL);
    pn_history_commit_now (h);
    pn_history_undo (h);
    PN_CHECK (pn_history_can_redo (h));

    /* The node pointer is stale: the undo changed the node's text. */
    node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
    g_object_set (node, "text", "two", NULL);
    pn_history_commit_now (h);
    PN_CHECK_FALSE (pn_history_can_redo (h));

    g_object_unref (flow);
}

/* The record() → idle commit path coalesces a burst into one step once
 * the main loop runs. */
static void
test_idle_coalesces_one_step (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

    /* Each set funnels through pn_history_record; the second finds an
     * idle already pending, so only one commit should land. */
    g_object_set (node, "text", "p", NULL);
    g_object_set (node, "text", "q", NULL);

    while (g_main_context_iteration (NULL, FALSE))
        ;

    PN_CHECK (pn_history_can_undo (h));
    pn_history_undo (h);
    PN_CHECK_FALSE (pn_history_can_undo (h));   /* it was a single step */
    PN_CHECK_FALSE (flow_has (flow, "\"q\""));

    g_object_unref (flow);
}

/* A redo that comes before the last edit is committed leaves that edit
 * alone: like any edit it has ended what there was to redo. */
static void
test_redo_keeps_pending_edit (void)
{
    guint frozen;

    for (frozen = 0; frozen < 2; frozen++)
    {
        PnHistory *h;
        PnFlow    *flow = make_history_flow (&h);
        PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

        g_object_set (node, "text", "undone", NULL);
        pn_history_commit_now (h);
        pn_history_undo (h);
        PN_CHECK (pn_history_can_redo (h));

        /* Waiting for the main loop, or for the end of a drag. */
        node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
        if (frozen)
            pn_history_freeze (h);
        g_object_set (node, "text", "pending", NULL);
        pn_history_redo (h);
        PN_CHECK (flow_has (flow, "\"pending\""));
        PN_CHECK_FALSE (flow_has (flow, "\"undone\""));
        PN_CHECK_FALSE (pn_history_can_redo (h));
        if (frozen)
            pn_history_thaw (h);

        /* It is a step that can be taken back and brought again. */
        pn_history_undo (h);
        PN_CHECK_FALSE (flow_has (flow, "\"pending\""));
        PN_CHECK_FALSE (pn_history_can_undo (h));
        pn_history_redo (h);
        PN_CHECK (flow_has (flow, "\"pending\""));
        g_object_unref (flow);
    }
}

/* An undo within a drag takes back the drag, not the step before it. */
static void
test_undo_within_freeze (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

    g_object_set (node, "text", "before", NULL);
    pn_history_commit_now (h);
    pn_history_freeze (h);
    g_object_set (node, "text", "dragged", NULL);
    pn_history_undo (h);
    PN_CHECK (flow_has (flow, "\"before\""));
    pn_history_thaw (h);
    PN_CHECK (flow_has (flow, "\"before\""));
    pn_history_redo (h);
    PN_CHECK (flow_has (flow, "\"dragged\""));
    g_object_unref (flow);
}

/* A save in the middle of a drag writes what the document is then: going
 * back to before the drag makes it differ from the file. */
static void
test_save_within_freeze (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

    /* Nothing changes after the save. */
    pn_history_freeze (h);
    g_object_set (node, "text", "saved", NULL);
    pn_history_mark_saved (h);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));
    pn_history_thaw (h);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    pn_history_undo (h);
    PN_CHECK (pn_flow_is_modified (flow));
    PN_CHECK_FALSE (pn_history_can_undo (h));
    pn_history_redo (h);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    /* The drag goes on after the save, and is still one step. */
    node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
    pn_history_freeze (h);
    g_object_set (node, "text", "midway", NULL);
    pn_history_mark_saved (h);
    g_object_set (node, "text", "end", NULL);
    PN_CHECK (pn_flow_is_modified (flow));
    pn_history_thaw (h);
    PN_CHECK (pn_flow_is_modified (flow));
    pn_history_undo (h);
    PN_CHECK (flow_has (flow, "\"saved\""));
    PN_CHECK (pn_flow_is_modified (flow));
    g_object_unref (flow);
}

/* The modified flag follows the saved point across undo and redo. */
static void
test_modified_tracks_saved_point (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

    /* Establish the current state as "on disk". */
    pn_history_mark_saved (h);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    g_object_set (node, "text", "edit1", NULL);
    pn_history_commit_now (h);
    PN_CHECK (pn_flow_is_modified (flow));

    /* Undoing back to the saved state clears the dirty flag... */
    pn_history_undo (h);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    /* ...and redoing away from it sets it again. */
    pn_history_redo (h);
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

/* A recovered document stays modified through undo and redo, until it is
 * saved. */
static void
test_unsaved_until_saved (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);

    pn_history_mark_unsaved (h);
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_set (node, "text", "edit1", NULL);
    pn_history_commit_now (h);
    pn_history_undo (h);
    PN_CHECK (pn_flow_is_modified (flow));

    pn_history_mark_saved (h);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  What a restore keeps                                               */
/* ------------------------------------------------------------------ */

static PnNode *
flow_node (PnFlow *flow, guint index)
{
    return pn_node_store_get_node (pn_flow_get_nodes (flow), index);
}

static PnWire *
flow_wire (PnFlow *flow, guint index)
{
    return pn_wire_store_get_wire (pn_flow_get_wires (flow), index);
}

static void
move_node (PnNode *node, gdouble x, gdouble y)
{
    PnPoint p = { x, y };

    pn_node_set_position (node, &p);
}

static void
send_value (PnNode *node, const gchar *topic, gdouble value)
{
    PnMessage *msg = pn_message_new (NULL, topic);

    pn_message_set_double (msg, "value", value);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

static void
add_wire (PnFlow *flow, PnNode *source, PnNode *target)
{
    PnWire *wire = pn_wire_new (source, target);

    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    g_object_unref (wire);
}

static void
on_store_churn (gpointer store, gpointer item, guint index, gpointer counter)
{
    (void) store; (void) item; (void) index;
    (*(guint *) counter)++;
}

/* Undoing and redoing a move only moves the nodes: they go on with the
 * messages they hold and the plot they have drawn. */
static void
test_move_keeps_nodes (void)
{
    PnHistory *h;
    PnFlow    *flow  = make_history_flow (&h);
    PnNode    *delay = PN_NODE (pn_delay_new ());
    PnNode    *graph = PN_NODE (pn_graph_new ());
    PnWire    *wire;
    guint      churn = 0;
    gint64     end;

    g_object_set (delay, "delay-ms", 50, NULL);
    pn_flow_add_node (flow, delay);
    pn_flow_add_node (flow, graph);
    add_wire (flow, delay, graph);
    wire = flow_wire (flow, 0);
    pn_history_clear (h);

    move_node (delay, 300.0, 40.0);
    move_node (graph, 500.0, 40.0);
    pn_history_commit_now (h);

    send_value (graph, "drawn", 1.0);
    send_value (delay, "held", 2.0);

    g_signal_connect (pn_flow_get_nodes (flow), "node-added",
                      G_CALLBACK (on_store_churn), &churn);
    g_signal_connect (pn_flow_get_nodes (flow), "node-removed",
                      G_CALLBACK (on_store_churn), &churn);
    g_signal_connect (pn_flow_get_wires (flow), "wire-added",
                      G_CALLBACK (on_store_churn), &churn);
    g_signal_connect (pn_flow_get_wires (flow), "wire-removed",
                      G_CALLBACK (on_store_churn), &churn);

    pn_history_undo (h);
    PN_CHECK (flow_node (flow, 1) == delay);
    PN_CHECK (flow_node (flow, 2) == graph);
    PN_CHECK (flow_wire (flow, 0) == wire);
    PN_CHECK_NEAR (pn_node_get_position (flow_node (flow, 1))->x, 0.0, 1e-9);
    PN_CHECK_NEAR (pn_node_get_position (flow_node (flow, 2))->x, 0.0, 1e-9);

    pn_history_redo (h);
    PN_CHECK (flow_node (flow, 1) == delay);
    PN_CHECK_NEAR (pn_node_get_position (flow_node (flow, 1))->x, 300.0,
                   1e-9);
    PN_CHECK_NEAR (pn_node_get_position (flow_node (flow, 2))->y, 40.0, 1e-9);
    PN_CHECK_CMPINT (churn, ==, 0);

    graph = flow_node (flow, 2);
    PN_CHECK_CMPINT (pn_graph_get_series_count (PN_GRAPH (graph)), ==, 1);

    /* The held message arrives over the wire, as a second series. */
    end = g_get_monotonic_time () + G_USEC_PER_SEC;
    while (pn_graph_get_series_count (PN_GRAPH (graph)) < 2 &&
           g_get_monotonic_time () < end)
    {
        g_main_context_iteration (NULL, FALSE);
        g_usleep (500);
    }
    PN_CHECK_CMPINT (pn_graph_get_series_count (PN_GRAPH (graph)), ==, 2);

    g_object_unref (flow);
}

/* A changed property still builds the node anew, and only that one; its
 * wires lead to the new node. */
static void
test_change_rebuilds_one (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *a    = PN_NODE (pn_inject_new ());
    PnNode    *b    = PN_NODE (pn_delay_new ());
    PnNode    *c    = PN_NODE (pn_graph_new ());
    guint      ms   = 0;

    pn_flow_add_node (flow, a);
    pn_flow_add_node (flow, b);
    pn_flow_add_node (flow, c);
    add_wire (flow, a, c);
    add_wire (flow, a, b);
    add_wire (flow, b, c);
    pn_history_clear (h);

    g_object_set (b, "delay-ms", 77, NULL);
    pn_history_commit_now (h);
    g_object_ref (b);               /* so its address is not used again */

    pn_history_undo (h);
    g_object_get (flow_node (flow, 2), "delay-ms", &ms, NULL);
    PN_CHECK_CMPINT (ms, !=, 77);
    PN_CHECK_CMPINT (flow_node_count (flow), ==, 4);
    PN_CHECK (flow_node (flow, 1) == a);
    PN_CHECK (flow_node (flow, 2) != b);
    PN_CHECK (flow_node (flow, 3) == c);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 3);
    PN_CHECK (pn_wire_get_target (flow_wire (flow, 0)) == c);
    PN_CHECK (pn_wire_get_target (flow_wire (flow, 1)) ==
              flow_node (flow, 2));
    PN_CHECK (pn_wire_get_source (flow_wire (flow, 2)) ==
              flow_node (flow, 2));
    PN_CHECK (pn_node_get_flow (b) == NULL);

    g_object_unref (b);
    g_object_unref (flow);
}

/* A deleted node comes back to its place in the drawing order, and its
 * wires to theirs, the order in which the targets get a message. */
static void
test_delete_restores_order (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *a    = flow_node (flow, 0);
    PnNode    *b    = PN_NODE (pn_graph_new ());
    PnNode    *c    = PN_NODE (pn_graph_new ());
    gchar     *before;
    gchar     *after;

    pn_flow_add_node (flow, b);
    pn_flow_add_node (flow, c);
    add_wire (flow, a, b);
    add_wire (flow, a, c);
    pn_history_clear (h);
    before = pn_flow_to_string (flow);

    pn_wire_store_remove (pn_flow_get_wires (flow), flow_wire (flow, 0));
    pn_node_store_remove (pn_flow_get_nodes (flow), b);
    pn_history_commit_now (h);

    pn_history_undo (h);
    after = pn_flow_to_string (flow);
    PN_CHECK_CMPSTR (after, ==, before);
    PN_CHECK (flow_node (flow, 0) == a);
    PN_CHECK (flow_node (flow, 2) == c);

    pn_history_redo (h);
    PN_CHECK_CMPINT (flow_node_count (flow), ==, 2);
    PN_CHECK (flow_node (flow, 0) == a);
    PN_CHECK (flow_node (flow, 1) == c);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 1);

    g_free (before);
    g_free (after);
    g_object_unref (flow);
}

/* The same nodes in another order, as a document written over D-Bus may
 * have them, are put back in the old one. */
static void
test_reorder_restores_order (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    PnNode    *a    = flow_node (flow, 0);
    gchar     *before;
    gchar     *after;

    pn_flow_add_node (flow, PN_NODE (pn_graph_new ()));
    pn_history_clear (h);
    before = pn_flow_to_string (flow);

    g_object_ref (a);
    pn_node_store_remove (pn_flow_get_nodes (flow), a);
    pn_node_store_add (pn_flow_get_nodes (flow), a);
    g_object_unref (a);
    pn_history_commit_now (h);
    PN_CHECK (pn_history_can_undo (h));

    pn_history_undo (h);
    after = pn_flow_to_string (flow);
    PN_CHECK_CMPSTR (after, ==, before);

    g_free (before);
    g_free (after);
    g_object_unref (flow);
}

static void
on_sheet_churn (PnFlow *flow, const gchar *name, gpointer log)
{
    (void) flow;
    g_string_append_printf (log, "%s ", name);
}

/* The sheets and the globals follow the snapshot; a sheet that is there
 * before and after is not taken away in between. */
static void
test_document_state (void)
{
    PnHistory *h;
    PnFlow    *flow    = make_history_flow (&h);
    PnNode    *node    = flow_node (flow, 0);
    GString   *removed = g_string_new (NULL);
    GString   *added   = g_string_new (NULL);
    GValue     v       = G_VALUE_INIT;
    GValue     out     = G_VALUE_INIT;

    pn_flow_add_sheet (flow, "Two");
    g_value_init (&v, G_TYPE_INT64);
    g_value_set_int64 (&v, 1);
    pn_flow_set_global (flow, "g", &v);
    pn_history_clear (h);

    pn_flow_add_sheet (flow, "Three");
    pn_flow_set_active_sheet (flow, "Three");
    g_value_set_int64 (&v, 2);
    pn_flow_set_global (flow, "g", &v);
    pn_flow_set_global (flow, "h", &v);
    pn_history_commit_now (h);

    g_signal_connect (flow, "sheet-removed",
                      G_CALLBACK (on_sheet_churn), removed);
    g_signal_connect (flow, "sheet-added",
                      G_CALLBACK (on_sheet_churn), added);

    pn_history_undo (h);
    PN_CHECK_CMPSTR (removed->str, ==, "Three ");
    PN_CHECK_CMPSTR (added->str, ==, "");
    PN_CHECK_CMPSTR (pn_flow_get_active_sheet (flow), ==, "Worksheet");
    PN_CHECK (flow_node (flow, 0) == node);
    PN_CHECK (pn_flow_get_global (flow, "g", &out));
    PN_CHECK_CMPINT (g_value_get_int64 (&out), ==, 1);
    g_value_unset (&out);
    PN_CHECK_FALSE (pn_flow_get_global (flow, "h", &out));

    pn_history_redo (h);
    PN_CHECK_CMPSTR (added->str, ==, "Three ");
    PN_CHECK_CMPSTR (pn_flow_get_active_sheet (flow), ==, "Three");
    PN_CHECK (pn_flow_get_global (flow, "h", &out));
    g_value_unset (&out);

    g_value_unset (&v);
    g_string_free (removed, TRUE);
    g_string_free (added, TRUE);
    g_object_unref (flow);
}

/* The layout placements of kept nodes follow the snapshot, and whoever
 * shows them is told, although no node comes or goes. */
static void
test_layout_follows (void)
{
    PnHistory   *h;
    PnFlow      *flow  = make_history_flow (&h);
    const gchar *uuid  = pn_node_get_uuid (flow_node (flow, 0));
    guint        told  = 0;
    gdouble      x     = 0.0;

    pn_flow_set_panel_position   (flow, uuid, 10.0, 0.0);
    pn_flow_set_desktop_position (flow, uuid, 20.0, 0.0);
    pn_history_clear (h);
    pn_flow_set_panel_position   (flow, uuid, 110.0, 0.0);
    pn_flow_set_desktop_position (flow, uuid, 120.0, 0.0);
    pn_history_commit_now (h);

    g_signal_connect_swapped (flow, "panel-layout-changed",
                              G_CALLBACK (g_atomic_int_inc), &told);
    g_signal_connect_swapped (flow, "desktop-layout-changed",
                              G_CALLBACK (g_atomic_int_inc), &told);

    pn_history_undo (h);
    PN_CHECK_CMPINT (told, ==, 2);
    uuid = pn_node_get_uuid (flow_node (flow, 0));
    PN_CHECK (pn_flow_get_panel_position (flow, uuid, &x, NULL));
    PN_CHECK_NEAR (x, 10.0, 1e-9);
    PN_CHECK (pn_flow_get_desktop_position (flow, uuid, &x, NULL));
    PN_CHECK_NEAR (x, 20.0, 1e-9);

    g_object_unref (flow);
}

/* Loading a document is no restore: every node starts anew, even one
 * that is already there with the same JSON. */
static void
test_load_rebuilds (void)
{
    PnFlow *flow = make_history_flow (NULL);
    PnNode *node = g_object_ref (flow_node (flow, 0));
    gchar  *json = pn_flow_to_string (flow);

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK (flow_node (flow, 0) != node);

    g_free (json);
    g_object_unref (node);
    g_object_unref (flow);
}

/* ---- through the main loop, as in the editor ---- */

static void
run_loop (void)
{
    while (g_main_context_iteration (NULL, FALSE))
        ;
}

typedef void (*EditFunc) (PnFlow *flow, const gchar *uuid);

static void
set_int_global (PnFlow *flow, const gchar *name, gint64 number)
{
    GValue v = G_VALUE_INIT;

    g_value_init (&v, G_TYPE_INT64);
    g_value_set_int64 (&v, number);
    pn_flow_set_global (flow, name, &v);
    g_value_unset (&v);
}

static void
edit_set_global (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    set_int_global (flow, "new", 7);
}

static void
edit_change_global (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    set_int_global (flow, "old", 7);
}

static void
edit_remove_global (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    pn_flow_remove_global (flow, "old");
}

static void
edit_add_sheet (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    pn_flow_add_sheet (flow, "Three");
}

static void
edit_remove_sheet (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    pn_flow_remove_sheet (flow, "Two");     /* holds no nodes */
}

static void
edit_rename_sheet (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    pn_flow_rename_sheet (flow, "Two", "Zwei");
}

static void
edit_reorder_sheet (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    pn_flow_reorder_sheet (flow, "Two", 0);
}

static void
edit_panel_position (PnFlow *flow, const gchar *uuid)
{
    pn_flow_set_panel_position (flow, uuid, 30.0, 40.0);
}

static void
edit_panel_editor (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    pn_flow_set_panel_editor_open (flow, TRUE);
}

static void
edit_desktop_position (PnFlow *flow, const gchar *uuid)
{
    pn_flow_set_desktop_position (flow, uuid, 30.0, 40.0);
}

static void
edit_desktop_size (PnFlow *flow, const gchar *uuid)
{
    pn_flow_set_desktop_size (flow, uuid, 300.0, 200.0);
}

static void
edit_desktop_editor (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    pn_flow_set_desktop_editor_open (flow, TRUE);
}

/* Every change of the document that is not one of a node or a wire is a step
 * of its own, and survives an undo and redo of the edit before it.  After a
 * save, undoing it leaves a modified document. */
static void
test_document_edits_recorded (void)
{
    static const EditFunc edits[] = {
        edit_set_global, edit_change_global, edit_remove_global,
        edit_add_sheet, edit_remove_sheet, edit_rename_sheet,
        edit_reorder_sheet, edit_panel_position, edit_panel_editor,
        edit_desktop_position, edit_desktop_size, edit_desktop_editor,
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (edits); i++)
    {
        PnHistory *h;
        PnFlow    *flow = make_history_flow (&h);
        PnNode    *node = PN_NODE (pn_inject_new ());
        gchar     *uuid = g_strdup (pn_node_get_uuid (flow_node (flow, 0)));
        gchar     *before, *after, *now;

        pn_flow_add_sheet (flow, "Two");
        set_int_global (flow, "old", 1);
        pn_flow_set_desktop_position (flow, uuid, 1.0, 2.0);
        run_loop ();
        pn_history_clear (h);

        pn_flow_add_node (flow, node);
        g_object_unref (node);
        run_loop ();
        before = pn_flow_to_string (flow);

        edits[i] (flow, uuid);
        run_loop ();
        after = pn_flow_to_string (flow);
        PN_CHECK (g_strcmp0 (before, after) != 0);
        pn_history_mark_saved (h);

        pn_history_undo (h);
        now = pn_flow_to_string (flow);
        PN_CHECK_CMPSTR (now, ==, before);
        PN_CHECK (pn_flow_is_modified (flow));
        g_free (now);

        pn_history_undo (h);
        PN_CHECK_CMPINT (flow_node_count (flow), ==, 1);
        PN_CHECK_FALSE (pn_history_can_undo (h));
        pn_history_redo (h);
        pn_history_redo (h);
        now = pn_flow_to_string (flow);
        PN_CHECK_CMPSTR (now, ==, after);
        PN_CHECK_FALSE (pn_flow_is_modified (flow));
        PN_CHECK_FALSE (pn_history_can_redo (h));

        g_free (now);
        g_free (after);
        g_free (before);
        g_free (uuid);
        g_object_unref (flow);
    }
}

static void
edit_remove_active_sheet (PnFlow *flow, const gchar *uuid)
{
    (void) uuid;
    pn_flow_set_active_sheet (flow, "Two");
    pn_flow_remove_sheet (flow, "Two");
}

/* The same edits on a sheet that holds nodes: undo brings back the nodes,
 * the wires among them and to the other sheet, and their layouts. */
static void
test_sheet_with_nodes (void)
{
    static const struct { EditFunc edit; guint n_nodes, n_wires; } cases[] = {
        { edit_remove_sheet,        1, 0 },
        { edit_remove_active_sheet, 1, 0 },
        { edit_rename_sheet,        3, 1 },
        { edit_reorder_sheet,       3, 1 },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        PnHistory   *h;
        PnFlow      *flow  = make_history_flow (&h);
        PnWireStore *wires = pn_flow_get_wires (flow);
        PnNode      *a     = PN_NODE (pn_inject_new ());
        PnNode      *b     = PN_NODE (pn_delay_new ());
        PnWire      *wire;
        gchar       *before, *after, *now;

        pn_flow_add_sheet (flow, "Two");
        pn_node_set_worksheet (a, "Two");
        pn_node_set_worksheet (b, "Two");
        pn_flow_add_node (flow, a);
        pn_flow_add_node (flow, b);
        wire = pn_wire_new (a, b);
        pn_wire_store_add (wires, wire);
        g_object_unref (wire);
        pn_flow_set_panel_position   (flow, pn_node_get_uuid (a), 1.0, 2.0);
        pn_flow_set_desktop_position (flow, pn_node_get_uuid (b), 3.0, 4.0);
        g_object_unref (a);
        g_object_unref (b);
        run_loop ();
        pn_history_clear (h);
        before = pn_flow_to_string (flow);

        cases[i].edit (flow, NULL);
        run_loop ();
        after = pn_flow_to_string (flow);
        PN_CHECK (g_strcmp0 (before, after) != 0);
        PN_CHECK (pn_history_can_undo (h));
        PN_CHECK_CMPINT (flow_node_count (flow), ==, cases[i].n_nodes);
        PN_CHECK_CMPINT (pn_wire_store_get_length (wires), ==,
                         cases[i].n_wires);

        pn_history_undo (h);
        run_loop ();
        now = pn_flow_to_string (flow);
        PN_CHECK_CMPSTR (now, ==, before);
        g_free (now);
        PN_CHECK_FALSE (pn_history_can_undo (h));
        PN_CHECK_FALSE (pn_flow_is_modified (flow));
        PN_CHECK_CMPINT (pn_wire_store_get_length (wires), ==, 1u);

        /* What the restore did is not taken for a new edit. */
        PN_CHECK (pn_history_can_redo (h));
        pn_history_redo (h);
        run_loop ();
        now = pn_flow_to_string (flow);
        PN_CHECK_CMPSTR (now, ==, after);
        PN_CHECK_CMPINT (flow_node_count (flow), ==, cases[i].n_nodes);
        PN_CHECK_CMPINT (pn_wire_store_get_length (wires), ==,
                         cases[i].n_wires);

        g_free (now);
        g_free (after);
        g_free (before);
        g_object_unref (flow);
    }
}

/* The title and the size of the desktop window change with every keystroke:
 * a run is one step, also when an undo or another edit ends it. */
static void
test_typing_is_one_step (void)
{
    PnHistory *h;
    PnFlow    *flow = make_history_flow (&h);
    gint64     end;
    guint      commits = 0;

    pn_flow_set_desktop_title (flow, "A");
    run_loop ();
    pn_flow_set_desktop_title (flow, "Ab");
    run_loop ();
    PN_CHECK_FALSE (pn_history_can_undo (h));
    PN_CHECK (pn_flow_is_modified (flow));

    pn_history_undo (h);
    PN_CHECK_CMPSTR (pn_flow_get_desktop_title (flow), ==, "");
    PN_CHECK_FALSE (pn_history_can_undo (h));
    pn_history_redo (h);
    PN_CHECK_CMPSTR (pn_flow_get_desktop_title (flow), ==, "Ab");

    /* A pause ends it. */
    pn_flow_set_desktop_title (flow, "Abc");
    g_signal_connect_swapped (h, "changed",
                              G_CALLBACK (g_atomic_int_inc), &commits);
    end = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
    while (commits == 0 && g_get_monotonic_time () < end)
    {
        run_loop ();
        g_usleep (5000);
    }
    PN_CHECK_CMPINT (commits, ==, 1);
    pn_flow_set_desktop_window (flow, 500, 400);
    set_int_global (flow, "g", 1);
    run_loop ();

    pn_history_undo (h);
    PN_CHECK_FALSE (flow_has (flow, "\"g\""));
    PN_CHECK_CMPSTR (pn_flow_get_desktop_title (flow), ==, "Abc");
    pn_history_undo (h);
    PN_CHECK_CMPSTR (pn_flow_get_desktop_title (flow), ==, "Ab");

    g_object_unref (flow);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-history");
    pn_test_add ("commit_undo_redo",      test_commit_undo_redo);
    pn_test_add ("noop_commit_nothing",   test_noop_commit_records_nothing);
    pn_test_add ("freeze_one_step",       test_freeze_collapses_to_one_step);
    pn_test_add ("burst_one_step",        test_burst_is_one_step);
    pn_test_add ("new_edit_clears_redo",  test_new_edit_clears_redo);
    pn_test_add ("idle_coalesces",        test_idle_coalesces_one_step);
    pn_test_add ("redo_keeps_pending",    test_redo_keeps_pending_edit);
    pn_test_add ("undo_within_freeze",    test_undo_within_freeze);
    pn_test_add ("save_within_freeze",    test_save_within_freeze);
    pn_test_add ("modified_saved_point",  test_modified_tracks_saved_point);
    pn_test_add ("unsaved_until_saved",   test_unsaved_until_saved);
    pn_test_add ("move_keeps_nodes",      test_move_keeps_nodes);
    pn_test_add ("change_rebuilds_one",   test_change_rebuilds_one);
    pn_test_add ("delete_restores_order", test_delete_restores_order);
    pn_test_add ("reorder_restores_order", test_reorder_restores_order);
    pn_test_add ("document_state",        test_document_state);
    pn_test_add ("layout_follows",        test_layout_follows);
    pn_test_add ("document_edits",        test_document_edits_recorded);
    pn_test_add ("sheet_with_nodes",      test_sheet_with_nodes);
    pn_test_add ("typing_one_step",       test_typing_is_one_step);
    pn_test_add ("load_rebuilds",         test_load_rebuilds);
    return pn_test_run ();
}
