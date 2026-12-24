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

/* Unit tests for PnPing.  The actual probe shells out to ping(8) on the
 * worker thread, which is real network I/O, so these headless tests
 * never let that path run: nodes are created with the construct-only
 * "autostart" = FALSE so no worker thread ticks, and the trigger is
 * driven only when the host is empty (the node's "configuration
 * required" short-circuit returns before spawning ping).  What is
 * covered: the host property round-trips (including the empty string,
 * which the project convention forbids coercing to "localhost"), the
 * unconfigured-host has-error gating, the source contract (no input,
 * one output), the relaxed 5 s default period, that an empty host
 * emits nothing, the ping command line, and the parsing of ping's
 * output.  The last two are static, so the node's .c is included. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-auto-trigger.h"

/* The node's translation unit, static helpers and all. */
#include "pn-ping.c"

/* A quiescent ping node: autostart off, so no worker thread spawns and
 * nothing reaches ping(8) unless we explicitly drive a tick. */
static PnPing *
quiescent_ping (void)
{
    return g_object_new (PN_TYPE_PING, "autostart", FALSE, NULL);
}

static void
test_host_default_empty (void)
{
    PnPing *ping = quiescent_ping ();
    gchar  *host = NULL;

    /* A fresh ping has no host.  The project convention is that an
     * empty host is NOT coerced to "localhost" -- it stays the
     * unconfigured value. */
    g_object_get (ping, "host", &host, NULL);
    PN_CHECK (host == NULL || *host == '\0');
    PN_CHECK_CMPSTR (host, !=, "localhost");

    g_free (host);
    g_object_unref (ping);
}

static void
test_host_round_trip (void)
{
    PnPing *ping = quiescent_ping ();
    gchar  *host = NULL;

    g_object_set (ping, "host", "router.example", NULL);
    g_object_get (ping, "host", &host, NULL);
    PN_CHECK_CMPSTR (host, ==, "router.example");
    g_clear_pointer (&host, g_free);

    /* The empty string round-trips as the unconfigured state and is
     * never turned into a loopback default. */
    g_object_set (ping, "host", "", NULL);
    g_object_get (ping, "host", &host, NULL);
    PN_CHECK (host == NULL || *host == '\0');
    PN_CHECK_CMPSTR (host, !=, "localhost");

    g_free (host);
    g_object_unref (ping);
}

static void
test_unconfigured_gating (void)
{
    PnPing *ping = quiescent_ping ();
    PnNode *node = PN_NODE (ping);

    /* No host -> the node advertises the error/needs-configuration
     * state; a host clears it; clearing the host sets it again. */
    PN_CHECK (pn_node_get_has_error (node));

    g_object_set (ping, "host", "10.0.0.1", NULL);
    PN_CHECK_FALSE (pn_node_get_has_error (node));

    g_object_set (ping, "host", "", NULL);
    PN_CHECK (pn_node_get_has_error (node));

    g_object_unref (ping);
}

static void
test_is_source (void)
{
    PnPing *ping = quiescent_ping ();
    PnNode *node = PN_NODE (ping);

    /* A pure source: probes on a timer, emits downstream, takes no
     * upstream input. */
    PN_CHECK_FALSE (pn_node_get_has_input  (node));
    PN_CHECK       (pn_node_get_has_output (node));

    g_object_unref (ping);
}

static void
test_default_period (void)
{
    PnPing *ping = quiescent_ping ();

    /* The ping node relaxes the base-class 1 s cadence to 5 s so a
     * freshly-configured node does not immediately flood. */
    PN_CHECK_CMPINT (pn_auto_trigger_get_period (PN_AUTO_TRIGGER (ping)),
                     ==, 5u);

    g_object_unref (ping);
}

static void
test_empty_host_no_emit (void)
{
    PnPing *ping  = quiescent_ping ();
    guint   emits = 0;

    g_signal_connect (ping, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);

    /* Drive exactly one trigger on this thread with no host set.  The
     * "configuration required" short-circuit must return before any
     * ping(8) is spawned, so nothing is emitted -- and crucially no
     * network call happens. */
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (ping));

    PN_CHECK_CMPINT (emits, ==, 0);

    g_object_unref (ping);
}

/* Check that ping gets @host as one argument, behind the "--" that ends
 * the options. */
