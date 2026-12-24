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

/* Test for saving the document from the editor window, and for the
 * question whether to save, discard or cancel when changes would be lost.
 *
 * The windows are real and do show up.  The question is answered by a
 * callback of the test, or in the dialog itself; the file chooser and the
 * error message are answered by a timer.
 *
 * Pinned here: what each answer does to the window and to the file, on
 * closing, Quit, New and Open; that nothing is asked without changes; and
 * that a failed or cancelled save keeps the window open and the document
 * modified. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <gtk/gtk.h>
#include <glib/gstdio.h>

#include "pnisolate.h"
#include "unit/pntest.h"
#include "pn-flow.h"
#include "pn-inverter.h"
#include "pn-node.h"
#include "pn-node-store.h"
#include "pn-window.h"

/* Exit status that tells automake the test was skipped. */
#define EXIT_SKIPPED 77

typedef struct
{
    PnWindow       *win;
    gchar          *dir;          /* temporary, holds only @path */
    gchar          *path;
    guint           tick;

    GtkResponseType answer;       /* to the question, asked either way */
    const gchar    *choose;       /* what to pick in the chooser, or NULL */

    guint           n_asked;      /* calls of the callback */
    guint           n_questions;  /* dialogs with the question */
    guint           n_choosers;
    guint           n_errors;
    guint           n_unknown;
    gboolean        closed;
} Fixture;

static GtkResponseType
on_ask_save (PnWindow *win, gpointer user_data)
{
    Fixture *f = user_data;

    PN_CHECK (win == f->win);
    f->n_asked++;
    return f->answer;
}

static void
on_destroy (GtkWidget *widget, gpointer user_data)
{
    (void) widget;
    ((Fixture *) user_data)->closed = TRUE;
}

static void
answer_chooser (Fixture *f, GtkWidget *dialog)
{
    GtkFileChooser *chooser = GTK_FILE_CHOOSER (dialog);
    gchar          *dir, *name, *chosen;

    if (f->choose == NULL)
    {
        f->n_choosers++;
        gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CANCEL);
        return;
    }

    if (g_object_get_data (G_OBJECT (dialog), "accepted") != NULL)
        return;     /* it checks the file before it closes */

    /* The chooser takes a folder only after a while, so it is told once
     * and accepted on a later tick. */
    chosen = gtk_file_chooser_get_filename (chooser);
    if (g_strcmp0 (chosen, f->choose) == 0)
    {
        f->n_choosers++;
        g_object_set_data (G_OBJECT (dialog), "accepted", dialog);
        gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_ACCEPT);
    }
    else if (g_object_get_data (G_OBJECT (dialog), "told") == NULL)
    {
        dir  = g_path_get_dirname (f->choose);
        name = g_path_get_basename (f->choose);
        gtk_file_chooser_set_current_folder (chooser, dir);
        gtk_file_chooser_set_current_name (chooser, name);
        g_object_set_data (G_OBJECT (dialog), "told", dialog);
        g_free (dir);
        g_free (name);
    }
    g_free (chosen);
}

static void
answer_dialog (Fixture *f, GtkWidget *dialog)
{
    GtkMessageType type = GTK_MESSAGE_OTHER;

    if (GTK_IS_FILE_CHOOSER (dialog))
    {
        answer_chooser (f, dialog);
        return;
    }

    if (GTK_IS_MESSAGE_DIALOG (dialog))
        g_object_get (dialog, "message-type", &type, NULL);

    if (type == GTK_MESSAGE_QUESTION)
    {
        f->n_questions++;
        gtk_dialog_response (GTK_DIALOG (dialog), f->answer);
    }
    else if (type == GTK_MESSAGE_ERROR)
    {
        f->n_errors++;
        gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_CLOSE);
    }
    else
    {
        f->n_unknown++;
        gtk_dialog_response (GTK_DIALOG (dialog), GTK_RESPONSE_DELETE_EVENT);
    }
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

static void
settle (void)
{
    while (gtk_events_pending ())
        gtk_main_iteration ();
}

static void
add_node (Fixture *f)
{
    PnNode *node = PN_NODE (pn_inverter_new ());

    pn_flow_add_node (pn_window_get_flow (f->win), node);
    g_object_unref (node);
    settle ();
}

static guint
count_nodes (Fixture *f)
{
    return pn_node_store_get_length (
            pn_flow_get_nodes (pn_window_get_flow (f->win)));
}

static gboolean
is_modified (Fixture *f)
{
    return pn_flow_is_modified (pn_window_get_flow (f->win));
}

