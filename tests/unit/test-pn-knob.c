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

/* Unit tests for PnKnob: a rotary value source.  pn_knob_set_value()
 * clamps to [min, max] and updates the value silently; pn_knob_scroll()
 * moves the value by a fixed fraction of the range per detent and emits
 * a message carrying the new data.value.  Scrolling against an end stop
 * (or across a zero-width range) emits nothing.  pn_knob_turn_to() is
 * the programmatic twin of a turn (D-Bus SetControlValue): it clamps and
 * emits on every call, even when the value does not move.  A number on
 * the input turns the knob and is sent on, unless it stands there. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-knob.h"

/* Without a "step", one scroll detent moves the value by
 * (max - min) / 24. */
#define KNOB_TICKS  24.0

typedef struct
{
    guint      count;
    PnMessage *last;
} Capture;

static void
on_emit (PnNode *node, PnMessage *message, gpointer user_data)
{
    Capture *cap = user_data;

    (void) node;
    cap->count++;
    g_clear_object (&cap->last);
    cap->last = g_object_ref (message);
}

static PnKnob *
make_node (Capture *cap)
{
    PnKnob *node = pn_knob_new ();

    cap->count = 0;
    cap->last  = NULL;
    g_signal_connect (node, "message", G_CALLBACK (on_emit), cap);
    return node;
}

