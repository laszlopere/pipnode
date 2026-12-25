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

/* Unit tests of the remote samples of the CPU Temperature and Ambient
 * Temperature nodes: the script they send through ssh must arrive at the
 * remote shell in one piece, and only its own output may come back.
 *
 * No host is contacted.  "ssh" is a stand-in at the front of PATH, which
 * does what the real one does with the command: it joins the words with
 * spaces and gives them to a shell.  It also points the script to a
 * directory of made-up sensors instead of /sys/class. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>
#include <glib/gstdio.h>

#include "pntest.h"
#include "pn-ambient.h"
#include "pn-auto-trigger.h"
#include "pn-message.h"
#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-ssh-profile.h"
#include "pn-temp.h"
#include "pn-vault.h"

/* Drops the options and the host, then runs the rest. */
#define FAKE_SSH \
    "#!/bin/sh\n" \
    "while [ \"$1\" = -o ]; do shift 2; done\n" \
    "shift\n" \
    "cmd=$(printf '%s' \"$*\" | sed \"s|/sys/class|$PN_TEST_SYS|g\")\n" \
    "exec /bin/sh -c \"$cmd\"\n"

static gchar *sys_dir;

static void
put (const gchar *name, const gchar *text)
{
    gchar *file = g_build_filename (sys_dir, name, NULL);
    gchar *dir  = g_path_get_dirname (file);

    g_mkdir_with_parents (dir, 0700);
    PN_CHECK (g_file_set_contents (file, text, -1, NULL));
    g_free (dir);
    g_free (file);
}

/* A sensor that is there but cannot be read, for root neither. */
static void
put_broken (const gchar *name)
{
    gchar *dir = g_build_filename (sys_dir, name, NULL);

    g_mkdir_with_parents (dir, 0700);
    g_free (dir);
}

static void
remove_tree (const gchar *path)
{
    GDir        *dir = g_dir_open (path, 0, NULL);
    const gchar *name;

    while (dir != NULL && (name = g_dir_read_name (dir)) != NULL)
    {
        gchar *child = g_build_filename (path, name, NULL);

        remove_tree (child);
        g_free (child);
    }
    if (dir != NULL)
        g_dir_close (dir);
    g_remove (path);
}

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    PnMessage **got = user_data;

    (void) node;
    g_set_object (got, message);
}

/* What a node of @type sends for one sample; no worker thread. */
static PnMessage *
sample (GType type)
{
    PnMessage *got  = NULL;
    GObject   *node = g_object_new (type, "autostart", FALSE,
                                    "hostname", "node.host",
                                    "auth-profile", PN_PROFILE_REF_NONE,
                                    NULL);

    g_signal_connect (node, "message", G_CALLBACK (on_message), &got);
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    g_object_unref (node);
    return got;
}

/* @hot is the label of the warmest sensor. */
static void
check_sample (GType type, gint count, gdouble average, const gchar *hot)
{
    PnMessage *msg = sample (type);

    PN_CHECK (msg != NULL);
    if (msg == NULL)
        return;

    PN_CHECK (pn_test_bool (msg, "success"));
    PN_CHECK_CMPSTR (pn_test_str (msg, "host"), ==, "node.host");
    if (pn_test_bool (msg, "success"))
    {
        PN_CHECK_CMPINT ((gint) pn_test_num (msg, "count"), ==, count);
        PN_CHECK_NEAR   (pn_test_num (msg, "value"), average, 1e-9);
        PN_CHECK_CMPSTR (pn_test_str (msg, "hot"), ==, hot);
    }
    g_object_unref (msg);
}

static void
check_no_sensors (GType type, const gchar *what)
{
    PnMessage *msg = sample (type);

    PN_CHECK (msg != NULL);
    if (msg == NULL)
        return;

    PN_CHECK_FALSE (pn_test_bool (msg, "success"));
    PN_CHECK (g_str_has_suffix (pn_test_str (msg, "output"), what));
    g_object_unref (msg);
}

