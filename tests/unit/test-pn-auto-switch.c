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

/* Unit tests for PnAutoSwitch, the Off / Auto / On switch: what a turn
 * sends, what is blocked and passed on, the startup announce, and the
 * saved position under the names peth-nodes has for it. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-auto-switch.h"
#include "pn-flow.h"
#include "pn-inject.h"
#include "pn-node-factory.h"

#define UUID_A "aaaaaaaa-0000-4000-8000-000000000001"

/* The messages sent: how many, and the last one. */
typedef struct
{
    guint      n;
    PnMessage *last;
} Sent;

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    Sent *sent = user_data;

    (void) node;
    sent->n++;
    g_set_object (&sent->last, message);
}

static PnNode *
make_node (Sent *sent)
{
    PnNode *node = PN_NODE (pn_auto_switch_new ());

    sent->n    = 0;
    sent->last = NULL;
    g_signal_connect (node, "message", G_CALLBACK (on_message), sent);
    return node;
}

static void
drop_node (PnNode *node, Sent *sent)
{
    g_clear_object (&sent->last);
    g_object_unref (node);
}

static void
turn (PnNode *node, PnAutoSwitchMode mode)
{
    pn_auto_switch_turn_to (PN_AUTO_SWITCH (node), mode);
}

static PnAutoSwitchMode
mode_of (PnNode *node)
{
    return pn_auto_switch_get_mode (PN_AUTO_SWITCH (node));
}

static void
send (PnNode *node, gdouble value, const gchar *topic)
{
    PnMessage *msg = pn_message_new (NULL, topic);

    pn_message_set_double (msg, "value", value);
    pn_message_set_string (msg, "output", "input");
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

static void
run_idles (void)
{
    while (g_main_context_iteration (NULL, FALSE))
        ;
}

static void
test_auto_passes_everything (void)
{
    Sent       sent;
    PnNode    *node = make_node (&sent);
    PnMessage *text = pn_message_new (NULL, NULL);

    PN_CHECK_CMPINT (mode_of (node), ==, PN_AUTO_SWITCH_AUTO);

    send (node, 21.5, "room");
    PN_CHECK_CMPINT (sent.n, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (sent.last, "value"), 21.5, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (sent.last, "output"), ==, "input");
    PN_CHECK_CMPSTR (pn_message_get_topic (sent.last), ==, "room");

    send (node, 21.5, "room");       /* a repeat too */
    PN_CHECK_CMPINT (sent.n, ==, 2);

    pn_message_set_string (text, "output", "no value");
    pn_node_receive_message (node, text);
    PN_CHECK_CMPINT (sent.n, ==, 3);

    g_object_unref (text);
    drop_node (node, &sent);
}

static void
test_off_and_on_send_and_block (void)
{
    Sent    sent;
    PnNode *node = make_node (&sent);

    turn (node, PN_AUTO_SWITCH_ON);
    PN_CHECK_CMPINT (sent.n, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (sent.last, "value"), 1.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (sent.last, "output"), ==, "on");
    PN_CHECK        (pn_test_bool (sent.last, "success"));
    PN_CHECK        (pn_message_validate (sent.last, NULL));

    send (node, 0.0, NULL);
    PN_CHECK_CMPINT (sent.n, ==, 1);

    turn (node, PN_AUTO_SWITCH_OFF);
    PN_CHECK_CMPINT (sent.n, ==, 2);
    PN_CHECK_NEAR   (pn_test_num (sent.last, "value"), 0.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (sent.last, "output"), ==, "off");
    PN_CHECK        (pn_test_bool (sent.last, "success"));

    send (node, 1.0, NULL);
    PN_CHECK_CMPINT (sent.n, ==, 2);

    turn (node, PN_AUTO_SWITCH_OFF);     /* there already: sent again */
    PN_CHECK_CMPINT (sent.n, ==, 3);

    drop_node (node, &sent);
}

static void
test_auto_sends_last_input (void)
{
    Sent    sent;
    PnNode *node = make_node (&sent);

    turn (node, PN_AUTO_SWITCH_AUTO);    /* nothing came in yet */
    PN_CHECK_CMPINT (sent.n, ==, 0);

    turn (node, PN_AUTO_SWITCH_OFF);
    send (node, 3.0, "old");
    send (node, 4.0, "new");             /* both blocked */
    PN_CHECK_CMPINT (sent.n, ==, 1);

    turn (node, PN_AUTO_SWITCH_AUTO);
    PN_CHECK_CMPINT (sent.n, ==, 2);
    PN_CHECK_NEAR   (pn_test_num (sent.last, "value"), 4.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (sent.last, "output"), ==, "input");
    PN_CHECK_CMPSTR (pn_message_get_topic (sent.last), ==, "new");

    /* What a receiver does to it must not reach the stored one. */
    pn_message_set_double (sent.last, "value", 99.0);
    turn (node, PN_AUTO_SWITCH_ON);
    turn (node, PN_AUTO_SWITCH_AUTO);
    PN_CHECK_CMPINT (sent.n, ==, 4);
    PN_CHECK_NEAR   (pn_test_num (sent.last, "value"), 4.0, 1e-9);

    send (node, 5.0, NULL);
    PN_CHECK_CMPINT (sent.n, ==, 5);

    drop_node (node, &sent);
}

/* The stored input names its sender, but does not keep it alive. */
static void
test_input_source (void)
{
    Sent       sent;
    PnNode    *node   = make_node (&sent);
    PnNode    *source = g_object_new (PN_TYPE_INJECT, NULL);
    PnMessage *msg    = pn_message_new (source, NULL);

    g_object_add_weak_pointer (G_OBJECT (source), (gpointer *) &source);

    turn (node, PN_AUTO_SWITCH_OFF);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);

    turn (node, PN_AUTO_SWITCH_AUTO);
    PN_CHECK (pn_message_get_source (sent.last) == source);
    g_clear_object (&sent.last);

    g_object_unref (source);
    PN_CHECK (source == NULL);

    turn (node, PN_AUTO_SWITCH_AUTO);
    PN_CHECK_CMPINT (sent.n, ==, 3);
    PN_CHECK (pn_message_get_source (sent.last) == NULL);

    drop_node (node, &sent);
}

