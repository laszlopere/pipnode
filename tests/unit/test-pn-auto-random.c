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

/* Unit tests for PnAutoRandom: a self-firing source that emits a random
 * sample drawn on [min, max] each tick.  The exact value is not
 * predictable, so the tests assert what the sampler guarantees: many
 * draws together have the shape of the distribution, every draw is clamped into the configured range, a
 * zero-width range collapses to its single value, and the static
 * payload members (output / success) ride along unchanged. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pntimer.h"
#include "pn-auto-random.h"

static void
test_default_range_and_payload (void)
{
    PnNode       *node = g_object_new (PN_TYPE_AUTO_RANDOM, NULL);
    PnTimerDriver d;
    gdouble       v;

    pn_timer_attach (node, &d);
    pn_timer_kick_wait (node, &d);

    PN_CHECK_CMPINT (d.count, ==, 1);
    PN_CHECK_CMPSTR (pn_test_str  (d.last, "output"), ==, "AutoRandom sample.");
    PN_CHECK        (pn_test_bool (d.last, "success"));

    /* Default range is [0, 1]. */
    v = pn_test_num (d.last, "value");
    PN_CHECK (v >= 0.0 && v <= 1.0);

    pn_timer_destroy (node, &d);
}

static void
test_value_stays_within_custom_range (void)
{
    PnNode       *node = g_object_new (PN_TYPE_AUTO_RANDOM, NULL);
    PnTimerDriver d;
    guint         i;

    pn_timer_attach (node, &d);
    g_object_set (node, "min", 10.0, "max", 20.0, NULL);

    /* Sample several times: every draw must land inside [10, 20]
     * regardless of which one the RNG produces. */
    for (i = 0; i < 8; i++)
    {
        gdouble v;
        pn_timer_kick_wait (node, &d);
        v = pn_test_num (d.last, "value");
        PN_CHECK (v >= 10.0 && v <= 20.0);
    }

    pn_timer_destroy (node, &d);
}

static void
test_zero_width_range_is_constant (void)
{
    PnNode       *node = g_object_new (PN_TYPE_AUTO_RANDOM, NULL);
    PnTimerDriver d;

    pn_timer_attach (node, &d);
    g_object_set (node, "min", 7.0, "max", 7.0, NULL);
    pn_timer_kick_wait (node, &d);

    /* With min == max the only possible sample is that value. */
    PN_CHECK_CMPINT (d.count, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (d.last, "value"), 7.0, 1e-9);

    pn_timer_destroy (node, &d);
}

#define DRAWS 10000

static void
store_value (PnNode *node, PnMessage *message, gpointer user_data)
{
    gdouble v = pn_test_num (message, "value");

    (void) node;
    g_array_append_val ((GArray *) user_data, v);
}

static gint
compare_doubles (gconstpointer a, gconstpointer b)
{
    gdouble x = *(const gdouble *) a, y = *(const gdouble *) b;

    return (x > y) - (x < y);
}

/* The part of the draws expected at or below @x, where 0 is the lower limit
 * of the range and 1 the upper one. */
static gdouble
expected_part (PnAutoRandomDistribution dist, gdouble x)
{
    switch (dist)
    {
    case PN_AUTO_RANDOM_NORMAL:       /* mean 1/2, deviation 1/6 */
        return 0.5 * erfc (-(x - 0.5) * 6.0 / sqrt (2.0));
    case PN_AUTO_RANDOM_TRIANGULAR:   /* peak at 1/2 */
        return x < 0.5 ? 2.0 * x * x : 1.0 - 2.0 * (1.0 - x) * (1.0 - x);
    case PN_AUTO_RANDOM_EXPONENTIAL:  /* mean 1/3, before the upper limit
                                       * catches the rest */
        return 1.0 - exp (-3.0 * x);
    case PN_AUTO_RANDOM_UNIFORM:
    default:
        return x;
    }
}

/* The largest difference between the part of the draws up to a value and
 * the part expected (Kolmogorov-Smirnov).  For draws of the right
 * distribution it exceeds 3 / sqrt (DRAWS) once in 30 million runs. */
static void
test_distributions (void)
{
    static const struct
    {
        gdouble min, max;
    } ranges[] = {
        {   0.0,  1.0 },
        { -10.0, 30.0 },
        {  30.0, -10.0 },             /* the wrong way round: the same */
    };
    static const PnAutoRandomDistribution dists[] = {
        PN_AUTO_RANDOM_UNIFORM,    PN_AUTO_RANDOM_NORMAL,
        PN_AUTO_RANDOM_TRIANGULAR, PN_AUTO_RANDOM_EXPONENTIAL,
    };
    guint d, r, i;

    for (d = 0; d < G_N_ELEMENTS (dists); d++)
    {
        for (r = 0; r < G_N_ELEMENTS (ranges); r++)
        {
            gdouble  lo     = MIN (ranges[r].min, ranges[r].max);
            gdouble  hi     = MAX (ranges[r].min, ranges[r].max);
            GArray  *draws  = g_array_new (FALSE, FALSE, sizeof (gdouble));
            gdouble  worst  = 0.0;
            guint    beyond = 0;
            PnNode  *node   = g_object_new (PN_TYPE_AUTO_RANDOM,
                                            "autostart", FALSE,
                                            "min", ranges[r].min,
                                            "max", ranges[r].max,
                                            "distribution", dists[d], NULL);

            g_signal_connect (node, "message", G_CALLBACK (store_value),
                              draws);
            for (i = 0; i < DRAWS; i++)
                pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
            PN_CHECK_CMPINT (draws->len, ==, DRAWS);

            g_array_sort (draws, compare_doubles);
            for (i = 0; i < draws->len; i++)
            {
                gdouble v = g_array_index (draws, gdouble, i);
                gdouble x = (v - lo) / (hi - lo);

                if (v < lo || v > hi)
                    beyond++;
                /* The draws beyond a limit are all at the limit. */
                if (v > lo && v < hi)
                    worst = MAX (worst, fabs ((i + 1) / (gdouble) DRAWS -
                                              expected_part (dists[d], x)));
            }
            if (worst >= 3.0 / sqrt (DRAWS))
                g_printerr ("distribution %d on %g to %g: off by %.3f\n",
                            dists[d], ranges[r].min, ranges[r].max, worst);
            PN_CHECK_CMPINT (beyond, ==, 0);
            PN_CHECK (worst < 3.0 / sqrt (DRAWS));

            g_object_unref (node);
            g_array_unref (draws);
        }
    }
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-auto-random");
    pn_test_add ("default_range",          test_default_range_and_payload);
    pn_test_add ("within_custom_range",    test_value_stays_within_custom_range);
    pn_test_add ("zero_width_constant",    test_zero_width_range_is_constant);
    pn_test_add ("distributions",          test_distributions);
    return pn_test_run ();
}
