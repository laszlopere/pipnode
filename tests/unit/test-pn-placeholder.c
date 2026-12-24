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

/* Unit tests for PnPlaceholder: a node of an unknown type opens as an
 * inert stand-in and is saved back as it was, also through undo and
 * copy/paste. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-flow.h"
#include "pn-history.h"
#include "pn-node-factory.h"
#include "pn-placeholder.h"
#include "pn-wire.h"

#include <json-glib/json-glib.h>
#include <string.h>

#define UUID_IN  "11111111-1111-4111-8111-111111111111"
#define UUID_X   "22222222-2222-4222-8222-222222222222"
#define UUID_OUT "33333333-3333-4333-8333-333333333333"

/* The unknown node's entry: settings of every JSON kind, a key of its own
 * and a name for an input that no wire is on. */
#define ENTRY \
    "{\"type\": \"PnNoSuchNode\", \"uuid\": \"" UUID_X "\"," \
    " \"name\": \"Relay\", \"worksheet\": \"Sheet A\"," \
    " \"position\": {\"x\": 200, \"y\": 40.5, \"z\": 3}," \
    " \"disabled\": false, \"topic\": \"/a/b\"," \
    " \"input-names\": {\"1\": \"level\", \"7\": \"spare\"}," \
    " \"color\": \"#123456\"," \
    " \"properties\": {\"n\": 5, \"s\": \"x\", \"none\": null," \
    "   \"list\": [1, {\"k\": 2.5}], \"topic\": \"/in/bag\"}}"

/* in -> unknown (input 1), unknown (output 2) -> out. */
static gchar *
make_document (const gchar *connections)
{
    return g_strdup_printf (
        "{\"format\": \"pipnode\", \"version\": 1, \"nodes\": ["
        "{\"type\": \"PnInject\", \"uuid\": \"" UUID_IN "\","
        " \"name\": \"in\", \"worksheet\": \"Sheet A\"},"
        ENTRY ","
        "{\"type\": \"PnDebug\", \"uuid\": \"" UUID_OUT "\","
        " \"name\": \"out\", \"worksheet\": \"Sheet A\"}],"
        "\"connections\": [%s], \"sheets\": [\"Sheet A\"]}",
        connections);
}

#define WIRE_IN  "{\"source_id\": \"" UUID_IN "\"," \
                 " \"target_id\": \"" UUID_X "\", \"target_input\": 1}"
#define WIRE_OUT "{\"source_id\": \"" UUID_X "\"," \
                 " \"target_id\": \"" UUID_OUT "\", \"source_output\": 2}"

static PnFlow *
load (const gchar *connections)
{
    PnFlow *flow = pn_flow_new ();
    gchar  *json = make_document (connections);

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    g_free (json);
    return flow;
}

/* The nth placeholder of the flow. */
static PnNode *
placeholder (PnFlow *flow, guint nth)
{
    PnNodeStore *nodes = pn_flow_get_nodes (flow);
    guint        i;

    for (i = 0; i < pn_node_store_get_length (nodes); i++)
    {
        PnNode *node = pn_node_store_get_node (nodes, i);
        if (PN_IS_PLACEHOLDER (node) && nth-- == 0)
            return node;
    }
    return NULL;
}

/* Does the entry the placeholder is saved as equal @expected? */
static gboolean
saved_as (PnNode *node, const gchar *expected)
{
    JsonNode *want = json_from_string (expected, NULL);
    JsonNode *got  = json_node_new (JSON_NODE_OBJECT);
    gboolean  same;

    json_node_take_object (got, pn_placeholder_to_json (PN_PLACEHOLDER (node)));
    same = json_node_equal (want, got);
    if (!same)
    {
        gchar *text = json_to_string (got, TRUE);
        g_printerr ("saved as: %s\n", text);
        g_free (text);
    }
    json_node_unref (want);
    json_node_unref (got);
    return same;
}

static guint
n_wires (PnFlow *flow)
{
    return pn_wire_store_get_length (pn_flow_get_wires (flow));
}

