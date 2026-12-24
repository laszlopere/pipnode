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

/* Unit tests for PnInverter: a logical NOT on data.value that leaves the
 * rest of the message alone.  Emission is synchronous in receive(), so no
 * main loop is needed. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-inverter.h"
#include "pn-node-factory.h"

/* What a message with this value comes out as, or -1 when dropped. */
static gdouble
run (PnMessage *m)
{
    PnNode *node  = PN_NODE (pn_inverter_new ());
    guint   emits = 0;
    gdouble out;

    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);
    /* receive() changes the message in place before sending it on. */
    pn_node_receive_message (node, m);
    out = (emits == 1) ? pn_test_num (m, "value") : -1.0;
    g_object_unref (m);
    g_object_unref (node);
    return out;
}

static gdouble
run_number (gdouble value)
{
    PnMessage *m = pn_message_new (NULL, NULL);
    pn_message_set_double (m, "value", value);
    return run (m);
}

static gdouble
run_string (const gchar *value)
{
    PnMessage *m = pn_message_new (NULL, NULL);
    pn_message_set_string (m, "value", value);
    return run (m);
}

static gdouble
run_boolean (gboolean value)
{
    PnMessage *m = pn_message_new (NULL, NULL);
    pn_message_set_boolean (m, "value", value);
    return run (m);
}

static void
test_numbers (void)
{
    PN_CHECK_NEAR (run_number (1.0),   0.0, 1e-9);
    PN_CHECK_NEAR (run_number (0.0),   1.0, 1e-9);
    PN_CHECK_NEAR (run_number (0.5),   1.0, 1e-9);
    PN_CHECK_NEAR (run_number (0.501), 0.0, 1e-9);
    PN_CHECK_NEAR (run_number (42.0),  0.0, 1e-9);
    PN_CHECK_NEAR (run_number (-3.0),  1.0, 1e-9);
}

static void
test_booleans_and_strings (void)
{
    PN_CHECK_NEAR (run_boolean (TRUE),  0.0, 1e-9);
    PN_CHECK_NEAR (run_boolean (FALSE), 1.0, 1e-9);
    PN_CHECK_NEAR (run_string ("1"),    0.0, 1e-9);
    PN_CHECK_NEAR (run_string (" 0 "),  1.0, 1e-9);
}

static void
test_unusable_dropped (void)
{
    PN_CHECK_NEAR (run (pn_message_new (NULL, NULL)), -1.0, 1e-9);
    PN_CHECK_NEAR (run_string (""),    -1.0, 1e-9);
    PN_CHECK_NEAR (run_string ("on"),  -1.0, 1e-9);
    PN_CHECK_NEAR (run_string ("1x"),  -1.0, 1e-9);
    PN_CHECK_NEAR (run_string ("nan"), -1.0, 1e-9);
}

static void
test_every_message_sent (void)
{
    PnNode *node  = PN_NODE (pn_inverter_new ());
    guint   emits = 0;
    guint   i;

    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);
    for (i = 0; i < 3; i++)
    {
        PnMessage *m = pn_message_new (NULL, NULL);
        pn_message_set_double (m, "value", 1.0);
        pn_node_receive_message (node, m);
        g_object_unref (m);
    }
    PN_CHECK_CMPINT (emits, ==, 3);
    g_object_unref (node);
}

static void
test_preserves_other_members (void)
{
    PnNode    *node = PN_NODE (pn_inverter_new ());
    PnMessage *m    = pn_message_new (NULL, "alarm/door");

    pn_message_set_double  (m, "value", 1.0);
    pn_message_set_string  (m, "output", "door open");
    pn_message_set_boolean (m, "success", FALSE);
    pn_node_receive_message (node, m);

    PN_CHECK_NEAR   (pn_test_num (m, "value"), 0.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (m, "output"), ==, "door open");
    PN_CHECK        (pn_test_has (m, "success"));
    PN_CHECK_FALSE  (pn_test_bool (m, "success"));
    PN_CHECK_CMPSTR (pn_message_get_topic (m), ==, "alarm/door");

    g_object_unref (m);
    g_object_unref (node);
}

/* A worksheet file from peth-nodes has its own name for this node. */
static void
test_factory_names (void)
{
    PnNodeFactory *factory = pn_node_factory_get_default ();

    PN_CHECK (pn_node_factory_lookup (factory, "PnInverter")
              == PN_TYPE_INVERTER);
    PN_CHECK (pn_node_factory_lookup (factory, "PethInverter")
              == PN_TYPE_INVERTER);
    PN_CHECK (pn_node_factory_lookup (factory, "PethNoSuchNode")
              == G_TYPE_INVALID);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-inverter");
    pn_test_add ("numbers",              test_numbers);
    pn_test_add ("booleans_and_strings", test_booleans_and_strings);
    pn_test_add ("unusable_dropped",     test_unusable_dropped);
    pn_test_add ("every_message_sent",   test_every_message_sent);
    pn_test_add ("preserves_members",    test_preserves_other_members);
    pn_test_add ("factory_names",        test_factory_names);
    return pn_test_run ();
}
