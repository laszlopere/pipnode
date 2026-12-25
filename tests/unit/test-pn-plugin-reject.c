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

/* Unit tests for plugins that pn_node_factory_load_plugin() refuses after
 * their entry point has run.  The node types that it registered must leave
 * the factory, and must not crash the program although GObject still knows
 * them.  The plugins are built from plugin-fixture.c. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-node.h"
#include "pn-node-factory.h"

#include <gmodule.h>
#include <string.h>

/* Load the fixture @file twice: each time it is refused with @code and
 * @text in the message, and leaves nothing behind in the factory. */
static void
check_refused (const gchar *file,
               const gchar *type_name,
               gint         code,
               const gchar *text)
{
    PnNodeFactory *factory  = pn_node_factory_get_default ();
    const guint    n_types  = pn_node_factory_get_n_types (factory);
    GList         *profiles = pn_node_factory_list_profile_types (factory);
    const guint    n_prof   = g_list_length (profiles);
    gchar         *name     = g_strconcat (file, "." G_MODULE_SUFFIX, NULL);
    gchar         *path     = g_build_filename (FIXTURE_DIR, name, NULL);
    GObject       *object;
    GType          type;
    gint           i;

    g_list_free (profiles);

    for (i = 0; i < 2; i++)
    {
        GError *error = NULL;

        PN_CHECK_FALSE (pn_node_factory_load_plugin (factory, path, &error));
        PN_CHECK (g_error_matches (error, PN_NODE_FACTORY_PLUGIN_ERROR, code));
        PN_CHECK (error != NULL && strstr (error->message, text) != NULL);
        g_clear_error (&error);

        PN_CHECK_CMPINT (pn_node_factory_get_n_types (factory), ==, n_types);
        PN_CHECK (pn_node_factory_lookup (factory, type_name)
                  == G_TYPE_INVALID);

        profiles = pn_node_factory_list_profile_types (factory);
        PN_CHECK_CMPINT (g_list_length (profiles), ==, n_prof);
        g_list_free (profiles);
        PN_CHECK (pn_node_factory_lookup_profile_type (factory, type_name)
                  == NULL);
        PN_CHECK (pn_node_factory_get_loaded_plugin_paths (factory) == NULL);
    }

    /* GObject knows the type for good, so its code must still be there. */
    type = g_type_from_name (type_name);
    PN_CHECK (type != G_TYPE_INVALID);
    object = type != G_TYPE_INVALID ? g_object_new (type, NULL) : NULL;
    PN_CHECK (PN_IS_NODE (object));
    g_clear_object (&object);

    g_free (path);
    g_free (name);
}

static void
test_empty_name (void)
{
    check_refused ("fixture_empty_name", "PnFixtureEmptyName",
                   PN_NODE_FACTORY_PLUGIN_ERROR_INIT_FAILED,
                   "PnPluginInfo.name is empty");
}

static void
test_null_name (void)
{
    check_refused ("fixture_null_name", "PnFixtureNullName",
                   PN_NODE_FACTORY_PLUGIN_ERROR_INIT_FAILED,
                   "PnPluginInfo.name is empty");
}

static void
test_null_info (void)
{
    check_refused ("fixture_null_info", "PnFixtureNullInfo",
                   PN_NODE_FACTORY_PLUGIN_ERROR_INIT_FAILED,
                   "returned NULL");
}

static void
test_wrong_abi (void)
{
    check_refused ("fixture_wrong_abi", "PnFixtureWrongAbi",
                   PN_NODE_FACTORY_PLUGIN_ERROR_ABI_MISMATCH,
                   "ABI version 1 does not match");
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-plugin-reject");

    pn_test_add ("empty_name", test_empty_name);
    pn_test_add ("null_name",  test_null_name);
    pn_test_add ("null_info",  test_null_info);
    pn_test_add ("wrong_abi",  test_wrong_abi);

    return pn_test_run ();
}
