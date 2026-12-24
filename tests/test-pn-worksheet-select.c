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

/* Test for selecting nodes and wires on the worksheet with the mouse, and
 * for pulling new wires from port to port.
 *
 * The worksheet is a real widget, but it is never shown and the clicks
 * are made-up events handed straight to it: no window appears and the
 * user's pointer does not move.  GTK still needs a display to start, so
 * the test is skipped without one.
 *
 * Pinned here: Shift and Ctrl click add a node to the selection or remove
 * it, a plain click keeps its meaning, a node just added drags the group
 * with it, and a click with a modifier works no control of the node and
 * opens no dialog.
 *
 * For wires: a click selects one, Delete removes that one only, a wire
 * and nodes are never selected together, and a rectangle pulled from a
 * wire selects no wire.
 *
 * For new wires: a drag from an output to an input makes one, and so does
 * a drag from an input to an output, between the very ports it joins.
 * Nothing comes of a drag that ends elsewhere, joins two ports of a kind,
 * repeats a wire, returns to its own node or reaches for another sheet. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <gtk/gtk.h>

#include "pnisolate.h"
#include "unit/pntest.h"
#include "pn-clock-divider.h"
#include "pn-comparator.h"
#include "pn-flow.h"
#include "pn-inverter.h"
#include "pn-node.h"
#include "pn-switch.h"
#include "pn-wire.h"
#include "pn-wire-store.h"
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
    f->a     = add_node (f, PN_NODE (pn_inverter_new ()), 100.0, 100.0);
    f->b     = add_node (f, PN_NODE (pn_inverter_new ()), 100.0, 300.0);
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

/* ---- wires ---- */

static PnWire *
add_wire (Fixture *f, PnNode *from, PnNode *to)
{
    PnWire *wire = pn_wire_new_ports (from, 0, to, 0);

    pn_wire_store_add (pn_worksheet_get_wires (PN_WORKSHEET (f->sheet)), wire);
    g_object_unref (wire);   /* the store holds it */
    return wire;
}

static guint
count_wires (Fixture *f)
{
    return pn_wire_store_get_length (
            pn_worksheet_get_wires (PN_WORKSHEET (f->sheet)));
}

static void
move_node (PnNode *node, double x, double y)
{
    const PnPoint at = { x, y };

    pn_node_set_position (node, &at);
}

/* A point on the wire from @from to @to, both with their ports on the
 * header; @t goes along it from 0 to 1. */
static void
on_wire (PnNode *from, PnNode *to, double t, double *x, double *y)
{
    const PnPoint *a = pn_node_get_position (from);
    const PnPoint *b = pn_node_get_position (to);
    const double   u = 1.0 - t;
    double         w, h, x1, y1, x2, y2, dx;

    pn_node_get_size (from, &w, &h);
    x1 = a->x + w;
    y1 = a->y + pn_node_get_header_height (from) / 2.0;
    x2 = b->x;
    y2 = b->y + pn_node_get_header_height (to) / 2.0;
    dx = MAX (ABS (x2 - x1) / 2.0, 30.0);

    *x = u * u * u * x1 + 3 * u * u * t * (x1 + dx)
         + 3 * u * t * t * (x2 - dx) + t * t * t * x2;
    *y = (u * u * u + 3 * u * u * t) * y1 + (3 * u * t * t + t * t * t) * y2;
}

static void
click_at (Fixture *f, double x, double y)
{
    send_button (f, GDK_BUTTON_PRESS,   x, y, 0);
    send_button (f, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK);
}

/* Returns whether the worksheet used the key. */
static gboolean
press_delete (Fixture *f)
{
    GdkEvent *event   = gdk_event_new (GDK_KEY_PRESS);
    gboolean  handled = FALSE;

    event->key.keyval = GDK_KEY_Delete;
    g_signal_emit_by_name (f->sheet, "key-press-event", event, &handled);
    gdk_event_free (event);
    return handled;
}

