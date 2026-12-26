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

/* Test for the sheet tabs of the editor window: the menu a right click on
 * a tab opens, the close button of the tab, and dragging it.
 *
 * The windows, menus and dialogs are real and do show up, but the mouse is
 * not touched: the right click and the drag are made-up events, and a timer
 * answers the dialogs.
 *
 * Pinned here: renaming, moving and deleting act on the tab clicked, not
 * on the one shown; the tabs, the document and the nodes agree afterwards;
 * renaming and deleting are one step each for undo; nothing changes when
 * cancelled or refused; the last sheet cannot be deleted; and a new
 * document has the one default sheet. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include <gtk/gtk.h>

#include "pnisolate.h"
#include "unit/pntest.h"
#include "pn-flow.h"
#include "pn-history.h"
#include "pn-inverter.h"
#include "pn-node.h"
#include "pn-node-store.h"
#include "pn-window.h"
#include "pn-wire.h"
#include "pn-wire-store.h"
#include "pn-worksheet.h"

/* Exit status that tells automake the test was skipped. */
#define EXIT_SKIPPED 77

typedef struct
{
    PnWindow    *win;
    PnFlow      *flow;
    GtkNotebook *tabs;
    guint        tick;

    const gchar *new_name;     /* for the name prompt, or NULL to cancel */
    gboolean     confirm;      /* the answer to the question */

    gchar       *offered;      /* what the last prompt was filled with */
    gchar       *question;     /* the text of the last question */
    guint        n_prompts;
    guint        n_questions;
    guint        n_errors;
    guint        n_unknown;
} Fixture;

static void
settle (void)
{
    while (gtk_events_pending ())
        gtk_main_iteration ();
}

/* ---- widgets ---- */

/* The first widget of @type below @widget.  The tabs of a notebook are not
 * among its children. */
static GtkWidget *
find_type (GtkWidget *widget, GType type)
{
    GtkWidget *found = NULL;
    GList     *children, *l;

    if (g_type_is_a (G_OBJECT_TYPE (widget), type))
        return widget;
    if (!GTK_IS_CONTAINER (widget))
        return NULL;

    children = gtk_container_get_children (GTK_CONTAINER (widget));
    for (l = children; l != NULL && found == NULL; l = l->next)
        found = find_type (l->data, type);
    g_list_free (children);
    return found;
}

static GtkWidget *
find_item (GtkWidget *widget, const gchar *label)
{
    GtkWidget *found = NULL;
    GList     *children, *l;

    if (GTK_IS_MENU_ITEM (widget))
    {
        GtkWidget *submenu =
                gtk_menu_item_get_submenu (GTK_MENU_ITEM (widget));

        if (g_strcmp0 (gtk_menu_item_get_label (GTK_MENU_ITEM (widget)),
                       label) == 0)
            return widget;
        return submenu != NULL ? find_item (submenu, label) : NULL;
    }
    if (!GTK_IS_CONTAINER (widget))
        return NULL;

    children = gtk_container_get_children (GTK_CONTAINER (widget));
    for (l = children; l != NULL && found == NULL; l = l->next)
        found = find_item (l->data, label);
    g_list_free (children);
    return found;
}

/* ---- the dialogs ---- */

static void
answer_dialog (Fixture *f, GtkWidget *dialog)
{
    GtkMessageType  type = GTK_MESSAGE_OTHER;
    GtkWidget      *entry;

    if (GTK_IS_MESSAGE_DIALOG (dialog))
    {
        g_object_get (dialog, "message-type", &type, NULL);
        if (type == GTK_MESSAGE_QUESTION)
        {
            f->n_questions++;
            g_free (f->question);
            g_object_get (dialog, "text", &f->question, NULL);
            gtk_dialog_response (GTK_DIALOG (dialog),
                                 f->confirm ? GTK_RESPONSE_OK
                                            : GTK_RESPONSE_CANCEL);
            return;
        }
        if (type == GTK_MESSAGE_ERROR)
        {
            f->n_errors++;
            gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
            return;
        }
    }

    entry = find_type (gtk_dialog_get_content_area (GTK_DIALOG (dialog)),
                       GTK_TYPE_ENTRY);
    if (entry == NULL)
    {
        f->n_unknown++;
        gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_DELETE_EVENT);
        return;
    }

    f->n_prompts++;
    g_free (f->offered);
    f->offered = g_strdup (gtk_entry_get_text (GTK_ENTRY (entry)));
    if (f->new_name != NULL)
        gtk_entry_set_text (GTK_ENTRY (entry), f->new_name);
    gtk_dialog_response (GTK_DIALOG (dialog),
                         f->new_name != NULL ? GTK_RESPONSE_ACCEPT
                                             : GTK_RESPONSE_CANCEL);
}

