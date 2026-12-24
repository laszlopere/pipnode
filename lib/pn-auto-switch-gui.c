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

/* Paints the Off / Auto / On control of the three-way switch on its
 * header.  The logic is in pn-auto-switch.c. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pn-auto-switch-gui.h"
#include "pn-auto-switch.h"

#include <gtk/gtk.h>

/* Between the node's label and the control. */
#define PN_AUTO_SWITCH_LABEL_GAP 6.0

#define PN_AUTO_SWITCH_FONT      "Sans Bold"
#define PN_AUTO_SWITCH_FONT_PX   10.0

static const struct {
    const gchar *label;
    GdkRGBA      fill;      /* while the switch stands there */
} modes[PN_AUTO_SWITCH_N_MODES] = {
    [PN_AUTO_SWITCH_OFF]  = { "Off",  { 0.75, 0.25, 0.22, 1.0 } },
    [PN_AUTO_SWITCH_AUTO] = { "Auto", { 0.20, 0.45, 0.75, 1.0 } },
    [PN_AUTO_SWITCH_ON]   = { "On",   { 0.18, 0.58, 0.28, 1.0 } },
};

static void
rounded_path (cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path (cr);
    cairo_arc (cr, x + w - r, y + r,     r, -G_PI_2,      0.0);
    cairo_arc (cr, x + w - r, y + h - r, r,  0.0,         G_PI_2);
    cairo_arc (cr, x + r,     y + h - r, r,  G_PI_2,      G_PI);
    cairo_arc (cr, x + r,     y + r,     r,  G_PI,  3.0 * G_PI_2);
    cairo_close_path (cr);
}

static void
pn_auto_switch_paint_header_overlay (
        PnNode  *node,
        cairo_t *cr,
        double   x,
        double   y,
        double   w,
        double   h)
{
    PnAutoSwitch         *self   = PN_AUTO_SWITCH (node);
    PnAutoSwitchMode      mode   = pn_auto_switch_get_mode (self);
    PangoLayout          *layout = pango_cairo_create_layout (cr);
    PangoFontDescription *desc   =
            pango_font_description_from_string (PN_AUTO_SWITCH_FONT);
    double                mx, my, mw, mh;
    gint                  i;

    (void) w;
    (void) h;

    pango_font_description_set_absolute_size (
            desc, PN_AUTO_SWITCH_FONT_PX * PANGO_SCALE);
    pango_layout_set_font_description (layout, desc);
    pango_font_description_free (desc);

    cairo_save (cr);

    pn_auto_switch_get_mode_rect (self, PN_AUTO_SWITCH_OFF,
                                  &mx, &my, &mw, &mh);
    rounded_path (cr, x + mx, y + my, mw * PN_AUTO_SWITCH_N_MODES, mh, 5.0);
    cairo_set_source_rgb (cr, 0.28, 0.30, 0.32);
    cairo_fill_preserve (cr);
    cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, 0.55);
    cairo_set_line_width (cr, 1.0);
    cairo_stroke (cr);

    for (i = 0; i < PN_AUTO_SWITCH_N_MODES; i++)
    {
        const gboolean here = (PnAutoSwitchMode) i == mode;
        int            tw, th;

        pn_auto_switch_get_mode_rect (self, i, &mx, &my, &mw, &mh);

        if (here)
        {
            rounded_path (cr, x + mx + 1.5, y + my + 1.5,
                          mw - 3.0, mh - 3.0, 4.0);
            gdk_cairo_set_source_rgba (cr, &modes[i].fill);
            cairo_fill_preserve (cr);
            cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, 0.45);
            cairo_set_line_width (cr, 1.0);
            cairo_stroke (cr);
        }

        pango_layout_set_text (layout, modes[i].label, -1);
        pango_layout_get_pixel_size (layout, &tw, &th);
        cairo_set_source_rgba (cr, 1.0, 1.0, 1.0, here ? 1.0 : 0.60);
        cairo_move_to (cr, x + mx + (mw - tw) * 0.5,
                           y + my + (mh - th) * 0.5);
        pango_cairo_show_layout (cr, layout);
    }

    cairo_restore (cr);
    g_object_unref (layout);
}

void
pn_auto_switch_gui_install (void)
{
    /* The reference is kept, so that the slots stay set. */
    PnNodeClass *node_class =
            PN_NODE_CLASS (g_type_class_ref (PN_TYPE_AUTO_SWITCH));

    node_class->paint_header_overlay         =
            pn_auto_switch_paint_header_overlay;
    node_class->paint_right_decoration_width =
            PN_AUTO_SWITCH_N_MODES * PN_AUTO_SWITCH_MODE_WIDTH
            + PN_AUTO_SWITCH_RIGHT_PAD + PN_AUTO_SWITCH_LABEL_GAP;
}
