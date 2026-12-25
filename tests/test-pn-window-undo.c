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

/* Test for undo and redo from the editor window: the Edit menu, its keys
 * and the toolbar.
 *
 * The windows are real and do show up, but the mouse is not touched: the
 * clicks are made-up events handed straight to the worksheet.  The main
 * loop runs between them, as it does while somebody works, so an edit that
 * is not held together falls apart into several steps here too.
 *
 * Pinned here: the items are sensitive just when there is something to
 * undo or redo; each edit is taken back and made again; and dragging a
 * node or a group, resizing a comment box and all that is changed in one
 * property dialog are one step each, and none when nothing changed. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <gtk/gtk.h>

#include "pnisolate.h"
#include "unit/pntest.h"
#include "pn-comment.h"
#include "pn-delay.h"
#include "pn-document-settings-dialog.h"
#include "pn-flow.h"
#include "pn-history.h"
#include "pn-inverter.h"
#include "pn-node.h"
#include "pn-node-dialog.h"
#include "pn-node-store.h"
#include "pn-window.h"
#include "pn-wire.h"
#include "pn-wire-store.h"
#include "pn-worksheet.h"

/* Exit status that tells automake the test was skipped. */
#define EXIT_SKIPPED 77

/* The nodes of the document, in the order of the store. */
enum { NODE_A, NODE_B, NODE_COMMENT, NODE_DELAY, N_NODES };

typedef struct
{
    PnWindow    *win;
    PnFlow      *flow;
    PnWorksheet *sheet;
} Fixture;

static void
settle (void)
{
    while (gtk_events_pending ())
        gtk_main_iteration ();
}

/* An undo may build a node anew, so none is kept in a variable. */
static PnNode *
node_at (Fixture *f, guint index)
{
    return pn_node_store_get_node (pn_flow_get_nodes (f->flow), index);
}

static guint
count_nodes (Fixture *f)
{
    return pn_node_store_get_length (pn_flow_get_nodes (f->flow));
}

static guint
count_wires (Fixture *f)
{
    return pn_wire_store_get_length (pn_flow_get_wires (f->flow));
}

static void
add_node (Fixture *f, PnNode *node, double x, double y)
{
    const PnPoint at = { x, y };

    pn_node_set_position (node, &at);
    pn_node_set_worksheet (node, pn_worksheet_get_sheet_name (f->sheet));
    pn_flow_add_node (f->flow, node);
    g_object_unref (node);   /* the store holds it */
}

/* A window with the nodes above and nothing to undo. */
static void
setup (Fixture *f)
{
    f->win   = g_object_ref (pn_window_new (NULL));
    f->flow  = pn_window_get_flow (f->win);
    f->sheet = pn_window_get_worksheet (f->win);

    add_node (f, PN_NODE (pn_inverter_new ()), 100.0, 100.0);
    add_node (f, PN_NODE (pn_inverter_new ()), 100.0, 300.0);
    add_node (f, PN_NODE (pn_comment_new ()),  500.0, 100.0);
    add_node (f, PN_NODE (pn_delay_new ()),    100.0, 500.0);
    settle ();

    pn_history_clear (pn_flow_get_history (f->flow));
    pn_flow_set_modified (f->flow, FALSE);
}

static void
teardown (Fixture *f)
{
    gtk_widget_destroy (GTK_WIDGET (f->win));
    settle ();
    g_object_unref (f->win);
}

/* ---- the menu ---- */

typedef gboolean (*MatchFunc) (GtkWidget *widget, gconstpointer data);

/* The first widget below @widget that @match accepts, menus included. */
static GtkWidget *
find_widget (GtkWidget *widget, MatchFunc match, gconstpointer data)
{
    GtkWidget *found = NULL;
    GList     *children, *l;

    if (match (widget, data))
        return widget;
    if (GTK_IS_MENU_ITEM (widget))
    {
        GtkWidget *submenu =
                gtk_menu_item_get_submenu (GTK_MENU_ITEM (widget));

        return submenu != NULL ? find_widget (submenu, match, data) : NULL;
    }
    if (!GTK_IS_CONTAINER (widget))
        return NULL;

    children = gtk_container_get_children (GTK_CONTAINER (widget));
    for (l = children; l != NULL && found == NULL; l = l->next)
        found = find_widget (l->data, match, data);
    g_list_free (children);
    return found;
}

