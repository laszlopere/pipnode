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

#include "pn-clock.h"

static const PnClock system_clock =
{
    g_get_monotonic_time,
    g_date_time_new_now_local,
    g_timeout_add,
};

/* Read from the worker threads of the auto-trigger nodes too. */
static const PnClock *current_clock = &system_clock;

static const PnClock *
get_clock (void)
{
    return g_atomic_pointer_get (&current_clock);
}

void
pn_clock_replace (const PnClock *clock)
{
    g_atomic_pointer_set (&current_clock,
                          clock != NULL ? clock : &system_clock);
}

gint64
pn_clock_get_monotonic_time (void)
{
    return get_clock ()->get_monotonic_time ();
}

GDateTime *
pn_clock_new_now_local (void)
{
    return get_clock ()->new_now_local ();
}

guint
pn_clock_timeout_add (guint       interval_ms,
                      GSourceFunc function,
                      gpointer    data)
{
    return get_clock ()->timeout_add (interval_ms, function, data);
}
