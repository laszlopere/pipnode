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

/* Unit tests of what the Tmux Monitor sends from one capture of a pane to
 * the next: only what is new in it, and nothing when nothing is.
 *
 * "tmux" is a stand-in at the front of PATH, which prints a file the tests
 * write the pane into.  No tmux server is asked. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <glib/gstdio.h>

#include "pntest.h"
#include "pn-auto-trigger.h"
#include "pn-message.h"
#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-ssh-profile.h"
#include "pn-tmux-monitor.h"
#include "pn-vault.h"

/* Without a pane it fails, with the error in the other file. */
#define FAKE_TMUX \
    "#!/bin/sh\n" \
    "[ \"$1\" = capture-pane ] || { echo main; exit 0; }\n" \
    "cat \"$PN_TEST_DIR/pane\" 2>/dev/null && exit 0\n" \
    "cat \"$PN_TEST_DIR/error\" >&2\n" \
    "exit 1\n"

static gchar *pane_file;
static gchar *error_file;

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    PnMessage **got = user_data;

    (void) node;
    g_set_object (got, message);
}

static PnTmuxMonitor *
new_monitor (void)
{
    return g_object_new (PN_TYPE_TMUX_MONITOR, "autostart", FALSE,
                         "auth-profile", PN_PROFILE_REF_NONE,
                         "tmux-session", "main", NULL);
}

/* One capture.  @expect is what the node has to send, NULL for nothing. */
static void
check_capture (PnTmuxMonitor *tm, gboolean success, const gchar *expect)
{
    PnMessage *got = NULL;
    gulong     id  = g_signal_connect (tm, "message",
                                       G_CALLBACK (on_message), &got);

    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (tm));
    g_signal_handler_disconnect (tm, id);

    PN_CHECK ((got != NULL) == (expect != NULL));
    PN_CHECK_CMPSTR (pn_test_str (got, "output"), ==, expect);
    if (got != NULL)
        PN_CHECK (pn_test_bool (got, "success") == success);
    g_clear_object (&got);
}

/* The pane shows @pane now. */
static void
check_pane (PnTmuxMonitor *tm, const gchar *pane, const gchar *expect)
{
    PN_CHECK (g_file_set_contents (pane_file, pane, -1, NULL));
    check_capture (tm, TRUE, expect);
}

/* There is no pane, and tmux says @error. */
static void
check_failure (PnTmuxMonitor *tm, const gchar *error, const gchar *expect)
{
    g_unlink (pane_file);
    PN_CHECK (g_file_set_contents (error_file, error, -1, NULL));
    check_capture (tm, FALSE, expect);
}

static void
test_new_lines (void)
{
    PnTmuxMonitor *tm = new_monitor ();

    check_pane (tm, "a\nb\n",          "a\nb");
    check_pane (tm, "a\nb\n",          NULL);
    check_pane (tm, "a\nb\nc\n",       "c");
    check_pane (tm, "a\nb\nc\nd\ne\n", "d\ne");

    /* The oldest lines leave the window, with and without new ones. */
    check_pane (tm, "c\nd\ne\nf\n",    "f");
    check_pane (tm, "e\nf\n",          NULL);
    check_pane (tm, "f\ng\nh\n",       "g\nh");

    g_object_unref (tm);
}

static void
test_blank_lines (void)
{
    PnTmuxMonitor *tm = new_monitor ();

    /* The unused rows at the bottom do not count. */
    check_pane (tm, "a\nb\n\n\n\n",       "a\nb");
    check_pane (tm, "a\nb\n",             NULL);
    check_pane (tm, "a\nb\n  \n\n",       NULL);

    /* Those between two lines do, and so does an indent. */
    check_pane (tm, "a\nb\n\n  c\n\n\n",  "\n  c");
    check_pane (tm, "a\nb\n\n  c\n\nd\n", "\nd");

    g_object_unref (tm);
}

static void
test_repeated_lines (void)
{
    PnTmuxMonitor *tm = new_monitor ();

    /* The longest match counts, so nothing already seen is sent again. */
    check_pane (tm, "x\nx\n",             "x\nx");
    check_pane (tm, "x\nx\nx\n",          "x");
    check_pane (tm, "x\nx\nx\ny\nx\n",    "y\nx");
    check_pane (tm, "x\ny\nx\ny\nx\n",    "y\nx");

    g_object_unref (tm);
}

static void
test_grown_line (void)
{
    PnTmuxMonitor *tm = new_monitor ();

    /* Typing sends the line it is done in, and none of those above. */
    check_pane (tm, "a\nb\n$ \n",              "a\nb\n$");
    check_pane (tm, "a\nb\n$ l\n",             "$ l");
    check_pane (tm, "a\nb\n$ ls\n",            "$ ls");
    check_pane (tm, "a\nb\n$ ls\n",            NULL);

    /* So does a line that grew and got others below it. */
    check_pane (tm, "a\nb\n$ ls -l\nx\n$ \n", "$ ls -l\nx\n$");

    /* The oldest lines may leave the window at the same time. */
    check_pane (tm, "$ ls -l\nx\n$ id\ny\n",   "$ id\ny");

    /* Only the last line can grow: a change above it is another pane. */
    check_pane (tm, "$ ls -l\nxx\n$ id\nyy\n",
                "$ ls -l\nxx\n$ id\nyy");

    g_object_unref (tm);
}

