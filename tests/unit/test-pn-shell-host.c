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


/* Unit tests of where the shell nodes run their commands: on this machine
 * or on another one, depending on the node's host and on its SSH Login.
 *
 * The nodes do start programs here, but only stand-ins: "ssh" and every
 * command a node runs by name are scripts in a temporary directory at the
 * front of PATH, which print how they were called.  No host is contacted.
 * The credentials are in a temporary vault. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>
#include <glib/gstdio.h>

#include "pntest.h"
#include "pn-auto-trigger.h"
#include "pn-df-command.h"
#include "pn-free-command.h"
#include "pn-lxc-ls-command.h"
#include "pn-message.h"
#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-shell-command.h"
#include "pn-shell-host.h"
#include "pn-shell-script.h"
#include "pn-ssh-profile.h"
#include "pn-tmux-monitor.h"
#include "pn-vault.h"

#define SSH "ssh [-o] [BatchMode=yes] [-o] [StrictHostKeyChecking=accept-new]" \
            " [-o] [ConnectTimeout=5]"

static const gchar *const programs[] = { "ssh", "df", "free", "sudo", "tmux" };

/* Every shell node: what it runs here, and what it hands to ssh. */
static const struct
{
    GType       (*type) (void);
    const gchar  *prop;         /* a setting it needs to run, or NULL */
    const gchar  *value;
    const gchar  *local;
    const gchar  *remote;
} nodes[] = {
    { pn_df_command_get_type,     NULL, NULL, "df\n", "[df]" },
    { pn_free_command_get_type,   NULL, NULL, "free\n", "[free]" },
    { pn_lxc_ls_command_get_type, NULL, NULL,
      "sudo [lxc-ls] [-f]\n", "[sudo] [lxc-ls] [-f]" },
    { pn_shell_command_get_type,  "shell-command", "echo a  b",
      "a b\n", "[echo a  b]" },
    { pn_shell_script_get_type,   "shell-script", "echo a  b",
      "a b\n", "[echo a  b]" },
    { pn_tmux_monitor_get_type,   "tmux-session", "main",
      "tmux [capture-pane] [-p] [-T] [-S] [-50] [-t] [main]",
      "['tmux' 'capture-pane' '-p' '-T' '-S' '-50' '-t' 'main']" },
};

static PnProfile *
new_login (const gchar *name, const gchar *host)
{
    PnProfile *p = pn_vault_create_profile (pn_vault_get_default (),
                                            PN_PROFILE_SSH, name);

    pn_profile_set_field (p, "host", host);
    return p;
}

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    PnMessage **got = user_data;

    (void) node;
    g_set_object (got, message);
}

/* What the node @i sends when it runs once; no worker thread. */
static PnMessage *
run_node (guint i, const gchar *host, const gchar *auth_profile)
{
    PnMessage *got  = NULL;
    GObject   *node = g_object_new (nodes[i].type (),
                                    "autostart", FALSE, NULL);

    g_object_set (node, "host", host, "auth-profile", auth_profile, NULL);
    if (nodes[i].prop != NULL)
        g_object_set (node, nodes[i].prop, nodes[i].value, NULL);
    g_signal_connect (node, "message", G_CALLBACK (on_message), &got);
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    g_object_unref (node);
    return got;
}

/* @target: the host to be reached, NULL for this machine. */
static void
check_nodes (const gchar *host, const gchar *auth_profile,
             const gchar *target)
{
    guint i;

    for (i = 0; i < G_N_ELEMENTS (nodes); i++)
    {
        PnMessage *msg    = run_node (i, host, auth_profile);
        gchar     *expect = target != NULL
                ? g_strdup_printf (SSH " [%s] %s", target, nodes[i].remote)
                : g_strdup (nodes[i].local);
        gchar     *output;

        PN_CHECK (msg != NULL);
        if (msg != NULL)
        {
            output = g_strdup (pn_test_str (msg, "output"));
            PN_CHECK_CMPSTR (g_strchomp (output), ==, g_strchomp (expect));
            PN_CHECK (pn_test_bool (msg, "success"));
            if (nodes[i].type == pn_tmux_monitor_get_type)
                PN_CHECK_CMPSTR (pn_test_str (msg, "host"), ==,
                                 target != NULL ? target
                                                : g_get_host_name ());
            g_free (output);
            g_object_unref (msg);
        }
        g_free (expect);
    }
}

/* ---- without a credential ---------------------------------------- */

static void
test_no_credential (void)
{
    check_nodes ("",          PN_PROFILE_REF_NONE, NULL);
    check_nodes ("localhost", PN_PROFILE_REF_NONE, NULL);
    check_nodes ("127.0.0.1", PN_PROFILE_REF_NONE, NULL);
    check_nodes ("::1",       PN_PROFILE_REF_NONE, NULL);
    check_nodes ("node.host", PN_PROFILE_REF_NONE, "node.host");
    check_nodes ("me@node.host", PN_PROFILE_REF_NONE, "me@node.host");
}

/* ---- the credential names a host --------------------------------- */