static gboolean
is_item (GtkWidget *widget, gconstpointer label)
{
    return GTK_IS_MENU_ITEM (widget) &&
           g_strcmp0 (gtk_menu_item_get_label (GTK_MENU_ITEM (widget)),
                      label) == 0;
}

static gboolean
is_tool (GtkWidget *widget, gconstpointer tooltip)
{
    gchar   *text;
    gboolean same;

    if (!GTK_IS_BUTTON (widget))
        return FALSE;
    text = gtk_widget_get_tooltip_text (widget);
    same = g_strcmp0 (text, tooltip) == 0;
    g_free (text);
    return same;
}

/* Whether the menu item and the tool button both are (in)sensitive. */
static gboolean
both_are (Fixture *f, const gchar *label, const gchar *tooltip,
          gboolean sensitive)
{
    GtkWidget *item = find_widget (GTK_WIDGET (f->win), is_item, label);
    GtkWidget *tool = find_widget (GTK_WIDGET (f->win), is_tool, tooltip);

    return item != NULL && gtk_widget_get_sensitive (item) == sensitive &&
           tool != NULL && gtk_widget_get_sensitive (tool) == sensitive;
}

static void
check_items (Fixture *f, gboolean can_undo, gboolean can_redo)
{
    PN_CHECK (both_are (f, "_Undo", "Undo", can_undo));
    PN_CHECK (both_are (f, "_Redo", "Redo", can_redo));
}

static void
choose_item (Fixture *f, const gchar *label)
{
    GtkWidget *item = find_widget (GTK_WIDGET (f->win), is_item, label);

    PN_CHECK (item != NULL);
    if (item != NULL)
        gtk_menu_item_activate (GTK_MENU_ITEM (item));
    settle ();
}

static void
click_tool (Fixture *f, const gchar *tooltip)
{
    GtkWidget *tool = find_widget (GTK_WIDGET (f->win), is_tool, tooltip);

    PN_CHECK (tool != NULL);
    if (tool != NULL)
        gtk_button_clicked (GTK_BUTTON (tool));
    settle ();
}

/* Checks that the document changed from @before in one step: a single undo
 * leads back to it, with nothing more to undo, and a redo returns.  Frees
 * @before. */
static void
check_one_step (Fixture *f, gchar *before)
{
    gchar *after = pn_flow_to_string (f->flow);
    gchar *now;

    PN_CHECK (g_strcmp0 (before, after) != 0);
    PN_CHECK (pn_flow_is_modified (f->flow));
    check_items (f, TRUE, FALSE);

    choose_item (f, "_Undo");
    now = pn_flow_to_string (f->flow);
    PN_CHECK_CMPSTR (now, ==, before);
    PN_CHECK_FALSE (pn_flow_is_modified (f->flow));
    check_items (f, FALSE, TRUE);
    g_free (now);

    choose_item (f, "_Redo");
    now = pn_flow_to_string (f->flow);
    PN_CHECK_CMPSTR (now, ==, after);
    PN_CHECK (pn_flow_is_modified (f->flow));
    check_items (f, TRUE, FALSE);
    g_free (now);

    g_free (after);
    g_free (before);
}

/* ---- the mouse ---- */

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
    settle ();
}

