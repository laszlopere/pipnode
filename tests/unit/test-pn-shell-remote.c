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

/* Unit tests of what becomes of a command of the shell nodes on its way
 * through ssh: a shell on the other side has to understand it as it was
 * meant, with all its quotes, spaces and special characters.
 *
 * No host is contacted.  "ssh" is a stand-in at the front of PATH, which
 * does what the real one does with the command: it joins the words with
 * spaces and gives them to a shell.  "tmux" is one too, and prints how it
 * was called. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>
#include <glib/gstdio.h>

#include "pntest.h"
#include "pn-auto-trigger.h"
#include "pn-message.h"
#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-shell-command.h"
#include "pn-shell-script.h"
#include "pn-ssh-profile.h"
#include "pn-tmux-monitor.h"
#include "pn-vault.h"

/* Drops the options, then runs the rest; the host "down" is not there. */
#define FAKE_SSH \
    "#!/bin/sh\n" \
    "while [ \"$1\" = -o ]; do shift 2; done\n" \
    "[ \"$1\" != down ] || { echo 'No route to host' >&2; exit 255; }\n" \
    "shift\n" \
    "WHERE=remote exec /bin/sh -c \"$*\"\n"

#define FAKE_TMUX \
    "#!/bin/sh\n" \
    "printf '[%s]' \"$WHERE\" \"$@\"\necho\n"

/* Commands with what they print, on this machine and on another one. */
static const struct
{
    const gchar *command;
    const gchar *output;
} commands[] = {
    { "echo a  b",                          "a b\n" },
    { "echo 'a  b'",                        "a  b\n" },
    { "echo \"it's\"",                      "it's\n" },
    { "echo 'say \"hi\"'",                  "say \"hi\"\n" },
    { "printf '%s\\n' '*' '$HOME' '#' '\\'", "*\n$HOME\n#\n\\\n" },
    { "echo one # two",                     "one\n" },
    { "printf 'b\\na\\n' | sort",           "a\nb\n" },
    { "a=1; b=2; echo $((a + b))",          "3\n" },
    { "echo $(echo in) `echo side`",        "in side\n" },
    { "false || echo no && echo yes",       "no\nyes\n" },
    { "echo \xc3\xa9\xe2\x82\xac",          "\xc3\xa9\xe2\x82\xac\n" },
    { "for i in 1 2; do\n"
      "  echo \"$i  .\"\n"
      "done\n",                             "1  .\n2  .\n" },
    { "cat <<'END'\n"
      "it's  $HOME\n"
      "END\n",                              "it's  $HOME\n" },
};

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    PnMessage **got = user_data;

    (void) node;
    g_set_object (got, message);
}

/* What @node sends when it runs once; no worker thread. */
static PnMessage *
run (gpointer node)
{
    PnMessage *got = NULL;
    gulong     id  = g_signal_connect (node, "message",
                                       G_CALLBACK (on_message), &got);

    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    g_signal_handler_disconnect (node, id);
    return got;
}

static gpointer
new_node (GType type, const gchar *host)
{
    return g_object_new (type, "autostart", FALSE, "host", host,
                         "auth-profile", PN_PROFILE_REF_NONE, NULL);
}

/* @prop holds the command of a node of @type. */
static void
check_run (GType type, const gchar *prop, const gchar *host,
           const gchar *command, gboolean success, const gchar *output)
{
    GObject   *node = new_node (type, host);
    PnMessage *msg;

    g_object_set (node, prop, command, NULL);
    msg = run (node);
    PN_CHECK (msg != NULL);
    PN_CHECK (pn_test_bool (msg, "success") == success);
    PN_CHECK_CMPSTR (pn_test_str (msg, "output"), ==, output);
    g_clear_object (&msg);
    g_object_unref (node);
}

static void
check_commands (GType type, const gchar *prop)
{
    guint i;

    for (i = 0; i < G_N_ELEMENTS (commands); i++)
    {
        check_run (type, prop, "",    commands[i].command, TRUE,
                   commands[i].output);
        check_run (type, prop, "box", commands[i].command, TRUE,
                   commands[i].output);
    }

    /* The variables are those of the machine it runs on. */
    check_run (type, prop, "",         "echo $WHERE", TRUE, "local\n");
    check_run (type, prop, "box",      "echo $WHERE", TRUE, "remote\n");
    check_run (type, prop, "user@box", "echo $WHERE", TRUE, "remote\n");

    check_run (type, prop, "",     "echo a; exit 3", FALSE, "a\n");
    check_run (type, prop, "box",  "echo a; exit 3", FALSE, "a\n");
    check_run (type, prop, "down", "echo a", FALSE, "No route to host\n");
}

static void
test_shell_command (void)
{
    check_commands (PN_TYPE_SHELL_COMMAND, "shell-command");
}

static void
test_shell_script (void)
{
    check_commands (PN_TYPE_SHELL_SCRIPT, "shell-script");
}