/* Answers the one dialog that is open, if any; it is modal. */
static gboolean
on_tick (gpointer user_data)
{
    GList *list = gtk_window_list_toplevels ();
    GList *l;

    for (l = list; l != NULL; l = l->next)
        if (GTK_IS_DIALOG (l->data) && gtk_widget_get_mapped (l->data))
        {
            answer_dialog (user_data, l->data);
            break;
        }
    g_list_free (list);
    return G_SOURCE_CONTINUE;
}

/* How many dialogs of each kind there were since the last call. */
static void
check_dialogs (Fixture *f, guint prompts, guint questions, guint errors)
{
    PN_CHECK_CMPINT (f->n_prompts,   ==, prompts);
    PN_CHECK_CMPINT (f->n_questions, ==, questions);
    PN_CHECK_CMPINT (f->n_errors,    ==, errors);
    PN_CHECK_CMPINT (f->n_unknown,   ==, 0);
    f->n_prompts = f->n_questions = f->n_errors = f->n_unknown = 0;
}

/* ---- the document ---- */

static void
add_node (Fixture *f, const gchar *name, const gchar *sheet, double x)
{
    const PnPoint  at   = { x, 100.0 };
    PnNode        *node = PN_NODE (pn_inverter_new ());

    pn_node_set_name (node, name);
    pn_node_set_position (node, &at);
    pn_node_set_worksheet (node, sheet);
    pn_flow_add_node (f->flow, node);
    g_object_unref (node);   /* the store holds it */
}

/* Nothing to undo and nothing to save. */
static void
forget_changes (Fixture *f)
{
    settle ();
    pn_history_clear (pn_flow_get_history (f->flow));
    pn_flow_set_modified (f->flow, FALSE);
}

/* The sheets A, B and C.  Each has two nodes, a1 and a2 on A and so on,
 * with a wire between them.  B is shown. */
static void
setup (Fixture *f)
{
    static const gchar *const sheets[] = { "A", "B", "C" };
    guint i;

    *f = (Fixture) { .win = g_object_ref (pn_window_new (NULL)) };
    f->flow = pn_window_get_flow (f->win);
    f->tabs = GTK_NOTEBOOK (find_type (GTK_WIDGET (f->win),
                                       GTK_TYPE_NOTEBOOK));
    f->tick = g_timeout_add (20, on_tick, f);

    pn_flow_rename_sheet (f->flow, "Worksheet", "A");
    pn_flow_add_sheet (f->flow, "B");
    pn_flow_add_sheet (f->flow, "C");
    for (i = 0; i < G_N_ELEMENTS (sheets); i++)
    {
        PnNodeStore *nodes = pn_flow_get_nodes (f->flow);
        gchar       *one   = g_strdup_printf ("%c1", 'a' + (int) i);
        gchar       *two   = g_strdup_printf ("%c2", 'a' + (int) i);
        PnWire      *wire;

        add_node (f, one, sheets[i], 100.0);
        add_node (f, two, sheets[i], 400.0);
        wire = pn_wire_new_ports (pn_node_store_get_node (nodes, 2 * i), 0,
                                  pn_node_store_get_node (nodes, 2 * i + 1),
                                  0);
        pn_wire_store_add (pn_flow_get_wires (f->flow), wire);
        g_object_unref (wire);
        g_free (one);
        g_free (two);
    }
    pn_flow_set_active_sheet (f->flow, "B");
    forget_changes (f);
}

