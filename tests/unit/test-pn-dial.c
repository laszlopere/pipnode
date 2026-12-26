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

/* Unit tests for PnDial.  The needle animation only matters on screen,
 * so the headless tests cover the receive() contract that holds without
 * a display: it is a pure sink (never forwards), it resolves its #key
 * path against the message and surfaces the raw reading on the
 * read-only "value" property (un-clamped — clamping is display-only),
 * an unparseable / missing value or an empty key is a safe no-op, and a
 * repeated value is deduplicated.  These pin the logic half that the
 * headless/core split (TODO #23) must keep loadable without GTK. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pnmanualclock.h"
#include "pn-dial.h"

/* Read the read-only "value" property the needle was last sent to. */
static gdouble
dial_value (PnNode *node)
{
    gdouble v = -1.0;
    g_object_get (node, "value", &v, NULL);
    return v;
}

static void
test_is_a_sink (void)
{
    guint      emits = 0;
    PnNode    *node  = PN_NODE (pn_dial_new ());
    PnMessage *msg   = pn_message_new (NULL, NULL);

    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);

    /* Receiving moves the needle but produces no downstream message. */
    pn_message_set_double (msg, "value", 42.0);
    pn_node_receive_message (node, msg);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (emits, ==, 0);

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_key_default (void)
{
    PnNode *node = PN_NODE (pn_dial_new ());
    gchar  *key  = NULL;

    /* The default path matches the data.value convention every other
     * keyed node uses, so a bare numeric feed wires in unchanged. */
    g_object_get (node, "key", &key, NULL);
    PN_CHECK_CMPSTR (key, ==, "data/value");

    g_free (key);
    g_object_unref (node);
}

