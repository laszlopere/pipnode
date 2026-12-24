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

/* Test for adding a node from the palette without dragging it.
 *
 * The palette and a scrolled worksheet live in an off-screen window, so
 * nothing appears on the user's screen, but GTK still needs a display to
 * start: the test is skipped without one.
 *
 * Pinned here: activating a node in the palette names its type and a
 * group row does nothing; the new node lies in view, covers no other
 * node, is on the right sheet and is the selection; and when the view is
 * full the sheet scrolls to the node. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <gtk/gtk.h>

#include "pnisolate.h"
#include "unit/pntest.h"
#include "pn-flow.h"
#include "pn-node.h"
#include "pn-palette.h"
#include "pn-worksheet.h"

/* Exit status that tells automake the test was skipped. */
#define EXIT_SKIPPED 77

#define VIEW_WIDTH  700
#define VIEW_HEIGHT 400

typedef struct
{
    GtkWidget     *window;
    GtkWidget     *scrolled;
    PnWorksheet   *sheet;
    PnFlow        *flow;
} Fixture;

static void
settle (void)
{
    /* Bounded: a repainting widget may never let the loop run dry. */
    const gint64 until = g_get_monotonic_time () + 200 * G_TIME_SPAN_MILLISECOND;

    while (g_get_monotonic_time () < until)
        if (!g_main_context_iteration (NULL, FALSE))
            g_usleep (1000);
}

static void
setup (Fixture *f)
{
    GtkWidget *sheet;

    f->flow     = pn_flow_new ();
    sheet       = pn_worksheet_new_for_flow (f->flow, "Second");
    f->sheet    = PN_WORKSHEET (sheet);
    f->scrolled = gtk_scrolled_window_new (NULL, NULL);
    f->window   = gtk_offscreen_window_new ();
    gtk_widget_set_size_request (f->scrolled, VIEW_WIDTH, VIEW_HEIGHT);
    gtk_container_add (GTK_CONTAINER (f->scrolled), sheet);
    gtk_container_add (GTK_CONTAINER (f->window), f->scrolled);
    gtk_widget_show_all (f->window);
    settle ();
}

static void
teardown (Fixture *f)
{
    gtk_widget_destroy (f->window);
    g_object_unref (f->flow);
}

static void
get_view (Fixture *f, double *x, double *y, double *w, double *h)
{
    GtkScrolledWindow *sw = GTK_SCROLLED_WINDOW (f->scrolled);
    GtkAdjustment     *ha = gtk_scrolled_window_get_hadjustment (sw);
    GtkAdjustment     *va = gtk_scrolled_window_get_vadjustment (sw);

    *x = gtk_adjustment_get_value (ha);
    *y = gtk_adjustment_get_value (va);
    *w = gtk_adjustment_get_page_size (ha);
    *h = gtk_adjustment_get_page_size (va);
}

static gboolean
is_in_view (Fixture *f, PnNode *node)
{
    const PnPoint *p = pn_node_get_position (node);
    double         x, y, w, h, nw, nh;

    get_view (f, &x, &y, &w, &h);
    pn_node_get_size (node, &nw, &nh);
    return p->x >= x && p->y >= y && p->x + nw <= x + w && p->y + nh <= y + h;
}

static guint
count_overlaps (Fixture *f)
{
    PnNodeStore *nodes = pn_flow_get_nodes (f->flow);
    const guint  n     = pn_node_store_get_length (nodes);
    guint        i, j, hits = 0;

    for (i = 0; i < n; i++)
        for (j = i + 1; j < n; j++)
        {
            PnNode        *a = pn_node_store_get_node (nodes, i);
            PnNode        *b = pn_node_store_get_node (nodes, j);
            const PnPoint *p = pn_node_get_position (a);
            const PnPoint *q = pn_node_get_position (b);
            double         aw, ah, bw, bh;

            if (g_strcmp0 (pn_node_get_worksheet (a),
                           pn_node_get_worksheet (b)) != 0)
                continue;
            pn_node_get_size (a, &aw, &ah);
            pn_node_get_size (b, &bw, &bh);
            if (p->x < q->x + bw && q->x < p->x + aw &&
                p->y < q->y + bh && q->y < p->y + ah)
                hits++;
        }
    return hits;
}

static void
test_first_node (void)
{
    Fixture        f;
    PnNode        *node;
    const PnPoint *p;
    double         w, h;
    gchar        **uuids;

    setup (&f);
    node = pn_worksheet_add_node_at_free_spot (f.sheet, "PnInverter");
    PN_CHECK (node != NULL);
    PN_CHECK_CMPSTR (pn_node_get_worksheet (node), ==, "Second");

    /* In the middle, give or take the snap to the grid. */
    p = pn_node_get_position (node);
    pn_node_get_size (node, &w, &h);
    PN_CHECK_NEAR (p->x + w / 2.0, VIEW_WIDTH / 2.0, 11.0);
    PN_CHECK_NEAR (p->y + h / 2.0, VIEW_HEIGHT / 2.0, 11.0);

    uuids = pn_worksheet_get_selection_uuids (f.sheet);
    PN_CHECK_CMPINT (g_strv_length (uuids), ==, 1);
    PN_CHECK_CMPSTR (uuids[0], ==, pn_node_get_uuid (node));
    g_strfreev (uuids);

    PN_CHECK (pn_worksheet_add_node_at_free_spot (f.sheet, "NoSuch") == NULL);
    PN_CHECK_CMPINT (pn_node_store_get_length (
            pn_flow_get_nodes (f.flow)), ==, 1);

    teardown (&f);
}

