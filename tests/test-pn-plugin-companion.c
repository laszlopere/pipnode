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

/* Tests for pn_gui_load_plugin_companions(): a GUI companion that it
 * refuses must leave the node classes as they were, also when its entry point
 * has put functions on them already.  The plugins are built from
 * unit/plugin-fixture.c and their companions from plugin-gui-fixture.c. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "unit/pntest.h"
#include "pn-gui.h"
#include "pn-node.h"
#include "pn-node-factory.h"

#include <gmodule.h>
#include <string.h>

/* The warnings of the loader, for the test to look at. */
static GString *warnings;

/* Collects the warnings and drops the messages, which are printed to the
 * output of the test otherwise. */
static void
on_log (const gchar    *domain  G_GNUC_UNUSED,
        GLogLevelFlags  level,
        const gchar    *message,
        gpointer        data    G_GNUC_UNUSED)
{
    if ((level & G_LOG_LEVEL_WARNING) == 0)
        return;
    g_string_append (warnings, message);
    g_string_append_c (warnings, '\n');
}

/* Load the plugin @file and then its companion. */
static void
load (const gchar *file)
{
    PnNodeFactory *factory = pn_node_factory_get_default ();
    gchar         *name    = g_strconcat (file, "." G_MODULE_SUFFIX, NULL);
    gchar         *path    = g_build_filename (FIXTURE_DIR, name, NULL);
    GError        *error   = NULL;

    PN_CHECK (pn_node_factory_load_plugin (factory, path, &error));
    g_assert_no_error (error);

    g_string_truncate (warnings, 0);
    pn_gui_load_plugin_companions (factory);

    g_free (path);
    g_free (name);
}

/* The part of a node class that comes after the one of GObject. */
static gpointer
copy_slots (PnNodeClass *klass)
{
    return g_memdup2 ((const guint8 *) klass + sizeof (GObjectClass),
                      sizeof (PnNodeClass) - sizeof (GObjectClass));
}

static gboolean
same_slots (PnNodeClass *klass, gconstpointer slots)
{
    return memcmp ((const guint8 *) klass + sizeof (GObjectClass), slots,
                   sizeof (PnNodeClass) - sizeof (GObjectClass)) == 0;
}

/* The companion of the plugin @file is refused with @text in the warning, and
 * neither the class @type_name of the plugin nor a built-in one is changed. */
static void
check_refused (const gchar *file,
               const gchar *type_name,
               const gchar *text)
{
    PnNodeClass *plain    = g_type_class_ref (PN_TYPE_NODE);
    PnNodeClass *built_in = g_type_class_ref (g_type_from_name ("PnCounter"));
    gpointer     before   = copy_slots (built_in);
    PnNodeClass *klass;
    PnNode      *node;
    double       width = 0.0, height = 0.0;

    load (file);
    PN_CHECK (strstr (warnings->str, text) != NULL);

    klass = g_type_class_ref (g_type_from_name (type_name));
    PN_CHECK (klass->get_size == plain->get_size);
    PN_CHECK (klass->paint_plot == NULL);
    PN_CHECK_FALSE (klass->paint_plot_skip_shadow);
    PN_CHECK (klass->build_class_tab == NULL);
    PN_CHECK_CMPSTR (klass->class_name, ==, type_name);
    PN_CHECK (same_slots (built_in, before));

    /* Crashes if a function of a closed module is still there. */
    node = g_object_new (G_TYPE_FROM_CLASS (klass), NULL);
    klass->get_size (node, &width, &height);
    PN_CHECK (width > 0.0 && width != 1234.0);
    g_object_unref (node);

    g_type_class_unref (klass);
    g_free (before);
    g_type_class_unref (built_in);
    g_type_class_unref (plain);
}

static void
test_null_info (void)
{
    check_refused ("fixture_gui_null_info", "PnFixtureGuiNullInfo",
                   "returned NULL");
}

static void
test_wrong_abi (void)
{
    check_refused ("fixture_gui_wrong_abi", "PnFixtureGuiWrongAbi",
                   "ABI version 1 does not match");
}

static void
test_no_entry (void)
{
    check_refused ("fixture_gui_no_entry", "PnFixtureGuiNoEntry",
                   "does not export pn_plugin_gui_init");
}

/* A good companion loaded after the refused ones keeps its functions, and so
 * it does when another one is refused later. */
static void
test_accepted (void)
{
    PnNodeClass *klass;
    gpointer     slots;

    load ("fixture_gui_good");
    PN_CHECK_CMPSTR (warnings->str, ==, "");

    klass = g_type_class_ref (g_type_from_name ("PnFixtureGuiGood"));
    PN_CHECK (klass->paint_plot != NULL);
    PN_CHECK (klass->paint_plot_skip_shadow);
    PN_CHECK (klass->build_class_tab != NULL);

    slots = copy_slots (klass);
    check_refused ("fixture_gui_late", "PnFixtureGuiLate", "returned NULL");
    PN_CHECK (same_slots (klass, slots));

    g_free (slots);
    g_type_class_unref (klass);
}

int
main (int argc, char **argv)
{
    int status;

    pn_test_init (&argc, &argv, "pn-plugin-companion");
    warnings = g_string_new (NULL);
    g_log_set_handler (NULL, G_LOG_LEVEL_WARNING | G_LOG_LEVEL_MESSAGE,
                       on_log, NULL);

    /* Registers the built-in node types. */
    pn_node_factory_get_default ();

    pn_test_add ("null_info", test_null_info);
    pn_test_add ("wrong_abi", test_wrong_abi);
    pn_test_add ("no_entry",  test_no_entry);
    pn_test_add ("accepted",  test_accepted);

    status = pn_test_run ();
    g_string_free (warnings, TRUE);
    return status;
}