static void
test_set_value_clamps_without_emitting (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);     /* default range [0, 1] */

    pn_knob_set_value (node, 2.0);       /* above max -> clamps to 1 */
    PN_CHECK_NEAR (pn_knob_get_value (node), 1.0, 1e-9);

    pn_knob_set_value (node, -3.0);      /* below min -> clamps to 0 */
    PN_CHECK_NEAR (pn_knob_get_value (node), 0.0, 1e-9);

    /* set_value is the programmatic path and never emits; only a user
     * scroll does. */
    PN_CHECK_CMPINT (cap.count, ==, 0);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_scroll_steps_and_emits (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);     /* default range [0, 1], value 0 */

    /* Wheel up (dy < 0) raises the value by one detent and emits the
     * new value. */
    pn_knob_scroll (node, -1.0);
    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_knob_get_value (node),         1.0 / KNOB_TICKS, 1e-9);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"),  1.0 / KNOB_TICKS, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_scroll_at_end_stop_is_silent (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    /* A single big notch saturates the value at max (a full range of
     * travel), emitting once. */
    pn_knob_scroll (node, -KNOB_TICKS);
    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 1.0, 1e-9);

    /* Already parked at the end stop: another up-scroll changes nothing
     * and emits nothing. */
    pn_knob_scroll (node, -1.0);
    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 1.0, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_announces_value_once_on_startup (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);     /* default range [0, 1], value 0 */

    /* A knob announces its current position once shortly after it is
     * constructed, so a freshly-loaded worksheet lets downstream nodes
     * learn the knob's state without a manual turn.  The announce is a
     * one-shot main-loop idle scheduled at construction; set_value is
     * silent, so nothing has fired yet. */
    pn_knob_set_value (node, 0.5);
    PN_CHECK_CMPINT (cap.count, ==, 0);

    /* Pump the default context until the idle fires. */
    while (cap.count == 0 && g_main_context_iteration (NULL, TRUE))
        ;

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 0.5, 1e-9);

    /* One-shot: no recurring emit like a periodic data source would. */
    while (g_main_context_iteration (NULL, FALSE))
        ;
    PN_CHECK_CMPINT (cap.count, ==, 1);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_zero_width_range_does_not_rotate (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    g_object_set (node, "min", 5.0, "max", 5.0, NULL);
    pn_knob_scroll (node, -1.0);

    PN_CHECK_CMPINT (cap.count, ==, 0);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 5.0, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
on_notify_value (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
    (void) obj;
    (void) pspec;
    (*(guint *) user_data)++;
}

static void
test_turn_to_clamps_and_always_emits (void)
{
    Capture cap;
    guint   notifies = 0;
    PnKnob *node = make_node (&cap);     /* default range [0, 1], value 0 */

    g_signal_connect (node, "notify::value",
                      G_CALLBACK (on_notify_value), &notifies);

    pn_knob_turn_to (node, 0.25);
    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_CMPINT (notifies,  ==, 1);
    PN_CHECK_NEAR   (pn_knob_get_value (node),        0.25, 1e-9);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 0.25, 1e-9);

    /* Out of range clamps to max, and the message carries the clamp. */
    pn_knob_turn_to (node, 7.0);
    PN_CHECK_CMPINT (cap.count, ==, 2);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 1.0, 1e-9);

    /* Same value again: no notify (nothing moved) but still one
     * message -- unlike the wheel at an end stop. */
    pn_knob_turn_to (node, 1.0);
    PN_CHECK_CMPINT (cap.count, ==, 3);
    PN_CHECK_CMPINT (notifies,  ==, 2);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 1.0, 1e-9);

    /* The silent setter stays silent beside it. */
    pn_knob_set_value (node, 0.5);
    PN_CHECK_CMPINT (cap.count, ==, 3);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_step_sets_the_notch (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    g_object_set (node, "min", 5.0, "max", 30.0, "step", 0.5, NULL);
    PN_CHECK_NEAR (pn_knob_get_value (node), 5.0, 1e-9);

    pn_knob_scroll (node, -1.0);
    PN_CHECK_NEAR (pn_knob_get_value (node),        5.5, 1e-9);
    PN_CHECK_NEAR (pn_test_num (cap.last, "value"), 5.5, 1e-9);
    pn_knob_scroll (node, -3.0);
    PN_CHECK_NEAR (pn_knob_get_value (node),        7.0, 1e-9);
    pn_knob_scroll (node, 1.0);
    PN_CHECK_NEAR (pn_knob_get_value (node),        6.5, 1e-9);
    PN_CHECK_CMPINT (cap.count, ==, 3);

    /* Setting the step moves nothing and sends nothing. */
    g_object_set (node, "step", 4.0, NULL);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 6.5, 1e-9);
    PN_CHECK_CMPINT (cap.count, ==, 3);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_step_brings_back_to_the_grid (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    g_object_set (node, "min", 5.0, "max", 10.0, "step", 2.0, NULL);

    pn_knob_set_value (node, 7.3);
    pn_knob_scroll (node, -1.0);
    PN_CHECK_NEAR (pn_knob_get_value (node), 9.0, 1e-9);

    pn_knob_set_value (node, 7.3);
    pn_knob_scroll (node, 1.0);
    PN_CHECK_NEAR (pn_knob_get_value (node), 7.0, 1e-9);

    /* The end of the range is reached even when it is off the grid. */
    pn_knob_scroll (node, -2.0);
    PN_CHECK_NEAR (pn_knob_get_value (node), 10.0, 1e-9);
    cap.count = 0;
    pn_knob_scroll (node, -1.0);
    PN_CHECK_CMPINT (cap.count, ==, 0);
    pn_knob_scroll (node, 1.0);
    PN_CHECK_NEAR (pn_knob_get_value (node), 9.0, 1e-9);

    /* The step is for the wheel only. */
    pn_knob_turn_to (node, 6.1);
    PN_CHECK_NEAR (pn_knob_get_value (node), 6.1, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_step_leaves_no_rounding_errors (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);
    gint    i;

    g_object_set (node, "min", -0.3, "max", 1.0, "step", 0.1, NULL);
    pn_knob_set_value (node, -0.3);

    for (i = 0; i < 3; i++)
        pn_knob_scroll (node, -1.0);
    PN_CHECK (pn_knob_get_value (node) == 0.0);
    for (i = 0; i < 3; i++)
        pn_knob_scroll (node, -1.0);
    PN_CHECK (pn_knob_get_value (node) == 0.3);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_step_on_inverted_range (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    g_object_set (node, "min", 10.0, "max", 0.0, "step", 3.0, NULL);
    pn_knob_set_value (node, 10.0);

    /* Wheel up goes toward max here too. */
    pn_knob_scroll (node, -1.0);
    PN_CHECK_NEAR (pn_knob_get_value (node), 7.0, 1e-9);
    pn_knob_scroll (node, 1.0);
    PN_CHECK_NEAR (pn_knob_get_value (node), 10.0, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_step_adds_up_fractions (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    g_object_set (node, "max", 10.0, "step", 1.0, NULL);

    pn_knob_scroll (node, -0.5);
    PN_CHECK_CMPINT (cap.count, ==, 0);
    pn_knob_scroll (node, -0.5);
    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 1.0, 1e-9);

    /* Turning back drops the fraction. */
    pn_knob_scroll (node, -0.75);
    pn_knob_scroll (node, 1.0);
    PN_CHECK_CMPINT (cap.count, ==, 2);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 0.0, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
check_text (PnKnob *node, const gchar *expected)
{
    gchar *text = pn_knob_dup_value_text (node);

    PN_CHECK_CMPSTR (text, ==, pn_test_localized (expected));
    g_free (text);
}

static void
test_value_text_has_unit (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);
    gchar  *unit = NULL;

    g_object_get (node, "unit", &unit, NULL);
    PN_CHECK_CMPSTR (unit, ==, "");
    g_free (unit);

    g_object_set (node, "max", 30.0, "value", 21.25, NULL);
    check_text (node, "21.25");

    g_object_set (node, "unit", "°C", NULL);
    check_text (node, "21.25 °C");

    /* As many decimals as the step has, or the minimum if that has more. */
    g_object_set (node, "step", 0.5, "value", 21.0, NULL);
    check_text (node, "21.0 °C");
    g_object_set (node, "step", 1.0, NULL);
    check_text (node, "21 °C");
    g_object_set (node, "min", 0.25, "value", 21.25, NULL);
    check_text (node, "21.25 °C");

    g_object_set (node, "unit", NULL, NULL);
    check_text (node, "21.25");

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static PnMessage *
number_message (gdouble value)
{
    PnMessage *msg = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", value);
    return msg;
}

static void
test_input_turns_and_sends_on (void)
{
    Capture    cap;
    PnKnob    *node = make_node (&cap);
    PnMessage *msg;

    PN_CHECK (pn_node_get_has_input (PN_NODE (node)));
    g_object_set (node, "min", 5.0, "max", 30.0, "step", 0.5, NULL);

    msg = number_message (21.3);
    pn_message_set_string (msg, "output", "from the device");
    pn_node_receive_message (PN_NODE (node), msg);
    g_object_unref (msg);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_knob_get_value (node),        21.3, 1e-9);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 21.3, 1e-9);
    /* The knob's own message, not the one that came in. */
    PN_CHECK (pn_message_get_member (cap.last, "output") == NULL);

    /* It stands there already. */
    msg = number_message (21.3);
    pn_node_receive_message (PN_NODE (node), msg);
    g_object_unref (msg);
    PN_CHECK_CMPINT (cap.count, ==, 1);

    /* Out of range: the end stop, sent once. */
    msg = number_message (99.0);
    pn_node_receive_message (PN_NODE (node), msg);
    pn_node_receive_message (PN_NODE (node), msg);
    g_object_unref (msg);
    PN_CHECK_CMPINT (cap.count, ==, 2);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 30.0, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_input_needs_a_number (void)
{
    Capture    cap;
    PnKnob    *node = make_node (&cap);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    pn_node_receive_message (PN_NODE (node), msg);
    pn_message_set_string (msg, "value", "warm");
    pn_node_receive_message (PN_NODE (node), msg);
    PN_CHECK_CMPINT (cap.count, ==, 0);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 0.0, 1e-9);

    pn_message_set_string (msg, "value", "0.75");
    pn_node_receive_message (PN_NODE (node), msg);
    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 0.75, 1e-9);

    g_object_unref (msg);
    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
wait_turning_over (PnKnob *node)
{
    while (pn_knob_is_turning (node))
        g_main_context_iteration (NULL, TRUE);
}

/* A device that takes whole degrees only and reports what it was set to. */
static void
on_emit_answer_rounded (PnNode *node, PnMessage *message, gpointer user_data)
{
    PnMessage *answer =
            number_message (floor (pn_test_num (message, "value")));

    (*(guint *) user_data)++;
    pn_node_receive_message (node, answer);
    g_object_unref (answer);
}

static void
test_ring_settles (void)
{
    PnKnob *node = pn_knob_new ();
    guint   sent = 0;

    g_object_set (node, "max", 10.0, "step", 0.5, NULL);
    pn_knob_set_value (node, 4.0);
    g_signal_connect (node, "message",
                      G_CALLBACK (on_emit_answer_rounded), &sent);

    /* 4.5 is answered with 4, which the knob takes and sends once the
     * hand is off it; the answer to that changes nothing. */
    g_main_context_iteration (NULL, FALSE);   /* the startup announce */
    sent = 0;
    pn_knob_scroll (node, -1.0);
    PN_CHECK_CMPINT (sent, ==, 1);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 4.5, 1e-9);
    wait_turning_over (node);
    PN_CHECK_CMPINT (sent, ==, 2);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 4.0, 1e-9);

    g_object_unref (node);
}