/* Different shapes: a fire button on the left, a plot below. */
static void
test_no_overlap (void)
{
    const gchar *const types[] = { "PnInject", "PnInverter", "PnGraph",
                                   "PnInject", "PnCounter" };
    Fixture f;
    guint   i;

    setup (&f);
    for (i = 0; i < 20; i++)
    {
        PnNode *node = pn_worksheet_add_node_at_free_spot (
                f.sheet, types[i % G_N_ELEMENTS (types)]);

        PN_CHECK (node != NULL);
        settle ();
        PN_CHECK (node != NULL && is_in_view (&f, node));
    }
    PN_CHECK_CMPINT (count_overlaps (&f), ==, 0);

    teardown (&f);
}

/* As long as there is room in view, the sheet stays where it is. */
static void
test_scrolled_view (void)
{
    Fixture f;
    double  x, y, w, h, x2, y2;
    guint   i;

    setup (&f);

    /* A node far away makes the sheet large enough to scroll. */
    pn_node_set_position (
            pn_worksheet_add_node_at_free_spot (f.sheet, "PnInverter"),
            &(PnPoint) { 3000.0, 2000.0 });
    settle ();
    pn_worksheet_set_scroll (f.sheet, 300.0, 200.0);
    get_view (&f, &x, &y, &w, &h);
    PN_CHECK_NEAR (x, 300.0, 0.5);      /* the sheet did scroll */

    for (i = 0; i < 6; i++)
        PN_CHECK (is_in_view (&f, pn_worksheet_add_node_at_free_spot (
                f.sheet, "PnInverter")));
    settle ();
    get_view (&f, &x2, &y2, &w, &h);
    PN_CHECK_NEAR (x2, x, 0.01);
    PN_CHECK_NEAR (y2, y, 0.01);

    teardown (&f);
}

/* Nodes of another sheet take no room on this one. */
static void
test_other_sheet (void)
{
    Fixture f;
    PnNode *a, *b;

    setup (&f);
    a = pn_worksheet_add_node_at_free_spot (f.sheet, "PnInverter");
    pn_node_set_worksheet (a, "Third");
    b = pn_worksheet_add_node_at_free_spot (f.sheet, "PnInverter");
    PN_CHECK_NEAR (pn_node_get_position (a)->x,
                   pn_node_get_position (b)->x, 0.01);
    PN_CHECK_NEAR (pn_node_get_position (a)->y,
                   pn_node_get_position (b)->y, 0.01);

    teardown (&f);
}

/* Removed before the sheet got around to scrolling to it. */
static void
test_removed_at_once (void)
{
    Fixture f;

    setup (&f);
    pn_worksheet_delete_node (f.sheet, pn_worksheet_add_node_at_free_spot (
            f.sheet, "PnInverter"));
    settle ();
    PN_CHECK_CMPINT (pn_node_store_get_length (
            pn_flow_get_nodes (f.flow)), ==, 0);

    teardown (&f);
}

/* ---- the palette ---- */

static void
on_node_activated (PnPalette *palette, const gchar *type_name,
                   gpointer user_data)
{
    (void) palette;
    g_ptr_array_add (user_data, g_strdup (type_name));
}

static void
find_tree (GtkWidget *widget, gpointer user_data)
{
    GtkWidget **tree = user_data;

    if (GTK_IS_TREE_VIEW (widget))
        *tree = widget;
    else if (GTK_IS_CONTAINER (widget))
        gtk_container_foreach (GTK_CONTAINER (widget), find_tree, tree);
}

static gboolean
activate_row (GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter,
              gpointer user_data)
{
    GtkTreeView *tree = user_data;

    (void) model;
    (void) iter;
    gtk_tree_view_row_activated (tree, path,
                                 gtk_tree_view_get_column (tree, 0));
    return FALSE;
}

static gboolean
count_leaf (GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter,
            gpointer user_data)
{
    (void) path;
    if (!gtk_tree_model_iter_has_child (model, iter))
        (*(guint *) user_data)++;
    return FALSE;
}

static void
test_palette (void)
{
    GtkWidget    *palette = g_object_ref_sink (pn_palette_new ());
    GtkWidget    *tree    = NULL;
    GPtrArray    *names   = g_ptr_array_new_with_free_func (g_free);
    GtkTreeModel *model;
    guint         n_leaves = 0, n_unknown = 0, i;

    find_tree (palette, &tree);
    PN_CHECK (tree != NULL);
    g_signal_connect (palette, "node-activated",
                      G_CALLBACK (on_node_activated), names);

    /* Every row, groups too: one signal for each node, none for groups. */
    model = gtk_tree_view_get_model (GTK_TREE_VIEW (tree));
    gtk_tree_model_foreach (model, activate_row, tree);
    gtk_tree_model_foreach (model, count_leaf, &n_leaves);
    PN_CHECK_CMPINT (n_leaves, >, 10);
    PN_CHECK_CMPINT (names->len, ==, n_leaves);

    for (i = 0; i < names->len; i++)
        if (g_type_from_name (g_ptr_array_index (names, i)) == G_TYPE_INVALID)
            n_unknown++;
    PN_CHECK_CMPINT (n_unknown, ==, 0);

    g_ptr_array_unref (names);
    gtk_widget_destroy (palette);
    g_object_unref (palette);
}

int
main (int argc, char **argv)
{
    pn_isolate ();
    pn_test_init (&argc, &argv, "pn-palette-add");
    if (!gtk_init_check (&argc, &argv))
    {
        g_print ("pn-palette-add: skipped, no display\n");
        return EXIT_SKIPPED;
    }

    pn_test_add ("first_node",      test_first_node);
    pn_test_add ("no_overlap",      test_no_overlap);
    pn_test_add ("scrolled_view",   test_scrolled_view);
    pn_test_add ("other_sheet",     test_other_sheet);
    pn_test_add ("removed_at_once", test_removed_at_once);
    pn_test_add ("palette",         test_palette);
    return pn_test_run ();
}
