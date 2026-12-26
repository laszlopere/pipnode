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

/* ------------------------------------------------------------------ */
/*  pnmanualclock                                                      */
/*                                                                     */
/*  A clock for the nodes that read theirs from pn-clock.h: it stands  */
/*  still until the test moves it, and the timers of the nodes run     */
/*  when it passes them, on the thread of the test.  No main loop is   */
/*  needed and no real time passes.                                    */
/* ------------------------------------------------------------------ */

#ifndef PNMANUALCLOCK_H
#define PNMANUALCLOCK_H

#include <glib.h>

G_BEGIN_DECLS

/* Takes the place of the clock of the system, for the rest of the program.
 * Call it before the first node is made. */
void  pn_manual_clock_install    (void);

/* Moves the clock by @us microseconds; every timer that is due in between
 * runs in its turn, with the clock at the instant it is due. */
void  pn_manual_clock_advance    (gint64 us);

/* Moves the clock by @us microseconds in one step, as when the program was
 * not running meanwhile: each timer that is due runs once, late. */
void  pn_manual_clock_stall      (gint64 us);

/* The number of timers that are running. */
guint pn_manual_clock_timers     (void);

/* Sets the wall clock to @unix_time in the time zone @tz.  From there it
 * moves along with the other one. */
void  pn_manual_clock_set_wall   (gint64 unix_time, GTimeZone *tz);

G_END_DECLS

#endif /* PNMANUALCLOCK_H */
