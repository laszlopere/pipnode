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

/* The GUI companion of a plugin built from unit/plugin-fixture.c.  Built
 * several times, each with the FIXTURE_TYPE of its plugin.  The entry point
 * puts drawing and dialog functions on that node class and on a built-in one,
 * and returns a descriptor of FIXTURE_ABI, or %NULL with FIXTURE_NULL_INFO;
 * with FIXTURE_NO_ENTRY there is none.  Loaded by test-pn-plugin-companion. */

#include <gmodule.h>

#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-plugin.h"

#ifndef FIXTURE_ABI
#define FIXTURE_ABI PN_PLUGIN_ABI_VERSION
#endif

#ifdef FIXTURE_NO_ENTRY

G_MODULE_EXPORT const gchar *fixture_not_a_companion (void);

const gchar *
fixture_not_a_companion (void)
{
    return FIXTURE_TYPE;
}

#else

static void
fixture_get_size (PnNode *self G_GNUC_UNUSED, double *width, double *height)
{
    *width  = 1234.0;
    *height = 567.0;
}

static void
fixture_paint_plot (PnNode *self G_GNUC_UNUSED, cairo_t *cr G_GNUC_UNUSED,
                    double x G_GNUC_UNUSED, double y G_GNUC_UNUSED,
                    double w G_GNUC_UNUSED, double h G_GNUC_UNUSED)
{
}

static GtkWidget *
fixture_build_class_tab (PnNode    *self   G_GNUC_UNUSED,
                         GtkWindow *parent G_GNUC_UNUSED)
{
    return NULL;
}

static void
install (const gchar *type_name)
{
    /* The reference is kept, as companions do. */
    PnNodeClass *klass = g_type_class_ref (g_type_from_name (type_name));

    klass->get_size               = fixture_get_size;
    klass->paint_plot             = fixture_paint_plot;
    klass->paint_plot_skip_shadow = TRUE;
    klass->build_class_tab        = fixture_build_class_tab;
}

G_MODULE_EXPORT const PnPluginInfo *
pn_plugin_gui_init (PnNodeFactory *factory G_GNUC_UNUSED)
{
    install (FIXTURE_TYPE);
    install ("PnCounter");

#ifdef FIXTURE_NULL_INFO
    return NULL;
#else
    {
        static const PnPluginInfo info = {
            .abi_version = FIXTURE_ABI,
            .name        = "Fixture (GUI)",
            .version     = "1.0.0",
        };

        return &info;
    }
#endif
}

#endif /* FIXTURE_NO_ENTRY */