static void
test_drag_turns (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    g_object_set (node, "min", 10.0, "max", 30.0, "value", 20.0, NULL);

    /* Not without a begin. */
    pn_knob_drag (node, 0.5);
    PN_CHECK_CMPINT (cap.count, ==, 0);

    pn_knob_drag_begin (node);
    PN_CHECK (pn_knob_is_turning (node));
    pn_knob_drag (node, 0.0);
    PN_CHECK_CMPINT (cap.count, ==, 0);

    /* The travel is from the start of the drag, not from the last move. */
    pn_knob_drag (node, 0.1);
    pn_knob_drag (node, 0.2);
    PN_CHECK_CMPINT (cap.count, ==, 2);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 24.0, 1e-9);

    /* Past the end stop, and back by the same way. */
    pn_knob_drag (node, 3.0);
    pn_knob_drag (node, 4.0);
    PN_CHECK_CMPINT (cap.count, ==, 3);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 30.0, 1e-9);
    pn_knob_drag (node, -0.25);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 15.0, 1e-9);

    pn_knob_drag_end (node);
    pn_knob_drag (node, 0.5);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 15.0, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_drag_lands_on_steps (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    g_object_set (node, "min", 0.0, "max", 10.0, "step", 3.0, NULL);

    pn_knob_drag_begin (node);
    pn_knob_drag (node, 0.1);
    PN_CHECK_CMPINT (cap.count, ==, 0);
    pn_knob_drag (node, 0.2);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 3.0, 1e-9);
    pn_knob_drag (node, 0.95);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 9.0, 1e-9);
    /* The end of the range, though off the grid. */
    pn_knob_drag (node, 1.1);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 10.0, 1e-9);
    pn_knob_drag_end (node);

    /* Up is toward max on an inverted range too. */
    g_object_set (node, "min", 10.0, "max", 0.0, "value", 10.0, NULL);
    pn_knob_drag_begin (node);
    pn_knob_drag (node, 0.3);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 7.0, 1e-9);
    pn_knob_drag_end (node);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