/* The number of nodes in the file at @path, or -1 without a file. */
static gint
count_saved (const gchar *path)
{
    PnFlow *flow = pn_flow_new ();
    gint    n    = -1;

    if (pn_flow_load_from_file (flow, path, NULL))
        n = (gint) pn_node_store_get_length (pn_flow_get_nodes (flow));
    g_object_unref (flow);
    return n;
}

/* A window with an empty document that was never saved. */
static void
setup_window (Fixture *f, PnWindow *win)
{
    GError *error = NULL;

    *f = (Fixture) { .win = g_object_ref (win) };
    f->answer = GTK_RESPONSE_CANCEL;
    f->dir    = g_dir_make_tmp ("pn-window-save-XXXXXX", &error);
    if (f->dir == NULL)
        g_error ("no temporary directory: %s", error->message);
    f->path   = g_build_filename (f->dir, "sheet.json", NULL);
    f->tick   = g_timeout_add (20, on_tick, f);

    pn_window_set_ask_save_func (f->win, on_ask_save, f);
    g_signal_connect (f->win, "destroy", G_CALLBACK (on_destroy), f);
    settle ();
}

static void
setup_empty (Fixture *f)
{
    setup_window (f, pn_window_new (NULL));
}

/* A document with one node in the file and a second one not saved yet. */
static void
make_changes (Fixture *f)
{
    add_node (f);
    PN_CHECK (pn_window_save_to (f->win, f->path, NULL));
    PN_CHECK_FALSE (is_modified (f));
    add_node (f);
    PN_CHECK (is_modified (f));
}

static void
setup (Fixture *f)
{
    setup_empty (f);
    make_changes (f);
}

static void
teardown (Fixture *f)
{
    PN_CHECK_CMPINT (f->n_unknown, ==, 0);

    if (!f->closed)
        gtk_widget_destroy (GTK_WIDGET (f->win));
    settle ();
    g_source_remove (f->tick);
    g_object_unref (f->win);

    g_remove (f->path);
    g_rmdir (f->dir);
    g_free (f->path);
    g_free (f->dir);
}

