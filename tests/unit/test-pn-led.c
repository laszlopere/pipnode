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

/* Unit tests for PnLed.  The visible "lit" state is driven by a hold
 * timer and only matters on screen, so the headless tests cover the
 * contract that holds without a display: it is a pure sink (it never
 * forwards a message), its hold period is floored so a one-shot flash
 * stays visible, its colour round-trips through the property, and the
 * Mode property defaults to Flash and round-trips its two values. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pnmanualclock.h"
#include "pn-led.h"

static void
test_is_a_sink (void)
{
    guint      emits;
    PnNode    *node = PN_NODE (pn_led_new ());
    PnMessage *msg  = pn_message_new (NULL, NULL);

    emits = 0;
    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);

    /* Receiving lights the LED but produces no downstream message. */
    pn_message_set_boolean (msg, "success", TRUE);
    pn_node_receive_message (node, msg);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (emits, ==, 0);

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_hold_ms_floor_and_default (void)
{
    PnNode         *node = PN_NODE (pn_led_new ());
    GParamSpec     *pspec;
    GParamSpecUInt *uspec;
    guint           hold = 0;

    /* The 100 ms floor (so a one-shot flash stays visible on a 60 Hz
     * display) is the property's minimum, with a 250 ms default. */
    pspec = g_object_class_find_property (G_OBJECT_GET_CLASS (node), "hold-ms");
    PN_CHECK (pspec != NULL && G_IS_PARAM_SPEC_UINT (pspec));
    uspec = G_PARAM_SPEC_UINT (pspec);
    PN_CHECK_CMPINT (uspec->minimum,       ==, 100u);
    PN_CHECK_CMPINT (uspec->default_value, ==, 250u);

    /* A value above the floor round-trips unchanged. */
    g_object_set (node, "hold-ms", 4000u, NULL);
    g_object_get (node, "hold-ms", &hold, NULL);
    PN_CHECK_CMPINT (hold, ==, 4000u);

    g_object_unref (node);
}

static void
test_color_round_trips (void)
{
    PnNode  *node = PN_NODE (pn_led_new ());
    PnColor  in   = { 0.10, 0.20, 0.30, 1.0 };
    PnColor *out  = NULL;

    g_object_set (node, "color", &in, NULL);
    g_object_get (node, "color", &out, NULL);

    PN_CHECK (out != NULL && pn_color_equal (out, &in));

    if (out != NULL)
        pn_color_free (out);
    g_object_unref (node);
}

static void
test_mode_default_and_round_trip (void)
{
    PnNode    *node = PN_NODE (pn_led_new ());
    PnLedMode  mode = PN_LED_MODE_STEADY;

    /* A fresh LED defaults to Flash -- the historical behaviour. */
    g_object_get (node, "mode", &mode, NULL);
    PN_CHECK_CMPINT (mode, ==, PN_LED_MODE_FLASH);

    /* All four values round-trip through the property. */
    g_object_set (node, "mode", PN_LED_MODE_STEADY, NULL);
    g_object_get (node, "mode", &mode, NULL);
    PN_CHECK_CMPINT (mode, ==, PN_LED_MODE_STEADY);

    g_object_set (node, "mode", PN_LED_MODE_BLINK_SLOW, NULL);
    g_object_get (node, "mode", &mode, NULL);
    PN_CHECK_CMPINT (mode, ==, PN_LED_MODE_BLINK_SLOW);

    g_object_set (node, "mode", PN_LED_MODE_BLINK_FAST, NULL);
    g_object_get (node, "mode", &mode, NULL);
    PN_CHECK_CMPINT (mode, ==, PN_LED_MODE_BLINK_FAST);

    g_object_set (node, "mode", PN_LED_MODE_FLASH, NULL);
    g_object_get (node, "mode", &mode, NULL);
    PN_CHECK_CMPINT (mode, ==, PN_LED_MODE_FLASH);

    g_object_unref (node);
}

static void
test_steady_is_still_a_sink (void)
{
    guint      emits;
    PnNode    *node = PN_NODE (pn_led_new ());
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* Steady mode is a sink too: latching to data.value never forwards
     * a downstream message. */
    g_object_set (node, "mode", PN_LED_MODE_STEADY, NULL);

    emits = 0;
    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);

    pn_message_set_double (msg, "value", 1.0);
    pn_node_receive_message (node, msg);
    pn_message_set_double (msg, "value", 0.0);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (emits, ==, 0);

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_blink_modes_are_still_sinks (void)
{
    /* The Blink modes share Steady's level latch but oscillate the
     * visible flag on a timer.  They are still pure sinks: feeding
     * data.value through them never produces a downstream message,
     * whichever blink rate is selected. */
    const PnLedMode modes[] = {
        PN_LED_MODE_BLINK_SLOW,
        PN_LED_MODE_BLINK_FAST,
    };

    for (guint i = 0; i < G_N_ELEMENTS (modes); ++i)
    {
        guint      emits = 0;
        PnNode    *node  = PN_NODE (pn_led_new ());
        PnMessage *msg   = pn_message_new (NULL, NULL);

        g_object_set (node, "mode", modes[i], NULL);

        g_signal_connect (node, "message",
                          G_CALLBACK (pn_test_count_emits), &emits);

        pn_message_set_double (msg, "value", 1.0);
        pn_node_receive_message (node, msg);
        pn_message_set_double (msg, "value", 0.0);
        pn_node_receive_message (node, msg);

        PN_CHECK_CMPINT (emits, ==, 0);

        g_object_unref (msg);
        g_object_unref (node);
    }
}

