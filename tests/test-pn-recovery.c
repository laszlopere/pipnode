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


/* Test for the copies of unsaved work the editor keeps.
 *
 * Two owners in one process exclude each other just as two editors do,
 * because the lock belongs to the open file and not to the process. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utime.h>

#include <glib/gstdio.h>

#include "unit/pntest.h"
#include "pn-recovery.h"

static gchar *base;

/** Point the module at a directory that does not exist yet. */
static gchar *
fresh_dir (const gchar *name)
{
    gchar *dir = g_build_filename (base, name, "recovery", NULL);

    g_setenv ("PIPNODE_RECOVERY_DIR", dir, TRUE);
    return dir;
}

static guint
count_files (const gchar *path)
{
    GDir  *dir = g_dir_open (path, 0, NULL);
    guint  n   = 0;

    if (dir == NULL)
        return 0;
    while (g_dir_read_name (dir) != NULL)
        n++;
    g_dir_close (dir);
    return n;
}

static void
test_orphan_comes_back (void)
{
    gchar      *dir = fresh_dir ("orphan");
    PnRecovery *r   = pn_recovery_new ("/home/me/sheet.json", NULL);
    GList      *found;
    GStatBuf    st;
    gchar      *text;

    PN_CHECK (r != NULL);
    PN_CHECK (pn_recovery_write (r, "{\"a\":1}", NULL));
    PN_CHECK (pn_recovery_write (r, "{\"a\":2}", NULL));
    PN_CHECK (g_stat (dir, &st) == 0);
    PN_CHECK_CMPINT (st.st_mode & 0777, ==, 0700);

    /* Not while its owner lives. */
    PN_CHECK (pn_recovery_claim_orphans () == NULL);

    pn_recovery_release (r);
    found = pn_recovery_claim_orphans ();
    PN_CHECK_CMPINT (g_list_length (found), ==, 1);
    r = found->data;
    PN_CHECK_CMPSTR (pn_recovery_get_document_path (r), ==,
                     "/home/me/sheet.json");
    PN_CHECK (pn_recovery_get_time (r) > 0);
    text = pn_recovery_read (r, NULL);
    PN_CHECK_CMPSTR (text, ==, "{\"a\":2}");
    g_free (text);

    /* Nobody else gets it while it is claimed. */
    PN_CHECK (pn_recovery_claim_orphans () == NULL);

    pn_recovery_discard (r);
    g_list_free (found);
    PN_CHECK (pn_recovery_claim_orphans () == NULL);
    PN_CHECK_CMPINT (count_files (dir), ==, 0);
    g_free (dir);
}

static void
test_never_saved (void)
{
    gchar      *dir = fresh_dir ("never-saved");
    PnRecovery *r   = pn_recovery_new (NULL, NULL);
    GList      *found;

    pn_recovery_write (r, "{}", NULL);
    pn_recovery_release (r);
    found = pn_recovery_claim_orphans ();
    PN_CHECK_CMPINT (g_list_length (found), ==, 1);
    PN_CHECK (pn_recovery_get_document_path (found->data) == NULL);
    g_list_free_full (found, (GDestroyNotify) pn_recovery_discard);
    g_free (dir);
}

/* An editor that died before its first write leaves only a lock file. */
static void
test_empty_is_cleaned_up (void)
{
    gchar *dir = fresh_dir ("empty");

    pn_recovery_release (pn_recovery_new ("/x.json", NULL));
    PN_CHECK_CMPINT (count_files (dir), ==, 1);
    PN_CHECK (pn_recovery_claim_orphans () == NULL);
    PN_CHECK_CMPINT (count_files (dir), ==, 0);
    g_free (dir);
}

static void
test_newest_first (void)
{
    gchar          *dir = fresh_dir ("order");
    PnRecovery     *r;
    GDir           *d;
    const gchar    *name;
    GList          *found;
    struct utimbuf  old = { 1000, 1000 };

    r = pn_recovery_new ("/old.json", NULL);
    pn_recovery_write (r, "{}", NULL);
    pn_recovery_release (r);
    d = g_dir_open (dir, 0, NULL);
    while ((name = g_dir_read_name (d)) != NULL)
    {
        gchar *path = g_build_filename (dir, name, NULL);
        g_utime (path, &old);
        g_free (path);
    }
    g_dir_close (d);

    r = pn_recovery_new ("/new.json", NULL);
    pn_recovery_write (r, "{}", NULL);
    pn_recovery_release (r);

    found = pn_recovery_claim_orphans ();
    PN_CHECK_CMPINT (g_list_length (found), ==, 2);
    PN_CHECK_CMPSTR (pn_recovery_get_document_path (found->data), ==,
                     "/new.json");
    PN_CHECK_CMPINT (pn_recovery_get_time (found->next->data), ==, 1000);
    g_list_free_full (found, (GDestroyNotify) pn_recovery_discard);
    g_free (dir);
}