static void
test_hwmon (void)
{
    put ("hwmon/hwmon0/name",        "coretemp\n");
    put ("hwmon/hwmon0/temp1_input", "40000\n");
    put ("hwmon/hwmon0/temp1_label", "Package id 0\n");
    put ("hwmon/hwmon0/temp2_input", "50000\n");
    put ("hwmon/hwmon1/name",        "acpitz\n");
    put ("hwmon/hwmon1/temp1_input", "27000\n");
    put ("hwmon/hwmon2/name",        "nvme\n");
    put ("hwmon/hwmon2/temp1_input", "70000\n");

    check_sample (PN_TYPE_TEMP,    2, 45.0, "coretemp/temp2");
    check_sample (PN_TYPE_AMBIENT, 1, 27.0, "acpitz/temp1");
    remove_tree (sys_dir);
}

static void
test_thermal_zones (void)
{
    put ("thermal/thermal_zone0/type", "x86_pkg_temp\n");
    put ("thermal/thermal_zone0/temp", "55000\n");
    put ("thermal/thermal_zone1/type", "INT3403 Thermal\n");
    put ("thermal/thermal_zone1/temp", "31000\n");
    put ("thermal/thermal_zone2/type", "pch_skylake\n");
    put ("thermal/thermal_zone2/temp", "41000\n");
    put ("thermal/thermal_zone3/type", "INT3400 Thermal\n");
    put ("thermal/thermal_zone3/temp", "20000\n");

    check_sample (PN_TYPE_TEMP,    1, 55.0, "x86_pkg_temp/thermal_zone0");
    check_sample (PN_TYPE_AMBIENT, 2, 36.0, "pch_skylake/thermal_zone2");
    remove_tree (sys_dir);
}

/* The others still count, also those after the broken one. */
static void
test_unreadable_sensor (void)
{
    put ("hwmon/hwmon0/name",        "coretemp\n");
    put_broken ("hwmon/hwmon0/temp1_input");
    put ("hwmon/hwmon0/temp2_input", "50000\n");
    put ("thermal/thermal_zone0/type", "acpitz\n");
    put_broken ("thermal/thermal_zone0/temp");
    put ("thermal/thermal_zone1/type", "acpitz\n");
    put ("thermal/thermal_zone1/temp", "27000\n");

    check_sample (PN_TYPE_TEMP,    1, 50.0, "coretemp/temp2");
    check_sample (PN_TYPE_AMBIENT, 1, 27.0, "acpitz/thermal_zone1");
    remove_tree (sys_dir);
}

static void
test_no_sensors (void)
{
    check_no_sensors (PN_TYPE_TEMP, "no CPU temperature sensors found");
    check_no_sensors (PN_TYPE_AMBIENT, "no ambient temperature sensors found");
}

int
main (int argc, char **argv)
{
    gchar *dir  = g_dir_make_tmp ("pn-remote-sensors-XXXXXX", NULL);
    gchar *ssh  = g_build_filename (dir, "ssh", NULL);
    gchar *cred = g_build_filename (dir, "credentials.json", NULL);
    gchar *path = g_strconcat (dir, ":", g_getenv ("PATH"), NULL);
    int    rc;

    sys_dir = g_build_filename (dir, "sys", NULL);
    g_setenv ("PIPNODE_CREDENTIALS_FILE", cred, TRUE);
    g_setenv ("PN_TEST_SYS", sys_dir, TRUE);
    g_setenv ("PATH", path, TRUE);
    /* Looks like a sensor, if the remote environment gets into the sample. */
    g_setenv ("PN_TEST_LEAK", "not|a sensor|99000", TRUE);
    g_file_set_contents (ssh, FAKE_SSH, -1, NULL);
    g_chmod (ssh, 0700);

    pn_test_init (&argc, &argv, "pn-remote-sensors");
    pn_ssh_register_profile_type (pn_node_factory_get_default ());

    pn_test_add ("hwmon",             test_hwmon);
    pn_test_add ("thermal_zones",     test_thermal_zones);
    pn_test_add ("unreadable_sensor", test_unreadable_sensor);
    pn_test_add ("no_sensors",        test_no_sensors);
    rc = pn_test_run ();

    remove_tree (dir);
    g_free (sys_dir);
    g_free (path);
    g_free (cred);
    g_free (ssh);
    g_free (dir);
    return rc;
}