deliver_number (PnKnob *node, gdouble value)
{
    PnMessage *msg = number_message (value);

    pn_node_receive_message (PN_NODE (node), msg);
    g_object_unref (msg);
}

static void
test_input_waits_while_turning (void)
{
    Capture cap;
    PnKnob *node = make_node (&cap);

    g_object_set (node, "max", 10.0, "step", 1.0, NULL);
    pn_knob_drag_begin (node);
    pn_knob_drag (node, 0.1);
    pn_knob_drag (node, 0.2);
    pn_knob_drag (node, 0.3);
    pn_knob_drag_end (node);
    cap.count = 0;

    /* The late reports about the way there do not turn it back. */
    deliver_number (node, 1.0);
    deliver_number (node, 2.0);
    deliver_number (node, 3.0);
    PN_CHECK_NEAR (pn_knob_get_value (node), 3.0, 1e-9);
    wait_turning_over (node);
    PN_CHECK_NEAR (pn_knob_get_value (node), 3.0, 1e-9);

    /* The startup announce came in the meantime, nothing else. */
    PN_CHECK_CMPINT (cap.count, ==, 1);

    /* Now it follows at once. */
    deliver_number (node, 6.0);
    PN_CHECK_CMPINT (cap.count, ==, 2);
    PN_CHECK_NEAR   (pn_knob_get_value (node), 6.0, 1e-9);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-knob");
    pn_test_add ("set_value_clamps",       test_set_value_clamps_without_emitting);
    pn_test_add ("scroll_steps_emits",     test_scroll_steps_and_emits);
    pn_test_add ("scroll_end_stop_silent", test_scroll_at_end_stop_is_silent);
    pn_test_add ("startup_announce",       test_announces_value_once_on_startup);
    pn_test_add ("zero_width_no_rotate",   test_zero_width_range_does_not_rotate);
    pn_test_add ("turn_to_always_emits",   test_turn_to_clamps_and_always_emits);
    pn_test_add ("step_sets_notch",        test_step_sets_the_notch);
    pn_test_add ("step_back_to_grid",      test_step_brings_back_to_the_grid);
    pn_test_add ("step_no_rounding",       test_step_leaves_no_rounding_errors);
    pn_test_add ("step_inverted_range",    test_step_on_inverted_range);
    pn_test_add ("step_adds_fractions",    test_step_adds_up_fractions);
    pn_test_add ("value_text_unit",        test_value_text_has_unit);
    pn_test_add ("input_turns",            test_input_turns_and_sends_on);
    pn_test_add ("input_needs_number",     test_input_needs_a_number);
    pn_test_add ("ring_settles",           test_ring_settles);
    pn_test_add ("drag_turns",             test_drag_turns);
    pn_test_add ("drag_lands_on_steps",    test_drag_lands_on_steps);
    pn_test_add ("input_waits_turning",    test_input_waits_while_turning);
    return pn_test_run ();
}
