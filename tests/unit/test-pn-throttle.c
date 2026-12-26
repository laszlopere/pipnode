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

/* Unit tests for PnThrottle: forward the first message, then drop any
 * that arrive within the configured interval.  The clock is moved by hand,
 * so no real time passes. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pnmanualclock.h"
#include "pn-throttle.h"

static PnNode *
make_node (guint interval_seconds, guint *out_emits)
{
    PnNode *node = g_object_new (PN_TYPE_THROTTLE,
                                 "interval", interval_seconds,
                                 NULL);

    *out_emits = 0;
    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), out_emits);
    return node;
}

static void
send (PnNode *node)
{
    PnMessage *msg = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", 1.0);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

static void
test_first_passes_burst_dropped (void)
{
    guint   emits;
    PnNode *node = make_node (60, &emits);

    send (node);                      /* first -> forwarded */
    PN_CHECK_CMPINT (emits, ==, 1);

    send (node);                      /* within 60s -> dropped */
    PN_CHECK_CMPINT (emits, ==, 1);

    send (node);                      /* still within window -> dropped */
    PN_CHECK_CMPINT (emits, ==, 1);

    g_object_unref (node);
}

static void
test_default_interval_drops_burst (void)
{
    guint   emits;
    PnNode *node = make_node (1, &emits);   /* minimum / default interval */

    send (node);
    send (node);
    PN_CHECK_CMPINT (emits, ==, 1);

    g_object_unref (node);
}

static void
test_reopens_after_interval (void)
{
    guint   emits;
    PnNode *node = make_node (60, &emits);

    send (node);
    PN_CHECK_CMPINT (emits, ==, 1);

    pn_manual_clock_advance (60 * G_TIME_SPAN_SECOND - 1);
    send (node);                      /* a microsecond early -> dropped */
    PN_CHECK_CMPINT (emits, ==, 1);

    /* The interval counts from the last message that went through, so the
     * dropped one does not hold the gate closed. */
    pn_manual_clock_advance (1);
    send (node);
    PN_CHECK_CMPINT (emits, ==, 2);

    /* ... and the one just forwarded closes it again. */
    pn_manual_clock_advance (59 * G_TIME_SPAN_SECOND);
    send (node);
    PN_CHECK_CMPINT (emits, ==, 2);
    pn_manual_clock_advance (G_TIME_SPAN_HOUR);
    send (node);
    PN_CHECK_CMPINT (emits, ==, 3);

    g_object_unref (node);
}

/* A steady stream of 10 messages a second leaves as one a second. */
static void
test_limits_a_stream (void)
{
    guint   emits;
    PnNode *node = make_node (1, &emits);
    guint   i;

    for (i = 0; i < 100; i++)
    {
        send (node);
        pn_manual_clock_advance (100 * G_TIME_SPAN_MILLISECOND);
    }
    PN_CHECK_CMPINT (emits, ==, 10);

    g_object_unref (node);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-throttle");
    pn_manual_clock_install ();
    pn_test_add ("first_passes_burst_dropped", test_first_passes_burst_dropped);
    pn_test_add ("default_interval_drops",     test_default_interval_drops_burst);
    pn_test_add ("reopens_after_interval",     test_reopens_after_interval);
    pn_test_add ("limits_a_stream",            test_limits_a_stream);
    return pn_test_run ();
}
