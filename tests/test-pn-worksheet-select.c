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

/* Test for selecting nodes on the worksheet with the mouse.
 *
 * The worksheet is a real widget, but it is never shown and the clicks
 * are made-up events handed straight to it: no window appears and the
 * user's pointer does not move.  GTK still needs a display to start, so
 * the test is skipped without one.
 *
 * Pinned here: Shift and Ctrl click add a node to the selection or remove
 * it, a plain click keeps its meaning, a node just added drags the group
 * with it, and a click with a modifier works no control of the node and
 * opens no dialog. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <gtk/gtk.h>

#include "unit/pntest.h"
#include "pn-counter.h"
#include "pn-flow.h"
#include "pn-node.h"
#include "pn-switch.h"
#include "pn-worksheet.h"

/* Exit status that tells automake the test was skipped. */
#define EXIT_SKIPPED 77

typedef struct
{
    GtkWidget *sheet;
    PnNode    *a;
    PnNode    *b;
    PnNode    *sw;
    guint      n_changed;   /* "selection-changed" signals seen */
} Fixture;

static void
on_selection_changed (PnWorksheet *sheet, gpointer user_data)
{
    (void) sheet;
    ((Fixture *) user_data)->n_changed++;
}

static PnNode *
add_node (Fixture *f, PnNode *node, double x, double y)
{
    const PnPoint at = { x, y };

    pn_node_set_position (node, &at);
    pn_node_set_worksheet (node,
            pn_worksheet_get_sheet_name (PN_WORKSHEET (f->sheet)));
    pn_node_store_add (pn_worksheet_get_nodes (PN_WORKSHEET (f->sheet)), node);
    g_object_unref (node);   /* the store holds it */
    return node;
}

static void
setup (Fixture *f)
{
    f->sheet = g_object_ref_sink (pn_worksheet_new ());
    f->a     = add_node (f, PN_NODE (pn_counter_new ()), 100.0, 100.0);
    f->b     = add_node (f, PN_NODE (pn_counter_new ()), 100.0, 300.0);
    f->sw    = add_node (f, PN_NODE (pn_switch_new ()),  100.0, 500.0);
    f->n_changed = 0;
    g_signal_connect (f->sheet, "selection-changed",
                      G_CALLBACK (on_selection_changed), f);
}

static void
teardown (Fixture *f)
{
    gtk_widget_destroy (f->sheet);
    g_object_unref (f->sheet);
}

static void
send_button (Fixture *f, GdkEventType type, double x, double y, guint state)
{
    GdkEvent *event   = gdk_event_new (type);
    gboolean  handled = FALSE;

    event->button.button = GDK_BUTTON_PRIMARY;
    event->button.x      = x;
    event->button.y      = y;
    event->button.state  = state;
    g_signal_emit_by_name (f->sheet,
                           type == GDK_BUTTON_RELEASE ? "button-release-event"
                                                      : "button-press-event",
                           event, &handled);
    gdk_event_free (event);
}

static void
send_motion (Fixture *f, double x, double y, guint state)
{
    GdkEvent *event   = gdk_event_new (GDK_MOTION_NOTIFY);
    gboolean  handled = FALSE;

    event->motion.x     = x;
    event->motion.y     = y;
    event->motion.state = state | GDK_BUTTON1_MASK;
    g_signal_emit_by_name (f->sheet, "motion-notify-event", event, &handled);
    gdk_event_free (event);
}

/* The middle of a node's header, away from its ports. */
static void
middle_of (PnNode *node, double *x, double *y)
{
    const PnPoint *p = pn_node_get_position (node);
    double         w, h;

    pn_node_get_size (node, &w, &h);
    *x = p->x + w / 2.0;
    *y = p->y + pn_node_get_header_height (node) / 2.0;
}

static void
click (Fixture *f, PnNode *node, guint state)
{
    double x, y;

    middle_of (node, &x, &y);
    send_button (f, GDK_BUTTON_PRESS,   x, y, state);
    send_button (f, GDK_BUTTON_RELEASE, x, y, state | GDK_BUTTON1_MASK);
}

static gboolean
is_selected (Fixture *f, PnNode *node)
{
    gchar  **uuids = pn_worksheet_get_selection_uuids (PN_WORKSHEET (f->sheet));
    gboolean found = g_strv_contains ((const gchar *const *) uuids,
                                      pn_node_get_uuid (node));

    g_strfreev (uuids);
    return found;
}

static void
check_toggles (guint modifier)
{
    Fixture f;

    setup (&f);

    click (&f, f.a, modifier);              /* from an empty selection */
    PN_CHECK (is_selected (&f, f.a));
    click (&f, f.b, modifier);
    PN_CHECK (is_selected (&f, f.a));
    PN_CHECK (is_selected (&f, f.b));
    PN_CHECK_CMPINT (f.n_changed, ==, 2);

    click (&f, f.a, modifier);
    PN_CHECK_FALSE (is_selected (&f, f.a));
    PN_CHECK (is_selected (&f, f.b));
    PN_CHECK_CMPINT (f.n_changed, ==, 3);

    click (&f, f.b, modifier);
    PN_CHECK_FALSE (pn_worksheet_has_selection (PN_WORKSHEET (f.sheet)));

    teardown (&f);
}

static void
test_ctrl_click (void)
{
    check_toggles (GDK_CONTROL_MASK);
}

static void
test_shift_click (void)
{
    check_toggles (GDK_SHIFT_MASK);
}