static void
send_motion (Fixture *f, double x, double y)
{
    GdkEvent *event   = gdk_event_new (GDK_MOTION_NOTIFY);
    gboolean  handled = FALSE;

    event->motion.x     = x;
    event->motion.y     = y;
    event->motion.state = GDK_BUTTON1_MASK;
    g_signal_emit_by_name (f->sheet, "motion-notify-event", event, &handled);
    gdk_event_free (event);
    settle ();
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

/* From one point to another in steps; nothing can be undone on the way. */
static void
drag (Fixture *f, double x, double y, double dx, double dy)
{
    const int n = 4;
    int       i;

    send_button (f, GDK_BUTTON_PRESS, x, y, 0);
    for (i = 1; i <= n; i++)
    {
        send_motion (f, x + dx * i / n, y + dy * i / n);
        check_items (f, FALSE, FALSE);
    }
    send_button (f, GDK_BUTTON_RELEASE, x + dx, y + dy, GDK_BUTTON1_MASK);
}

/* ---- single edits ---- */

static void
test_menu (void)
{
    Fixture f;

    setup (&f);
    check_items (&f, FALSE, FALSE);

    add_node (&f, PN_NODE (pn_inverter_new ()), 500.0, 500.0);
    settle ();
    check_items (&f, TRUE, FALSE);
    pn_worksheet_delete_node (f.sheet, node_at (&f, NODE_A));
    settle ();
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES);

    /* Step by step back, and forward again. */
    choose_item (&f, "_Undo");
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES + 1);
    check_items (&f, TRUE, TRUE);
    choose_item (&f, "_Undo");
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES);
    PN_CHECK_FALSE (pn_flow_is_modified (f.flow));
    check_items (&f, FALSE, TRUE);
    choose_item (&f, "_Redo");
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES + 1);
    check_items (&f, TRUE, TRUE);

    /* A new edit in between ends what could be redone. */
    pn_worksheet_delete_node (f.sheet, node_at (&f, NODE_B));
    settle ();
    check_items (&f, TRUE, FALSE);

    /* So does a new document, and it cannot be undone. */
    pn_window_new_document (f.win);
    settle ();
    check_items (&f, FALSE, FALSE);
    PN_CHECK_CMPINT (count_nodes (&f), ==, 0);
    teardown (&f);
}

/* The keys and the toolbar do what the menu does. */
static void
test_keys_and_toolbar (void)
{
    Fixture f;

    setup (&f);
    pn_worksheet_delete_node (f.sheet, node_at (&f, NODE_A));
    settle ();
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES - 1);

    PN_CHECK (gtk_accel_groups_activate (G_OBJECT (f.win), GDK_KEY_z,
                                         GDK_CONTROL_MASK));
    settle ();
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES);
    PN_CHECK (gtk_accel_groups_activate (G_OBJECT (f.win), GDK_KEY_z,
                                         GDK_CONTROL_MASK | GDK_SHIFT_MASK));
    settle ();
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES - 1);

    click_tool (&f, "Undo");
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES);
    click_tool (&f, "Redo");
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES - 1);
    teardown (&f);
}

/* A node goes together with its wire, and so they come back. */
static void
test_delete_wired (void)
{
    Fixture f;
    PnWire *wire;
    gchar  *before;

    setup (&f);
    wire = pn_wire_new_ports (node_at (&f, NODE_A), 0,
                              node_at (&f, NODE_B), 0);
    before = pn_flow_to_string (f.flow);
    pn_wire_store_add (pn_flow_get_wires (f.flow), wire);
    g_object_unref (wire);
    settle ();
    check_one_step (&f, before);

    pn_worksheet_delete_node (f.sheet, node_at (&f, NODE_A));
    settle ();
    PN_CHECK_CMPINT (count_wires (&f), ==, 0);
    choose_item (&f, "_Undo");
    PN_CHECK_CMPINT (count_nodes (&f), ==, N_NODES);
    PN_CHECK_CMPINT (count_wires (&f), ==, 1);
    teardown (&f);
}

/* ---- dragging ---- */

