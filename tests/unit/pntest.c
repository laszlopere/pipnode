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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <stdlib.h>

#define PN_TEST_MAX 256

typedef struct
{
    const gchar *name;
    PnTestFunc   func;
} PnTestEntry;

static PnTestEntry  entries[PN_TEST_MAX];
static guint        n_entries;
static const gchar *suite_name = "test";
static gboolean     verbose;

/* Whole-binary tallies (checks, not test cases). */
static guint total_checks;
static guint total_failed;

/* Per-test-case tallies, reset before each case runs. */
static guint cur_checks;
static guint cur_failed;

/* A C program starts in the "C" locale, where the decimal separator is a
 * point, but gtk_init() gives the editor the locale of the user.  When the
 * variable PIPNODE_TEST_LC_NUMERIC names a locale, the tests run with the
 * numbers of that one, so that a printf() or strtod() where the decimal
 * separator matters shows up.  A locale that does not exist here is an error:
 * the tests would pass without testing anything new. */
static void
set_numeric_locale (void)
{
    const gchar *name = g_getenv ("PIPNODE_TEST_LC_NUMERIC");

    if (name == NULL || *name == '\0')
        return;

    if (setlocale (LC_NUMERIC, name) == NULL)
    {
        g_printerr ("%s: no locale \"%s\" on this machine\n",
                    suite_name, name);
        exit (1);
    }
}

void
pn_test_init (int *argc, char ***argv, const gchar *suite)
{
    /* We parse --verbose ourselves rather than going through
     * g_test_init(): GLib's GTest reporter wraps everything in the TAP
     * protocol (a "TAP version 13" banner, a random-seed line, and a
     * "# " prefix on every g_print), which cannot be reduced to the
     * single summary line this harness is meant to print by default. */
    if (argc != NULL && argv != NULL)
    {
        int i;
        for (i = 1; i < *argc; i++)
            if (g_strcmp0 ((*argv)[i], "--verbose") == 0 ||
                g_strcmp0 ((*argv)[i], "-v") == 0)
                verbose = TRUE;
    }

    /* Nodes follow the primary credentials of the vault, so the ones of
     * whoever runs the tests would change what is tested, up to logging in
     * to their servers.  A suite that needs a vault sets its own first. */
    g_setenv ("PIPNODE_CREDENTIALS_FILE", "/nonexistent/credentials.json",
              FALSE);

    /* A critical is a bug in the code or in the test: end the program at
     * once.  This is what G_DEBUG=fatal-criticals does, but GLib reads that
     * variable before main(), so setting it here would come too late. */
    g_log_set_always_fatal (g_log_set_always_fatal (G_LOG_FATAL_MASK) |
                            G_LOG_LEVEL_CRITICAL);

    if (suite != NULL)
        suite_name = suite;

    set_numeric_locale ();
}

void
pn_test_add (const gchar *name, PnTestFunc func)
{
    g_assert (n_entries < PN_TEST_MAX);
    entries[n_entries].name = name;
    entries[n_entries].func = func;
    n_entries++;
}

const gchar *
pn_test_localized (const gchar *text)
{
    const gchar *point = localeconv ()->decimal_point;
    GString     *out   = g_string_new (NULL);
    const gchar *result;
    const gchar *p;

    for (p = text; *p != '\0'; p++)
    {
        if (*p == '.' && p > text &&
            g_ascii_isdigit (p[-1]) && g_ascii_isdigit (p[1]))
            g_string_append (out, point);
        else
            g_string_append_c (out, *p);
    }

    result = g_intern_string (out->str);
    g_string_free (out, TRUE);
    return result;
}

void
pn_test_remove_dir (const gchar *dir)
{
    GDir        *entries_dir;
    const gchar *name;

    g_return_if_fail (dir != NULL);

    entries_dir = g_dir_open (dir, 0, NULL);
    if (entries_dir != NULL)
    {
        while ((name = g_dir_read_name (entries_dir)) != NULL)
        {
            gchar *path = g_build_filename (dir, name, NULL);

            g_unlink (path);
            g_free (path);
        }
        g_dir_close (entries_dir);
    }

    if (g_rmdir (dir) != 0)
        g_printerr ("%s: cannot remove %s: %s\n",
                    suite_name, dir, g_strerror (errno));
}

void
pn_test_check_ (gboolean ok, const gchar *expr, const gchar *file, int line)
{
    total_checks++;
    cur_checks++;

    if (!ok)
    {
        cur_failed++;
        total_failed++;
        if (verbose)
            g_print ("      FAIL  %s  (%s:%d)\n", expr, file, line);
    }
    else if (verbose)
    {
        g_print ("      PASS  %s\n", expr);
    }
}

int
pn_test_run (void)
{
    guint     i;
    const int namew = PN_TEST_NAME_WIDTH;

    /* The test unit, then the list of its test cases. */
    g_print ("%s\n", suite_name);

    if (n_entries == 0)
    {
        g_print ("  FAIL  no test cases\n");
        return 1;
    }

    for (i = 0; i < n_entries; i++)
    {
        cur_checks = 0;
        cur_failed = 0;

        /* In --verbose mode the case name heads its check list; the
         * count line below repeats it so the tally stays attached. */
        if (verbose)
            g_print ("  %s\n", entries[i].name);

        entries[i].func ();

        /* A case that checks nothing tests nothing, whatever the reason:
         * an early return, a loop over an empty list. */
        if (cur_checks == 0)
        {
            cur_failed++;
            total_failed++;
            g_print ("  FAIL  %s: no checks\n", entries[i].name);
        }

        g_print ("  %-*s  %u checks, %u failed\n",
                 namew, entries[i].name, cur_checks, cur_failed);
    }

    g_print ("  total: %u checks, %u failed\n", total_checks, total_failed);

    return total_failed > 0 ? 1 : 0;
}
