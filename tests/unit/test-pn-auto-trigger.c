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

/* Unit tests for the PnAutoTrigger synchronous test seam.  A tiny
 * test-only subclass whose trigger() emits a canned message lets us
 * verify, without touching any real IO node, that:
 *   - "autostart" = FALSE yields a quiescent instance (no worker thread);
 *   - pn_auto_trigger_run_once_sync() runs trigger() once on the calling
 *     thread and delivers the message synchronously via "message";
 *   - period clamping still holds.
 * No filesystem, network, or GUI. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-auto-trigger.h"
#include "pn-node.h"

/* ---- test-only PnAutoTrigger subclass ---- */

#define TEST_TYPE_TRIGGER (test_trigger_get_type ())
G_DECLARE_FINAL_TYPE (TestTrigger, test_trigger, TEST, TRIGGER, PnAutoTrigger)

struct _TestTrigger
{
    PnAutoTrigger parent_instance;
    guint         trigger_calls;
    gboolean      block;        /* until cancelled, emitting nothing */
};

G_DEFINE_TYPE (TestTrigger, test_trigger, PN_TYPE_AUTO_TRIGGER)

/* Outlive the node that counts in them. */
static gint blocked_triggers;
static gint cancelled_triggers;

static void
test_trigger_trigger (PnAutoTrigger *trigger)
{
    TestTrigger *self = TEST_TRIGGER (trigger);
    PnMessage   *msg;

    if (self->block)
    {
        GCancellable *cancellable = pn_auto_trigger_get_cancellable (trigger);

        g_atomic_int_inc (&blocked_triggers);
        while (!g_cancellable_is_cancelled (cancellable))
            g_usleep (1000);
        g_atomic_int_inc (&cancelled_triggers);
        return;
    }

    msg = pn_message_new (PN_NODE (self), NULL);
    g_atomic_int_inc (&self->trigger_calls);
    pn_message_set_double (msg, "value", 42.0);
    pn_message_set_string (msg, "output", "tick");

    /* Real IO subclasses discover failures on the worker thread and
     * report them through this helper, which marshals to the main
     * thread (or appends synchronously under run_once_sync). */
    pn_auto_trigger_log_on_main (trigger, PN_LOG_LEVEL_WARNING,
                                 "tick %u", self->trigger_calls);

    pn_auto_trigger_emit_on_main (trigger, msg);   /* transfer */
}

static void
test_trigger_class_init (TestTriggerClass *klass)
{
    PN_AUTO_TRIGGER_CLASS (klass)->trigger = test_trigger_trigger;
}

static void
test_trigger_init (TestTrigger *self)
{
    self->trigger_calls = 0;
}

/* ---- emission capture ---- */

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

/* ---- tests ---- */

static void
test_run_once_sync_emits (void)
{
    Capture      cap  = { 0 };
    TestTrigger *node = g_object_new (TEST_TYPE_TRIGGER,
                                      "autostart", FALSE, NULL);

    g_signal_connect (node, "message", G_CALLBACK (on_emit), &cap);

    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));

    /* trigger() ran exactly once and its message arrived synchronously,
     * before run_once_sync returned — no main loop was spun. */
    PN_CHECK_CMPINT (node->trigger_calls, ==, 1);
    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 42.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "output"), ==, "tick");

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_run_once_sync_repeats (void)
{
    Capture      cap  = { 0 };
    TestTrigger *node = g_object_new (TEST_TYPE_TRIGGER,
                                      "autostart", FALSE, NULL);

    g_signal_connect (node, "message", G_CALLBACK (on_emit), &cap);

    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));

    PN_CHECK_CMPINT (node->trigger_calls, ==, 3);
    PN_CHECK_CMPINT (cap.count, ==, 3);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_log_on_main_sync (void)
{
    TestTrigger *node = g_object_new (TEST_TYPE_TRIGGER,
                                      "autostart", FALSE, NULL);
    GPtrArray   *log;

    /* Under run_once_sync the helper appends straight away on the
     * calling thread, so the entry is visible without spinning a main
     * loop. */
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));

    log = pn_node_get_log (PN_NODE (node));
    PN_CHECK_CMPINT (log->len, ==, 2);
    {
        const PnLogEntry *e0 = g_ptr_array_index (log, 0);
        const PnLogEntry *e1 = g_ptr_array_index (log, 1);

        PN_CHECK_CMPINT (pn_log_entry_get_level (e0), ==,
                         PN_LOG_LEVEL_WARNING);
        PN_CHECK_CMPSTR (pn_log_entry_get_message (e0), ==, "tick 1");
        PN_CHECK_CMPSTR (pn_log_entry_get_message (e1), ==, "tick 2");
    }

    g_object_unref (node);
}

static void
test_autostart_false_is_quiescent (void)
{
    Capture      cap       = { 0 };
    gboolean     autostart = TRUE;
    TestTrigger *node      = g_object_new (TEST_TYPE_TRIGGER,
                                           "autostart", FALSE, NULL);

    g_signal_connect (node, "message", G_CALLBACK (on_emit), &cap);

    g_object_get (node, "autostart", &autostart, NULL);
    PN_CHECK_FALSE (autostart);

    /* With no worker thread, nothing fires on its own.  Drain any
     * pending main-context sources to catch a stray emission; the
     * worker (were it running) would not fire within this window
     * anyway, so this guards against an accidental construct-time or
     * one-shot emission rather than the full periodic schedule. */
    g_usleep (20 * 1000);
    while (g_main_context_iteration (NULL, FALSE))
        ;

    PN_CHECK_CMPINT (node->trigger_calls, ==, 0);
    PN_CHECK_CMPINT (cap.count, ==, 0);

    g_clear_object (&cap.last);
    g_object_unref (node);
}

