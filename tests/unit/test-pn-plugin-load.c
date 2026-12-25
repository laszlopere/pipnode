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


/* Unit tests for loading plugins that are fine: what the factory knows of
 * them afterwards, the search path, the copy of a plugin that wins, the
 * filter of the host, and files that are no plugins.  The plugins are built
 * from plugin-fixture.c.  A plugin cannot be unloaded, so each test has one
 * of its own. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-plugin.h"
#include "pn-profile-schema.h"

#include <gmodule.h>
#include <glib/gstdio.h>
#include <string.h>

#define SO "." G_MODULE_SUFFIX

static gchar *tmp_dir;      /* holds "a" and "b", two plugin directories */
static guint  n_warnings;

/* The loader reports each plugin that it loads, skips or cannot load; count
 * the last and keep all of it out of the output. */
static void
on_log (const gchar *domain, GLogLevelFlags level,
        const gchar *message, gpointer user_data)
{
    (void) domain;
    (void) message;
    (void) user_data;
    if (level & G_LOG_LEVEL_WARNING)
        n_warnings++;
}

/* Copy the built plugin @name into the directory @dir of the temporary one.
 * Returns the path of the copy. */
static gchar *
copy_fixture (const gchar *name, const gchar *dir)
{
    gchar *from = g_build_filename (FIXTURE_DIR, name, NULL);
    gchar *to   = g_build_filename (tmp_dir, dir, name, NULL);
    gchar *data = NULL;
    gsize  length = 0;

    PN_CHECK (g_file_get_contents (from, &data, &length, NULL));
    PN_CHECK (g_file_set_contents (to, data, (gssize) length, NULL));
    g_free (data);
    g_free (from);
    return to;
}

static void
write_file (const gchar *dir, const gchar *name, const gchar *text)
{
    gchar *path = g_build_filename (tmp_dir, dir, name, NULL);

    PN_CHECK (g_file_set_contents (path, text, -1, NULL));
    g_free (path);
}

static void
empty_dir (const gchar *name)
{
    gchar *path = g_build_filename (tmp_dir, name, NULL);

    pn_test_remove_dir (path);
    PN_CHECK_CMPINT (g_mkdir (path, 0700), ==, 0);
    g_free (path);
}

static gboolean
is_loaded (const gchar *path)
{
    GList   *paths = pn_node_factory_get_loaded_plugin_paths (
                         pn_node_factory_get_default ());
    gboolean found = g_list_find_custom (paths, path,
                                         (GCompareFunc) g_strcmp0) != NULL;

    g_list_free_full (paths, g_free);
    return found;
}

/* What pn_node_factory_list_plugins() says of the file @basename. */
static PnPluginDescriptor *
describe (const gchar *basename)
{
    GList *list = pn_node_factory_list_plugins (pn_node_factory_get_default ());
    GList *l;
    PnPluginDescriptor *found = NULL;

    for (l = list; l != NULL; l = l->next)
    {
        PnPluginDescriptor *desc = l->data;

        if (found == NULL && g_strcmp0 (desc->basename, basename) == 0)
            found = desc;
        else
            pn_plugin_descriptor_free (desc);
    }
    g_list_free (list);
    return found;
}

/* ------------------------------------------------------------------ */

static void
test_load (void)
{
    PnNodeFactory *factory = pn_node_factory_get_default ();
    const guint    n_types = pn_node_factory_get_n_types (factory);
    gchar         *path    = copy_fixture ("fixture_one" SO, "a");
    gchar         *copy    = copy_fixture ("fixture_one" SO, "b");
    GError        *error   = NULL;
    GType          type;
    PnNode        *node;
    guint          i;

    /* The second time, and then another copy: nothing is loaded again. */
    for (i = 0; i < 3; i++)
    {
        PN_CHECK (pn_node_factory_load_plugin (factory, i < 2 ? path : copy,
                                               &error));
        PN_CHECK (error == NULL);
        g_clear_error (&error);
        PN_CHECK_CMPINT (pn_node_factory_get_n_types (factory), ==,
                         n_types + 1);
    }
    PN_CHECK (is_loaded (path));
    PN_CHECK_FALSE (is_loaded (copy));

    type = pn_node_factory_lookup (factory, "PnFixtureOne");
    PN_CHECK (type != G_TYPE_INVALID);
    PN_CHECK (pn_node_factory_get_type_at (factory, n_types) == type);
    PN_CHECK_CMPSTR (pn_node_factory_get_class_name (factory, type), ==,
                     "PnFixtureOne");
    PN_CHECK_CMPSTR (pn_node_factory_get_plugin_name (factory, type), ==,
                     "One");
    PN_CHECK (pn_node_factory_lookup_profile_type (factory, "PnFixtureOne")
              != NULL);

    node = pn_node_factory_create (factory, "PnFixtureOne");
    PN_CHECK (PN_IS_NODE (node));
    g_clear_object (&node);

    g_free (copy);
    g_free (path);
}