static void
test_wire_delete (void)
{
    Fixture f;
    PnWire *a_sw;
    double  x, y;

    setup (&f);
    move_node (f.b, 500.0, 300.0);
    move_node (f.sw, 500.0, 100.0);
    add_wire (&f, f.a, f.b);
    a_sw = add_wire (&f, f.a, f.sw);

    PN_CHECK_FALSE (press_delete (&f));     /* nothing selected */

    on_wire (f.a, f.b, 0.5, &x, &y);
    click_at (&f, x, y);
    PN_CHECK_CMPINT (count_wires (&f), ==, 2);
    PN_CHECK (press_delete (&f));
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);
    PN_CHECK (pn_wire_store_get_wire (
            pn_worksheet_get_wires (PN_WORKSHEET (f.sheet)), 0) == a_sw);

    PN_CHECK_FALSE (press_delete (&f));     /* the selection went with it */
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);

    /* Beside the wire: nothing is selected. */
    on_wire (f.a, f.sw, 0.5, &x, &y);
    click_at (&f, x, y);
    click_at (&f, x, y + 60.0);
    PN_CHECK_FALSE (press_delete (&f));
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);

    teardown (&f);
}

static void
test_wire_or_nodes (void)
{
    Fixture            f;
    double             x, y;
    const gchar *const no_uuids[] = { NULL };

    setup (&f);
    move_node (f.b, 500.0, 300.0);
    add_wire (&f, f.a, f.b);
    on_wire (f.a, f.b, 0.5, &x, &y);

    /* The wire takes over from the nodes ... */
    click (&f, f.a, 0);
    click_at (&f, x, y);
    PN_CHECK_FALSE (pn_worksheet_has_selection (PN_WORKSHEET (f.sheet)));

    /* ... and the nodes from the wire. */
    click (&f, f.sw, 0);
    PN_CHECK (press_delete (&f));
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);
    PN_CHECK_CMPINT (pn_node_store_get_length (
            pn_worksheet_get_nodes (PN_WORKSHEET (f.sheet))), ==, 2);

    /* So do the calls behind the D-Bus methods. */
    click_at (&f, x, y);
    pn_worksheet_clear_selection (PN_WORKSHEET (f.sheet));
    PN_CHECK_FALSE (press_delete (&f));
    click_at (&f, x, y);
    pn_worksheet_select_nodes_by_uuid (PN_WORKSHEET (f.sheet), no_uuids, 0);
    PN_CHECK_FALSE (press_delete (&f));

    /* The wire goes with its node; no trace is left in the selection. */
    click_at (&f, x, y);
    pn_worksheet_delete_node (PN_WORKSHEET (f.sheet), f.a);
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);
    PN_CHECK_FALSE (press_delete (&f));

    teardown (&f);
}

/* A long wire can be hit anywhere, not only at some points of it. */
static void
test_wire_long (void)
{
    Fixture f;
    guint   i, n_missed = 0;

    setup (&f);
    move_node (f.b, 4000.0, 1000.0);
    add_wire (&f, f.a, f.b);

    for (i = 0; i <= 200; i++)
    {
        double x, y;

        on_wire (f.a, f.b, 0.1 + 0.8 * i / 200.0, &x, &y);
        click_at (&f, x, y);
        if (!press_delete (&f))
            n_missed++;
        else
            add_wire (&f, f.a, f.b);
    }
    PN_CHECK_CMPINT (n_missed, ==, 0);

    teardown (&f);
}

