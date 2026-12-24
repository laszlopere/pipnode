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

/* Unit tests for pn_shell_run(), the program runner of the shell nodes.
 * Unlike the tests of the nodes these do start programs: short local
 * /bin/sh scripts that touch nothing. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-shell-run.h"

#include <signal.h>
#include <string.h>

/* Runs @script by /bin/sh; tells in seconds how long it took. */
static gdouble
run_script (const gchar   *script,
            gdouble        timeout_s,
            GCancellable  *cancellable,
            PnShellResult *result)
{
    gchar  *argv[] = { "/bin/sh", "-c", (gchar *) script, NULL };
    gint64  start  = g_get_monotonic_time ();

    pn_shell_run (argv, NULL, NULL, timeout_s, 0, cancellable, result);
    return (g_get_monotonic_time () - start) / (gdouble) G_TIME_SPAN_SECOND;
}

/* Is the process whose id was printed gone, or at least a zombie? */
static gboolean
process_gone (const gchar *pid_text)
{
    pid_t pid = (pid_t) g_ascii_strtoll (pid_text, NULL, 10);
    guint i;

    if (pid <= 1)
        return FALSE;

    for (i = 0; i < 100; i++)
    {
        gchar    *path = g_strdup_printf ("/proc/%d/stat", (int) pid);
        gchar    *stat = NULL;
        gboolean  gone = !g_file_get_contents (path, &stat, NULL, NULL)
                         || strstr (stat, ") Z ") != NULL;

        g_free (stat);
        g_free (path);
        if (gone)
            return TRUE;
        g_usleep (10 * 1000);
    }
    return FALSE;
}

static void
test_output (void)
{
    PnShellResult result;
    gchar        *output;

    run_script ("echo out; echo err >&2", 10, NULL, &result);

    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_EXITED);
    PN_CHECK_CMPINT (result.status, ==, 0);
    PN_CHECK (pn_shell_result_success (&result));
    PN_CHECK_CMPSTR (result.stdout_text, ==, "out\n");
    PN_CHECK_CMPSTR (result.stderr_text, ==, "err\n");

    output = pn_shell_result_dup_output (&result);
    PN_CHECK_CMPSTR (output, ==, "out\nerr\n");
    g_free (output);
    pn_shell_result_clear (&result);
}

static void
test_status (void)
{
    PnShellResult result;

    run_script ("echo no; exit 3", 10, NULL, &result);
    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_EXITED);
    PN_CHECK_CMPINT (result.status, ==, 3);
    PN_CHECK_FALSE (pn_shell_result_success (&result));
    PN_CHECK_CMPSTR (result.stdout_text, ==, "no\n");
    pn_shell_result_clear (&result);

    run_script ("kill -TERM $$", 10, NULL, &result);
    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_EXITED);
    PN_CHECK_CMPINT (result.status, ==, -SIGTERM);
    PN_CHECK_FALSE (pn_shell_result_success (&result));
    pn_shell_result_clear (&result);

    /* Goes on after it closed its output. */
    run_script ("exec >&- 2>&-; sleep 0.1; exit 4", 10, NULL, &result);
    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_EXITED);
    PN_CHECK_CMPINT (result.status, ==, 4);
    pn_shell_result_clear (&result);
}

static void
test_not_started (void)
{
    gchar        *argv[] = { "/nonexistent/program", NULL };
    PnShellResult result;

    pn_shell_run (argv, NULL, NULL, 10, 0, NULL, &result);

    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_NOT_STARTED);
    PN_CHECK_CMPINT (result.status, ==, -1);
    PN_CHECK_FALSE (pn_shell_result_success (&result));
    PN_CHECK_CMPSTR (result.stdout_text, ==, "");
    PN_CHECK (*result.stderr_text != '\0');
    pn_shell_result_clear (&result);
}