/** Leave a recovery file of @document from the time @when behind. */
static void
leave_orphan (const gchar *dir, const gchar *document, time_t when)
{
    PnRecovery     *r = pn_recovery_new (document, NULL);
    struct utimbuf  times = { when, when };
    GDir           *d;
    const gchar    *name;

    pn_recovery_write (r, document, NULL);
    pn_recovery_release (r);

    /* The names are random: it is the one that has this text. */
    d = g_dir_open (dir, 0, NULL);
    while ((name = g_dir_read_name (d)) != NULL)
    {
        gchar *path = g_build_filename (dir, name, NULL);
        gchar *text = NULL;

        if (g_str_has_suffix (name, ".json") &&
            g_file_get_contents (path, &text, NULL, NULL) &&
            g_strcmp0 (text, document) == 0)
            g_utime (path, &times);
        g_free (text);
        g_free (path);
    }
    g_dir_close (d);
}

/** The documents of the orphans in the order they are offered, which are
 *  discarded or else left for the next one to claim. */
static gchar *
claim_names (gboolean discard)
{
    GList   *found = pn_recovery_claim_orphans ();
    GString *names = g_string_new (NULL);
    GList   *l;

    for (l = found; l != NULL; l = l->next)
        g_string_append_printf (names, "%s ",
                                pn_recovery_get_document_path (l->data));
    g_list_free_full (found, (GDestroyNotify) (discard
                                               ? pn_recovery_discard
                                               : pn_recovery_release));
    return g_string_free (names, FALSE);
}

static void
check_claim (gboolean discard, const gchar *expected)
{
    gchar *names = claim_names (discard);

    PN_CHECK_CMPSTR (names, ==, expected);
    g_free (names);
}

/* By the time of the last write, whatever the order they were made in. */
static void
test_order_of_many (void)
{
    gchar *dir = fresh_dir ("many");

    leave_orphan (dir, "/c", 3000);
    leave_orphan (dir, "/e", 5000);
    leave_orphan (dir, "/a", 1000);
    leave_orphan (dir, "/d", 4000);
    leave_orphan (dir, "/b", 2000);

    /* Not restored and not discarded, they are offered again. */
    check_claim (FALSE, "/e /d /c /b /a ");
    check_claim (TRUE,  "/e /d /c /b /a ");
    check_claim (TRUE,  "");
    PN_CHECK_CMPINT (count_files (dir), ==, 0);
    g_free (dir);
}

/* Another process keeps its file as long as it runs, while those around it
 * are offered; once it is killed, its file is offered too. */
static void
test_running_editor (void)
{
    gchar *dir = fresh_dir ("running");
    int    ready[2];
    pid_t  pid;
    char   byte = 0;
    int    status;

    leave_orphan (dir, "/old", 1000);
    leave_orphan (dir, "/older", 500);
    PN_CHECK_CMPINT (pipe (ready), ==, 0);

    pid = fork ();
    if (pid == 0)
    {
        PnRecovery *r = pn_recovery_new ("/running", NULL);

        if (r == NULL || !pn_recovery_write (r, "{}", NULL) ||
            write (ready[1], "x", 1) != 1)
            _exit (1);
        alarm (60);     /* should the test die first */
        for (;;)
            pause ();
    }
    close (ready[1]);
    PN_CHECK (pid > 0);
    PN_CHECK_CMPINT (read (ready[0], &byte, 1), ==, 1);
    close (ready[0]);

    check_claim (FALSE, "/old /older ");
    check_claim (TRUE,  "/old /older ");
    PN_CHECK_CMPINT (count_files (dir), ==, 2);

    if (pid > 0)
    {
        kill (pid, SIGKILL);
        waitpid (pid, &status, 0);
    }
    check_claim (TRUE, "/running ");
    PN_CHECK_CMPINT (count_files (dir), ==, 0);
    g_free (dir);
}

static void
test_unusable_directory (void)
{
    gchar  *file  = g_build_filename (base, "file", NULL);
    gchar  *dir   = g_build_filename (file, "recovery", NULL);
    GError *error = NULL;

    g_file_set_contents (file, "", -1, NULL);
    g_setenv ("PIPNODE_RECOVERY_DIR", dir, TRUE);
    PN_CHECK (pn_recovery_new (NULL, &error) == NULL);
    PN_CHECK (error != NULL);
    PN_CHECK (pn_recovery_claim_orphans () == NULL);
    g_clear_error (&error);
    g_unlink (file);
    g_free (dir);
    g_free (file);
}

int
main (int argc, char **argv)
{
    const gchar *names[] = { "orphan", "never-saved", "empty", "order",
                             "many", "running" };
    guint        i;
    int          status;

    base = g_dir_make_tmp ("pn-recovery-XXXXXX", NULL);

    pn_test_init (&argc, &argv, "pn-recovery");
    pn_test_add ("orphan_comes_back",   test_orphan_comes_back);
    pn_test_add ("never_saved",         test_never_saved);
    pn_test_add ("empty_is_cleaned_up", test_empty_is_cleaned_up);
    pn_test_add ("newest_first",        test_newest_first);
    pn_test_add ("order_of_many",       test_order_of_many);
    pn_test_add ("running_editor",      test_running_editor);
    pn_test_add ("unusable_directory",  test_unusable_directory);
    status = pn_test_run ();

    for (i = 0; i < G_N_ELEMENTS (names); i++)
    {
        gchar *dir    = fresh_dir (names[i]);
        gchar *parent = g_path_get_dirname (dir);

        g_rmdir (dir);
        g_rmdir (parent);
        g_free (parent);
        g_free (dir);
    }
    g_rmdir (base);
    g_free (base);
    return status;
}
