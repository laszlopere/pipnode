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

#ifndef _GNU_SOURCE
#define _GNU_SOURCE             /* memfd_create */
#endif

#include "pn-shell-run.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

/* How long a killed program may take to go away. */
#define KILL_WAIT_US (2 * G_TIME_SPAN_SECOND)

/* The longest pause between two looks at whether the program ended. */
#define REAP_PAUSE_MAX_MS 50

/* ------------------------------------------------------------------ */
/*  Child process                                                      */
/* ------------------------------------------------------------------ */

/* Between fork and exec: only async-signal-safe calls. */
static void
child_setup (gpointer data)
{
    (void) data;
    setsid ();
}

static gint
status_from_wait (int wait_status)
{
    if (WIFEXITED (wait_status))
        return WEXITSTATUS (wait_status);
    if (WIFSIGNALED (wait_status))
        return -WTERMSIG (wait_status);
    return -1;
}

/* Milliseconds until @deadline for poll(), rounded up, never negative. */
static int
ms_until (gint64 deadline)
{
    gint64 left = deadline - g_get_monotonic_time ();

    return left <= 0 ? 0 : (int) MIN ((left + 999) / 1000, G_MAXINT);
}

/* Is the program gone?  Its status goes to @status then. */
static gboolean
child_ended (GPid pid, gint *status)
{
    int   wait_status = 0;
    pid_t got;

    do
        got = waitpid (pid, &wait_status, WNOHANG);
    while (got < 0 && errno == EINTR);

    if (got == 0)
        return FALSE;

    *status = got == pid ? status_from_wait (wait_status) : -1;
    return TRUE;
}

/* Wait for the program to end until @deadline, or until @cancel_fd (-1
 * for none) becomes readable. */
static gboolean
child_wait (GPid pid, gint64 deadline, int cancel_fd, gint *status)
{
    int pause = 1;

    for (;;)
    {
        struct pollfd pfd = { cancel_fd, POLLIN, 0 };
        int           left;

        if (child_ended (pid, status))
            return TRUE;

        left = ms_until (deadline);
        if (left == 0)
            return FALSE;

        if (poll (&pfd, 1, MIN (pause, left)) > 0)
            return FALSE;
        pause = MIN (pause * 2, REAP_PAUSE_MAX_MS);
    }
}

static void
on_late_exit (GPid pid, gint wait_status, gpointer data)
{
    (void) wait_status;
    (void) data;
    g_spawn_close_pid (pid);
}

/* Kill the program with all it started, and reap it.  Its status is of no
 * interest: it may even have ended well, only leaving a background process
 * behind that kept its output open. */
static void
child_kill (GPid pid)
{
    gint status;

    kill (-pid, SIGKILL);

    /* A program that runs as root (sudo) cannot be killed by us.  Leave
     * it alone then; the main loop reaps it whenever it ends. */
    if (!child_wait (pid, g_get_monotonic_time () + KILL_WAIT_US, -1,
                     &status))
        g_child_watch_add (pid, on_late_exit, NULL);
}

/* ------------------------------------------------------------------ */
/*  Input                                                              */
/* ------------------------------------------------------------------ */

/* A file in memory with @text in it, to be read from its start; -1 with
 * @error set on failure.  With a file rather than a pipe there is nothing
 * to feed while the program runs, and no SIGPIPE when it does not read. */
static int
open_input (const gchar *text, GError **error)
{
    gsize left = strlen (text);
    int   fd   = memfd_create ("pipnode-shell-input", MFD_CLOEXEC);

    while (fd >= 0 && left > 0)
    {
        gssize n = write (fd, text, left);

        if (n > 0)
        {
            text += n;
            left -= n;
        }
        else if (n == 0 || errno != EINTR)
            break;
    }

    if (fd < 0 || left > 0 || lseek (fd, 0, SEEK_SET) < 0)
    {
        g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (errno),
                     "cannot pass the input: %s", g_strerror (errno));
        if (fd >= 0)
            close (fd);
        return -1;
    }

    return fd;
}

/* ------------------------------------------------------------------ */
/*  Output                                                             */
/* ------------------------------------------------------------------ */

/* Read what there is on @fd.  FALSE when nothing more will come.  @into
 * grows to one byte over @max at most, which tells that there was more. */
static gboolean
read_output (int fd, GString *into, gsize max)
{
    gchar   chunk[4096];
    gssize  n;

    do
        n = read (fd, chunk, sizeof chunk);
    while (n < 0 && errno == EINTR);

    if (n <= 0)
        return FALSE;

    if (max > 0)
        n = MIN ((gsize) n, max + 1 - into->len);
    g_string_append_len (into, chunk, n);
    return TRUE;
}

static void
cut_output (GString *text, gsize max)
{
    if (max == 0 || text->len <= max)
        return;

    g_string_truncate (text, pn_shell_text_cut (text->str, text->len, max));
    g_string_append (text, "\n(output cut)\n");
}

static void
append_timeout_note (GString *out, GString *err, gdouble timeout_s)
{
    GString *last = err->len > 0 ? err : out;
    gchar    seconds[G_ASCII_DTOSTR_BUF_SIZE];

    if (last->len > 0 && last->str[last->len - 1] != '\n')
        g_string_append_c (err, '\n');

    g_ascii_formatd (seconds, sizeof seconds, "%g", timeout_s);
    g_string_append_printf (err, "(killed: still running after %s s)\n",
                            seconds);
}

/* ------------------------------------------------------------------ */
/*  Public                                                             */
/* ------------------------------------------------------------------ */