static void
test_loads (void)
{
    PnFlow *flow = load (WIRE_IN "," WIRE_OUT);
    PnNode *node = placeholder (flow, 0);

    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 3u);
    PN_CHECK (node != NULL);
    PN_CHECK_CMPSTR (pn_placeholder_get_type_name (PN_PLACEHOLDER (node)), ==,
                  "PnNoSuchNode");
    PN_CHECK_CMPSTR (pn_node_get_class_name (node), ==, "PnNoSuchNode");
    PN_CHECK_CMPSTR (pn_node_get_name (node), ==, "Relay");
    PN_CHECK_CMPSTR (pn_node_get_uuid (node), ==, UUID_X);
    PN_CHECK_CMPSTR (pn_node_get_worksheet (node), ==, "Sheet A");
    PN_CHECK_CMPSTR (pn_node_get_topic (node), ==, "/a/b");
    PN_CHECK_NEAR (pn_node_get_position (node)->x, 200.0, 1e-9);
    PN_CHECK (pn_node_get_has_error (node));
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    /* The palette lists what the factory has. */
    PN_CHECK_FALSE (pn_node_factory_has_type (pn_node_factory_get_default (),
                                              PN_TYPE_PLACEHOLDER));
    g_object_unref (flow);
}

static void
test_ports_follow_wires (void)
{
    PnFlow *flow = load (WIRE_IN "," WIRE_OUT);
    PnNode *node = placeholder (flow, 0);

    PN_CHECK_CMPINT (n_wires (flow), ==, 2u);
    PN_CHECK_CMPINT (pn_node_get_n_inputs  (node), ==, 2);
    PN_CHECK_CMPINT (pn_node_get_n_outputs (node), ==, 3);
    PN_CHECK_CMPSTR (pn_node_get_input_name (node, 1), ==, "level");
    g_object_unref (flow);

    flow = load ("");
    node = placeholder (flow, 0);
    PN_CHECK_CMPINT (pn_node_get_n_inputs  (node), ==, 0);
    PN_CHECK_CMPINT (pn_node_get_n_outputs (node), ==, 0);
    PN_CHECK_FALSE (pn_node_get_has_input  (node));
    PN_CHECK_FALSE (pn_node_get_has_output (node));
    g_object_unref (flow);
}

static void
test_port_limit (void)
{
    PnFlow *flow = load ("{\"source_id\": \"" UUID_X "\", \"target_id\": \""
                         UUID_OUT "\", \"source_output\": 63},"
                         "{\"source_id\": \"" UUID_X "\", \"target_id\": \""
                         UUID_OUT "\", \"source_output\": 64}");

    PN_CHECK_CMPINT (n_wires (flow), ==, 1u);
    PN_CHECK_CMPINT (pn_node_get_n_outputs (placeholder (flow, 0)), ==, 64);
    g_object_unref (flow);
}

static void
test_saved_unchanged (void)
{
    PnFlow *flow = load (WIRE_IN "," WIRE_OUT);
    PnFlow *again;
    gchar  *json;

    PN_CHECK (saved_as (placeholder (flow, 0), ENTRY));

    json  = pn_flow_to_string (flow);
    again = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_data (again, json, NULL));
    PN_CHECK (saved_as (placeholder (again, 0), ENTRY));
    PN_CHECK_CMPINT (n_wires (again), ==, 2u);
    g_free (json);
    g_object_unref (again);
    g_object_unref (flow);
}

static void
test_sparse_entry (void)
{
    PnFlow *flow = pn_flow_new ();
    gchar  *want;

    /* A default topic spelled out is no override to PnNode, but stays. */
    PN_CHECK (pn_flow_load_from_data (
            flow,
            "{\"nodes\": [{\"type\": \"PnNoSuchNode\", \"name\": \"a\","
            " \"topic\": \"/pnode/${nodeclass}/${nodename}\"}]}", NULL));
    want = g_strdup_printf (
            "{\"type\": \"PnNoSuchNode\", \"name\": \"a\","
            " \"topic\": \"/pnode/${nodeclass}/${nodename}\","
            " \"uuid\": \"%s\"}",
            pn_node_get_uuid (placeholder (flow, 0)));
    PN_CHECK (saved_as (placeholder (flow, 0), want));
    g_free (want);

    /* No type at all is still an error, and leaves the flow alone. */
    PN_CHECK_FALSE (pn_flow_load_from_data (
            flow, "{\"nodes\": [{\"name\": \"a\"}]}", NULL));
    PN_CHECK_FALSE (pn_flow_load_from_data (
            flow, "{\"nodes\": [{\"type\": 5}]}", NULL));
    PN_CHECK (placeholder (flow, 0) != NULL);
    g_object_unref (flow);
}

