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

/* Unit tests of the rates the CPU, Disk I/O and Network I/O nodes compute
 * from the counters of two samples.
 *
 * No host is contacted.  "ssh" is a stand-in at the front of PATH, which
 * prints a file the tests write the counters into. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>
#include <glib/gstdio.h>

#include "pntest.h"
#include "pn-auto-trigger.h"
#include "pn-cpu.h"
#include "pn-disk-io.h"
#include "pn-message.h"
#include "pn-net-io.h"
#include "pn-node-factory.h"
#include "pn-ssh-profile.h"
#include "pn-vault.h"

/* Without the file it fails, as when the host cannot be reached.  It always
 * says something on stderr too, as ssh does about a new host key. */
#define FAKE_SSH \
    "#!/bin/sh\n" \
    "echo 'Note from ssh' >&2\n" \
    "exec cat \"$PN_TEST_DIR/proc\" 2>/dev/null\n"

static gchar *proc_file;

/* ---- the nodes, sampling through ssh ----------------------------- */

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    PnMessage **got = user_data;

    (void) node;
    g_set_object (got, message);
}

/* What @node sends when the file of the kernel reads @text, or cannot be
 * read when that is NULL. */
static PnMessage *
sample (GObject *node, const gchar *text)
{
    PnMessage *got = NULL;
    gulong     id  = g_signal_connect (node, "message",
                                       G_CALLBACK (on_message), &got);

    if (text != NULL)
        PN_CHECK (g_file_set_contents (proc_file, text, -1, NULL));
    else
        g_unlink (proc_file);
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    g_signal_handler_disconnect (node, id);
    PN_CHECK (got != NULL);
    return got;
}

static gboolean
output_has (PnMessage *msg, const gchar *text)
{
    const gchar *output = pn_test_str (msg, "output");

    return output != NULL && strstr (output, text) != NULL;
}

static void
check_warming_up (GObject *node, const gchar *text)
{
    PnMessage *msg = sample (node, text);

    PN_CHECK (pn_test_bool (msg, "success"));
    PN_CHECK (pn_test_has (msg, "value"));
    PN_CHECK_NEAR (pn_test_num (msg, "value"), 0.0, 0.0);
    PN_CHECK (output_has (msg, "warming up"));
    g_clear_object (&msg);
}

static void
check_rate (GObject *node, const gchar *text)
{
    PnMessage *msg = sample (node, text);

    PN_CHECK (pn_test_bool (msg, "success"));
    PN_CHECK (pn_test_num (msg, "value") > 0.0);
    PN_CHECK_FALSE (output_has (msg, "warming up"));
    PN_CHECK_CMPSTR (pn_test_str (msg, "host"), ==, "node.host");
    g_clear_object (&msg);
}

static void
check_failure (GObject *node, const gchar *text, const gchar *reason)
{
    PnMessage *msg = sample (node, text);

    PN_CHECK_FALSE (pn_test_bool (msg, "success"));
    PN_CHECK_FALSE (pn_test_has (msg, "value"));
    PN_CHECK (output_has (msg, "Failed to read"));
    PN_CHECK (output_has (msg, reason));
    g_clear_object (&msg);
}

/* @first and @second are what the kernel says at two times, @row the
 * property that selects a part of it, @name a part that is there and
 * @missing the reason when one is not. */
static void
check_node (GType type, const gchar *row, const gchar *name,
            const gchar *first, const gchar *second, const gchar *missing)
{
    GObject *node = g_object_new (type, "autostart", FALSE,
                                  "hostname", "node.host",
                                  "auth-profile", PN_PROFILE_REF_NONE, NULL);

    check_warming_up (node, first);
    check_rate       (node, second);

    /* A sample that failed does not replace the last good one. */
    g_object_set (node, row, name, NULL);
    check_warming_up (node, first);
    check_failure    (node, NULL, "Note from ssh");
    check_rate       (node, second);

    /* Another part or another host starts anew. */
    g_object_set (node, row, "", NULL);
    check_warming_up (node, second);
    g_object_set (node, "hostname", "node.host", NULL);
    check_warming_up (node, second);

    g_object_set (node, row, "77", NULL);
    check_failure (node, second, missing);

    g_object_unref (node);
}

/* ---- the kernel's files ------------------------------------------ */

#define STAT_1 \
    "cpu  100 0 0 900 0 0 0 0\n" \
    "cpu0 100 0 0 900 0 0 0 0\n"
#define STAT_2 \
    "cpu  120 0 0 980 0 0 0 0\n" \
    "cpu0 120 0 0 980 0 0 0 0\n"

