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

#ifndef PN_CLOCK_H
#define PN_CLOCK_H

#include <glib.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  Replaceable clock                                                  */
/*                                                                     */
/*  Nodes whose behaviour depends on the time that passes read the     */
/*  time and start their timers here, not with GLib directly.  Normally */
/*  these are the calls of GLib.  A unit test puts its own clock in    */
/*  their place and moves it by hand, so hours pass in no time and     */
/*  every run sees the same instants.                                  */
/* ------------------------------------------------------------------ */

/**
 * PnClock:
 * @get_monotonic_time: as g_get_monotonic_time()
 * @new_now_local:      as g_date_time_new_now_local()
 * @timeout_add:        as g_timeout_add(); the id it returns must work
 *                      with g_source_remove()
 */
typedef struct
{
    gint64     (*get_monotonic_time) (void);
    GDateTime *(*new_now_local)      (void);
    guint      (*timeout_add)        (guint       interval_ms,
                                      GSourceFunc function,
                                      gpointer    data);
} PnClock;

/* Use @clock, which must stay valid, from now on; %NULL for the clock of
 * the system.  To be called while no node exists: the times a node has
 * stored mean nothing on another clock. */
void       pn_clock_replace            (const PnClock *clock);

/* Microseconds of a clock that never jumps, for measuring how long
 * something takes. */
gint64     pn_clock_get_monotonic_time (void);

/* Date and time on the wall clock, in the local time zone. */
GDateTime *pn_clock_new_now_local      (void);

/* Calls @function every @interval_ms milliseconds until it returns
 * %G_SOURCE_REMOVE or g_source_remove() is called with the returned id. */
guint      pn_clock_timeout_add        (guint          interval_ms,
                                        GSourceFunc    function,
                                        gpointer       data);

G_END_DECLS

#endif /* PN_CLOCK_H */