/* The message reaches the script unharmed, and nothing in it is run. */
static void
test_script_message (void)
{
    static const gchar *const hosts[] = { "", "box" };
    static const gchar text[] =
            "it's  \"$HOME\"\n`echo x` $(echo y) \\ # ; *";
    guint i;

    for (i = 0; i < G_N_ELEMENTS (hosts); i++)
    {
        GObject   *node   = new_node (PN_TYPE_SHELL_SCRIPT, hosts[i]);
        PnMessage *in     = pn_message_new (NULL, "/a 'b'/c");
        gchar     *json   = NULL;
        gchar     *expect;
        PnMessage *msg;

        g_object_set (node, "run-on", PN_SHELL_RUN_ON_MESSAGE,
                      "shell-script",
                      "echo \"$MESSAGE_TOPIC|$MESSAGE_VALUE|"
                      "$MESSAGE_SUCCESS|$WHERE\"\n"
                      "printf '%s\\n' \"$MESSAGE_OUTPUT\"\n"
                      "cat", NULL);
        pn_message_set_double  (in, "value", -0.5);
        pn_message_set_string  (in, "output", text);
        pn_message_set_boolean (in, "success", TRUE);
        json = pn_message_serialize (in, FALSE);
        pn_node_receive_message (PN_NODE (node), in);

        msg    = run (node);
        expect = g_strdup_printf ("/a 'b'/c|-0.5|1|%s\n%s\n%s",
                                  i == 0 ? "local" : "remote", text, json);
        PN_CHECK (pn_test_bool (msg, "success"));
        PN_CHECK_CMPSTR (pn_test_str (msg, "output"), ==, expect);

        g_free (expect);
        g_free (json);
        g_clear_object (&msg);
        g_object_unref (in);
        g_object_unref (node);
    }
}

static void
test_tmux_capture (void)
{
    static const gchar *const sessions[] = {
        "main", "two  words", "it's", "a#b", "#c", "$HOME", "a;b", "*",
        "\"q\"", "back\\slash", "\xc3\xa9",
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (sessions) * 2; i++)
    {
        const gchar *session = sessions[i / 2];
        gboolean     remote  = i % 2 != 0;
        GObject     *node    = new_node (PN_TYPE_TMUX_MONITOR,
                                         remote ? "box" : "");
        gchar       *expect  = g_strdup_printf (
                "[%s][capture-pane][-p][-T][-S][-7][-t][%s]",
                remote ? "remote" : "local", session);
        PnMessage   *msg;

        g_object_set (node, "tmux-session", session, "line-limit", 7u, NULL);
        msg = run (node);
        PN_CHECK (pn_test_bool (msg, "success"));
        PN_CHECK_CMPSTR (pn_test_str (msg, "output"),  ==, expect);
        PN_CHECK_CMPSTR (pn_test_str (msg, "session"), ==, session);

        g_clear_object (&msg);
        g_free (expect);
        g_object_unref (node);
    }
}

/* A bare "#S" would be a comment to the shell on the other side. */
static void
test_tmux_sessions (void)
{
    GObject  *node     = new_node (PN_TYPE_TMUX_MONITOR, "box");
    gchar   **sessions = NULL;
    gboolean  busy     = TRUE;
    guint     i;

    for (i = 0; i < 1000 && busy; i++)
    {
        while (g_main_context_iteration (NULL, FALSE))
            ;
        g_object_get (node, "busy", &busy, NULL);
        if (busy)
            g_usleep (10 * 1000);
    }
    PN_CHECK_FALSE (busy);

    g_object_get (node, "sessions", &sessions, NULL);
    PN_CHECK (sessions != NULL && g_strv_length (sessions) == 1);
    if (sessions != NULL)
        PN_CHECK_CMPSTR (sessions[0], ==, "[remote][list-sessions][-F][#S]");

    g_strfreev (sessions);
    g_object_unref (node);
}

static void
add_program (const gchar *dir, const gchar *name, const gchar *text)
{
    gchar *file = g_build_filename (dir, name, NULL);

    g_file_set_contents (file, text, -1, NULL);
    g_chmod (file, 0700);
    g_free (file);
}

int
main (int argc, char **argv)
{
    gchar *dir  = g_dir_make_tmp ("pn-shell-remote-XXXXXX", NULL);
    gchar *cred = g_build_filename (dir, "credentials.json", NULL);
    gchar *path = g_strconcat (dir, ":", g_getenv ("PATH"), NULL);
    int    rc;

    g_setenv ("PIPNODE_CREDENTIALS_FILE", cred, TRUE);
    g_setenv ("PATH", path, TRUE);
    g_setenv ("WHERE", "local", TRUE);
    add_program (dir, "ssh",  FAKE_SSH);
    add_program (dir, "tmux", FAKE_TMUX);

    pn_test_init (&argc, &argv, "pn-shell-remote");
    pn_ssh_register_profile_type (pn_node_factory_get_default ());

    pn_test_add ("shell_command",  test_shell_command);
    pn_test_add ("shell_script",   test_shell_script);
    pn_test_add ("script_message", test_script_message);
    pn_test_add ("tmux_capture",   test_tmux_capture);
    pn_test_add ("tmux_sessions",  test_tmux_sessions);
    rc = pn_test_run ();

    pn_test_remove_dir (dir);
    g_free (path);
    g_free (cred);
    g_free (dir);
    return rc;
}