#define DISKSTATS_1 "   8  0 sda 1 0 1000 0 1 0 2000 0 0 0 0\n"
#define DISKSTATS_2 "   8  0 sda 1 0 3000 0 1 0 2500 0 0 0 0\n"

#define NET_DEV(rx, tx) \
    "Inter-|   Receive                    |  Transmit\n" \
    " face |bytes    packets errs drop fifo frame compressed multicast|" \
    "bytes    packets errs drop fifo colls carrier compressed\n" \
    "    lo: 5 1 0 0 0 0 0 0 5 1 0 0 0 0 0 0\n" \
    "  eth0: " rx " 1 0 0 0 0 0 0 " tx " 1 0 0 0 0 0 0\n"

static void
test_cpu_node (void)
{
    check_node (PN_TYPE_CPU, "core", "0", STAT_1, STAT_2,
                "core not present in /proc/stat");
}

static void
test_disk_node (void)
{
    check_node (PN_TYPE_DISK_IO, "device", "sda", DISKSTATS_1, DISKSTATS_2,
                "device not present in /proc/diskstats");
}

static void
test_net_node (void)
{
    check_node (PN_TYPE_NET_IO, "interface", "eth0",
                NET_DEV ("1000", "2000"), NET_DEV ("9000", "2500"),
                "interface not present in /proc/net/dev");
}

/* ---- the rate of two samples ------------------------------------- */

/* Takes over @msg. */
static void
check_message (PnMessage *msg, gboolean success,
               const gchar *row, const gchar *name, const gchar *output)
{
    PN_CHECK (pn_test_bool (msg, "success") == success);
    PN_CHECK (pn_test_has (msg, "value") == success);
    PN_CHECK_CMPSTR (pn_test_str (msg, "host"),   ==, "box");
    PN_CHECK_CMPSTR (pn_test_str (msg, row),      ==, name);
    PN_CHECK_CMPSTR (pn_test_str (msg, "output"), ==,
                     pn_test_localized (output));
    g_object_unref (msg);
}

static void
check_number (PnMessage *msg, const gchar *key, gdouble value)
{
    PN_CHECK (pn_test_has (msg, key));
    if (pn_test_has (msg, key))
        PN_CHECK_NEAR (pn_test_num (msg, key), value, 1e-9);
}

/* All three numbers of one message, and its unit. */
static void
check_numbers (PnMessage *msg, gdouble value,
               const gchar *key_a, gdouble a, const gchar *key_b, gdouble b,
               const gchar *unit)
{
    check_number (msg, "value", value);
    check_number (msg, key_a, a);
    check_number (msg, key_b, b);
    PN_CHECK_CMPSTR (pn_test_str (msg, "unit"), ==, unit);
}

static void
test_cpu_rate (void)
{
    PnNode     *node  = g_object_new (PN_TYPE_CPU, "autostart", FALSE, NULL);
    /*                    busy  idle  iowait  total */
    PnCpuSample prev  = {  100,  900,    50,  1000 };
    PnCpuSample now   = {  125,  975,    60,  1100 };
    PnCpuSample less  = {  140,  960,    40,  1100 };
    PnCpuSample reset = {   10,   90,     0,   100 };
    PnMessage  *msg;

    msg = pn_cpu_sample_to_message (node, "box", "", "cpu", &now, NULL, NULL);
    check_numbers (msg, 0.0, "idle", 0.0, "iowait", 0.0, "%");
    check_message (msg, TRUE, "core", "cpu",
                   "CPU on box [cpu]: warming up "
                   "(next tick has the first delta).");

    msg = pn_cpu_sample_to_message (node, "box", "", "cpu", &now, &prev, NULL);
    check_numbers (msg, 25.0, "idle", 75.0, "iowait", 10.0, "%");
    check_message (msg, TRUE, "core", "cpu",
                   "CPU on box [cpu]: 25.0% busy (idle 75.0%, iowait 10.0%).");

    /* The kernel may take back some of iowait. */
    msg = pn_cpu_sample_to_message (node, "box", "", "cpu", &less, &prev,
                                    NULL);
    check_numbers (msg, 40.0, "idle", 60.0, "iowait", 0.0, "%");
    g_object_unref (msg);

    msg = pn_cpu_sample_to_message (node, "box", "1", "cpu1", &reset, &prev,
                                    NULL);
    check_message (msg, FALSE, "core", "cpu1",
                   "Failed to read CPU from box: "
                   "the counters were reset since the previous sample");
    msg = pn_cpu_sample_to_message (node, "box", "1", "cpu1", &now, &now,
                                    NULL);
    check_message (msg, FALSE, "core", "cpu1",
                   "Failed to read CPU from box: "
                   "the counters did not advance since the previous sample");

    msg = pn_cpu_sample_to_message (node, "box", "9", NULL, &now, &prev, NULL);
    check_message (msg, FALSE, "core", "9",
                   "Failed to read CPU from box: "
                   "core not present in /proc/stat");
    msg = pn_cpu_sample_to_message (node, "box", "", NULL, &now, NULL, NULL);
    check_message (msg, FALSE, "core", "",
                   "Failed to read CPU from box: no cpu row in /proc/stat");
    msg = pn_cpu_sample_to_message (node, "box", "9", NULL, &now, &prev,
                                    "no route");
    check_message (msg, FALSE, "core", "9",
                   "Failed to read CPU from box: no route");

    g_object_unref (node);
}

