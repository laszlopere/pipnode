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

/* Unit tests for PnCpu's /proc/stat parser.  Canned kernel text stands
 * in for the live file (the "stub" for /proc).  The parser selects a row
 * ("" -> the aggregate "cpu" row, "N" -> "cpuN") and splits the eight
 * jiffy columns into busy / idle / iowait / total:
 *   busy  = user + nice + system + irq + softirq + steal
 *   idle  = idle + iowait
 *   total = busy + idle
 * guest / guest_nice are intentionally ignored (already folded into
 * user / nice by the kernel).
 *
 * The node itself is tested with a stand-in for "ssh" at the front of PATH,
 * which prints a file the tests write the counters into. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <glib/gstdio.h>

#include "pntest.h"
#include "pn-auto-trigger.h"
#include "pn-cpu.h"
#include "pn-message.h"
#include "pn-node-factory.h"
#include "pn-ssh-profile.h"
#include "pn-vault.h"

/* Says something on stderr too, as ssh does about a new host key. */
#define FAKE_SSH \
    "#!/bin/sh\n" \
    "echo 'Warning: new host key' >&2\n" \
    "cat \"$PN_TEST_DIR/stat\"\n"

static gchar *stat_file;

/* Defined (non-static) in lib/pn-cpu.c — see the note there. */
gboolean pn_cpu_parse_proc_stat (const gchar *text,
                                 const gchar *want_core,
                                 guint64 *out_busy,
                                 guint64 *out_idle,
                                 guint64 *out_iowait,
                                 guint64 *out_total,
                                 gchar **out_label);

/* Columns: user nice system idle iowait irq softirq steal.  "cpu12" is
 * placed before "cpu1" so the per-core test also proves the trailing
 * space anchors the match (cpu1 must not pick up cpu12). */
static const gchar STAT[] =
        "cpu  100 20 30 1000 50 5 5 0\n"
        "cpu12 1 1 1 1 1 1 1 1\n"
        "cpu1 90 20 25 800 45 5 5 0\n"
        "intr 123456\n";

static void
test_aggregate_row (void)
{
    guint64  busy = 0, idle = 0, iowait = 0, total = 0;
    gchar   *label = NULL;

    PN_CHECK (pn_cpu_parse_proc_stat (STAT, "",
                                      &busy, &idle, &iowait, &total, &label));
    PN_CHECK_CMPINT (busy,   ==, 100 + 20 + 30 + 5 + 5 + 0);   /* 160  */
    PN_CHECK_CMPINT (idle,   ==, 1000 + 50);                   /* 1050 */
    PN_CHECK_CMPINT (iowait, ==, 50);
    PN_CHECK_CMPINT (total,  ==, 160 + 1050);                  /* 1210 */
    PN_CHECK_CMPSTR (label,  ==, "cpu");

    g_free (label);
}

static void
test_per_core_anchored (void)
{
    guint64  busy = 0, idle = 0, iowait = 0, total = 0;
    gchar   *label = NULL;

    /* "1" -> "cpu1 ", which must skip the earlier "cpu12" row. */
    PN_CHECK (pn_cpu_parse_proc_stat (STAT, "1",
                                      &busy, &idle, &iowait, &total, &label));
    PN_CHECK_CMPINT (busy,  ==, 90 + 20 + 25 + 5 + 5 + 0);     /* 145 */
    PN_CHECK_CMPINT (total, ==, 145 + (800 + 45));             /* 990 */
    PN_CHECK_CMPSTR (label, ==, "cpu1");

    g_free (label);
}

static void
test_missing_core_fails (void)
{
    guint64  busy, idle, iowait, total;
    gchar   *label = (gchar *) 0x1;   /* must be cleared to NULL on miss */

    PN_CHECK_FALSE (pn_cpu_parse_proc_stat (STAT, "9",
                                            &busy, &idle, &iowait, &total,
                                            &label));
    PN_CHECK (label == NULL);
}