static void
test_steady_reads_numeric_string (void)
{
    PnNode    *node = PN_NODE (pn_led_new ());
    PnMessage *msg  = pn_message_new (NULL, NULL);

    g_object_set (node, "mode", PN_LED_MODE_STEADY, NULL);

    pn_message_set_string (msg, "value", "1");
    pn_node_receive_message (node, msg);
    PN_CHECK (pn_led_get_lit (PN_LED (node)));

    /* Not a number: the lamp stays as it is. */
    pn_message_set_string (msg, "value", "off");
    pn_node_receive_message (node, msg);
    PN_CHECK (pn_led_get_lit (PN_LED (node)));

    pn_message_set_string (msg, "value", "0.0");
    pn_node_receive_message (node, msg);
    PN_CHECK_FALSE (pn_led_get_lit (PN_LED (node)));

    g_object_unref (msg);
    g_object_unref (node);
}

static void
send_led (PnNode *node, gdouble value)
{
    PnMessage *msg = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", value);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

static void
advance_ms (gint64 ms)
{
    pn_manual_clock_advance (ms * G_TIME_SPAN_MILLISECOND);
}

static void
test_flash_goes_out (void)
{
    PnNode *node = PN_NODE (pn_led_new ());
    PnLed  *led  = PN_LED (node);

    g_object_set (node, "hold-ms", 250u, NULL);
    PN_CHECK_FALSE (pn_led_get_lit (led));

    send_led (node, 0.0);            /* any message lights it */
    PN_CHECK (pn_led_get_lit (led));
    advance_ms (249);
    PN_CHECK (pn_led_get_lit (led));
    advance_ms (1);
    PN_CHECK_FALSE (pn_led_get_lit (led));
    PN_CHECK_CMPINT (pn_manual_clock_timers (), ==, 0);

    /* The hold time counts from the last message, not from the first. */
    send_led (node, 1.0);
    advance_ms (200);
    send_led (node, 1.0);
    PN_CHECK_CMPINT (pn_manual_clock_timers (), ==, 1);
    advance_ms (249);
    PN_CHECK (pn_led_get_lit (led));
    advance_ms (1);
    PN_CHECK_FALSE (pn_led_get_lit (led));

    /* A node that goes away while lit takes its timer along. */
    send_led (node, 1.0);
    g_object_unref (node);
    PN_CHECK_CMPINT (pn_manual_clock_timers (), ==, 0);
}

static void
test_blink_rate (void)
{
    static const struct
    {
        PnLedMode mode;
        gint      half_ms;           /* time lit, and time dark */
    } cases[] = {
        { PN_LED_MODE_BLINK_SLOW, 500 },
        { PN_LED_MODE_BLINK_FAST, 125 },
    };
    guint i, k;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        PnNode *node = PN_NODE (pn_led_new ());
        PnLed  *led  = PN_LED (node);

        g_object_set (node, "mode", cases[i].mode, NULL);
        send_led (node, 1.0);

        /* Look just before and at every change, over 3 full periods. */
        for (k = 0; k < 6; k++)
        {
            gboolean lit = (k % 2 == 0);

            PN_CHECK_CMPINT (pn_led_get_lit (led), ==, lit);
            advance_ms (cases[i].half_ms - 1);
            PN_CHECK_CMPINT (pn_led_get_lit (led), ==, lit);
            advance_ms (1);
        }

        /* The same value again does not disturb the rhythm. */
        advance_ms (cases[i].half_ms - 1);
        send_led (node, 1.0);
        PN_CHECK (pn_led_get_lit (led));
        advance_ms (1);
        PN_CHECK_FALSE (pn_led_get_lit (led));

        /* Off stays off. */
        send_led (node, 0.0);
        PN_CHECK_CMPINT (pn_manual_clock_timers (), ==, 0);
        advance_ms (cases[i].half_ms);
        PN_CHECK_FALSE (pn_led_get_lit (led));

        /* So does a lamp whose mode changes while it blinks. */
        send_led (node, 1.0);
        g_object_set (node, "mode", PN_LED_MODE_FLASH, NULL);
        PN_CHECK_CMPINT (pn_manual_clock_timers (), ==, 0);
        PN_CHECK_FALSE (pn_led_get_lit (led));

        g_object_unref (node);
    }
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-led");
    pn_manual_clock_install ();
    pn_test_add ("is_a_sink",                 test_is_a_sink);
    pn_test_add ("hold_ms_floor_default",     test_hold_ms_floor_and_default);
    pn_test_add ("color_round_trips",         test_color_round_trips);
    pn_test_add ("mode_default_round_trip",   test_mode_default_and_round_trip);
    pn_test_add ("steady_is_still_a_sink",    test_steady_is_still_a_sink);
    pn_test_add ("blink_modes_are_sinks",     test_blink_modes_are_still_sinks);
    pn_test_add ("steady_numeric_string",     test_steady_reads_numeric_string);
    pn_test_add ("flash_goes_out",            test_flash_goes_out);
    pn_test_add ("blink_rate",                test_blink_rate);
    return pn_test_run ();
}