static void
test_drag (void)
{
    Fixture f;
    gchar  *before;
    double  x, y;

    setup (&f);
    before = pn_flow_to_string (f.flow);
    middle_of (node_at (&f, NODE_A), &x, &y);
    drag (&f, x, y, 200.0, 40.0);
    PN_CHECK_NEAR (pn_node_get_position (node_at (&f, NODE_A))->x,
                   300.0, 0.01);
    check_one_step (&f, before);
    teardown (&f);
}

static void
test_drag_group (void)
{
    Fixture f;
    gchar  *before;
    double  x, y;

    setup (&f);
    before = pn_flow_to_string (f.flow);
    click (&f, node_at (&f, NODE_A), 0);
    click (&f, node_at (&f, NODE_B), GDK_CONTROL_MASK);
    middle_of (node_at (&f, NODE_A), &x, &y);
    drag (&f, x, y, 200.0, 0.0);
    PN_CHECK_NEAR (pn_node_get_position (node_at (&f, NODE_A))->x,
                   300.0, 0.01);
    PN_CHECK_NEAR (pn_node_get_position (node_at (&f, NODE_B))->x,
                   300.0, 0.01);
    check_one_step (&f, before);
    teardown (&f);
}

/* Each drag is a step of its own. */
static void
test_drag_twice (void)
{
    Fixture f;
    double  x, y;

    setup (&f);
    middle_of (node_at (&f, NODE_A), &x, &y);
    drag (&f, x, y, 200.0, 0.0);
    send_button (&f, GDK_BUTTON_PRESS, x + 200.0, y, 0);
    send_motion (&f, x + 400.0, y);
    send_button (&f, GDK_BUTTON_RELEASE, x + 400.0, y, GDK_BUTTON1_MASK);
    PN_CHECK_NEAR (pn_node_get_position (node_at (&f, NODE_A))->x,
                   500.0, 0.01);

    choose_item (&f, "_Undo");
    PN_CHECK_NEAR (pn_node_get_position (node_at (&f, NODE_A))->x,
                   300.0, 0.01);
    choose_item (&f, "_Undo");
    PN_CHECK_NEAR (pn_node_get_position (node_at (&f, NODE_A))->x,
                   100.0, 0.01);
    check_items (&f, FALSE, TRUE);
    teardown (&f);
}

/* A click, and a drag that returns to where it began, are no steps. */
static void
test_drag_nowhere (void)
{
    Fixture f;
    double  x, y;

    setup (&f);
    click (&f, node_at (&f, NODE_A), 0);
    check_items (&f, FALSE, FALSE);

    middle_of (node_at (&f, NODE_A), &x, &y);
    send_button (&f, GDK_BUTTON_PRESS, x, y, 0);
    send_motion (&f, x + 200.0, y);
    send_motion (&f, x, y);
    send_button (&f, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK);
    check_items (&f, FALSE, FALSE);

    /* Edits are recorded again afterwards. */
    pn_worksheet_delete_node (f.sheet, node_at (&f, NODE_A));
    settle ();
    check_items (&f, TRUE, FALSE);
    teardown (&f);
}

/* ---- resizing ---- */

static void
comment_size (Fixture *f, double *w, double *h)
{
    pn_node_get_size (node_at (f, NODE_COMMENT), w, h);
}

static void
test_resize (void)
{
    Fixture f;
    gchar  *before;
    double  w, h, new_w, new_h;

    setup (&f);
    before = pn_flow_to_string (f.flow);
    comment_size (&f, &w, &h);

    click (&f, node_at (&f, NODE_COMMENT), 0);   /* shows the handles */
    check_items (&f, FALSE, FALSE);
    drag (&f, 500.0 + w, 100.0 + h, 100.0, 60.0);
    comment_size (&f, &new_w, &new_h);
    PN_CHECK (new_w > w + 50.0);
    PN_CHECK (new_h > h + 30.0);
    PN_CHECK_NEAR (pn_node_get_position (node_at (&f, NODE_COMMENT))->x,
                   500.0, 0.01);
    check_one_step (&f, before);
    teardown (&f);
}

