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

#include <stdlib.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "pnisolate.h"

static gchar *base;

static void
remove_tree (const gchar *path)
{
    GDir        *dir;
    const gchar *name;

    /* A symbolic link is removed, never followed. */
    dir = g_file_test (path, G_FILE_TEST_IS_SYMLINK)
        ? NULL : g_dir_open (path, 0, NULL);
    if (dir != NULL)
    {
        while ((name = g_dir_read_name (dir)) != NULL)
        {
            gchar *child = g_build_filename (path, name, NULL);

            remove_tree (child);
            g_free (child);
        }
        g_dir_close (dir);
    }
    g_remove (path);
}

static void
cleanup (void)
{
    remove_tree (base);
    g_free (base);
}

void
pn_isolate (void)
{
    static const gchar *const vars[][2] = {
        { "XDG_CONFIG_HOME", "config" },
        { "XDG_DATA_HOME",   "data"   },
        { "XDG_CACHE_HOME",  "cache"  },
        { "XDG_STATE_HOME",  "state"  },
    };
    GError *error = NULL;
    guint   i;

    base = g_dir_make_tmp ("pipnode-test-home-XXXXXX", &error);
    if (base == NULL)
        g_error ("no temporary directory: %s", error->message);
    atexit (cleanup);

    for (i = 0; i < G_N_ELEMENTS (vars); i++)
    {
        gchar *path = g_build_filename (base, vars[i][1], NULL);

        g_mkdir (path, 0700);
        g_setenv (vars[i][0], path, TRUE);
        g_free (path);
    }
}