static void
test_disk_rate (void)
{
    PnNode        *node  = g_object_new (PN_TYPE_DISK_IO,
                                         "autostart", FALSE, NULL);
    /* 2000 sectors read and 500 written in two seconds. */
    PnDiskIoSample prev  = { 1000, 2000, 1000000 };
    PnDiskIoSample now   = { 3000, 2500, 3000000 };
    PnDiskIoSample reset = {   10, 2500, 3000000 };
    PnDiskIoSample zero  = {   10,   10, 3000000 };
    PnMessage     *msg;

#define DISK(want, found, unit, now, prev, error) \
    pn_disk_io_sample_to_message (node, "box", want, found, \
                                  PN_DISK_IO_UNIT_##unit, now, prev, error)

    msg = DISK ("", "sda+sdb", GBYTE, &now, NULL, NULL);
    check_numbers (msg, 0.0, "read", 0.0, "write", 0.0, "GByte/sec");
    check_message (msg, TRUE, "device", "sda+sdb",
                   "Disk I/O on box [sda+sdb]: warming up "
                   "(next tick has the first delta).");

    msg = DISK ("sda", "sda", BYTE, &now, &prev, NULL);
    check_numbers (msg, 640000, "read", 512000, "write", 128000, "B/sec");
    check_message (msg, TRUE, "device", "sda",
                   "Disk I/O on box [sda]: 640000 B/sec "
                   "(read 512000, write 128000).");
    msg = DISK ("sda", "sda", KBYTE, &now, &prev, NULL);
    check_numbers (msg, 640, "read", 512, "write", 128, "KByte/sec");
    g_object_unref (msg);
    msg = DISK ("sda", "sda", MBYTE, &now, &prev, NULL);
    check_numbers (msg, 0.64, "read", 0.512, "write", 0.128, "MByte/sec");
    check_message (msg, TRUE, "device", "sda",
                   "Disk I/O on box [sda]: 0.640 MByte/sec "
                   "(read 0.512, write 0.128).");
    msg = DISK ("sda", "sda", GBYTE, &now, &prev, NULL);
    check_numbers (msg, 0.00064, "read", 0.000512, "write", 0.000128,
                   "GByte/sec");
    g_object_unref (msg);

    /* A counter that was reset counts as nothing, and no spike. */
    msg = DISK ("sda", "sda", BYTE, &reset, &prev, NULL);
    check_numbers (msg, 128000, "read", 0, "write", 128000, "B/sec");
    g_object_unref (msg);
    msg = DISK ("sda", "sda", BYTE, &zero, &prev, NULL);
    check_numbers (msg, 0, "read", 0, "write", 0, "B/sec");
    g_object_unref (msg);

    msg = DISK ("sda", "sda", BYTE, &now, &now, NULL);
    check_message (msg, FALSE, "device", "sda",
                   "Failed to read disk I/O from box: "
                   "no time has passed since the previous sample");

    msg = DISK ("sdz", NULL, BYTE, &now, &prev, NULL);
    check_message (msg, FALSE, "device", "sdz",
                   "Failed to read disk I/O from box: "
                   "device not present in /proc/diskstats");
    msg = DISK ("", NULL, BYTE, &now, NULL, NULL);
    check_message (msg, FALSE, "device", "",
                   "Failed to read disk I/O from box: "
                   "no whole-disk rows in /proc/diskstats");
    msg = DISK ("sdz", NULL, BYTE, &now, &prev, "no route");
    check_message (msg, FALSE, "device", "sdz",
                   "Failed to read disk I/O from box: no route");

#undef DISK
    g_object_unref (node);
}

static void
test_net_rate (void)
{
    PnNode       *node  = g_object_new (PN_TYPE_NET_IO,
                                        "autostart", FALSE, NULL);
    /* 6000 bytes received and 1000 sent in half a second. */
    PnNetIoSample prev  = { 4000, 2000, 1000000 };
    PnNetIoSample now   = { 10000, 3000, 1500000 };
    PnNetIoSample reset = { 10000, 5, 1500000 };
    PnNetIoSample zero  = { 5, 5, 1500000 };
    PnMessage    *msg;

#define NET(want, found, unit, now, prev, error) \
    pn_net_io_sample_to_message (node, "box", want, found, \
                                 PN_NET_IO_UNIT_##unit, now, prev, error)

    msg = NET ("", "eth0+wlan0", MBYTE, &now, NULL, NULL);
    check_numbers (msg, 0.0, "rx", 0.0, "tx", 0.0, "MByte/sec");
    check_message (msg, TRUE, "interface", "eth0+wlan0",
                   "Network I/O on box [eth0+wlan0]: warming up "
                   "(next tick has the first delta).");

    msg = NET ("eth0", "eth0", BYTE, &now, &prev, NULL);
    check_numbers (msg, 14000, "rx", 12000, "tx", 2000, "B/sec");
    check_message (msg, TRUE, "interface", "eth0",
                   "Network I/O on box [eth0]: 14000 B/sec "
                   "(rx 12000, tx 2000).");
    msg = NET ("eth0", "eth0", KBYTE, &now, &prev, NULL);
    check_numbers (msg, 14, "rx", 12, "tx", 2, "KByte/sec");
    check_message (msg, TRUE, "interface", "eth0",
                   "Network I/O on box [eth0]: 14.000 KByte/sec "
                   "(rx 12.000, tx 2.000).");
    msg = NET ("eth0", "eth0", MBYTE, &now, &prev, NULL);
    check_numbers (msg, 0.014, "rx", 0.012, "tx", 0.002, "MByte/sec");
    g_object_unref (msg);
    msg = NET ("eth0", "eth0", GBYTE, &now, &prev, NULL);
    check_numbers (msg, 0.000014, "rx", 0.000012, "tx", 0.000002,
                   "GByte/sec");
    g_object_unref (msg);

    /* A counter that was reset counts as nothing, and no spike. */
    msg = NET ("eth0", "eth0", BYTE, &reset, &prev, NULL);
    check_numbers (msg, 12000, "rx", 12000, "tx", 0, "B/sec");
    g_object_unref (msg);
    msg = NET ("eth0", "eth0", BYTE, &zero, &prev, NULL);
    check_numbers (msg, 0, "rx", 0, "tx", 0, "B/sec");
    g_object_unref (msg);

    msg = NET ("eth0", "eth0", BYTE, &prev, &now, NULL);
    check_message (msg, FALSE, "interface", "eth0",
                   "Failed to read network I/O from box: "
                   "no time has passed since the previous sample");

    msg = NET ("eth9", NULL, BYTE, &now, &prev, NULL);
    check_message (msg, FALSE, "interface", "eth9",
                   "Failed to read network I/O from box: "
                   "interface not present in /proc/net/dev");
    msg = NET ("", NULL, BYTE, &now, NULL, NULL);
    check_message (msg, FALSE, "interface", "",
                   "Failed to read network I/O from box: "
                   "no non-loopback interfaces in /proc/net/dev");
    msg = NET ("eth9", NULL, BYTE, &now, &prev, "no route");
    check_message (msg, FALSE, "interface", "eth9",
                   "Failed to read network I/O from box: no route");

#undef NET
    g_object_unref (node);
}

int
main (int argc, char **argv)
{
    gchar *dir  = g_dir_make_tmp ("pn-host-rates-XXXXXX", NULL);
    gchar *ssh  = g_build_filename (dir, "ssh", NULL);
    gchar *cred = g_build_filename (dir, "credentials.json", NULL);
    gchar *path = g_strconcat (dir, ":", g_getenv ("PATH"), NULL);
    int    rc;

    proc_file = g_build_filename (dir, "proc", NULL);
    g_setenv ("PIPNODE_CREDENTIALS_FILE", cred, TRUE);
    g_setenv ("PN_TEST_DIR", dir, TRUE);
    g_setenv ("PATH", path, TRUE);
    g_file_set_contents (ssh, FAKE_SSH, -1, NULL);
    g_chmod (ssh, 0700);

    pn_test_init (&argc, &argv, "pn-host-rates");
    pn_ssh_register_profile_type (pn_node_factory_get_default ());

    pn_test_add ("cpu_rate",  test_cpu_rate);
    pn_test_add ("disk_rate", test_disk_rate);
    pn_test_add ("net_rate",  test_net_rate);
    pn_test_add ("cpu_node",  test_cpu_node);
    pn_test_add ("disk_node", test_disk_node);
    pn_test_add ("net_node",  test_net_node);
    rc = pn_test_run ();

    pn_test_remove_dir (dir);
    g_free (proc_file);
    g_free (path);
    g_free (cred);
    g_free (ssh);
    g_free (dir);
    return rc;
}