static void
test_surfaces_received_value (void)
{
    PnNode    *node = PN_NODE (pn_dial_new ());
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* Fresh dial parks at 0 until it sees a reading. */
    PN_CHECK_NEAR (dial_value (node), 0.0, 1e-9);

    pn_message_set_double (msg, "value", 42.0);
    pn_node_receive_message (node, msg);
    PN_CHECK_NEAR (dial_value (node), 42.0, 1e-9);

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_value_is_raw_not_clamped (void)
{
    PnNode    *node = PN_NODE (pn_dial_new ());
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* The default range is [0, 120]; a reading past the top still
     * surfaces verbatim on the property -- the clamp lives in the
     * (display-only) needle geometry, not in the recorded value. */
    pn_message_set_double (msg, "value", 999.0);
    pn_node_receive_message (node, msg);
    PN_CHECK_NEAR (dial_value (node), 999.0, 1e-9);

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_missing_value_is_noop (void)
{
    PnNode    *node = PN_NODE (pn_dial_new ());
    PnMessage *seed = pn_message_new (NULL, NULL);
    PnMessage *bare = pn_message_new (NULL, NULL);

    pn_message_set_double (seed, "value", 42.0);
    pn_node_receive_message (node, seed);
    PN_CHECK_NEAR (dial_value (node), 42.0, 1e-9);

    /* A message with nothing at data/value leaves the needle where it
     * was rather than snapping it to zero. */
    pn_node_receive_message (node, bare);
    PN_CHECK_NEAR (dial_value (node), 42.0, 1e-9);

    g_object_unref (seed);
    g_object_unref (bare);
    g_object_unref (node);
}

static void
test_reads_custom_key_path (void)
{
    PnNode    *node = PN_NODE (pn_dial_new ());
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* Point the dial at a non-default path; the needle then reads the
     * value sitting there rather than at data.value. */
    g_object_set (node, "key", "data/rpm", NULL);
    pn_message_set_double (msg, "rpm", 3000.0);
    pn_node_receive_message (node, msg);
    PN_CHECK_NEAR (dial_value (node), 3000.0, 1e-9);

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_string_value_drives_needle (void)
{
    PnNode    *node = PN_NODE (pn_dial_new ());
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* A numeric quantity arriving as a JSON string (as JSON-RPC feeds
     * often do) is parsed and still moves the needle. */
    pn_message_set_string (msg, "value", "55");
    pn_node_receive_message (node, msg);
    PN_CHECK_NEAR (dial_value (node), 55.0, 1e-9);

    g_object_unref (msg);
    g_object_unref (node);
}

/* Bumped by every notify::value, so a test can count how many times the
 * needle was actually retargeted. */
static void
on_value_notify (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
    (void) obj; (void) pspec;
    (*(guint *) user_data)++;
}

static void
test_repeated_value_deduplicated (void)
{
    PnNode    *node    = PN_NODE (pn_dial_new ());
    guint      notifies = 0;
    PnMessage *msg;

    g_signal_connect (node, "notify::value",
                      G_CALLBACK (on_value_notify), &notifies);

    /* First reading retargets the needle and notifies once. */
    msg = pn_message_new (NULL, NULL);
    pn_message_set_double (msg, "value", 42.0);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
    PN_CHECK_CMPINT (notifies, ==, 1);

    /* The same reading again is a no-op: no retarget, no extra notify. */
    msg = pn_message_new (NULL, NULL);
    pn_message_set_double (msg, "value", 42.0);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
    PN_CHECK_CMPINT (notifies, ==, 1);

    g_object_unref (node);
}

static void
on_repaint_needed (PnNode *node, gpointer user_data)
{
    (void) node;
    (*(guint *) user_data)++;
}

static void
test_first_value_at_target_repaints (void)
{
    PnNode          *node     = PN_NODE (pn_dial_new ());
    guint            repaints = 0;
    PnMessage       *msg      = pn_message_new (NULL, NULL);
    PnDialPaintState ps;

    g_signal_connect (node, "repaint-needed",
                      G_CALLBACK (on_repaint_needed), &repaints);

    pn_dial_get_paint_state (PN_DIAL (node), &ps);
    PN_CHECK_FALSE (ps.has_value);

    /* 0 is where the needle is parked already, so nothing animates; the
     * needle still has to appear. */
    pn_message_set_double (msg, "value", 0.0);
    pn_node_receive_message (node, msg);
    pn_dial_get_paint_state (PN_DIAL (node), &ps);
    PN_CHECK (ps.has_value);
    PN_CHECK_CMPINT (repaints, ==, 1);

    /* The same reading again changes nothing on the face. */
    pn_node_receive_message (node, msg);
    PN_CHECK_CMPINT (repaints, ==, 1);

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_empty_key_gates_receive (void)
{
    PnNode    *node = PN_NODE (pn_dial_new ());
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* With no key configured the dial has nothing to read, so receive
     * is a no-op and the value stays parked at zero. */
    g_object_set (node, "key", "", NULL);
    pn_message_set_double (msg, "value", 5.0);
    pn_node_receive_message (node, msg);
    PN_CHECK_NEAR (dial_value (node), 0.0, 1e-9);

    g_object_unref (msg);
    g_object_unref (node);
}

static gdouble
needle (PnNode *node)
{
    PnDialPaintState ps;

    pn_dial_get_paint_state (PN_DIAL (node), &ps);
    return ps.display_value;
}

static void
send_dial (PnNode *node, gdouble value)
{
    PnMessage *msg = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", value);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

/* The needle follows the motion of a mass on a damped spring, whose place
 * after t seconds has a closed form, and then stands still at the value. */
static void
test_needle_moves_as_spring (void)
{
    const gdouble k = 90.0, c = 11.0;      /* stiffness and damping */
    const gdouble decay = c / 2.0;
    const gdouble omega = sqrt (k - decay * decay);
    PnNode       *node  = PN_NODE (pn_dial_new ());
    gdouble       peak  = 0.0, worst = 0.0;
    guint         i;

    send_dial (node, 100.0);
    PN_CHECK_NEAR (needle (node), 0.0, 1e-9);        /* not a jump */

    for (i = 1; i <= 60; i++)                        /* 0.96 seconds */
    {
        gdouble t = i * 0.016;
        gdouble x = 100.0 * (1.0 - exp (-decay * t) *
                             (cos (omega * t) +
                              decay / omega * sin (omega * t)));

        pn_manual_clock_advance (16 * G_TIME_SPAN_MILLISECOND);
        worst = MAX (worst, fabs (needle (node) - x));
        peak  = MAX (peak, needle (node));
    }
    /* The node calculates in steps of 16 ms, in which the needle moves up
     * to 9, so it is not exactly the closed form. */
    if (worst > 8.0)
        g_printerr ("the needle is off by up to %.2f\n", worst);
    PN_CHECK (worst <= 8.0);
    PN_CHECK (peak > 105.0 && peak < 120.0);         /* swings over */

    /* At rest exactly at the value, and no timer runs any more. */
    pn_manual_clock_advance (3 * G_TIME_SPAN_SECOND);
    PN_CHECK_NEAR   (needle (node), 100.0, 1e-12);
    PN_CHECK_CMPINT (pn_manual_clock_timers (), ==, 0);

    /* The next value starts it again, from where it stands. */
    send_dial (node, 50.0);
    PN_CHECK_NEAR   (needle (node), 100.0, 1e-12);
    pn_manual_clock_advance (100 * G_TIME_SPAN_MILLISECOND);
    PN_CHECK        (needle (node) < 95.0 && needle (node) > 50.0);
    pn_manual_clock_advance (3 * G_TIME_SPAN_SECOND);
    PN_CHECK_NEAR   (needle (node), 50.0, 1e-12);

    /* A node that goes away in motion takes its timers along. */
    send_dial (node, 0.0);
    g_object_unref (node);
    PN_CHECK_CMPINT (pn_manual_clock_timers (), ==, 0);
}

/* After a long pause, with the program stopped or the computer asleep, the
 * needle goes on moving; it is not thrown off the scale. */
static void
test_needle_survives_pause (void)
{
    PnNode *node = PN_NODE (pn_dial_new ());
    gdouble low = 0.0, high = 0.0;
    guint   i;

    send_dial (node, 100.0);
    pn_manual_clock_advance (100 * G_TIME_SPAN_MILLISECOND);
    pn_manual_clock_stall (G_TIME_SPAN_HOUR);

    for (i = 0; i < 200; i++)
    {
        low  = MIN (low,  needle (node));
        high = MAX (high, needle (node));
        pn_manual_clock_advance (16 * G_TIME_SPAN_MILLISECOND);
    }
    PN_CHECK      (low >= 0.0 && high < 130.0);
    PN_CHECK_NEAR (needle (node), 100.0, 1e-12);

    g_object_unref (node);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-dial");
    pn_manual_clock_install ();
    pn_test_add ("is_a_sink",               test_is_a_sink);
    pn_test_add ("key_default",             test_key_default);
    pn_test_add ("surfaces_received_value", test_surfaces_received_value);
    pn_test_add ("value_is_raw_not_clamped", test_value_is_raw_not_clamped);
    pn_test_add ("missing_value_is_noop",   test_missing_value_is_noop);
    pn_test_add ("reads_custom_key",        test_reads_custom_key_path);
    pn_test_add ("string_value_drives",     test_string_value_drives_needle);
    pn_test_add ("repeated_value_dedup",    test_repeated_value_deduplicated);
    pn_test_add ("first_value_repaints",    test_first_value_at_target_repaints);
    pn_test_add ("empty_key_gates_receive", test_empty_key_gates_receive);
    pn_test_add ("needle_moves_as_spring",  test_needle_moves_as_spring);
    pn_test_add ("needle_survives_pause",   test_needle_survives_pause);
    return pn_test_run ();
}