static void
test_wire_marquee (void)
{
    Fixture f;
    double  x, y;

    setup (&f);
    move_node (f.b, 500.0, 300.0);
    add_wire (&f, f.a, f.b);
    on_wire (f.a, f.b, 0.5, &x, &y);

    /* A shaky click is still a click. */
    send_button (&f, GDK_BUTTON_PRESS, x, y, 0);
    send_motion (&f, x + 2.0, y + 1.0, 0);
    send_button (&f, GDK_BUTTON_RELEASE, x + 2.0, y + 1.0, GDK_BUTTON1_MASK);
    PN_CHECK (press_delete (&f));
    add_wire (&f, f.a, f.b);

    /* Around nothing: nothing is selected. */
    send_button (&f, GDK_BUTTON_PRESS, x, y, 0);
    send_motion (&f, x + 40.0, y - 40.0, 0);
    send_button (&f, GDK_BUTTON_RELEASE, x + 40.0, y - 40.0,
                 GDK_BUTTON1_MASK);
    PN_CHECK_FALSE (press_delete (&f));

    /* Up to a node: the node is selected. */
    send_button (&f, GDK_BUTTON_PRESS, x, y, 0);
    send_motion (&f, 110.0, 110.0, 0);
    send_button (&f, GDK_BUTTON_RELEASE, 110.0, 110.0, GDK_BUTTON1_MASK);
    PN_CHECK (is_selected (&f, f.a));
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);

    teardown (&f);
}

/* How many red pixels the worksheet paints. */
static guint
count_red (Fixture *f)
{
    cairo_surface_t *surface = cairo_image_surface_create (
            CAIRO_FORMAT_RGB24, 800, 600);
    cairo_t         *cr      = cairo_create (surface);
    const guint8    *data;
    gboolean         handled = FALSE;
    guint            n       = 0;
    int              x, y;

    g_signal_emit_by_name (f->sheet, "draw", cr, &handled);
    cairo_destroy (cr);
    cairo_surface_flush (surface);

    data = cairo_image_surface_get_data (surface);
    for (y = 0; y < 600; y++)
        for (x = 0; x < 800; x++)
        {
            const guint32 p = ((const guint32 *) (data
                    + y * cairo_image_surface_get_stride (surface)))[x];

            if ((p & 0xffffff) == 0xd92626)   /* 0.85, 0.15, 0.15 */
                n++;
        }

    cairo_surface_destroy (surface);
    return n;
}

static void
test_wire_painted (void)
{
    Fixture f;
    double  x, y;

    setup (&f);
    move_node (f.b, 500.0, 300.0);
    add_wire (&f, f.a, f.b);
    on_wire (f.a, f.b, 0.5, &x, &y);

    PN_CHECK_CMPINT (count_red (&f), ==, 0);
    click_at (&f, x, y);
    PN_CHECK_CMPINT (count_red (&f), >, 200);
    pn_worksheet_clear_selection (PN_WORKSHEET (f.sheet));
    PN_CHECK_CMPINT (count_red (&f), ==, 0);

    teardown (&f);
}

/* ---- pulling wires ---- */

/* The middle of a port, below the header on the side that has several. */
static void
port_of (PnNode *node, gboolean output, gint index, double *x, double *y)
{
    const PnPoint *p  = pn_node_get_position (node);
    const double   hh = pn_node_get_header_height (node);
    const gint     n  = output ? pn_node_get_n_outputs (node)
                               : pn_node_get_n_inputs (node);
    double         w, h;

    pn_node_get_size (node, &w, &h);
    *x = output ? p->x + w : p->x;
    *y = n > 1 ? p->y + hh + (index + 0.5) * PN_NODE_INPUT_ROW_HEIGHT
               : p->y + hh / 2.0;
}

static void
drag (Fixture *f, double x1, double y1, double x2, double y2)
{
    send_button (f, GDK_BUTTON_PRESS, x1, y1, 0);
    send_motion (f, (x1 + x2) / 2.0, (y1 + y2) / 2.0, 0);
    send_motion (f, x2, y2, 0);
    send_button (f, GDK_BUTTON_RELEASE, x2, y2, GDK_BUTTON1_MASK);
}

static void
drag_ports (Fixture *f, PnNode *from, gboolean from_output, gint from_index,
            PnNode *to, gboolean to_output, gint to_index)
{
    double x1, y1, x2, y2;

    port_of (from, from_output, from_index, &x1, &y1);
    port_of (to,   to_output,   to_index,   &x2, &y2);
    drag (f, x1, y1, x2, y2);
}

/* From an output to an input ... */
static void
pull_forward (Fixture *f, PnNode *source, gint output,
              PnNode *target, gint input)
{
    drag_ports (f, source, TRUE, output, target, FALSE, input);
}