static void
check_not_loaded (const gchar *path, gint code)
{
    PnNodeFactory *factory = pn_node_factory_get_default ();
    const guint    n_types = pn_node_factory_get_n_types (factory);
    GError        *error   = NULL;

    PN_CHECK_FALSE (pn_node_factory_load_plugin (factory, path, &error));
    PN_CHECK (g_error_matches (error, PN_NODE_FACTORY_PLUGIN_ERROR, code));
    PN_CHECK (error != NULL && strstr (error->message, path) != NULL);
    PN_CHECK_CMPINT (pn_node_factory_get_n_types (factory), ==, n_types);
    PN_CHECK_FALSE (is_loaded (path));
    g_clear_error (&error);
}

static void
test_no_plugin (void)
{
    gchar *path;

    path = g_build_filename (tmp_dir, "a", "missing" SO, NULL);
    check_not_loaded (path, PN_NODE_FACTORY_PLUGIN_ERROR_OPEN);
    g_free (path);

    write_file ("a", "text" SO, "not a shared object\n");
    path = g_build_filename (tmp_dir, "a", "text" SO, NULL);
    check_not_loaded (path, PN_NODE_FACTORY_PLUGIN_ERROR_OPEN);
    g_free (path);

    path = copy_fixture ("fixture_no_entry" SO, "a");
    check_not_loaded (path, PN_NODE_FACTORY_PLUGIN_ERROR_NO_ENTRY);
    g_free (path);
}

static gboolean
skip_two (const gchar *basename, gpointer calls)
{
    (*(guint *) calls)++;
    return g_strcmp0 (basename, "fixture_two" SO) == 0;
}

/* A plugin the host does not want is not opened, but still listed. */
static void
test_filter (void)
{
    PnNodeFactory      *factory = pn_node_factory_get_default ();
    gchar              *path;
    PnPluginDescriptor *desc;
    guint               calls   = 0;

    empty_dir ("a");
    empty_dir ("b");
    path = copy_fixture ("fixture_two" SO, "a");

    pn_node_factory_set_plugin_filter (factory, skip_two, &calls, NULL);
    PN_CHECK (pn_node_factory_load_plugin (factory, path, NULL));
    PN_CHECK_CMPINT (calls, ==, 1u);
    PN_CHECK (pn_node_factory_lookup (factory, "PnFixtureTwo")
              == G_TYPE_INVALID);
    PN_CHECK (g_type_from_name ("PnFixtureTwo") == G_TYPE_INVALID);
    PN_CHECK_FALSE (is_loaded (path));

    desc = describe ("fixture_two" SO);
    PN_CHECK (desc != NULL);
    PN_CHECK (desc != NULL && !desc->loaded && desc->name == NULL);
    PN_CHECK_CMPSTR (desc != NULL ? desc->path : NULL, ==, path);
    pn_plugin_descriptor_free (desc);

    /* Allowed again, it loads. */
    pn_node_factory_set_plugin_filter (factory, NULL, NULL, NULL);
    PN_CHECK (pn_node_factory_load_plugin (factory, path, NULL));
    PN_CHECK_CMPINT (calls, ==, 1u);
    PN_CHECK (pn_node_factory_lookup (factory, "PnFixtureTwo")
              != G_TYPE_INVALID);

    desc = describe ("fixture_two" SO);
    PN_CHECK (desc != NULL && desc->loaded);
    PN_CHECK_CMPSTR (desc != NULL ? desc->name : NULL, ==, "Two");
    PN_CHECK_CMPSTR (desc != NULL ? desc->version : NULL, ==, "1.0.0");
    PN_CHECK_CMPSTR (desc != NULL ? desc->description : NULL, ==, "A fixture");
    pn_plugin_descriptor_free (desc);

    g_free (path);
}

/* The directories of the search path are read in order, and the copy found
 * first wins.  What is broken is reported and does not stop the others; GUI
 * companions and other files are passed over. */