static void
test_period_clamping (void)
{
    PnAutoTrigger *node = g_object_new (TEST_TYPE_TRIGGER,
                                        "autostart", FALSE, NULL);

    pn_auto_trigger_set_period (node, 0);
    PN_CHECK_CMPINT (pn_auto_trigger_get_period (node), ==, 1);     /* min */

    pn_auto_trigger_set_period (node, 999999);
    PN_CHECK_CMPINT (pn_auto_trigger_get_period (node), ==, 3600);  /* max */

    pn_auto_trigger_set_period (node, 42);
    PN_CHECK_CMPINT (pn_auto_trigger_get_period (node), ==, 42);

    g_object_unref (node);
}

/* Disposing of a node joins its worker, so a trigger in long work has to
 * hear of it. */
static void
test_dispose_cancels (void)
{
    TestTrigger *node = g_object_new (TEST_TYPE_TRIGGER, NULL);
    guint        i;

    node->block = TRUE;
    pn_auto_trigger_kick (PN_AUTO_TRIGGER (node));
    for (i = 0; i < 5000 && g_atomic_int_get (&blocked_triggers) == 0; i++)
        g_usleep (1000);

    PN_CHECK_CMPINT (g_atomic_int_get (&blocked_triggers), ==, 1);
    PN_CHECK_CMPINT (g_atomic_int_get (&cancelled_triggers), ==, 0);
    g_object_unref (node);
    PN_CHECK_CMPINT (g_atomic_int_get (&cancelled_triggers), ==, 1);
}

/* Not periodic: a kick triggers, the passing of the period does not. */
static void
test_not_periodic (void)
{
    TestTrigger *node = g_object_new (TEST_TYPE_TRIGGER, NULL);
    guint        i;

    pn_auto_trigger_set_period   (PN_AUTO_TRIGGER (node), 1);
    pn_auto_trigger_set_periodic (PN_AUTO_TRIGGER (node), FALSE);
    g_usleep (1300 * 1000);
    PN_CHECK_CMPINT (g_atomic_int_get (&node->trigger_calls), ==, 0);

    pn_auto_trigger_kick (PN_AUTO_TRIGGER (node));
    for (i = 0; i < 3000 && g_atomic_int_get (&node->trigger_calls) < 1; i++)
        g_usleep (1000);
    PN_CHECK_CMPINT (g_atomic_int_get (&node->trigger_calls), ==, 1);

    /* Periodic again. */
    pn_auto_trigger_set_periodic (PN_AUTO_TRIGGER (node), TRUE);
    for (i = 0; i < 3000 && g_atomic_int_get (&node->trigger_calls) < 2; i++)
        g_usleep (1000);
    PN_CHECK (g_atomic_int_get (&node->trigger_calls) >= 2);

    while (g_main_context_iteration (NULL, FALSE))
        ;
    g_object_unref (node);
}

/* Runs on whichever thread delivers the message. */
static void
on_emit_note_thread (PnNode *node, PnMessage *message, gpointer user_data)
{
    (void) node;
    (void) message;
    g_atomic_pointer_set ((GThread **) user_data, g_thread_self ());
}

/* While no thread runs the main loop (a worksheet still loading, or closing)
 * the worker must leave its messages for the main thread, not deliver them
 * itself: it would then also drop the reference that goes with a message,
 * and if that was the last one, dispose would join the thread it runs on. */
static void
test_worker_leaves_delivery_to_main (void)
{
    GThread     *delivered_on = NULL;
    TestTrigger *node = g_object_new (TEST_TYPE_TRIGGER, NULL);
    gpointer     weak = node;
    guint        i;

    g_object_add_weak_pointer (G_OBJECT (node), &weak);
    pn_auto_trigger_set_periodic (PN_AUTO_TRIGGER (node), FALSE);
    g_signal_connect (node, "message",
                      G_CALLBACK (on_emit_note_thread), &delivered_on);

    pn_auto_trigger_kick (PN_AUTO_TRIGGER (node));
    for (i = 0; i < 3000 && g_atomic_int_get (&node->trigger_calls) < 1; i++)
        g_usleep (1000);
    PN_CHECK_CMPINT (g_atomic_int_get (&node->trigger_calls), ==, 1);

    /* Time enough for the worker to deliver, if it wrongly does. */
    g_usleep (50 * 1000);
    PN_CHECK (g_atomic_pointer_get (&delivered_on) == NULL);

    /* The waiting message keeps the node; the main thread lets it go. */
    g_object_unref (node);
    PN_CHECK (weak != NULL);
    while (g_main_context_iteration (NULL, FALSE))
        ;
    PN_CHECK (g_atomic_pointer_get (&delivered_on) == g_thread_self ());
    PN_CHECK (weak == NULL);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-auto-trigger");
    pn_test_add ("run_once_sync_emits",   test_run_once_sync_emits);
    pn_test_add ("run_once_sync_repeats", test_run_once_sync_repeats);
    pn_test_add ("log_on_main_sync",      test_log_on_main_sync);
    pn_test_add ("autostart_quiescent",   test_autostart_false_is_quiescent);
    pn_test_add ("period_clamping",       test_period_clamping);
    pn_test_add ("dispose_cancels",       test_dispose_cancels);
    pn_test_add ("not_periodic",          test_not_periodic);
    pn_test_add ("worker_leaves_delivery_to_main",
                 test_worker_leaves_delivery_to_main);
    return pn_test_run ();
}