gsize
pn_shell_text_cut (const gchar *text, gsize len, gsize max)
{
    gsize cut = max;

    if (len <= max)
        return len;

    /* text[cut] is the first byte to go: if it continues a character, the
     * beginning of that one has to go too.  A character has no more than
     * three such bytes; with more of them this is no UTF-8. */
    while (cut > 0 && max - cut < 3 && ((guchar) text[cut] & 0xc0) == 0x80)
        cut--;
    return ((guchar) text[cut] & 0xc0) == 0x80 ? max : cut;
}

void
pn_shell_run (gchar        **argv,
              gchar        **envp,
              const gchar   *stdin_text,
              gdouble        timeout_s,
              gsize          output_max,
              GCancellable  *cancellable,
              PnShellResult *result)
{
    /* The two outputs, then the cancellable; poll() skips a negative fd. */
    struct pollfd fds[3] = {
        { -1, POLLIN, 0 }, { -1, POLLIN, 0 }, { -1, POLLIN, 0 }
    };
    GString *texts[2];
    GError  *error  = NULL;
    GPid     pid    = 0;
    gint64   deadline;
    int      input  = -1;
    gboolean started;
    guint    i;

    g_return_if_fail (argv != NULL && argv[0] != NULL);
    g_return_if_fail (result != NULL);

    result->end    = PN_SHELL_RUN_EXITED;
    result->status = -1;

    if (g_cancellable_is_cancelled (cancellable))
    {
        result->end         = PN_SHELL_RUN_CANCELLED;
        result->stdout_text = g_strdup ("");
        result->stderr_text = g_strdup ("");
        return;
    }

    if (stdin_text != NULL)
        input = open_input (stdin_text, &error);

    started = error == NULL && g_spawn_async_with_pipes_and_fds (
                NULL, (const gchar * const *) argv,
                (const gchar * const *) envp,
                G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_SEARCH_PATH |
                G_SPAWN_CLOEXEC_PIPES,
                child_setup, NULL,
                input, -1, -1, NULL, NULL, 0,
                &pid, NULL, &fds[0].fd, &fds[1].fd, &error);
    if (input >= 0)
        close (input);

    if (!started)
    {
        result->end         = PN_SHELL_RUN_NOT_STARTED;
        result->stdout_text = g_strdup ("");
        result->stderr_text = g_strdup (error != NULL ? error->message
                                                      : "spawn failed");
        g_clear_error (&error);
        return;
    }

    deadline = g_get_monotonic_time ()
               + (gint64) (timeout_s * G_TIME_SPAN_SECOND);
    texts[0] = g_string_new (NULL);
    texts[1] = g_string_new (NULL);
    fds[2].fd = g_cancellable_get_fd (cancellable);

    while (fds[0].fd >= 0 || fds[1].fd >= 0)
    {
        int left = ms_until (deadline);

        /* Checked here too, as endless output keeps poll() from ever
         * running into its timeout. */
        if (left == 0)
        {
            result->end = PN_SHELL_RUN_TIMED_OUT;
            break;
        }

        if (poll (fds, G_N_ELEMENTS (fds), left) <= 0)
            continue;

        if (fds[2].revents != 0)
        {
            result->end = PN_SHELL_RUN_CANCELLED;
            break;
        }

        for (i = 0; i < 2; i++)
            if (fds[i].fd >= 0 && fds[i].revents != 0 &&
                !read_output (fds[i].fd, texts[i], output_max))
            {
                close (fds[i].fd);
                fds[i].fd = -1;
            }
    }

    /* The program may go on after it closed its output. */
    if (result->end == PN_SHELL_RUN_EXITED &&
        !child_wait (pid, deadline, fds[2].fd, &result->status))
        result->end = g_cancellable_is_cancelled (cancellable)
                      ? PN_SHELL_RUN_CANCELLED : PN_SHELL_RUN_TIMED_OUT;

    if (result->end != PN_SHELL_RUN_EXITED)
    {
        child_kill (pid);
        result->status = -SIGKILL;
    }
    for (i = 0; i < 2; i++)
        cut_output (texts[i], output_max);
    if (result->end == PN_SHELL_RUN_TIMED_OUT)
        append_timeout_note (texts[0], texts[1], timeout_s);

    for (i = 0; i < 2; i++)
        if (fds[i].fd >= 0)
            close (fds[i].fd);
    if (fds[2].fd >= 0)
        g_cancellable_release_fd (cancellable);

    result->stdout_text = g_string_free (texts[0], FALSE);
    result->stderr_text = g_string_free (texts[1], FALSE);
}

gboolean
pn_shell_result_success (const PnShellResult *result)
{
    return result->end == PN_SHELL_RUN_EXITED && result->status == 0;
}

gchar *
pn_shell_result_dup_output (const PnShellResult *result)
{
    return g_strconcat (result->stdout_text, result->stderr_text, NULL);
}

void
pn_shell_result_clear (PnShellResult *result)
{
    g_clear_pointer (&result->stdout_text, g_free);
    g_clear_pointer (&result->stderr_text, g_free);
}

GParamSpec *
pn_shell_timeout_param_spec (void)
{
    return g_param_spec_double (
            "timeout-s", "Timeout (s)",
            "Seconds a run may take.  One that takes longer is killed, "
            "with everything it started, and reported with success false.",
            PN_SHELL_TIMEOUT_MIN, PN_SHELL_TIMEOUT_MAX,
            PN_SHELL_TIMEOUT_DEFAULT,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
}