static void
test_search_path (void)
{
    PnNodeFactory      *factory = pn_node_factory_get_default ();
    const guint         n_types = pn_node_factory_get_n_types (factory);
    gchar              *winner, *loser;
    PnPluginDescriptor *desc;
    GType               type;

    empty_dir ("a");
    empty_dir ("b");
    write_file ("a", "broken" SO, "not a shared object\n");
    write_file ("a", "fixture_three" PN_PLUGIN_GUI_INFIX SO, "a companion\n");
    write_file ("a", "README", "no plugin\n");
    winner = copy_fixture ("fixture_three" SO, "a");
    loser  = copy_fixture ("fixture_three" SO, "b");

    n_warnings = 0;
    PN_CHECK (pn_node_factory_load_plugins_default (factory) > 0);
    PN_CHECK_CMPINT (n_warnings, ==, 1u);
    PN_CHECK_CMPINT (pn_node_factory_get_n_types (factory), ==, n_types + 1);
    PN_CHECK (is_loaded (winner));
    PN_CHECK_FALSE (is_loaded (loser));

    /* A class that names its plugin itself keeps the name. */
    type = pn_node_factory_lookup (factory, "PnFixtureThree");
    PN_CHECK_CMPSTR (pn_node_factory_get_plugin_name (factory, type), ==,
                     "Pinned");

    desc = describe ("fixture_three" SO);
    PN_CHECK (desc != NULL && desc->loaded);
    PN_CHECK_CMPSTR (desc != NULL ? desc->path : NULL, ==, winner);
    pn_plugin_descriptor_free (desc);
    desc = describe ("broken" SO);
    PN_CHECK (desc != NULL && !desc->loaded);
    pn_plugin_descriptor_free (desc);
    PN_CHECK (describe ("fixture_three" PN_PLUGIN_GUI_INFIX SO) == NULL);
    PN_CHECK (describe ("README") == NULL);

    /* Loaded, and then uninstalled: it is still in use, so still listed. */
    PN_CHECK_CMPINT (g_unlink (winner), ==, 0);
    PN_CHECK_CMPINT (g_unlink (loser), ==, 0);
    desc = describe ("fixture_three" SO);
    PN_CHECK (desc != NULL && desc->loaded && desc->path == NULL);
    pn_plugin_descriptor_free (desc);

    g_free (loser);
    g_free (winner);
}

static void
test_empty_dirs (void)
{
    PnNodeFactory *factory = pn_node_factory_get_default ();
    gchar         *path    = g_build_filename (tmp_dir, "missing", NULL);

    n_warnings = 0;
    PN_CHECK_CMPINT (pn_node_factory_load_plugins_in_dir (factory, path),
                     ==, 0u);
    empty_dir ("a");
    empty_dir ("b");
    PN_CHECK_CMPINT (pn_node_factory_load_plugins_default (factory), ==, 0u);
    PN_CHECK_CMPINT (n_warnings, ==, 0u);
    g_free (path);
}

int
main (int argc, char **argv)
{
    gchar *a, *b, *path;
    int    rc;

    /* Only the two directories, never the plugins that are installed. */
    tmp_dir = g_dir_make_tmp ("pn-plugin-load-XXXXXX", NULL);
    a       = g_build_filename (tmp_dir, "a", NULL);
    b       = g_build_filename (tmp_dir, "b", NULL);
    path    = g_strconcat (a, G_SEARCHPATH_SEPARATOR_S, b, NULL);
    g_mkdir (a, 0700);
    g_mkdir (b, 0700);
    g_setenv ("PIPNODE_PLUGIN_PATH", path, TRUE);
    g_setenv ("PIPNODE_PLUGIN_PATH_ONLY", "1", TRUE);

    pn_test_init (&argc, &argv, "pn-plugin-load");
    g_log_set_handler (NULL, G_LOG_LEVEL_WARNING | G_LOG_LEVEL_MESSAGE,
                       on_log, NULL);

    pn_test_add ("load",        test_load);
    pn_test_add ("no_plugin",   test_no_plugin);
    pn_test_add ("filter",      test_filter);
    pn_test_add ("search_path", test_search_path);
    pn_test_add ("empty_dirs",  test_empty_dirs);

    rc = pn_test_run ();

    pn_test_remove_dir (a);
    pn_test_remove_dir (b);
    pn_test_remove_dir (tmp_dir);
    g_free (path);
    g_free (b);
    g_free (a);
    g_free (tmp_dir);
    return rc;
}