static void
teardown (Fixture *f)
{
    check_dialogs (f, 0, 0, 0);
    gtk_widget_destroy (GTK_WIDGET (f->win));
    settle ();
    g_source_remove (f->tick);
    g_object_unref (f->win);
    g_free (f->offered);
    g_free (f->question);
}

/* The wires of @flow between two nodes that are both in it. */
static guint
count_wires (PnFlow *flow)
{
    PnNodeStore *nodes = pn_flow_get_nodes (flow);
    PnWireStore *wires = pn_flow_get_wires (flow);
    guint        count = 0;
    guint        i, j;

    for (i = 0; i < pn_wire_store_get_length (wires); i++)
    {
        PnWire *wire = pn_wire_store_get_wire (wires, i);
        guint   ends = 0;

        for (j = 0; j < pn_node_store_get_length (nodes); j++)
        {
            PnNode *node = pn_node_store_get_node (nodes, j);

            if (node == pn_wire_get_source (wire) ||
                node == pn_wire_get_target (wire))
                ends++;
        }
        if (ends == 2)
            count++;
    }
    return count;
}

/* The sheets of @flow in order, each with its nodes: "A:a1,a2 B: ". */
static gchar *
describe_flow (PnFlow *flow)
{
    PnNodeStore        *nodes = pn_flow_get_nodes (flow);
    GString            *text  = g_string_new (NULL);
    const gchar *const *sheets;
    guint               n, i, j;

    sheets = pn_flow_get_sheets (flow, &n);
    for (i = 0; i < n; i++)
    {
        const gchar *comma = "";

        g_string_append_printf (text, "%s%s:", i > 0 ? " " : "", sheets[i]);
        for (j = 0; j < pn_node_store_get_length (nodes); j++)
        {
            PnNode *node = pn_node_store_get_node (nodes, j);

            if (g_strcmp0 (pn_node_get_worksheet (node), sheets[i]) != 0)
                continue;
            g_string_append_printf (text, "%s%s", comma,
                                    pn_node_get_name (node));
            comma = ",";
        }
    }
    return g_string_free (text, FALSE);
}

/* The title on the tab of page @index. */
static const gchar *
tab_title (Fixture *f, gint index)
{
    GtkWidget *page = gtk_notebook_get_nth_page (f->tabs, index);

    return gtk_label_get_text (GTK_LABEL (find_type (
            gtk_notebook_get_tab_label (f->tabs, page), GTK_TYPE_LABEL)));
}

/* Checks the sheets with their nodes, the sheet shown, and that the tabs,
 * the canvases on them and a saved copy all agree. */
static void
check_sheets (Fixture *f, const gchar *expected, const gchar *shown)
{
    const gchar *const *sheets;
    PnFlow             *copy = pn_flow_new ();
    gchar              *text = describe_flow (f->flow);
    gchar              *json;
    guint               n, i, n_nodes;

    PN_CHECK_CMPSTR (text, ==, expected);
    g_free (text);

    sheets = pn_flow_get_sheets (f->flow, &n);
    PN_CHECK_CMPINT (gtk_notebook_get_n_pages (f->tabs), ==, n);
    for (i = 0; i < n && (gint) i < gtk_notebook_get_n_pages (f->tabs); i++)
    {
        GtkWidget *sheet = find_type (gtk_notebook_get_nth_page (f->tabs, i),
                                      PN_TYPE_WORKSHEET);

        PN_CHECK_CMPSTR (tab_title (f, i), ==, sheets[i]);
        PN_CHECK_CMPSTR (pn_worksheet_get_sheet_name (PN_WORKSHEET (sheet)),
                         ==, sheets[i]);
    }

    PN_CHECK_CMPSTR (pn_flow_get_active_sheet (f->flow), ==, shown);
    PN_CHECK_CMPSTR (tab_title (f, gtk_notebook_get_current_page (f->tabs)),
                     ==, shown);
    PN_CHECK_CMPSTR (pn_worksheet_get_sheet_name (
                             pn_window_get_worksheet (f->win)), ==, shown);

    /* Every pair of nodes still has its wire. */
    n_nodes = pn_node_store_get_length (pn_flow_get_nodes (f->flow));
    PN_CHECK_CMPINT (count_wires (f->flow), ==, n_nodes / 2);

    json = pn_flow_to_string (f->flow);
    PN_CHECK (pn_flow_load_from_data (copy, json, NULL));
    text = describe_flow (copy);
    PN_CHECK_CMPSTR (text, ==, expected);
    PN_CHECK_CMPSTR (pn_flow_get_active_sheet (copy), ==, shown);
    PN_CHECK_CMPINT (count_wires (copy), ==, n_nodes / 2);
    g_free (text);
    g_free (json);
    g_object_unref (copy);
}

