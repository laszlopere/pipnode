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

/* The GUI half of the test plugin: two providers for the Devices menu.
 *
 * "testdevice" uses all a device dialog offers.  It scans when it opens,
 * and each scan answers a little later, as a real one does, with the next
 * of the results below; the last one repeats.  Two of the results are the
 * loss of a single device, which leaves the rest of the list alone.  The
 * detail of "n-closed" tells how many times the close callback ran while
 * the dialog was still whole.
 *
 * "testplain" uses none of it: no list of devices, no scan, no details and
 * no icon. */

#include <gmodule.h>
#include <gtk/gtk.h>

#include "pn-device-dialog.h"
#include "pn-device-provider.h"
#include "pn-node-factory.h"
#include "pn-plugin.h"

#define SCAN_MS 100

typedef struct
{
    PnDeviceDialog *shell;
    guint           n_scans;
    guint           timer;      /* of the scan under way, or 0 */
} TestDevice;

typedef struct
{
    const gchar *id, *primary, *secondary, *disabled_reason;
} Row;

typedef struct
{
    const gchar *removed;       /* only this one goes, or NULL */
    Row          rows[4];       /* otherwise the new list */
} Result;

static guint n_closed = 0;

#define ROW_BUSY  { "busy",  "Device busy",  "port 0", "In use" }
#define ROW_ONE   { "one",   "Device one",   "port 1", NULL }
#define ROW_TWO   { "two",   "Device two",   NULL,     NULL }
#define ROW_THREE { "three", "Device three", "port 3", NULL }

static const Result results[] =
{
    { NULL,    { ROW_BUSY, ROW_ONE, ROW_TWO } },
    { NULL,    { ROW_BUSY, ROW_TWO, ROW_THREE } },  /* "one" is gone */
    { NULL,    { ROW_BUSY, ROW_THREE } },           /* "two" as well */
    { NULL,    { { NULL } } },                      /* all of them */
    { NULL,    { ROW_BUSY, ROW_TWO, ROW_THREE } },
    { "two",   { { NULL } } },
    { "three", { { NULL } } },
    { NULL,    { ROW_BUSY, ROW_ONE } },
};

static gboolean
on_scanned (gpointer user_data)
{
    TestDevice   *self   = user_data;
    const Result *result =
        &results[MIN (self->n_scans, G_N_ELEMENTS (results)) - 1];
    const Row    *row    = result->rows;
    GPtrArray    *rows;

    if (result->removed != NULL)
    {
        self->timer = 0;
        pn_device_dialog_set_statusf (self->shell, "Scan %u done",
                                      self->n_scans);
        pn_device_dialog_remove_device_row (self->shell, result->removed);
        return G_SOURCE_REMOVE;
    }

    rows = pn_device_row_array_new ();
    for (; row->id != NULL; row++)
        g_ptr_array_add (rows, pn_device_row_new (row->id, row->primary,
                                                  row->secondary,
                                                  row->disabled_reason));
    self->timer = 0;
    pn_device_dialog_set_statusf (self->shell, "Scan %u done", self->n_scans);
    pn_device_dialog_set_device_rows (self->shell, rows);
    g_ptr_array_unref (rows);
    return G_SOURCE_REMOVE;
}

static void
on_scan (gpointer user_data)
{
    TestDevice *self = user_data;

    if (self->timer != 0)
        return;
    self->n_scans++;
    self->timer = g_timeout_add (SCAN_MS, on_scanned, self);
    pn_device_dialog_set_status (self->shell, "Scanning");
}

static gchar *
get_detail (const gchar *device_id, gpointer user_data)
{
    (void) user_data;

    if (g_strcmp0 (device_id, "n-closed") == 0)
        return g_strdup_printf ("%u", n_closed);
    if (g_strcmp0 (device_id, "one") != 0)
        return NULL;
    return g_strdup ("{\"id\": \"one\", \"note\": \"tűzhely\"}");
}

static void
on_close (PnDeviceDialog *shell, gpointer user_data)
{
    GtkWidget *dialog = pn_device_dialog_get_dialog (shell);

    (void) user_data;
    if (!gtk_widget_in_destruction (dialog) && gtk_widget_get_visible (dialog))
        n_closed++;
}

static void
test_device_free (gpointer data)
{
    TestDevice *self = data;

    if (self->timer != 0)
        g_source_remove (self->timer);
    g_free (self);
}

static void
present_testdevice (GtkWindow *parent, gpointer user_data)
{
    PnDeviceDialog *shell = pn_device_dialog_lookup_open ("testdevice");
    TestDevice     *self;
    GtkWidget      *dialog;

    (void) user_data;

    if (shell != NULL)
    {
        gtk_window_present (GTK_WINDOW (pn_device_dialog_get_dialog (shell)));
        return;
    }

    shell  = pn_device_dialog_new (parent, "Test devices",
                                   PN_DEVICE_DIALOG_WITH_DEVICE_LIST);
    dialog = pn_device_dialog_get_dialog (shell);
    self   = g_new0 (TestDevice, 1);
    self->shell = shell;
    g_object_set_data_full (G_OBJECT (dialog), "test-device", self,
                            test_device_free);

    pn_device_dialog_set_scan_callback (shell, on_scan, self);
    pn_device_dialog_set_detail_callback (shell, get_detail, self);
    pn_device_dialog_set_close_callback (shell, on_close, self);
    pn_device_dialog_set_auto_scan (shell, TRUE);
    gtk_widget_show_all (dialog);
}

static void
present_testplain (GtkWindow *parent, gpointer user_data)
{
    PnDeviceDialog *shell = pn_device_dialog_new (parent, "Plain",
                                                  PN_DEVICE_DIALOG_NONE);

    (void) user_data;
    gtk_widget_show_all (pn_device_dialog_get_dialog (shell));
}

G_MODULE_EXPORT const PnPluginInfo *
pn_plugin_gui_init (PnNodeFactory *factory G_GNUC_UNUSED)
{
    static const PnPluginInfo info = {
        .abi_version = PN_PLUGIN_ABI_VERSION,
        .name        = "TestDevicePlugin (GUI)",
        .version     = "1.0.0",
        .description = "Test plugin: made-up devices for the Devices menu.",
    };

    pn_device_provider_register ("testdevice", "Test Device",
                                 "network-wireless",
                                 present_testdevice, NULL, NULL);
    pn_device_provider_register ("testplain", "Plain Test Device", NULL,
                                 present_testplain, NULL, NULL);
    return &info;
}