static void
test_property_is_silent (void)
{
    Sent    sent;
    PnNode *node = make_node (&sent);

    run_idles ();
    g_object_set (node, "mode", PN_AUTO_SWITCH_ON, NULL);
    run_idles ();
    PN_CHECK_CMPINT (sent.n, ==, 0);
    PN_CHECK_CMPINT (mode_of (node), ==, PN_AUTO_SWITCH_ON);

    send (node, 0.0, NULL);              /* but it blocks */
    PN_CHECK_CMPINT (sent.n, ==, 0);

    drop_node (node, &sent);
}

static void
test_startup (void)
{
    Sent    sent;
    PnNode *node = make_node (&sent);

    /* Set by the loader, before the idle: sent once. */
    g_object_set (node, "mode", PN_AUTO_SWITCH_ON, NULL);
    PN_CHECK_CMPINT (sent.n, ==, 0);
    run_idles ();
    PN_CHECK_CMPINT (sent.n, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (sent.last, "value"), 1.0, 1e-9);
    drop_node (node, &sent);

    /* Auto sends nothing of its own, nor an early input twice. */
    node = make_node (&sent);
    run_idles ();
    PN_CHECK_CMPINT (sent.n, ==, 0);
    drop_node (node, &sent);

    node = make_node (&sent);
    send (node, 1.0, NULL);
    run_idles ();
    PN_CHECK_CMPINT (sent.n, ==, 1);
    drop_node (node, &sent);

    /* A turn before the idle takes its place. */
    node = make_node (&sent);
    turn (node, PN_AUTO_SWITCH_OFF);
    run_idles ();
    PN_CHECK_CMPINT (sent.n, ==, 1);
    drop_node (node, &sent);

    /* Deleted before the idle. */
    node = make_node (&sent);
    g_object_set (node, "mode", PN_AUTO_SWITCH_ON, NULL);
    drop_node (node, &sent);
    run_idles ();
    PN_CHECK_CMPINT (sent.n, ==, 0);
}