#define ALL_SHEETS "A:a1,a2 B:b1,b2 C:c1,c2"

static void
check_unchanged (Fixture *f)
{
    check_sheets (f, ALL_SHEETS, "B");
    PN_CHECK_FALSE (pn_flow_is_modified (f->flow));
    PN_CHECK_FALSE (pn_history_can_undo (pn_flow_get_history (f->flow)));
}

static void
choose_item (Fixture *f, const gchar *label)
{
    GtkWidget *item = find_item (GTK_WIDGET (f->win), label);

    PN_CHECK (item != NULL);
    if (item != NULL)
        gtk_menu_item_activate (GTK_MENU_ITEM (item));
    settle ();
}

/* Checks what an edit of the sheets from setup() led to, and that it is
 * one step: undone at once, and made again. */
static void
check_one_step (Fixture *f, const gchar *expected, const gchar *shown)
{
    PnHistory *history = pn_flow_get_history (f->flow);

    check_sheets (f, expected, shown);
    PN_CHECK (pn_flow_is_modified (f->flow));
    PN_CHECK (pn_history_can_undo (history));

    choose_item (f, "_Undo");
    check_sheets (f, ALL_SHEETS, "B");
    PN_CHECK_FALSE (pn_flow_is_modified (f->flow));
    PN_CHECK_FALSE (pn_history_can_undo (history));

    choose_item (f, "_Redo");
    check_sheets (f, expected, shown);
    PN_CHECK (pn_flow_is_modified (f->flow));
}

/* ---- the tabs ---- */

static GtkWidget *
find_page (Fixture *f, const gchar *title)
{
    gint i;

    for (i = 0; i < gtk_notebook_get_n_pages (f->tabs); i++)
        if (g_strcmp0 (tab_title (f, i), title) == 0)
            return gtk_notebook_get_nth_page (f->tabs, i);
    g_error ("no tab is called %s", title);
}

static GtkWidget *
find_tab (Fixture *f, const gchar *title)
{
    return gtk_notebook_get_tab_label (f->tabs, find_page (f, title));
}

/* The window's menu for the tabs, once a right click opened it. */
static GtkWidget *
find_tab_menu (void)
{
    GtkWidget *menu = NULL;
    GList     *list = gtk_window_list_toplevels ();
    GList     *l;

    for (l = list; l != NULL && menu == NULL; l = l->next)
    {
        GtkWidget *child = gtk_bin_get_child (GTK_BIN (l->data));

        if (child != NULL && GTK_IS_MENU (child) &&
            find_item (child, "Move Left") != NULL)
            menu = child;
    }
    g_list_free (list);
    return menu;
}