/* The top left corner moves the box as well as resizing it. */
static void
test_resize_corner (void)
{
    Fixture f;
    gchar  *before;
    double  w, h, new_w, new_h;

    setup (&f);
    before = pn_flow_to_string (f.flow);
    comment_size (&f, &w, &h);

    click (&f, node_at (&f, NODE_COMMENT), 0);
    drag (&f, 500.0, 100.0, -100.0, -40.0);
    comment_size (&f, &new_w, &new_h);
    PN_CHECK (new_w > w + 50.0);
    PN_CHECK (new_h > h + 20.0);
    PN_CHECK (pn_node_get_position (node_at (&f, NODE_COMMENT))->x < 450.0);
    check_one_step (&f, before);
    teardown (&f);
}

/* ---- the property dialog ---- */

static GtkWidget *
find_dialog (void)
{
    GtkWidget *dialog = NULL;
    GList     *list   = gtk_window_list_toplevels ();
    GList     *l;

    for (l = list; l != NULL; l = l->next)
        if (PN_IS_NODE_DIALOG (l->data))
            dialog = l->data;
    g_list_free (list);
    return dialog;
}

/* What GDK sends for a double click. */
static GtkWidget *
open_dialog (Fixture *f, guint index)
{
    GtkWidget *dialog;
    double     x, y;

    middle_of (node_at (f, index), &x, &y);
    click (f, node_at (f, index), 0);
    send_button (f, GDK_BUTTON_PRESS,   x, y, 0);
    send_button (f, GDK_2BUTTON_PRESS,  x, y, 0);
    send_button (f, GDK_BUTTON_RELEASE, x, y, GDK_BUTTON1_MASK);

    dialog = find_dialog ();
    if (dialog == NULL)
        g_error ("the double click opened no dialog");
    return dialog;
}

static void
close_dialog (GtkWidget *dialog)
{
    gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
    settle ();
    PN_CHECK (find_dialog () == NULL);
}

static gboolean
is_named (GtkWidget *widget, gconstpointer name)
{
    return g_strcmp0 (gtk_widget_get_name (widget), name) == 0;
}

static guint
get_delay (Fixture *f)
{
    guint ms = 0;

    g_object_get (node_at (f, NODE_DELAY), "delay-ms", &ms, NULL);
    return ms;
}

static void
test_dialog (void)
{
    Fixture    f;
    GtkWidget *dialog, *spin;
    gchar     *before;
    guint      ms;

    setup (&f);
    before = pn_flow_to_string (f.flow);
    dialog = open_dialog (&f, NODE_DELAY);
    spin   = find_widget (dialog, is_named, "pn-prop-delay-ms");
    PN_CHECK (GTK_IS_SPIN_BUTTON (spin));

    /* Several values, and a second property. */
    for (ms = 2100; ms <= 2500; ms += 100)
    {
        gtk_spin_button_set_value (GTK_SPIN_BUTTON (spin), ms);
        settle ();
        PN_CHECK_CMPINT (get_delay (&f), ==, ms);
        check_items (&f, FALSE, FALSE);
    }
    pn_node_set_name (node_at (&f, NODE_DELAY), "Slow");
    settle ();
    check_items (&f, FALSE, FALSE);

    close_dialog (dialog);
    check_one_step (&f, before);
    PN_CHECK_CMPINT (get_delay (&f), ==, 2500);
    teardown (&f);
}

/* Closed without a change, also after one that was taken back. */
static void
test_dialog_unchanged (void)
{
    Fixture    f;
    GtkWidget *dialog, *spin;
    guint      ms;

    setup (&f);
    close_dialog (open_dialog (&f, NODE_DELAY));
    check_items (&f, FALSE, FALSE);

    ms     = get_delay (&f);
    dialog = open_dialog (&f, NODE_DELAY);
    spin   = find_widget (dialog, is_named, "pn-prop-delay-ms");
    gtk_spin_button_set_value (GTK_SPIN_BUTTON (spin), ms + 100);
    settle ();
    gtk_spin_button_set_value (GTK_SPIN_BUTTON (spin), ms);
    close_dialog (dialog);
    check_items (&f, FALSE, FALSE);

    /* Edits are recorded again afterwards. */
    pn_worksheet_delete_node (f.sheet, node_at (&f, NODE_A));
    settle ();
    check_items (&f, TRUE, FALSE);
    teardown (&f);
}