/* ... and the same wire the other way round. */
static void
pull_backward (Fixture *f, PnNode *source, gint output,
               PnNode *target, gint input)
{
    drag_ports (f, target, FALSE, input, source, TRUE, output);
}

typedef void (*PullFunc) (Fixture *f, PnNode *source, gint output,
                          PnNode *target, gint input);

/* Whether the newest wire joins these ports. */
static gboolean
last_wire_is (Fixture *f, PnNode *source, gint output,
              PnNode *target, gint input)
{
    const guint n = count_wires (f);
    PnWire     *wire;

    if (n == 0)
        return FALSE;
    wire = pn_wire_store_get_wire (
            pn_worksheet_get_wires (PN_WORKSHEET (f->sheet)), n - 1);
    return pn_wire_get_source (wire) == source &&
           pn_wire_get_source_output (wire) == output &&
           pn_wire_get_target (wire) == target &&
           pn_wire_get_target_input (wire) == input;
}

static void
check_pull (PullFunc pull)
{
    Fixture  f;
    PnFlow  *flow;

    setup (&f);
    move_node (f.b, 500.0, 300.0);
    flow = pn_worksheet_get_flow (PN_WORKSHEET (f.sheet));
    pn_flow_set_modified (flow, FALSE);

    pull (&f, f.a, 0, f.b, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);
    PN_CHECK (last_wire_is (&f, f.a, 0, f.b, 0));
    PN_CHECK (pn_flow_is_modified (flow));

    /* No node was moved or selected on the way. */
    PN_CHECK_NEAR (pn_node_get_position (f.a)->x, 100.0, 0.01);
    PN_CHECK_NEAR (pn_node_get_position (f.a)->y, 100.0, 0.01);
    PN_CHECK_FALSE (pn_worksheet_has_selection (PN_WORKSHEET (f.sheet)));

    /* The drag is over: moving on pulls nothing. */
    send_motion (&f, 300.0, 600.0, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);

    /* The opposite direction is another wire. */
    pull (&f, f.b, 0, f.a, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 2);
    PN_CHECK (last_wire_is (&f, f.b, 0, f.a, 0));

    teardown (&f);
}

static void
test_pull_forward (void)
{
    check_pull (pull_forward);
}

static void
test_pull_backward (void)
{
    check_pull (pull_backward);
}

/* Each port of a node with several is one of its own. */
static void
check_pull_ports (PullFunc pull)
{
    Fixture f;
    PnNode *divider, *comparator;

    setup (&f);
    divider    = add_node (&f, PN_NODE (pn_clock_divider_new ()),
                           500.0, 100.0);
    comparator = add_node (&f, PN_NODE (pn_comparator_new ()),
                           900.0, 100.0);
    PN_CHECK_CMPINT (pn_node_get_n_outputs (divider), >, 1);
    PN_CHECK_CMPINT (pn_node_get_n_inputs (comparator), ==, 2);

    pull (&f, divider, 0, comparator, 0);
    PN_CHECK (last_wire_is (&f, divider, 0, comparator, 0));
    pull (&f, divider, 0, comparator, 1);
    PN_CHECK (last_wire_is (&f, divider, 0, comparator, 1));
    pull (&f, divider, 1, comparator, 0);
    PN_CHECK (last_wire_is (&f, divider, 1, comparator, 0));
    PN_CHECK_CMPINT (count_wires (&f), ==, 3);

    pull (&f, divider, 0, comparator, 1);       /* there already */
    PN_CHECK_CMPINT (count_wires (&f), ==, 3);

    teardown (&f);
}

static void
test_pull_ports (void)
{
    check_pull_ports (pull_forward);
    check_pull_ports (pull_backward);
}

static void
test_pull_duplicate (void)
{
    Fixture f;

    setup (&f);
    move_node (f.b, 500.0, 300.0);

    pull_forward (&f, f.a, 0, f.b, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);
    pull_forward (&f, f.a, 0, f.b, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);
    pull_backward (&f, f.a, 0, f.b, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);

    teardown (&f);
}