static void
test_credential_host (void)
{
    PnProfile *p = new_login ("Box", "cred.host");

    check_nodes ("",          pn_profile_get_id (p), "cred.host");
    check_nodes ("localhost", pn_profile_get_id (p), "cred.host");
    check_nodes ("node.host", pn_profile_get_id (p), "cred.host");

    /* The only SSH Login is the primary one, which an empty reference
     * follows; "No credentials" does not. */
    check_nodes ("", "", "cred.host");
    check_nodes ("", PN_PROFILE_REF_NONE, NULL);

    pn_vault_delete_profile (pn_vault_get_default (), pn_profile_get_id (p));
}

static void
test_credential_without_host (void)
{
    PnProfile *p = new_login ("Hostless", "");

    check_nodes ("",          pn_profile_get_id (p), NULL);
    check_nodes ("node.host", pn_profile_get_id (p), "node.host");

    pn_vault_delete_profile (pn_vault_get_default (), pn_profile_get_id (p));
}

static void
test_credential_local_host (void)
{
    PnProfile *p = new_login ("Here", "localhost");

    check_nodes ("node.host", pn_profile_get_id (p), NULL);

    pn_vault_delete_profile (pn_vault_get_default (), pn_profile_get_id (p));
}

/* ---- the session list of the Tmux Monitor ------------------------ */

/* Waits for the listing under way and returns its only entry. */
static gchar *
wait_session (PnTmuxMonitor *tm)
{
    gchar  **sessions = NULL;
    gchar   *only     = NULL;
    gboolean busy     = TRUE;
    guint    i;

    for (i = 0; i < 1000 && busy; i++)
    {
        while (g_main_context_iteration (NULL, FALSE))
            ;
        g_object_get (tm, "busy", &busy, NULL);
        if (busy)
            g_usleep (10 * 1000);
    }
    PN_CHECK_FALSE (busy);

    g_object_get (tm, "sessions", &sessions, NULL);
    if (sessions != NULL)
        only = g_strdup (sessions[0]);
    g_strfreev (sessions);
    return only;
}

static void
check_session (PnTmuxMonitor *tm, const gchar *expect)
{
    gchar *only     = wait_session (tm);
    gchar *selected = NULL;

    PN_CHECK_CMPSTR (only, ==, expect);
    g_free (only);

    /* A credential does not touch what the user selected. */
    g_object_get (tm, "tmux-session", &selected, NULL);
    PN_CHECK_CMPSTR (selected, ==, "main");
    g_free (selected);
}

static void
test_tmux_sessions (void)
{
    PnProfile     *p  = new_login ("Tmux", "cred.host");
    PnTmuxMonitor *tm = g_object_new (PN_TYPE_TMUX_MONITOR,
                                      "autostart", FALSE,
                                      "auth-profile", PN_PROFILE_REF_NONE,
                                      "tmux-session", "main", NULL);

    check_session (tm, "tmux [list-sessions] [-F] [#S]");

    /* Another credential, then another host in it. */
    g_object_set (tm, "auth-profile", pn_profile_get_id (p), NULL);
    check_session (tm, SSH " [cred.host] ['tmux' 'list-sessions' '-F' '#S']");

    pn_profile_set_field (p, "host", "other.host");
    g_signal_emit_by_name (pn_vault_get_default (), "changed");
    check_session (tm, SSH " [other.host] ['tmux' 'list-sessions' '-F' '#S']");

    g_object_unref (tm);
    pn_vault_delete_profile (pn_vault_get_default (), pn_profile_get_id (p));
}

int
main (int argc, char **argv)
{
    gchar *dir  = g_dir_make_tmp ("pn-shell-host-XXXXXX", NULL);
    gchar *cred = g_build_filename (dir, "credentials.json", NULL);
    gchar *path = g_strconcat (dir, ":", g_getenv ("PATH"), NULL);
    guint  i;
    int    rc;

    g_setenv ("PIPNODE_CREDENTIALS_FILE", cred, TRUE);
    g_setenv ("PATH", path, TRUE);
    for (i = 0; i < G_N_ELEMENTS (programs); i++)
    {
        gchar *file = g_build_filename (dir, programs[i], NULL);

        g_file_set_contents (file,
                             "#!/bin/sh\nprintf %s \"${0##*/}\"\n"
                             "[ $# = 0 ] || printf ' [%s]' \"$@\"\necho\n",
                             -1, NULL);
        g_chmod (file, 0700);
        g_free (file);
    }

    pn_test_init (&argc, &argv, "pn-shell-host");
    pn_ssh_register_profile_type (pn_node_factory_get_default ());

    pn_test_add ("no_credential",           test_no_credential);
    pn_test_add ("credential_host",         test_credential_host);
    pn_test_add ("credential_without_host", test_credential_without_host);
    pn_test_add ("credential_local_host",   test_credential_local_host);
    pn_test_add ("tmux_sessions",           test_tmux_sessions);
    rc = pn_test_run ();

    for (i = 0; i < G_N_ELEMENTS (programs); i++)
    {
        gchar *file = g_build_filename (dir, programs[i], NULL);

        g_unlink (file);
        g_free (file);
    }
    g_unlink (cred);
    g_rmdir (dir);
    g_free (path);
    g_free (cred);
    g_free (dir);
    return rc;
}
