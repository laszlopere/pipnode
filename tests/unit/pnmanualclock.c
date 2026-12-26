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

#include "pnmanualclock.h"
#include "pn-clock.h"

/* A timer is a real source of the main context, for g_source_remove() to
 * work with its id, but one that is never ready: run_timer() calls it. */
typedef struct
{
    GSource      source;
    gint64       due_us;
    gint64       interval_us;
    GSourceFunc  function;
    gpointer     data;
} Timer;

/* Some start that is not 0, for a node that forgets to set a time. */
static gint64     now_us = 5000 * G_TIME_SPAN_SECOND;
static gint64     wall_offset_us;
static GTimeZone *wall_zone;
static GList     *timers;      /* of (Timer *), a reference each */

static gboolean
never_ready (GSource *source)
{
    (void) source;
    return FALSE;
}

static gboolean
never_ready_prepare (GSource *source, gint *timeout)
{
    *timeout = -1;
    return never_ready (source);
}

static gboolean
no_dispatch (GSource *source, GSourceFunc function, gpointer data)
{
    (void) source;
    (void) function;
    (void) data;
    return G_SOURCE_REMOVE;
}

static GSourceFuncs timer_funcs =
{
    .prepare  = never_ready_prepare,
    .check    = never_ready,
    .dispatch = no_dispatch,
};

static gint64
manual_monotonic_time (void)
{
    return now_us;
}

static GDateTime *
manual_now_local (void)
{
    GDateTime *utc = g_date_time_new_from_unix_utc (
            (now_us + wall_offset_us) / G_TIME_SPAN_SECOND);
    GDateTime *ret = wall_zone != NULL ? g_date_time_to_timezone (utc, wall_zone)
                                       : g_date_time_ref (utc);

    g_date_time_unref (utc);
    return ret;
}

static guint
manual_timeout_add (guint interval_ms, GSourceFunc function, gpointer data)
{
    GSource *source = g_source_new (&timer_funcs, sizeof (Timer));
    Timer   *t      = (Timer *) source;

    t->interval_us = (gint64) interval_ms * 1000;
    t->due_us      = now_us + t->interval_us;
    t->function    = function;
    t->data        = data;
    timers         = g_list_append (timers, t);

    return g_source_attach (source, NULL);
}

/* Forgets the timers that ended or were removed. */
static void
drop_ended (void)
{
    GList *l = timers;

    while (l != NULL)
    {
        GList *next = l->next;

        if (g_source_is_destroyed (l->data))
        {
            g_source_unref (l->data);
            timers = g_list_delete_link (timers, l);
        }
        l = next;
    }
}

/* The timer to run next, if it is due by @until; NULL otherwise. */
static Timer *
next_due (gint64 until)
{
    Timer *first = NULL;
    GList *l;

    drop_ended ();
    for (l = timers; l != NULL; l = l->next)
    {
        Timer *t = l->data;

        if (t->due_us <= until && (first == NULL || t->due_us < first->due_us))
            first = t;
    }
    return first;
}

static void
run_timer (Timer *t)
{
    /* As g_timeout_add(): the next time counts from when it ran. */
    t->due_us = now_us + MAX (t->interval_us, 1);
    if (!t->function (t->data))
        g_source_destroy (&t->source);
}

void
pn_manual_clock_advance (gint64 us)
{
    gint64 end = now_us + us;
    Timer *t;

    while ((t = next_due (end)) != NULL)
    {
        now_us = MAX (now_us, t->due_us);
        run_timer (t);
    }
    now_us = end;
}

void
pn_manual_clock_stall (gint64 us)
{
    Timer *t;

    now_us += us;
    while ((t = next_due (now_us)) != NULL)
        run_timer (t);
}

guint
pn_manual_clock_timers (void)
{
    drop_ended ();
    return g_list_length (timers);
}

void
pn_manual_clock_set_wall (gint64 unix_time, GTimeZone *tz)
{
    g_clear_pointer (&wall_zone, g_time_zone_unref);
    wall_zone      = g_time_zone_ref (tz);
    wall_offset_us = unix_time * G_TIME_SPAN_SECOND - now_us;
}

void
pn_manual_clock_install (void)
{
    static const PnClock clock =
    {
        manual_monotonic_time,
        manual_now_local,
        manual_timeout_add,
    };

    pn_clock_replace (&clock);
}