static void
test_pull_self_loop (void)
{
    Fixture f;

    setup (&f);
    pull_forward (&f, f.a, 0, f.a, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);
    pull_backward (&f, f.a, 0, f.a, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);
    teardown (&f);
}

/* Released where no wire can end. */
static void
test_pull_nowhere (void)
{
    Fixture f;
    double  x, y, to_x, to_y;

    setup (&f);
    move_node (f.b, 500.0, 300.0);

    drag_ports (&f, f.a, TRUE,  0, f.b, TRUE,  0);      /* two outputs */
    drag_ports (&f, f.a, FALSE, 0, f.b, FALSE, 0);      /* two inputs */
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);

    port_of (f.a, TRUE, 0, &x, &y);
    drag (&f, x, y, 400.0, 600.0);                      /* the canvas */
    middle_of (f.b, &to_x, &to_y);
    drag (&f, x, y, to_x, to_y);                        /* a node */
    port_of (f.a, FALSE, 0, &x, &y);
    drag (&f, x, y, 400.0, 600.0);
    drag (&f, x, y, to_x, to_y);
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);

    /* None of these is still going on. */
    port_of (f.b, FALSE, 0, &x, &y);
    send_button (&f, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK);
    port_of (f.b, TRUE, 0, &x, &y);
    send_button (&f, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK);
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);

    teardown (&f);
}

/* Pulls from a port of @from to the opposite port of @to, while @from goes
 * to the sheet "Other". */
static void
leave_while_pulling (Fixture *f, PnNode *from, gboolean output, PnNode *to)
{
    double x1, y1, x2, y2;

    pn_node_set_worksheet (from,
            pn_worksheet_get_sheet_name (PN_WORKSHEET (f->sheet)));
    port_of (from, output,  0, &x1, &y1);
    port_of (to,   !output, 0, &x2, &y2);
    send_button (f, GDK_BUTTON_PRESS, x1, y1, 0);
    pn_node_set_worksheet (from, "Other");
    send_button (f, GDK_BUTTON_RELEASE, x2, y2, GDK_BUTTON1_MASK);
}

/* A node of another sheet may lie at the same place, out of sight. */
static void
test_pull_other_sheet (void)
{
    Fixture f;

    setup (&f);
    move_node (f.b, 500.0, 300.0);
    PN_CHECK (pn_flow_add_sheet (
            pn_worksheet_get_flow (PN_WORKSHEET (f.sheet)), "Other"));
    pn_node_set_worksheet (f.b, "Other");

    pull_forward (&f, f.a, 0, f.b, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);
    pull_backward (&f, f.b, 0, f.a, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);

    /* Nor may the node leave the sheet in the middle of the drag. */
    leave_while_pulling (&f, f.b, TRUE,  f.a);
    leave_while_pulling (&f, f.b, FALSE, f.a);
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);

    /* Back on the same sheet, the same drag works. */
    pn_node_set_worksheet (f.b,
            pn_worksheet_get_sheet_name (PN_WORKSHEET (f.sheet)));
    pull_forward (&f, f.a, 0, f.b, 0);
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);

    teardown (&f);
}

int
main (int argc, char **argv)
{
    pn_isolate ();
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
    pn_test_add ("wire_delete",        test_wire_delete);
    pn_test_add ("wire_or_nodes",      test_wire_or_nodes);
    pn_test_add ("wire_long",          test_wire_long);
    pn_test_add ("wire_marquee",       test_wire_marquee);
    pn_test_add ("wire_painted",       test_wire_painted);
    pn_test_add ("pull_forward",       test_pull_forward);
    pn_test_add ("pull_backward",      test_pull_backward);
    pn_test_add ("pull_ports",         test_pull_ports);
    pn_test_add ("pull_duplicate",     test_pull_duplicate);
    pn_test_add ("pull_self_loop",     test_pull_self_loop);
    pn_test_add ("pull_nowhere",       test_pull_nowhere);
    pn_test_add ("pull_other_sheet",   test_pull_other_sheet);
    return pn_test_run ();
}