/* Right-clicks the tab of @sheet and picks @label from its menu. */
static void
choose_tab_item (Fixture *f, const gchar *sheet, const gchar *label)
{
    GtkWidget *box     = find_type (find_tab (f, sheet), GTK_TYPE_EVENT_BOX);
    GdkEvent  *event   = gdk_event_new (GDK_BUTTON_PRESS);
    GdkSeat   *seat    = gdk_display_get_default_seat (
                                 gtk_widget_get_display (box));
    gboolean   handled = FALSE;
    GtkWidget *menu, *item;

    event->button.window = g_object_ref (gtk_widget_get_window (box));
    event->button.button = GDK_BUTTON_SECONDARY;
    gdk_event_set_device (event, gdk_seat_get_pointer (seat));
    g_signal_emit_by_name (box, "button-press-event", event, &handled);
    gdk_event_free (event);
    PN_CHECK (handled);

    menu = find_tab_menu ();
    if (menu == NULL)
        g_error ("the right click opened no menu");
    item = find_item (menu, label);
    PN_CHECK (item != NULL);
    if (item != NULL)
        gtk_menu_shell_activate_item (GTK_MENU_SHELL (menu), item, TRUE);
    settle ();

    /* The window leaves it around, and the next one is to be found. */
    gtk_widget_destroy (menu);
    settle ();
}

static void
click_close (Fixture *f, const gchar *sheet)
{
    gtk_button_clicked (GTK_BUTTON (find_type (find_tab (f, sheet),
                                               GTK_TYPE_BUTTON)));
    settle ();
}

/* ---- renaming ---- */

static void
test_rename (void)
{
    static const struct
    {
        const gchar *sheet, *expected, *shown;
    } cases[] = {
        { "A", "New name:a1,a2 B:b1,b2 C:c1,c2", "B" },
        { "B", "A:a1,a2 New name:b1,b2 C:c1,c2", "New name" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        Fixture f;

        setup (&f);
        f.new_name = "New name";
        choose_tab_item (&f, cases[i].sheet, "Rename…");
        check_dialogs (&f, 1, 0, 0);
        PN_CHECK_CMPSTR (f.offered, ==, cases[i].sheet);
        check_one_step (&f, cases[i].expected, cases[i].shown);
        teardown (&f);
    }
}

/* A name in use is refused; the others change nothing, without a word. */
static void
test_rename_refused (void)
{
    static const struct
    {
        const gchar *name;
        guint        n_errors;
    } cases[] = {
        { "C",  1 },
        { "",   0 },
        { "A",  0 },   /* the name it has */
        { NULL, 0 },   /* cancelled */
    };
    Fixture f;
    guint   i;

    setup (&f);
    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        f.new_name = cases[i].name;
        choose_tab_item (&f, "A", "Rename…");
        check_dialogs (&f, 1, 0, cases[i].n_errors);
        check_unchanged (&f);
    }
    teardown (&f);
}

/* ---- a new document ---- */

/* File -> New, with and without a sheet that has the default name. */
static void
test_new (void)
{
    static const gchar *const names[] = { "A", "Worksheet" };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (names); i++)
    {
        Fixture f;

        setup (&f);
        pn_flow_rename_sheet (f.flow, "A", names[i]);
        forget_changes (&f);
        choose_item (&f, "_New");
        check_sheets (&f, "Worksheet:", "Worksheet");
        PN_CHECK_FALSE (pn_flow_is_modified (f.flow));
        teardown (&f);
    }
}

/* ---- moving ---- */