/* What the script started in the background is killed with it. */
static void
test_timeout (void)
{
    PnShellResult result;
    gdouble       took;

    took = run_script ("sleep 30 & echo $!; sleep 30", 1, NULL, &result);

    PN_CHECK (took >= 0.9 && took < 5);
    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_TIMED_OUT);
    PN_CHECK_CMPINT (result.status, ==, -SIGKILL);
    PN_CHECK_FALSE (pn_shell_result_success (&result));
    PN_CHECK (process_gone (result.stdout_text));
    PN_CHECK_CMPSTR (result.stderr_text, ==,
                     "(killed: still running after 1 s)\n");
    pn_shell_result_clear (&result);

    /* The shell is long gone, but its background process holds on to the
     * output: no success. */
    run_script ("sleep 30 & echo $!", 1.5, NULL, &result);
    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_TIMED_OUT);
    PN_CHECK_CMPINT (result.status, ==, -SIGKILL);
    PN_CHECK_FALSE (pn_shell_result_success (&result));
    PN_CHECK (process_gone (result.stdout_text));
    PN_CHECK_CMPSTR (result.stderr_text, ==,
                     "(killed: still running after 1.5 s)\n");
    pn_shell_result_clear (&result);
}

static void
test_timeout_note_line (void)
{
    PnShellResult result;
    gchar        *output;

    run_script ("printf started; exec sleep 30", 1, NULL, &result);
    output = pn_shell_result_dup_output (&result);
    PN_CHECK_CMPSTR (output, ==,
                     "started\n(killed: still running after 1 s)\n");
    g_free (output);
    pn_shell_result_clear (&result);
}

/* Endless output does not keep the timeout from coming. */
static void
test_timeout_busy (void)
{
    PnShellResult result;
    gdouble       took;

    took = run_script ("while :; do echo x; done", 1, NULL, &result);
    PN_CHECK (took < 5);
    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_TIMED_OUT);
    pn_shell_result_clear (&result);
}

static gpointer
cancel_soon (gpointer data)
{
    g_usleep (200 * 1000);
    g_cancellable_cancel (data);
    return NULL;
}

static void
test_cancel (void)
{
    static const gchar *const scripts[] = {
        "echo $$; exec sleep 30",
        "echo $$; exec sleep 30 >&- 2>&-",      /* with its output closed */
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (scripts); i++)
    {
        GCancellable  *cancellable = g_cancellable_new ();
        GThread       *thread = g_thread_new ("cancel", cancel_soon,
                                              cancellable);
        PnShellResult  result;
        gdouble        took;

        took = run_script (scripts[i], 20, cancellable, &result);
        g_thread_join (thread);

        PN_CHECK (took < 5);
        PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_CANCELLED);
        PN_CHECK (process_gone (result.stdout_text));
        pn_shell_result_clear (&result);

        /* Cancelled before: nothing is started. */
        run_script ("echo x", 20, cancellable, &result);
        PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_CANCELLED);
        PN_CHECK_CMPSTR (result.stdout_text, ==, "");
        pn_shell_result_clear (&result);
        g_object_unref (cancellable);
    }
}

static void
test_input (void)
{
    gchar        *cat[]    = { "cat", NULL };
    gchar        *ignore[] = { "/bin/sh", "-c", "echo \"$WHAT\"", NULL };
    gchar       **envp     = g_environ_setenv (g_get_environ (), "WHAT",
                                               "a b", TRUE);
    gchar        *big      = g_strnfill (300 * 1000, 'x');
    PnShellResult result;

    /* More than a pipe holds. */
    pn_shell_run (cat, NULL, big, 10, 0, NULL, &result);
    PN_CHECK (pn_shell_result_success (&result));
    PN_CHECK (g_strcmp0 (result.stdout_text, big) == 0);
    pn_shell_result_clear (&result);

    /* Nobody has to read it. */
    pn_shell_run (ignore, envp, big, 10, 0, NULL, &result);
    PN_CHECK (pn_shell_result_success (&result));
    PN_CHECK_CMPSTR (result.stdout_text, ==, "a b\n");
    pn_shell_result_clear (&result);

    /* No input: at its end at once. */
    pn_shell_run (cat, NULL, NULL, 10, 0, NULL, &result);
    PN_CHECK (pn_shell_result_success (&result));
    PN_CHECK_CMPSTR (result.stdout_text, ==, "");
    pn_shell_result_clear (&result);

    g_free (big);
    g_strfreev (envp);
}

