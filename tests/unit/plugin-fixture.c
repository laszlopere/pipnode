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

/* A plugin the loader must refuse, although its entry point registers a node
 * type and a profile type first.  Built once per reason to refuse it, each
 * with a FIXTURE_TYPE of its own; without FIXTURE_NULL_INFO the entry point
 * returns a descriptor of FIXTURE_NAME and FIXTURE_ABI.  Loaded by
 * test-pn-plugin-reject. */

#include <gmodule.h>

#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-plugin.h"
#include "pn-profile-schema.h"

#ifndef FIXTURE_NAME
#define FIXTURE_NAME "Fixture"
#endif
#ifndef FIXTURE_ABI
#define FIXTURE_ABI PN_PLUGIN_ABI_VERSION
#endif

typedef struct { PnNode      parent_instance; } Fixture;
typedef struct { PnNodeClass parent_class;    } FixtureClass;

static void
fixture_class_init (gpointer klass, gpointer data G_GNUC_UNUSED)
{
    PN_NODE_CLASS (klass)->class_name = FIXTURE_TYPE;
}

static void
fixture_init (GTypeInstance *instance, gpointer klass G_GNUC_UNUSED)
{
    pn_node_set_class_name (PN_NODE (instance), FIXTURE_TYPE);
}

G_MODULE_EXPORT const PnPluginInfo *
pn_plugin_init (PnNodeFactory *factory)
{
    static GType type = 0;

    if (type == 0)
        type = g_type_register_static_simple (
                PN_TYPE_NODE, FIXTURE_TYPE,
                sizeof (FixtureClass), fixture_class_init,
                sizeof (Fixture), fixture_init, 0);

    pn_node_factory_register (factory, type);
    pn_node_factory_register_profile_type (
            factory, pn_profile_schema_new (FIXTURE_TYPE, "Fixture"));

#ifdef FIXTURE_NULL_INFO
    return NULL;
#else
    {
        static const PnPluginInfo info = {
            .abi_version = FIXTURE_ABI,
            .name        = FIXTURE_NAME,
            .version     = "1.0.0",
        };

        return &info;
    }
#endif
}