/* As the close button of the window manager does. */
static void
close_window (Fixture *f)
{
    gtk_window_close (GTK_WINDOW (f->win));
    settle ();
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

static gboolean
is_sensitive (Fixture *f, const gchar *label)
{
    GtkWidget *item = find_item (GTK_WIDGET (f->win), label);

    return item != NULL && gtk_widget_get_sensitive (item);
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

/* ---- closing ---- */

static void
test_close_unmodified (void)
{
    Fixture f;

    setup (&f);
    PN_CHECK (pn_window_save_current (f.win, NULL));
    close_window (&f);
    PN_CHECK (f.closed);
    PN_CHECK_CMPINT (f.n_asked, ==, 0);
    teardown (&f);
}

static void
test_close_cancel (void)
{
    Fixture f;

    setup (&f);
    close_window (&f);
    PN_CHECK_CMPINT (f.n_asked, ==, 1);
    PN_CHECK_FALSE (f.closed);
    PN_CHECK (is_modified (&f));
    PN_CHECK_CMPINT (count_nodes (&f), ==, 2);
    PN_CHECK_CMPINT (count_saved (f.path), ==, 1);

    /* A question that is dismissed is no permission either. */
    f.answer = GTK_RESPONSE_DELETE_EVENT;
    close_window (&f);
    PN_CHECK_CMPINT (f.n_asked, ==, 2);
    PN_CHECK_FALSE (f.closed);
    teardown (&f);
}

static void
test_close_discard (void)
{
    Fixture f;

    setup (&f);
    f.answer = GTK_RESPONSE_REJECT;
    close_window (&f);
    PN_CHECK_CMPINT (f.n_asked, ==, 1);
    PN_CHECK (f.closed);
    PN_CHECK_CMPINT (count_saved (f.path), ==, 1);
    teardown (&f);
}

static void
test_close_save (void)
{
    Fixture f;

    setup (&f);
    f.answer = GTK_RESPONSE_ACCEPT;
    close_window (&f);
    PN_CHECK_CMPINT (f.n_asked, ==, 1);
    PN_CHECK (f.closed);
    PN_CHECK_CMPINT (count_saved (f.path), ==, 2);
    PN_CHECK_CMPINT (f.n_choosers, ==, 0);
    teardown (&f);
}

/* Without its directory the file cannot be written, not even by root. */
static void
break_saving (Fixture *f)
{
    PN_CHECK_CMPINT (g_remove (f->path), ==, 0);
    PN_CHECK_CMPINT (g_rmdir (f->dir), ==, 0);
}

static void
test_close_save_fails (void)
{
    Fixture f;

    setup (&f);
    break_saving (&f);
    f.answer = GTK_RESPONSE_ACCEPT;
    close_window (&f);
    PN_CHECK_CMPINT (f.n_errors, ==, 1);
    PN_CHECK_FALSE (f.closed);
    PN_CHECK (is_modified (&f));
    PN_CHECK_CMPINT (count_nodes (&f), ==, 2);

    /* Nothing is lost: the next attempt saves it all. */
    PN_CHECK_CMPINT (g_mkdir (f.dir, 0700), ==, 0);
    close_window (&f);
    PN_CHECK_CMPINT (f.n_asked, ==, 2);
    PN_CHECK_CMPINT (f.n_errors, ==, 1);
    PN_CHECK (f.closed);
    PN_CHECK_CMPINT (count_saved (f.path), ==, 2);
    teardown (&f);
}

/* Save on a document without a file asks for one. */
static void
test_close_never_saved (void)
{
    Fixture f;

    setup_empty (&f);
    add_node (&f);
    f.answer = GTK_RESPONSE_ACCEPT;
    close_window (&f);
    PN_CHECK_CMPINT (f.n_choosers, ==, 1);
    PN_CHECK_FALSE (f.closed);
    PN_CHECK (is_modified (&f));

    f.choose = f.path;
    close_window (&f);
    PN_CHECK_CMPINT (f.n_choosers, ==, 2);
    PN_CHECK (f.closed);
    PN_CHECK_CMPINT (count_saved (f.path), ==, 1);
    teardown (&f);
}

/* The window behind a panel applet saves without asking, and only hides. */
static void
test_close_panel (void)
{
    Fixture f;

    setup_window (&f, pn_window_new_panel (NULL));
    make_changes (&f);
    gtk_window_present (GTK_WINDOW (f.win));
    settle ();
    close_window (&f);
    PN_CHECK_CMPINT (f.n_asked, ==, 0);
    PN_CHECK_FALSE (f.closed);
    PN_CHECK_FALSE (gtk_widget_get_visible (GTK_WIDGET (f.win)));
    PN_CHECK_CMPINT (count_saved (f.path), ==, 2);
    teardown (&f);
}

/* The dialog itself, in place of the callback. */
static void
test_dialog (void)
{
    static const struct
    {
        GtkResponseType answer;
        gboolean        closed;
        gint            n_saved;
    } cases[] = {
        { GTK_RESPONSE_DELETE_EVENT, FALSE, 1 },
        { GTK_RESPONSE_CANCEL,       FALSE, 1 },
        { GTK_RESPONSE_REJECT,       TRUE,  1 },
        { GTK_RESPONSE_ACCEPT,       TRUE,  2 },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        Fixture f;

        setup (&f);
        pn_window_set_ask_save_func (f.win, NULL, NULL);
        f.answer = cases[i].answer;
        close_window (&f);
        PN_CHECK_CMPINT (f.n_asked, ==, 0);
        PN_CHECK_CMPINT (f.n_questions, ==, 1);
        PN_CHECK (f.closed == cases[i].closed);
        PN_CHECK_CMPINT (count_saved (f.path), ==, cases[i].n_saved);
        teardown (&f);
    }
}

/* ---- the File menu ---- */

static void
test_quit (void)
{
    Fixture f;

    setup (&f);
    choose_item (&f, "_Quit");
    PN_CHECK_CMPINT (f.n_asked, ==, 1);
    PN_CHECK_FALSE (f.closed);

    f.answer = GTK_RESPONSE_REJECT;
    choose_item (&f, "_Quit");
    PN_CHECK_CMPINT (f.n_asked, ==, 2);
    PN_CHECK (f.closed);
    teardown (&f);
}

static void
test_new (void)
{
    Fixture f;

    setup (&f);
    choose_item (&f, "_New");
    PN_CHECK_CMPINT (f.n_asked, ==, 1);
    PN_CHECK_CMPINT (count_nodes (&f), ==, 2);
    PN_CHECK_CMPSTR (pn_window_get_current_path (f.win), ==, f.path);

    f.answer = GTK_RESPONSE_ACCEPT;
    choose_item (&f, "_New");
    PN_CHECK_CMPINT (f.n_asked, ==, 2);
    PN_CHECK_CMPINT (count_nodes (&f), ==, 0);
    PN_CHECK (pn_window_get_current_path (f.win) == NULL);
    PN_CHECK_FALSE (is_modified (&f));
    PN_CHECK_CMPINT (count_saved (f.path), ==, 2);
    teardown (&f);
}

static void
test_open (void)
{
    Fixture f;

    setup (&f);
    choose_item (&f, "_Open…");
    PN_CHECK_CMPINT (f.n_asked, ==, 1);
    PN_CHECK_CMPINT (f.n_choosers, ==, 0);

    /* Discarding is not yet done while the chooser can be cancelled. */
    f.answer = GTK_RESPONSE_REJECT;
    choose_item (&f, "_Open…");
    PN_CHECK_CMPINT (f.n_asked, ==, 2);
    PN_CHECK_CMPINT (f.n_choosers, ==, 1);
    PN_CHECK_CMPINT (count_nodes (&f), ==, 2);
    PN_CHECK (is_modified (&f));
    teardown (&f);
}

static void
test_save (void)
{
    Fixture f;

    setup (&f);
    PN_CHECK (is_sensitive (&f, "_Save"));
    PN_CHECK (g_str_has_prefix (gtk_window_get_title (GTK_WINDOW (f.win)),
                                "*"));

    choose_item (&f, "_Save");
    PN_CHECK_CMPINT (f.n_choosers, ==, 0);
    PN_CHECK_CMPINT (count_saved (f.path), ==, 2);
    PN_CHECK_FALSE (is_modified (&f));
    PN_CHECK_FALSE (is_sensitive (&f, "_Save"));
    PN_CHECK_FALSE (g_str_has_prefix (
            gtk_window_get_title (GTK_WINDOW (f.win)), "*"));
    teardown (&f);
}

static void
test_save_fails (void)
{
    Fixture  f;
    GError  *error = NULL;

    setup (&f);
    break_saving (&f);

    choose_item (&f, "_Save");
    PN_CHECK_CMPINT (f.n_errors, ==, 1);
    PN_CHECK (is_modified (&f));
    PN_CHECK (is_sensitive (&f, "_Save"));
    PN_CHECK (g_str_has_prefix (gtk_window_get_title (GTK_WINDOW (f.win)),
                                "*"));

    /* So does the call behind the D-Bus method, without a dialog. */
    PN_CHECK_FALSE (pn_window_save_current (f.win, &error));
    PN_CHECK (error != NULL);
    g_clear_error (&error);
    PN_CHECK_CMPINT (f.n_errors, ==, 1);
    PN_CHECK (is_modified (&f));
    teardown (&f);
}

static void
test_save_as (void)
{
    Fixture f;
    gchar  *other;

    setup (&f);
    other = g_build_filename (f.dir, "other.json", NULL);

    choose_item (&f, "Save _As…");      /* cancelled */
    PN_CHECK_CMPINT (f.n_choosers, ==, 1);
    PN_CHECK (is_modified (&f));
    PN_CHECK_CMPSTR (pn_window_get_current_path (f.win), ==, f.path);

    f.choose = other;
    choose_item (&f, "Save _As…");
    PN_CHECK_CMPINT (f.n_choosers, ==, 2);
    PN_CHECK_FALSE (is_modified (&f));
    PN_CHECK_CMPSTR (pn_window_get_current_path (f.win), ==, other);
    PN_CHECK_CMPINT (count_saved (other), ==, 2);
    PN_CHECK_CMPINT (count_saved (f.path), ==, 1);

    g_remove (other);
    g_free (other);
    teardown (&f);
}

/* A file that cannot be written does not become the document's file. */
static void
test_save_as_fails (void)
{
    Fixture f;
    gchar  *bad;

    setup (&f);
    bad = g_build_filename (f.dir, "missing", "sheet.json", NULL);

    PN_CHECK_FALSE (pn_window_save_to (f.win, bad, NULL));
    PN_CHECK (is_modified (&f));
    PN_CHECK_CMPSTR (pn_window_get_current_path (f.win), ==, f.path);

    g_free (bad);
    teardown (&f);
}

int
main (int argc, char **argv)
{
    pn_isolate ();
    pn_test_init (&argc, &argv, "pn-window-save");
    if (!gtk_init_check (&argc, &argv))
    {
        g_print ("pn-window-save: skipped, no display\n");
        return EXIT_SKIPPED;
    }

    pn_test_add ("close_unmodified",  test_close_unmodified);
    pn_test_add ("close_cancel",      test_close_cancel);
    pn_test_add ("close_discard",     test_close_discard);
    pn_test_add ("close_save",        test_close_save);
    pn_test_add ("close_save_fails",  test_close_save_fails);
    pn_test_add ("close_never_saved", test_close_never_saved);
    pn_test_add ("close_panel",       test_close_panel);
    pn_test_add ("dialog",            test_dialog);
    pn_test_add ("quit",              test_quit);
    pn_test_add ("new",               test_new);
    pn_test_add ("open",              test_open);
    pn_test_add ("save",              test_save);
    pn_test_add ("save_fails",        test_save_fails);
    pn_test_add ("save_as",           test_save_as);
    pn_test_add ("save_as_fails",     test_save_as_fails);
    return pn_test_run ();
}
