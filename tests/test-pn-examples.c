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


/* Loads every worksheet in examples/ and expects no problems: no unknown
 * node type, no dropped wire, no value that does not fit its property.
 *
 * The worksheets are loaded, not run.  The main loop never starts, but some
 * nodes have a thread that would fetch a web page, run a command or open a
 * serial device all the same.  So every node is loaded as a disabled one,
 * which does none of that; the loader disables a node before it sets the
 * properties.  Two nodes do something local even so: the HTTPS tunnel
 * receiver listens on its port for a moment, and the tmux monitor lists the
 * tmux sessions. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "unit/pntest.h"
#include "pnisolate.h"
#include "pn-flow.h"
#include "pn-node-factory.h"

/** The directory @variable names: "make check" sets it. */
static const gchar *
directory_from (const gchar *variable)
{
    const gchar *path = g_getenv (variable);

    if (path == NULL || *path == '\0')
        g_error ("%s is not set; run this test with \"make check\"",
                 variable);
    return path;
}

static gint
compare_names (gconstpointer a, gconstpointer b)
{
    return g_strcmp0 (*(const gchar *const *) a, *(const gchar *const *) b);
}

/** The names in the directory @path, sorted, none when it cannot be read. */
static GPtrArray *
list_directory (const gchar *path)
{
    GPtrArray   *names = g_ptr_array_new_with_free_func (g_free);
    GDir        *dir   = g_dir_open (path, 0, NULL);
    const gchar *name;

    if (dir != NULL)
    {
        while ((name = g_dir_read_name (dir)) != NULL)
            g_ptr_array_add (names, g_strdup (name));
        g_dir_close (dir);
    }
    g_ptr_array_sort (names, compare_names);
    return names;
}

/** Load the bundled plugins from where the build leaves them. */
static void
load_plugins (void)
{
    gchar     *plugins = g_build_filename (directory_from ("PIPNODE_BUILD_DIR"),
                                           "plugins", NULL);
    GPtrArray *names   = list_directory (plugins);
    guint      i;

    for (i = 0; i < names->len; i++)
    {
        gchar *libs = g_build_filename (plugins, g_ptr_array_index (names, i),
                                        ".libs", NULL);

        if (g_file_test (libs, G_FILE_TEST_IS_DIR))
            pn_node_factory_load_plugins_in_dir (
                    pn_node_factory_get_default (), libs);
        g_free (libs);
    }

    g_ptr_array_unref (names);
    g_free (plugins);
}

/** The worksheet in the file @path with all its nodes disabled, or %NULL
 *  with @error set. */
static gchar *
read_disabled (const gchar *path, GError **error)
{
    JsonParser *parser = json_parser_new ();
    gchar      *text   = NULL;

    if (json_parser_load_from_file (parser, path, error))
    {
        JsonNode   *root   = json_parser_get_root (parser);
        JsonObject *object = root != NULL && JSON_NODE_HOLDS_OBJECT (root)
                           ? json_node_get_object (root) : NULL;

        /* Anything of another shape is for the loader to refuse. */
        if (object != NULL && json_object_has_member (object, "nodes"))
        {
            JsonArray *nodes = json_object_get_array_member (object, "nodes");
            guint      i;

            for (i = 0; i < json_array_get_length (nodes); i++)
                json_object_set_boolean_member (
                        json_array_get_object_element (nodes, i),
                        "disabled", TRUE);
        }
        text = root != NULL ? json_to_string (root, FALSE) : g_strdup ("");
    }

    g_object_unref (parser);
    return text;
}

static void
check_worksheet (const gchar *path)
{
    PnFlow             *flow  = pn_flow_new ();
    GError             *error = NULL;
    gchar              *text  = read_disabled (path, &error);
    gboolean            ok    = text != NULL &&
                                pn_flow_load_from_data (flow, text, &error);
    const gchar *const *line;

    /* Say which worksheet it is, for the checks below cannot. */
    if (!ok)
        g_print ("      %s: %s\n", path, error->message);
    PN_CHECK (ok);

    if (ok)
    {
        line = pn_flow_get_load_problems (flow);
        PN_CHECK (*line == NULL);
        for (; *line != NULL; line++)
            g_print ("      %s: %s\n", path, *line);
    }

    g_clear_error (&error);
    g_free (text);
    g_object_unref (flow);
}

/** Check the worksheets below @path; returns how many there are. */
static guint
check_directory (const gchar *path)
{
    GPtrArray *names = list_directory (path);
    guint      n     = 0;
    guint      i;

    for (i = 0; i < names->len; i++)
    {
        const gchar *name  = g_ptr_array_index (names, i);
        gchar       *child = g_build_filename (path, name, NULL);

        if (g_file_test (child, G_FILE_TEST_IS_DIR))
            n += check_directory (child);
        else if (g_str_has_suffix (name, ".json"))
        {
            check_worksheet (child);
            n++;
        }
        g_free (child);
    }

    g_ptr_array_unref (names);
    return n;
}

static void
test_examples_load (void)
{
    /* None at all means that the directory is not the right one. */
    PN_CHECK_CMPINT (check_directory (directory_from ("PIPNODE_EXAMPLES_DIR")),
                     >, 0u);
}

int
main (int argc, char **argv)
{
    pn_isolate ();
    pn_test_init (&argc, &argv, "pn-examples");
    load_plugins ();

    pn_test_add ("examples_load", test_examples_load);
    return pn_test_run ();
}