static gboolean
is_entry_of (GtkWidget *widget, gconstpointer text)
{
    return GTK_IS_ENTRY (widget) &&
           g_strcmp0 (gtk_entry_get_text (GTK_ENTRY (widget)), text) == 0;
}

static void
set_text_global (Fixture *f, const gchar *text)
{
    GValue v = G_VALUE_INIT;

    g_value_init (&v, G_TYPE_STRING);
    g_value_set_string (&v, text);
    pn_flow_set_global (f->flow, "place", &v);
    g_value_unset (&v);
    settle ();
}

/* The document settings stay open during an undo, and must show the value
 * that is back: a stale one would be written again. */
static void
test_settings_dialog (void)
{
    Fixture    f;
    GtkWidget *dialog = NULL;
    GtkWidget *entry;
    GList     *tops, *l;
    gchar     *before;
    gboolean   handled;

    setup (&f);
    set_text_global (&f, "first");
    pn_history_clear (pn_flow_get_history (f.flow));
    before = pn_flow_to_string (f.flow);

    pn_document_settings_dialog_present (GTK_WINDOW (f.win), f.flow);
    settle ();
    tops = gtk_window_list_toplevels ();
    for (l = tops; l != NULL; l = l->next)
        if (PN_IS_DOCUMENT_SETTINGS_DIALOG (l->data))
            dialog = l->data;
    g_list_free (tops);
    if (dialog == NULL)
        g_error ("no document settings");

    entry = find_widget (dialog, is_entry_of, "first");
    PN_CHECK (entry != NULL);
    if (entry != NULL)
    {
        gtk_entry_set_text (GTK_ENTRY (entry), "second");
        g_signal_emit_by_name (entry, "activate");
        settle ();
    }
    check_items (&f, TRUE, FALSE);

    choose_item (&f, "_Undo");
    PN_CHECK (find_widget (dialog, is_entry_of, "second") == NULL);
    entry = find_widget (dialog, is_entry_of, "first");
    PN_CHECK (entry != NULL);
    if (entry != NULL)
    {
        GdkEvent *event = gdk_event_new (GDK_FOCUS_CHANGE);

        event->focus_change.window =
                g_object_ref (gtk_widget_get_window (entry));
        g_signal_emit_by_name (entry, "focus-out-event", event, &handled);
        gdk_event_free (event);
        settle ();
    }
    check_items (&f, FALSE, TRUE);

    choose_item (&f, "_Redo");
    check_one_step (&f, before);

    gtk_widget_destroy (dialog);
    teardown (&f);
}

int
main (int argc, char **argv)
{
    pn_isolate ();
    pn_test_init (&argc, &argv, "pn-window-undo");
    if (!gtk_init_check (&argc, &argv))
    {
        g_print ("pn-window-undo: skipped, no display\n");
        return EXIT_SKIPPED;
    }

    pn_test_add ("menu",             test_menu);
    pn_test_add ("keys_and_toolbar", test_keys_and_toolbar);
    pn_test_add ("delete_wired",     test_delete_wired);
    pn_test_add ("drag",             test_drag);
    pn_test_add ("drag_group",       test_drag_group);
    pn_test_add ("drag_twice",       test_drag_twice);
    pn_test_add ("drag_nowhere",     test_drag_nowhere);
    pn_test_add ("resize",           test_resize);
    pn_test_add ("resize_corner",    test_resize_corner);
    pn_test_add ("dialog",           test_dialog);
    pn_test_add ("dialog_unchanged", test_dialog_unchanged);
    pn_test_add ("settings_dialog",  test_settings_dialog);
    return pn_test_run ();
}