static void
test_text_cut (void)
{
    PN_CHECK_CMPINT (pn_shell_text_cut ("abc", 3, 3), ==, 3);
    PN_CHECK_CMPINT (pn_shell_text_cut ("abc", 3, 2), ==, 2);
    /* "a", then a character of three bytes. */
    PN_CHECK_CMPINT (pn_shell_text_cut ("a\xe2\x82\xac", 4, 4), ==, 4);
    PN_CHECK_CMPINT (pn_shell_text_cut ("a\xe2\x82\xac", 4, 3), ==, 1);
    PN_CHECK_CMPINT (pn_shell_text_cut ("a\xe2\x82\xac", 4, 2), ==, 1);
    PN_CHECK_CMPINT (pn_shell_text_cut ("a\xe2\x82\xac", 4, 1), ==, 1);
    /* No UTF-8. */
    PN_CHECK_CMPINT (pn_shell_text_cut ("\x80\x80\x80\x80\x80\x80", 6, 5),
                     ==, 5);
}

static void
test_output_cut (void)
{
    /* The same on both outputs: 11 bytes, a euro sign from the 8th on. */
    gchar        *argv[] = { "/bin/sh", "-c",
                             "printf '1234567\\342\\202\\254z' | tee /dev/stderr",
                             NULL };
    gchar        *many[] = { "/bin/sh", "-c",
                             "head -c 5000000 /dev/zero | tr '\\0' x; exit 5",
                             NULL };
    PnShellResult result;

    pn_shell_run (argv, NULL, NULL, 10, 11, NULL, &result);
    PN_CHECK_CMPSTR (result.stdout_text, ==, "1234567\xe2\x82\xacz");
    pn_shell_result_clear (&result);

    pn_shell_run (argv, NULL, NULL, 10, 10, NULL, &result);
    PN_CHECK_CMPSTR (result.stdout_text, ==,
                     "1234567\xe2\x82\xac\n(output cut)\n");
    pn_shell_result_clear (&result);

    pn_shell_run (argv, NULL, NULL, 10, 9, NULL, &result);
    PN_CHECK_CMPSTR (result.stdout_text, ==, "1234567\n(output cut)\n");
    PN_CHECK_CMPSTR (result.stderr_text, ==, "1234567\n(output cut)\n");
    pn_shell_result_clear (&result);

    /* The program is not held up by what is dropped. */
    pn_shell_run (many, NULL, NULL, 10, PN_SHELL_OUTPUT_MAX, NULL, &result);
    PN_CHECK_CMPINT (result.end, ==, PN_SHELL_RUN_EXITED);
    PN_CHECK_CMPINT (result.status, ==, 5);
    PN_CHECK_CMPINT (strlen (result.stdout_text), ==,
                     PN_SHELL_OUTPUT_MAX + strlen ("\n(output cut)\n"));
    pn_shell_result_clear (&result);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-shell-run");
    pn_test_add ("output",            test_output);
    pn_test_add ("status",            test_status);
    pn_test_add ("not_started",       test_not_started);
    pn_test_add ("timeout",           test_timeout);
    pn_test_add ("timeout_note_line", test_timeout_note_line);
    pn_test_add ("timeout_busy",      test_timeout_busy);
    pn_test_add ("cancel",            test_cancel);
    pn_test_add ("input",             test_input);
    pn_test_add ("output_cut",        test_output_cut);
    pn_test_add ("text_cut",          test_text_cut);
    return pn_test_run ();
}