static void
test_garbage_fails (void)
{
    guint64  busy, idle, iowait, total;
    gchar   *label = NULL;

    PN_CHECK_FALSE (pn_cpu_parse_proc_stat ("intr 1\nctxt 2\n", "",
                                            &busy, &idle, &iowait, &total,
                                            &label));
    g_free (label);
}

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    PnMessage **got = user_data;

    (void) node;
    g_set_object (got, message);
}

/* What @node sends when the first row of /proc/stat is @row. */
static PnMessage *
sample (PnCpu *node, const gchar *row)
{
    PnMessage *got = NULL;
    gulong     id  = g_signal_connect (node, "message",
                                       G_CALLBACK (on_message), &got);

    PN_CHECK (g_file_set_contents (stat_file, row, -1, NULL));
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    g_signal_handler_disconnect (node, id);
    PN_CHECK (got != NULL);
    return got;
}

static void
check_value (PnCpu *node, const gchar *row, gdouble value)
{
    PnMessage *msg = sample (node, row);

    PN_CHECK (pn_test_bool (msg, "success"));
    PN_CHECK (pn_test_has (msg, "value"));
    if (pn_test_has (msg, "value"))
        PN_CHECK_NEAR (pn_test_num (msg, "value"), value, 1e-9);
    g_clear_object (&msg);
}

static void
check_failure (PnCpu *node, const gchar *row, const gchar *output)
{
    PnMessage *msg = sample (node, row);

    PN_CHECK_FALSE (pn_test_bool (msg, "success"));
    PN_CHECK_FALSE (pn_test_has (msg, "value"));
    PN_CHECK_CMPSTR (pn_test_str (msg, "output"), ==, output);
    g_clear_object (&msg);
}

/* Without a difference to the previous sample there is no percentage, and
 * the message tells why.  The next sample is compared with this one. */
static void
test_counters_stand_or_reset (void)
{
    PnCpu *node = g_object_new (PN_TYPE_CPU, "autostart", FALSE,
                                "hostname", "node.host",
                                "auth-profile", PN_PROFILE_REF_NONE, NULL);

    check_value   (node, "cpu  100 0 0 900 0 0 0 0\n",   0.0);
    check_value   (node, "cpu  125 0 0 975 0 0 0 0\n",  25.0);
    check_failure (node, "cpu  125 0 0 975 0 0 0 0\n",
                   "Failed to read CPU from node.host: "
                   "the counters did not advance since the previous sample");
    check_value   (node, "cpu  175 0 0 1025 0 0 0 0\n", 50.0);
    check_failure (node, "cpu  10 0 0 90 0 0 0 0\n",
                   "Failed to read CPU from node.host: "
                   "the counters were reset since the previous sample");
    check_value   (node, "cpu  20 0 0 180 0 0 0 0\n",   10.0);

    g_object_unref (node);
}

int
main (int argc, char **argv)
{
    gchar *dir  = g_dir_make_tmp ("pn-cpu-XXXXXX", NULL);
    gchar *ssh  = g_build_filename (dir, "ssh", NULL);
    gchar *cred = g_build_filename (dir, "credentials.json", NULL);
    gchar *path = g_strconcat (dir, ":", g_getenv ("PATH"), NULL);
    int    rc;

    stat_file = g_build_filename (dir, "stat", NULL);
    g_setenv ("PIPNODE_CREDENTIALS_FILE", cred, TRUE);
    g_setenv ("PN_TEST_DIR", dir, TRUE);
    g_setenv ("PATH", path, TRUE);
    g_file_set_contents (ssh, FAKE_SSH, -1, NULL);
    g_chmod (ssh, 0700);

    pn_test_init (&argc, &argv, "pn-cpu");
    pn_ssh_register_profile_type (pn_node_factory_get_default ());

    pn_test_add ("aggregate_row",          test_aggregate_row);
    pn_test_add ("per_core_anchored",      test_per_core_anchored);
    pn_test_add ("missing_core_fails",     test_missing_core_fails);
    pn_test_add ("garbage_fails",          test_garbage_fails);
    pn_test_add ("stand_or_reset",         test_counters_stand_or_reset);
    rc = pn_test_run ();

    pn_test_remove_dir (dir);
    g_free (stat_file);
    g_free (path);
    g_free (cred);
    g_free (ssh);
    g_free (dir);
    return rc;
}