static void
test_grown_single_line (void)
{
    PnTmuxMonitor *tm = new_monitor ();

    check_pane (tm, "$ \n",       "$");
    check_pane (tm, "$ l\n",      "$ l");
    check_pane (tm, "$ ls\nx\n", "$ ls\nx");

    /* A new pane whose first line happens to begin like the old last one
     * is sent complete. */
    check_pane (tm, "xyz\nq\n",  "xyz\nq");

    g_object_unref (tm);
}

static void
test_other_content (void)
{
    PnTmuxMonitor *tm = new_monitor ();

    check_pane (tm, "a\nb\nc\n", "a\nb\nc");

    /* Nothing in common: all of it is new. */
    check_pane (tm, "p\nq\n",    "p\nq");

    /* A line seen before is no overlap unless the old text ends in it. */
    check_pane (tm, "p\nr\n",    "p\nr");

    /* A cleared pane is nothing to send; what comes then is new, even if
     * it was there before. */
    check_pane (tm, "\n\n\n",    NULL);
    check_pane (tm, "p\nr\n",    "p\nr");

    g_object_unref (tm);
}

static void
test_other_session (void)
{
    PnTmuxMonitor *tm = new_monitor ();

    check_pane (tm, "a\nb\n", "a\nb");

    /* The same one again is no change. */
    g_object_set (tm, "tmux-session", "main", NULL);
    check_pane (tm, "a\nb\n", NULL);

    /* Another one is not compared with it. */
    g_object_set (tm, "tmux-session", "other", NULL);
    check_pane (tm, "a\nb\nc\n", "a\nb\nc");

    /* Another host has no session selected until the user does. */
    g_object_set (tm, "host", "localhost", NULL);
    check_pane (tm, "a\nb\nc\n", NULL);
    g_object_set (tm, "tmux-session", "other", NULL);
    check_pane (tm, "a\nb\nc\n", "a\nb\nc");

    g_object_unref (tm);
}

static void
test_failure (void)
{
    PnTmuxMonitor *tm = new_monitor ();

    check_pane (tm, "a\nb\n", "a\nb");

    /* Told once, until there is something else to tell. */
    check_failure (tm, "can't find pane: main\n", "can't find pane: main");
    check_failure (tm, "can't find pane: main\n", NULL);
    check_failure (tm, "no server running\n",     "no server running");
    check_failure (tm, "no server running\n",     NULL);

    /* Compared with the last good capture, not with the error. */
    check_pane    (tm, "a\nb\nc\n",               "c");

    /* A new failure after a good capture, though that one sent nothing. */
    check_failure (tm, "no server running\n",     "no server running");
    check_pane    (tm, "a\nb\nc\n",               NULL);
    check_failure (tm, "no server running\n",     "no server running");

    /* The same failure of another session is a new one. */
    g_object_set (tm, "tmux-session", "other", NULL);
    check_failure (tm, "no server running\n",     "no server running");

    g_object_unref (tm);
}

int
main (int argc, char **argv)
{
    gchar *dir  = g_dir_make_tmp ("pn-tmux-delta-XXXXXX", NULL);
    gchar *tmux = g_build_filename (dir, "tmux", NULL);
    gchar *cred = g_build_filename (dir, "credentials.json", NULL);
    gchar *path = g_strconcat (dir, ":", g_getenv ("PATH"), NULL);
    int    rc;

    pane_file  = g_build_filename (dir, "pane", NULL);
    error_file = g_build_filename (dir, "error", NULL);
    g_setenv ("PIPNODE_CREDENTIALS_FILE", cred, TRUE);
    g_setenv ("PN_TEST_DIR", dir, TRUE);
    g_setenv ("PATH", path, TRUE);
    g_file_set_contents (tmux, FAKE_TMUX, -1, NULL);
    g_chmod (tmux, 0700);

    pn_test_init (&argc, &argv, "pn-tmux-delta");
    pn_ssh_register_profile_type (pn_node_factory_get_default ());

    pn_test_add ("new_lines",      test_new_lines);
    pn_test_add ("blank_lines",    test_blank_lines);
    pn_test_add ("repeated_lines", test_repeated_lines);
    pn_test_add ("grown_line",     test_grown_line);
    pn_test_add ("grown_single",   test_grown_single_line);
    pn_test_add ("other_content",  test_other_content);
    pn_test_add ("other_session",  test_other_session);
    pn_test_add ("failure",        test_failure);
    rc = pn_test_run ();

    pn_test_remove_dir (dir);
    g_free (error_file);
    g_free (pane_file);
    g_free (path);
    g_free (cred);
    g_free (tmux);
    g_free (dir);
    return rc;
}