static void
test_edits_are_saved (void)
{
    PnFlow  *flow = load (WIRE_IN "," WIRE_OUT);
    PnNode  *node = placeholder (flow, 0);
    PnPoint  p    = { 300.0, 60.0 };

    pn_node_set_position   (node, &p);
    pn_node_set_name       (node, "Lamp");
    pn_node_set_disabled   (node, TRUE);
    pn_node_set_topic      (node, NULL);
    pn_node_set_worksheet  (node, "Sheet B");
    pn_node_set_input_name (node, 0, "first");
    pn_node_set_input_name (node, 1, NULL);

    PN_CHECK (saved_as (node,
        "{\"type\": \"PnNoSuchNode\", \"uuid\": \"" UUID_X "\","
        " \"name\": \"Lamp\", \"worksheet\": \"Sheet B\","
        " \"position\": {\"x\": 300.0, \"y\": 60.0, \"z\": 3},"
        " \"disabled\": true,"
        " \"input-names\": {\"0\": \"first\", \"7\": \"spare\"},"
        " \"color\": \"#123456\","
        " \"properties\": {\"n\": 5, \"s\": \"x\", \"none\": null,"
        "   \"list\": [1, {\"k\": 2.5}], \"topic\": \"/in/bag\"}}"));
    g_object_unref (flow);
}

static void
test_copy_paste (void)
{
    PnFlow     *flow = load (WIRE_IN "," WIRE_OUT);
    GList      *all  = NULL;
    GList      *pasted;
    PnNode     *copy;
    JsonObject *entry;
    gchar      *json;
    guint       i;

    for (i = 0; i < 3; i++)
        all = g_list_append (all, pn_node_store_get_node (
                pn_flow_get_nodes (flow), i));
    json = pn_flow_serialize_nodes (flow, all);
    g_list_free (all);

    pasted = pn_flow_paste_from_string (flow, json, 20.0, 20.0, NULL);
    PN_CHECK_CMPINT (g_list_length (pasted), ==, 3u);
    PN_CHECK_CMPINT (n_wires (flow), ==, 4u);
    g_list_free (pasted);
    g_free (json);

    copy = placeholder (flow, 1);
    PN_CHECK (copy != NULL);
    PN_CHECK_CMPINT (pn_node_get_n_inputs  (copy), ==, 2);
    PN_CHECK_CMPINT (pn_node_get_n_outputs (copy), ==, 3);

    entry = pn_placeholder_to_json (PN_PLACEHOLDER (copy));
    PN_CHECK_CMPSTR (json_object_get_string_member (entry, "uuid"), ==,
                  pn_node_get_uuid (copy));
    PN_CHECK (g_strcmp0 (pn_node_get_uuid (copy), UUID_X) != 0);
    PN_CHECK_CMPINT (json_object_get_int_member (
            json_object_get_object_member (entry, "properties"), "n"), ==, 5);
    json_object_unref (entry);

    /* The original is as it was. */
    PN_CHECK (saved_as (placeholder (flow, 0), ENTRY));
    g_object_unref (flow);
}

static void
test_undo (void)
{
    PnFlow    *flow    = load (WIRE_IN "," WIRE_OUT);
    PnHistory *history = pn_flow_get_history (flow);

    pn_node_store_remove (pn_flow_get_nodes (flow), placeholder (flow, 0));
    pn_history_commit_now (history);
    PN_CHECK (placeholder (flow, 0) == NULL);

    pn_history_undo (history);
    PN_CHECK (placeholder (flow, 0) != NULL);
    PN_CHECK (saved_as (placeholder (flow, 0), ENTRY));
    PN_CHECK_CMPINT (n_wires (flow), ==, 2u);

    pn_history_redo (history);
    PN_CHECK (placeholder (flow, 0) == NULL);
    g_object_unref (flow);
}

static void
test_inert (void)
{
    PnFlow    *flow  = load (WIRE_IN "," WIRE_OUT);
    PnNode    *node  = placeholder (flow, 0);
    PnMessage *m     = pn_message_new (NULL, NULL);
    guint      emits = 0;

    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);
    pn_message_set_double (m, "value", 1.0);
    pn_node_receive_message_on_input (node, m, 1);
    PN_CHECK_CMPINT (emits, ==, 0u);
    PN_CHECK (saved_as (node, ENTRY));
    g_object_unref (m);
    g_object_unref (flow);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-placeholder");
    pn_test_add ("loads",              test_loads);
    pn_test_add ("ports_follow_wires", test_ports_follow_wires);
    pn_test_add ("port_limit",         test_port_limit);
    pn_test_add ("saved_unchanged",    test_saved_unchanged);
    pn_test_add ("sparse_entry",       test_sparse_entry);
    pn_test_add ("edits_are_saved",    test_edits_are_saved);
    pn_test_add ("copy_paste",         test_copy_paste);
    pn_test_add ("undo",               test_undo);
    pn_test_add ("inert",              test_inert);
    return pn_test_run ();
}