static void
test_move (void)
{
    static const struct
    {
        const gchar *sheet, *item, *expected;
    } cases[] = {
        { "A", "Move Right", "B:b1,b2 A:a1,a2 C:c1,c2" },
        { "B", "Move Right", "A:a1,a2 C:c1,c2 B:b1,b2" },
        { "B", "Move Left",  "B:b1,b2 A:a1,a2 C:c1,c2" },
        { "C", "Move Left",  "A:a1,a2 C:c1,c2 B:b1,b2" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        Fixture f;

        setup (&f);
        choose_tab_item (&f, cases[i].sheet, cases[i].item);
        check_sheets (&f, cases[i].expected, "B");
        PN_CHECK (pn_flow_is_modified (f.flow));
        teardown (&f);
    }
}

/* From one end to the other, and no further. */
static void
test_move_ends (void)
{
    Fixture f;

    setup (&f);
    choose_tab_item (&f, "A", "Move Left");
    check_unchanged (&f);
    choose_tab_item (&f, "C", "Move Right");
    check_unchanged (&f);

    choose_tab_item (&f, "A", "Move Right");
    choose_tab_item (&f, "A", "Move Right");
    check_sheets (&f, "B:b1,b2 C:c1,c2 A:a1,a2", "B");
    choose_tab_item (&f, "A", "Move Right");
    check_sheets (&f, "B:b1,b2 C:c1,c2 A:a1,a2", "B");
    teardown (&f);
}

/* ---- dragging ---- */

static void
send_mouse (Fixture *f, GdkEventType type, gint x, gint y)
{
    GtkWidget *widget = GTK_WIDGET (f->tabs);
    GdkEvent  *event  = gdk_event_new (type);
    GdkWindow *window = g_object_ref (gtk_widget_get_window (widget));
    gint       left, top;

    /* The notebook follows a drag by the place on the screen. */
    gdk_window_get_origin (window, &left, &top);
    if (type == GDK_MOTION_NOTIFY)
    {
        event->motion.window = window;
        event->motion.x      = x;
        event->motion.y      = y;
        event->motion.x_root = left + x;
        event->motion.y_root = top + y;
        event->motion.state  = GDK_BUTTON1_MASK;
    }
    else
    {
        event->button.window = window;
        event->button.x      = x;
        event->button.y      = y;
        event->button.x_root = left + x;
        event->button.y_root = top + y;
        event->button.button = GDK_BUTTON_PRIMARY;
        event->button.state  = type == GDK_BUTTON_RELEASE ? GDK_BUTTON1_MASK
                                                          : 0;
    }
    gdk_event_set_device (event, gdk_seat_get_pointer (
            gdk_display_get_default_seat (gtk_widget_get_display (widget))));
    gtk_widget_event (widget, event);
    gdk_event_free (event);
}

/* Do the tabs stand side by side in their order?  A new or moved one does
 * only after the next layout of the window. */
static gboolean
tabs_in_place (Fixture *f)
{
    gint end = 0;
    gint i;

    for (i = 0; i < gtk_notebook_get_n_pages (f->tabs); i++)
    {
        GtkWidget     *page = gtk_notebook_get_nth_page (f->tabs, i);
        GtkAllocation  at;

        gtk_widget_get_allocation (gtk_notebook_get_tab_label (f->tabs, page),
                                   &at);
        if (at.x < end || at.width <= 1)
            return FALSE;
        end = at.x + at.width;
    }
    return TRUE;
}

static void
wait_for_tabs (Fixture *f)
{
    const gint64 deadline = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;

    /* The timer of the fixture ends each wait for an event. */
    settle ();
    while (!tabs_in_place (f) && g_get_monotonic_time () < deadline)
        gtk_main_iteration ();
    PN_CHECK (tabs_in_place (f));
}

/* Drags the tab called @tab over the one called @over, to the far side of
 * it, and drops it there. */
static void
drag_tab (Fixture *f, const gchar *tab, const gchar *over)
{
    GtkAllocation from, to;
    gint          x, y, end;

    wait_for_tabs (f);
    gtk_widget_get_allocation (find_tab (f, tab), &from);
    gtk_widget_get_allocation (find_tab (f, over), &to);
    x   = from.x + from.width / 2;
    y   = from.y + from.height / 2;
    end = to.x > from.x ? to.x + to.width - 1 : to.x + 1;

    send_mouse (f, GDK_BUTTON_PRESS, x, y);
    send_mouse (f, GDK_MOTION_NOTIFY, (x + end) / 2, y);
    send_mouse (f, GDK_MOTION_NOTIFY, end, y);
    send_mouse (f, GDK_BUTTON_RELEASE, end, y);
    settle ();
}

/* The titles of all tabs in order: "A,B,C". */
static void
check_tabs (Fixture *f, const gchar *expected)
{
    GString *text = g_string_new (NULL);
    gint     i;

    for (i = 0; i < gtk_notebook_get_n_pages (f->tabs); i++)
        g_string_append_printf (text, "%s%s", i > 0 ? "," : "",
                                tab_title (f, i));
    PN_CHECK_CMPSTR (text->str, ==, expected);
    g_string_free (text, TRUE);
}

/* A drag shows the sheet dragged. */
static void
test_drag (void)
{
    static const struct
    {
        const gchar *sheet, *over, *expected;
    } cases[] = {
        { "A", "B", "B:b1,b2 A:a1,a2 C:c1,c2" },
        { "A", "C", "B:b1,b2 C:c1,c2 A:a1,a2" },
        { "B", "A", "B:b1,b2 A:a1,a2 C:c1,c2" },
        { "C", "A", "C:c1,c2 A:a1,a2 B:b1,b2" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        Fixture f;

        setup (&f);
        pn_flow_set_active_sheet (f.flow, cases[i].sheet);
        forget_changes (&f);
        drag_tab (&f, cases[i].sheet, cases[i].over);
        check_sheets (&f, cases[i].expected, cases[i].sheet);
        PN_CHECK (pn_flow_is_modified (f.flow));
        teardown (&f);
    }
}

/* The layout tabs stay where the user put them, and only the order of the
 * sheets among themselves goes into the document. */
static void
test_drag_layouts (void)
{
    static const struct
    {
        const gchar *tab, *over, *tabs, *expected;
        gboolean     modified;
    } steps[] = {
        /* A layout between the sheets is no change of the document. */
        { "Panel Applet",   "B", "A,Panel Applet,B,C,Desktop Layout",
          "A:a1,a2 B:b1,b2 C:c1,c2", FALSE },
        { "Desktop Layout", "C", "A,Panel Applet,B,Desktop Layout,C",
          "A:a1,a2 B:b1,b2 C:c1,c2", FALSE },
        /* Nor is a sheet that only passes a layout. */
        { "A", "Panel Applet",   "Panel Applet,A,B,Desktop Layout,C",
          "A:a1,a2 B:b1,b2 C:c1,c2", FALSE },
        { "C", "B",              "Panel Applet,A,C,B,Desktop Layout",
          "A:a1,a2 C:c1,c2 B:b1,b2", TRUE },
        { "A", "Desktop Layout", "Panel Applet,C,B,Desktop Layout,A",
          "C:c1,c2 B:b1,b2 A:a1,a2", TRUE },
        { "A", "Panel Applet",   "A,Panel Applet,C,B,Desktop Layout",
          "A:a1,a2 C:c1,c2 B:b1,b2", TRUE },
    };
    Fixture f;
    guint   i;

    setup (&f);
    pn_flow_set_panel_editor_open (f.flow, TRUE);
    pn_flow_set_desktop_editor_open (f.flow, TRUE);
    settle ();
    check_tabs (&f, "A,B,C,Panel Applet,Desktop Layout");

    for (i = 0; i < G_N_ELEMENTS (steps); i++)
    {
        PnFlow *copy = pn_flow_new ();
        gchar  *json, *text;

        /* Shown before the drag, as that is no change to look for. */
        gtk_notebook_set_current_page (f.tabs, gtk_notebook_page_num (
                f.tabs, find_page (&f, steps[i].tab)));
        forget_changes (&f);
        drag_tab (&f, steps[i].tab, steps[i].over);

        check_tabs (&f, steps[i].tabs);
        PN_CHECK_CMPINT (pn_flow_is_modified (f.flow), ==,
                         steps[i].modified);
        json = pn_flow_to_string (f.flow);
        PN_CHECK (pn_flow_load_from_data (copy, json, NULL));
        text = describe_flow (copy);
        PN_CHECK_CMPSTR (text, ==, steps[i].expected);
        g_free (text);
        g_free (json);
        g_object_unref (copy);
    }
    teardown (&f);
}

/* ---- deleting ---- */

typedef void (*DeleteFunc) (Fixture *f, const gchar *sheet);

static void
delete_from_menu (Fixture *f, const gchar *sheet)
{
    choose_tab_item (f, sheet, "Delete");
}

/* The two ways to delete a sheet. */
static const DeleteFunc delete_funcs[] = { delete_from_menu, click_close };

static void
test_delete (void)
{
    static const struct
    {
        const gchar *sheet, *expected, *shown;
    } cases[] = {
        { "A", "B:b1,b2 C:c1,c2", "B" },
        { "B", "A:a1,a2 C:c1,c2", "C" },   /* the next one is shown */
        { "C", "A:a1,a2 B:b1,b2", "B" },
    };
    guint i, j;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
        for (j = 0; j < G_N_ELEMENTS (delete_funcs); j++)
        {
            Fixture  f;
            gchar   *quoted = g_strdup_printf ("\"%s\"", cases[i].sheet);

            setup (&f);
            f.confirm = TRUE;
            delete_funcs[j] (&f, cases[i].sheet);
            check_dialogs (&f, 0, 1, 0);
            PN_CHECK (f.question != NULL &&
                      strstr (f.question, quoted) != NULL);
            check_one_step (&f, cases[i].expected, cases[i].shown);
            teardown (&f);
            g_free (quoted);
        }
}

static void
test_delete_cancelled (void)
{
    Fixture f;
    guint   j;

    setup (&f);
    for (j = 0; j < G_N_ELEMENTS (delete_funcs); j++)
    {
        delete_funcs[j] (&f, "A");
        check_dialogs (&f, 0, 1, 0);
        check_unchanged (&f);
    }
    teardown (&f);
}

/* Down to one sheet, which is refused without a question. */
static void
test_delete_last (void)
{
    Fixture f;
    guint   j;

    setup (&f);
    f.confirm = TRUE;
    pn_flow_set_active_sheet (f.flow, "C");
    click_close (&f, "C");   /* with none after it, the one before is shown */
    check_dialogs (&f, 0, 1, 0);
    check_sheets (&f, "A:a1,a2 B:b1,b2", "B");
    click_close (&f, "B");
    check_dialogs (&f, 0, 1, 0);
    check_sheets (&f, "A:a1,a2", "A");
    forget_changes (&f);

    for (j = 0; j < G_N_ELEMENTS (delete_funcs); j++)
    {
        delete_funcs[j] (&f, "A");
        check_dialogs (&f, 0, 0, 1);
        check_sheets (&f, "A:a1,a2", "A");
        PN_CHECK_FALSE (pn_flow_is_modified (f.flow));
        PN_CHECK_FALSE (pn_history_can_undo (pn_flow_get_history (f.flow)));
    }
    teardown (&f);
}

/* The menu and the button of a tab go by the name it has now. */
static void
test_delete_renamed (void)
{
    guint j;

    for (j = 0; j < G_N_ELEMENTS (delete_funcs); j++)
    {
        Fixture f;

        setup (&f);
        f.new_name = "D";
        choose_tab_item (&f, "A", "Rename…");
        choose_tab_item (&f, "D", "Move Right");
        check_dialogs (&f, 1, 0, 0);
        f.confirm = TRUE;
        delete_funcs[j] (&f, "D");
        check_dialogs (&f, 0, 1, 0);
        check_sheets (&f, "B:b1,b2 C:c1,c2", "B");
        teardown (&f);
    }
}

int
main (int argc, char **argv)
{
    pn_isolate ();
    pn_test_init (&argc, &argv, "pn-window-sheets");
    if (!gtk_init_check (&argc, &argv))
    {
        g_print ("pn-window-sheets: skipped, no display\n");
        return EXIT_SKIPPED;
    }

    pn_test_add ("rename",           test_rename);
    pn_test_add ("rename_refused",   test_rename_refused);
    pn_test_add ("new",              test_new);
    pn_test_add ("move",             test_move);
    pn_test_add ("move_ends",        test_move_ends);
    pn_test_add ("drag",             test_drag);
    pn_test_add ("drag_layouts",     test_drag_layouts);
    pn_test_add ("delete",           test_delete);
    pn_test_add ("delete_cancelled", test_delete_cancelled);
    pn_test_add ("delete_last",      test_delete_last);
    pn_test_add ("delete_renamed",   test_delete_renamed);
    return pn_test_run ();
}