static void
check_ping_host_argument (const gchar *host)
{
    gchar  *cmd  = build_ping_command (host, 4);
    gchar **argv = NULL;
    gint    argc = 0;

    PN_CHECK (g_shell_parse_argv (cmd, &argc, &argv, NULL));
    PN_CHECK_CMPINT (argc, ==, 7);
    if (argc == 7)
    {
        PN_CHECK_CMPSTR (argv[0], ==, "ping");
        PN_CHECK_CMPSTR (argv[1], ==, "-c");
        PN_CHECK_CMPSTR (argv[2], ==, "1");
        PN_CHECK_CMPSTR (argv[3], ==, "-W");
        PN_CHECK_CMPSTR (argv[4], ==, "4");
        PN_CHECK_CMPSTR (argv[5], ==, "--");
        PN_CHECK_CMPSTR (argv[6], ==, host);
    }

    g_strfreev (argv);
    g_free (cmd);
}

static void
test_command_line (void)
{
    check_ping_host_argument ("router.example");
    check_ping_host_argument ("fe80::1%eth0");

    /* Would be options without the "--". */
    check_ping_host_argument ("-V");
    check_ping_host_argument ("-f");
    check_ping_host_argument ("--help");

    /* Shell characters stay part of the one argument. */
    check_ping_host_argument ("a b; c 'd' \"e\" $f");
}

/* @expected is negative when no round trip time may be found. */
static void
check_rtt (const gchar *output, gdouble expected)
{
    gboolean have = TRUE;
    gdouble  rtt  = -1.0;

    parse_rtt_ms (output, &have, &rtt);
    if (expected < 0.0)
    {
        PN_CHECK_FALSE (have);
        PN_CHECK_NEAR (rtt, 0.0, 1e-9);
    }
    else
    {
        PN_CHECK (have);
        PN_CHECK_NEAR (rtt, expected, 1e-9);
    }
}

static void
test_parse_rtt (void)
{
    /* Real iputils replies: IPv4, IPv6 with a name, whole milliseconds. */
    check_rtt ("PING 127.0.0.1 (127.0.0.1) 56(84) bytes of data.\n"
               "64 bytes from 127.0.0.1: icmp_seq=1 ttl=64 time=0.033 ms\n"
               "\n"
               "--- 127.0.0.1 ping statistics ---\n"
               "1 packets transmitted, 1 received, 0% packet loss, time 0ms\n"
               "rtt min/avg/max/mdev = 0.033/0.033/0.033/0.000 ms\n",
               0.033);
    check_rtt ("64 bytes from a.example (2001:db8::1): "
               "icmp_seq=1 ttl=57 time=12.4 ms\n", 12.4);
    check_rtt ("64 bytes from 10.0.0.1: icmp_seq=1 ttl=64 time=1043 ms\n",
               1043.0);
}

static void
test_parse_rtt_none (void)
{
    /* No reply: the statistics say "time 0ms", which is not a round
     * trip time. */
    check_rtt ("PING 10.0.0.9 (10.0.0.9) 56(84) bytes of data.\n"
               "\n"
               "--- 10.0.0.9 ping statistics ---\n"
               "1 packets transmitted, 0 received, 100% packet loss, "
               "time 0ms\n", -1.0);
    check_rtt ("From 10.0.0.2 icmp_seq=1 Destination Host Unreachable\n",
               -1.0);

    /* Nothing, and output cut off or garbled at the number. */
    check_rtt (NULL, -1.0);
    check_rtt ("", -1.0);
    check_rtt ("64 bytes from 10.0.0.1: icmp_seq=1 ttl=64 time=", -1.0);
    check_rtt ("64 bytes from 10.0.0.1: icmp_seq=1 ttl=64 time=x ms", -1.0);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-ping");
    pn_test_add ("host_default_empty",   test_host_default_empty);
    pn_test_add ("host_round_trip",      test_host_round_trip);
    pn_test_add ("unconfigured_gating",  test_unconfigured_gating);
    pn_test_add ("is_source",            test_is_source);
    pn_test_add ("default_period",       test_default_period);
    pn_test_add ("empty_host_no_emit",   test_empty_host_no_emit);
    pn_test_add ("command_line",         test_command_line);
    pn_test_add ("parse_rtt",            test_parse_rtt);
    pn_test_add ("parse_rtt_none",       test_parse_rtt_none);
    return pn_test_run ();
}