static void
test_plain_click (void)
{
    Fixture f;

    setup (&f);

    click (&f, f.a, 0);
    click (&f, f.b, 0);
    PN_CHECK_FALSE (is_selected (&f, f.a));
    PN_CHECK (is_selected (&f, f.b));

    /* Lock keys are no modifiers here. */
    click (&f, f.a, GDK_LOCK_MASK | GDK_MOD2_MASK);
    PN_CHECK (is_selected (&f, f.a));
    PN_CHECK_FALSE (is_selected (&f, f.b));

    /* On one of a group: the group stays. */
    click (&f, f.b, GDK_CONTROL_MASK);
    click (&f, f.a, 0);
    PN_CHECK (is_selected (&f, f.a));
    PN_CHECK (is_selected (&f, f.b));

    teardown (&f);
}

static void
test_drag (void)
{
    Fixture f;
    double  x, y;

    setup (&f);
    click (&f, f.a, 0);

    /* Added and dragged on in one go: both nodes move. */
    middle_of (f.b, &x, &y);
    send_button (&f, GDK_BUTTON_PRESS, x, y, GDK_CONTROL_MASK);
    send_motion (&f, x + 200.0, y, GDK_CONTROL_MASK);
    send_button (&f, GDK_BUTTON_RELEASE, x + 200.0, y, GDK_CONTROL_MASK);
    PN_CHECK_NEAR (pn_node_get_position (f.a)->x, 300.0, 0.01);
    PN_CHECK_NEAR (pn_node_get_position (f.b)->x, 300.0, 0.01);

    /* Removed: nothing moves. */
    middle_of (f.b, &x, &y);
    send_button (&f, GDK_BUTTON_PRESS, x, y, GDK_CONTROL_MASK);
    send_motion (&f, x + 200.0, y, GDK_CONTROL_MASK);
    send_button (&f, GDK_BUTTON_RELEASE, x + 200.0, y, GDK_CONTROL_MASK);
    PN_CHECK_NEAR (pn_node_get_position (f.a)->x, 300.0, 0.01);
    PN_CHECK_NEAR (pn_node_get_position (f.b)->x, 300.0, 0.01);
    PN_CHECK_FALSE (is_selected (&f, f.b));

    teardown (&f);
}

/* A point on the slider of a switch, found by asking the switch. */
static gboolean
find_slider (PnNode *node, double *x, double *y)
{
    const PnPoint *p = pn_node_get_position (node);
    double         w, h;

    pn_node_get_size (node, &w, &h);
    *y = p->y + pn_node_get_header_height (node) / 2.0;
    for (*x = p->x; *x < p->x + w; *x += 1.0)
        if (pn_switch_hit_slider (PN_SWITCH (node), *x, *y))
        {
            *x += 5.0;
            return pn_switch_hit_slider (PN_SWITCH (node), *x, *y);
        }
    return FALSE;
}

static void
test_controls_untouched (void)
{
    Fixture  f;
    double   x, y;
    gboolean on;

    setup (&f);
    on = pn_switch_get_on (PN_SWITCH (f.sw));
    PN_CHECK (find_slider (f.sw, &x, &y));

    send_button (&f, GDK_BUTTON_PRESS,   x, y, GDK_CONTROL_MASK);
    send_button (&f, GDK_BUTTON_RELEASE, x, y, GDK_CONTROL_MASK);
    PN_CHECK (is_selected (&f, f.sw));
    PN_CHECK (pn_switch_get_on (PN_SWITCH (f.sw)) == on);

    send_button (&f, GDK_BUTTON_PRESS,   x, y, 0);
    send_button (&f, GDK_BUTTON_RELEASE, x, y, 0);
    PN_CHECK (pn_switch_get_on (PN_SWITCH (f.sw)) != on);

    teardown (&f);
}

static guint
count_toplevels (void)
{
    GList *list = gtk_window_list_toplevels ();
    guint  n    = g_list_length (list);

    g_list_free (list);
    return n;
}

static void
test_double_click (void)
{
    Fixture     f;
    double      x, y;
    const guint n_windows = count_toplevels ();

    setup (&f);
    click (&f, f.a, 0);

    /* What GDK sends for a double click. */
    middle_of (f.b, &x, &y);
    click (&f, f.b, GDK_CONTROL_MASK);
    send_button (&f, GDK_BUTTON_PRESS,   x, y, GDK_CONTROL_MASK);
    send_button (&f, GDK_2BUTTON_PRESS,  x, y, GDK_CONTROL_MASK);
    send_button (&f, GDK_BUTTON_RELEASE, x, y, GDK_CONTROL_MASK);

    PN_CHECK (is_selected (&f, f.a));
    PN_CHECK_FALSE (is_selected (&f, f.b));
    PN_CHECK_CMPINT (count_toplevels (), ==, n_windows);

    teardown (&f);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-worksheet-select");
    if (!gtk_init_check (&argc, &argv))
    {
        g_print ("pn-worksheet-select: skipped, no display\n");
        return EXIT_SKIPPED;
    }

    pn_test_add ("ctrl_click",         test_ctrl_click);
    pn_test_add ("shift_click",        test_shift_click);
    pn_test_add ("plain_click",        test_plain_click);
    pn_test_add ("drag",               test_drag);
    pn_test_add ("controls_untouched", test_controls_untouched);
    pn_test_add ("double_click",       test_double_click);
    return pn_test_run ();
}
