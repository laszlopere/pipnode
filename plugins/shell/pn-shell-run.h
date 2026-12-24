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

#ifndef PN_SHELL_RUN_H
#define PN_SHELL_RUN_H

#include <gio/gio.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  Running the program of a shell node                                */
/*                                                                     */
/*  g_spawn_sync() waits for the program for as long as it runs, so a  */
/*  hung one would hold the node's worker thread for good, and with it */
/*  whoever deletes the node.  pn_shell_run() ends the program, with   */
/*  everything it started, after a timeout or when it is cancelled.    */
/* ------------------------------------------------------------------ */

#define PN_SHELL_TIMEOUT_MIN      1.0
#define PN_SHELL_TIMEOUT_MAX   3600.0
#define PN_SHELL_TIMEOUT_DEFAULT 60.0

/* Bytes of each of the two outputs that a node keeps. */
#define PN_SHELL_OUTPUT_MAX (1024u * 1024u)

typedef enum
{
    PN_SHELL_RUN_EXITED,        /* ended by itself, or by a signal */
    PN_SHELL_RUN_NOT_STARTED,
    PN_SHELL_RUN_TIMED_OUT,
    PN_SHELL_RUN_CANCELLED
} PnShellRunEnd;

typedef struct
{
    PnShellRunEnd  end;

    /* The exit code; the negative signal number if a signal ended the
     * program, or if we had to kill it; -1 if it did not start. */
    gint           status;

    /* Never %NULL.  @stderr_text also tells why the program did not
     * start, or that it was killed for running too long. */
    gchar         *stdout_text;
    gchar         *stderr_text;
} PnShellResult;

/**
 * pn_shell_run:
 * @argv:        (array zero-terminated=1): the program and its arguments,
 *               looked up in the PATH
 * @envp:        (nullable) (array zero-terminated=1): its environment;
 *               %NULL for our own
 * @stdin_text:  (nullable): what it finds on its standard input, which it
 *               need not read; %NULL for nothing
 * @timeout_s:   seconds after which the program is killed
 * @output_max:  bytes of standard output, and of standard error, to keep;
 *               the rest is read but dropped, and "(output cut)" put in
 *               its place.  0 for no limit
 * @cancellable: (nullable): kills the program when cancelled
 * @result:      (out caller-allocates): what came of it; free with
 *               pn_shell_result_clear()
 *
 * Runs a program and waits for it.  Called on a worker thread, needs no
 * main loop.  The program gets a session of its own, without a terminal,
 * so killing it reaches every process it started.  It counts as running
 * until its output is closed, also by a background process that still
 * holds it.
 */
void       pn_shell_run                (gchar        **argv,
                                        gchar        **envp,
                                        const gchar   *stdin_text,
                                        gdouble        timeout_s,
                                        gsize          output_max,
                                        GCancellable  *cancellable,
                                        PnShellResult *result);

/** How much of the @len bytes of @text to keep so that it is at most @max
 *  bytes and does not end within a UTF-8 character. */
gsize      pn_shell_text_cut           (const gchar   *text,
                                        gsize          len,
                                        gsize          max);

/** Did the program end by itself with exit code 0? */
gboolean   pn_shell_result_success     (const PnShellResult *result);

/** Standard output followed by standard error; free with g_free(). */
gchar     *pn_shell_result_dup_output  (const PnShellResult *result);

void       pn_shell_result_clear       (PnShellResult *result);

/** The "timeout-s" property all shell nodes have. */
GParamSpec *pn_shell_timeout_param_spec (void);

G_END_DECLS

#endif /* PN_SHELL_RUN_H */