static void
test_hit (void)
{
    PnNode       *node = PN_NODE (pn_auto_switch_new ());
    PnAutoSwitch *self = PN_AUTO_SWITCH (node);
    PnPoint       at   = { 300.0, 120.0 };
    gint          i;

    pn_node_set_position (node, &at);
    for (i = 0; i < PN_AUTO_SWITCH_N_MODES; i++)
    {
        double x, y, w, h;

        pn_auto_switch_get_mode_rect (self, i, &x, &y, &w, &h);
        PN_CHECK_CMPINT (pn_auto_switch_hit_mode (
                self, at.x + x + w / 2, at.y + y + h / 2), ==, i);
        PN_CHECK_CMPINT (pn_auto_switch_hit_mode (
                self, at.x + x + w / 2, at.y + y - 1.0), ==, -1);
    }
    PN_CHECK_CMPINT (pn_auto_switch_hit_mode (self, at.x + 5.0, at.y + 20.0),
                     ==, -1);
    g_object_unref (node);
}

/* A sheet with one switch whose file has these properties. */
static PnFlow *
load (const gchar *type, const gchar *properties)
{
    PnFlow *flow = pn_flow_new ();
    gchar  *json = g_strdup_printf (
            "{\"format\": \"pipnode\", \"version\": 1, \"nodes\": ["
            "  {\"type\": \"%s\", \"uuid\": \"" UUID_A "\","
            "   \"position\": {\"x\": 40, \"y\": 80},"
            "   \"properties\": {%s}}], \"connections\": []}",
            type, properties);

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    g_free (json);
    return flow;
}

static PnNode *
first_node (PnFlow *flow)
{
    return pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
}

static void
test_file (void)
{
    static const gchar *const names[] = { "off", "auto", "on" };
    gint i;

    for (i = 0; i < PN_AUTO_SWITCH_N_MODES; i++)
    {
        gchar      *props = g_strdup_printf ("\"position\": \"%s\"",
                                             names[i]);
        PnFlow     *flow  = load ("PethAutoSwitch", props);
        PnNode     *node  = first_node (flow);
        gchar      *saved;
        JsonParser *parser;
        JsonObject *entry;
        JsonObject *bag;

        PN_CHECK_CMPSTR (G_OBJECT_TYPE_NAME (node), ==, "PnAutoSwitch");
        PN_CHECK_CMPINT (mode_of (node), ==, i);
        PN_CHECK_NEAR   (pn_node_get_position (node)->x, 40.0, 1e-9);

        /* Saved by the names peth-nodes reads. */
        saved  = pn_flow_to_string (flow);
        parser = json_parser_new ();
        PN_CHECK (json_parser_load_from_data (parser, saved, -1, NULL));
        entry = json_array_get_object_element (
                json_object_get_array_member (
                        json_node_get_object (json_parser_get_root (parser)),
                        "nodes"), 0);
        bag   = json_object_get_object_member (entry, "properties");
        PN_CHECK_CMPSTR (json_object_get_string_member (entry, "type"),
                         ==, "PnAutoSwitch");
        PN_CHECK_CMPSTR (json_object_get_string_member (bag, "position"),
                         ==, names[i]);
        PN_CHECK_FALSE  (json_object_has_member (bag, "mode"));

        /* And read back. */
        PN_CHECK (pn_flow_load_from_data (flow, saved, NULL));
        PN_CHECK_CMPINT (mode_of (first_node (flow)), ==, i);

        g_object_unref (parser);
        g_free (saved);
        g_object_unref (flow);
        g_free (props);
    }
}

/* A turn is a change of the document, so it is saved. */
static void
test_turn_marks_dirty (void)
{
    PnFlow *flow = load ("PnAutoSwitch", "");

    PN_CHECK_CMPINT (mode_of (first_node (flow)), ==, PN_AUTO_SWITCH_AUTO);
    PN_CHECK_FALSE  (pn_flow_is_modified (flow));
    turn (first_node (flow), PN_AUTO_SWITCH_OFF);
    PN_CHECK        (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-auto-switch");
    pn_test_add ("auto_passes",        test_auto_passes_everything);
    pn_test_add ("off_on_block",       test_off_and_on_send_and_block);
    pn_test_add ("auto_last_input",    test_auto_sends_last_input);
    pn_test_add ("input_source",       test_input_source);
    pn_test_add ("property_silent",    test_property_is_silent);
    pn_test_add ("startup",            test_startup);
    pn_test_add ("hit",                test_hit);
    pn_test_add ("file",               test_file);
    pn_test_add ("turn_marks_dirty",   test_turn_marks_dirty);
    return pn_test_run ();
}
