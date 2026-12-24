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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pn-icon.h"
#include "pn-icon-tabler.h"

#include <math.h>
#include <string.h>

#define PN_ICON_TABLER_PREFIX "tabler:"
/* The box the icons are designed in, and their line width in it. */
#define PN_ICON_BOX           24.0
#define PN_ICON_LINE_WIDTH     2.0

/* ------------------------------------------------------------------ */
/*  SVG path data                                                      */
/* ------------------------------------------------------------------ */

static const gchar *
skip_separators (const gchar *p)
{
    while (g_ascii_isspace (*p) || *p == ',')
        p++;
    return p;
}

/** Read @n numbers at *@p into @out, moving *@p behind them. */
static gboolean
read_numbers (const gchar **p, gdouble *out, guint n)
{
    guint i;

    for (i = 0; i < n; i++)
    {
        const gchar *start = skip_separators (*p);
        gchar       *end   = NULL;

        /* strtod also takes "inf" and "nan", which are not path data. */
        if (*start == '\0' || strchr ("+-.0123456789", *start) == NULL)
            return FALSE;
        out[i] = g_ascii_strtod (start, &end);
        if (end == start || !isfinite (out[i]))
            return FALSE;
        *p = end;
    }
    return TRUE;
}

/** Read an arc flag: a single 0 or 1, which SVG lets run into what
 *  follows it ("a2 2 0 014 0"). */
static gboolean
read_flag (const gchar **p, gboolean *out)
{
    const gchar *start = skip_separators (*p);

    if (*start != '0' && *start != '1')
        return FALSE;
    *out = (*start == '1');
    *p   = start + 1;
    return TRUE;
}

/** Append an SVG elliptical arc from (@x0, @y0) to (@x1, @y1), following
 *  the endpoint-to-centre conversion of the SVG specification (appendix
 *  "Elliptical arc implementation notes"). */
static void
append_arc (cairo_t *cr,
            gdouble  x0, gdouble y0,
            gdouble  rx, gdouble ry, gdouble rotation_deg,
            gboolean large, gboolean sweep,
            gdouble  x1, gdouble y1)
{
    const gdouble phi = rotation_deg * G_PI / 180.0;
    const gdouble c   = cos (phi);
    const gdouble s   = sin (phi);
    const gdouble hx  = (x0 - x1) / 2.0;
    const gdouble hy  = (y0 - y1) / 2.0;
    gdouble       px, py, k, factor, ux, uy, a0, a1;

    if (x0 == x1 && y0 == y1)
        return;

    rx = fabs (rx);
    ry = fabs (ry);
    if (rx < 1e-9 || ry < 1e-9)
    {
        cairo_line_to (cr, x1, y1);
        return;
    }

    /* Half the chord, on a unit circle: the ellipse's axes scaled away. */
    px = ( c * hx + s * hy) / rx;
    py = (-s * hx + c * hy) / ry;
    k  = px * px + py * py;
    if (k > 1.0)
    {
        /* Radii too small to reach: grow them until they just do. */
        const gdouble grow = sqrt (k);

        rx *= grow;
        ry *= grow;
        px /= grow;
        py /= grow;
        k   = 1.0;
    }

    factor = sqrt ((1.0 - k) / k);
    if (large == sweep)
        factor = -factor;
    ux =  factor * py;
    uy = -factor * px;

    a0 = atan2 ( py - uy,  px - ux);
    a1 = atan2 (-py - uy, -px - ux);

    cairo_save (cr);
    cairo_translate (cr, (x0 + x1) / 2.0, (y0 + y1) / 2.0);
    cairo_rotate    (cr, phi);
    cairo_scale     (cr, rx, ry);
    if (sweep)
        cairo_arc          (cr, ux, uy, 1.0, a0, a1);
    else
        cairo_arc_negative (cr, ux, uy, 1.0, a0, a1);
    cairo_restore (cr);
}

gboolean
pn_icon_append_svg_path (cairo_t *cr, const gchar *data)
{
    const gchar *p   = data;
    gchar        cmd = '\0';
    gdouble      x = 0.0, y = 0.0;      /* current point            */
    gdouble      sx = 0.0, sy = 0.0;    /* start of the current part */

    g_return_val_if_fail (cr != NULL, FALSE);
    g_return_val_if_fail (data != NULL, FALSE);

    for (p = skip_separators (p); *p != '\0'; p = skip_separators (p))
    {
        gdouble  v[6];
        gdouble  ox, oy;
        gboolean large, sweep;

        /* Without a new letter the previous command repeats. */
        if (g_ascii_isalpha (*p))
        {
            if (cmd == '\0' && *p != 'M' && *p != 'm')
                return FALSE;
            cmd = *p++;
        }
        else if (cmd == '\0' || cmd == 'Z' || cmd == 'z')
            return FALSE;

        /* What relative coordinates count from. */
        ox = g_ascii_islower (cmd) ? x : 0.0;
        oy = g_ascii_islower (cmd) ? y : 0.0;

        switch (g_ascii_toupper (cmd))
        {
        case 'M':
            if (!read_numbers (&p, v, 2))
                return FALSE;
            sx = x = ox + v[0];
            sy = y = oy + v[1];
            cairo_move_to (cr, x, y);
            /* Further pairs after a move are lines. */
            cmd = (cmd == 'm') ? 'l' : 'L';
            break;
        case 'L':
            if (!read_numbers (&p, v, 2))
                return FALSE;
            x = ox + v[0];
            y = oy + v[1];
            cairo_line_to (cr, x, y);
            break;
        case 'H':
            if (!read_numbers (&p, v, 1))
                return FALSE;
            x = ox + v[0];
            cairo_line_to (cr, x, y);
            break;
        case 'V':
            if (!read_numbers (&p, v, 1))
                return FALSE;
            y = oy + v[0];
            cairo_line_to (cr, x, y);
            break;
        case 'C':
            if (!read_numbers (&p, v, 6))
                return FALSE;
            x = ox + v[4];
            y = oy + v[5];
            cairo_curve_to (cr, ox + v[0], oy + v[1],
                                ox + v[2], oy + v[3], x, y);
            break;
        case 'A':
            if (!read_numbers (&p, v, 3) ||
                !read_flag (&p, &large)  ||
                !read_flag (&p, &sweep)  ||
                !read_numbers (&p, v + 3, 2))
                return FALSE;
            append_arc (cr, x, y, v[0], v[1], v[2], large, sweep,
                        ox + v[3], oy + v[4]);
            x = ox + v[3];
            y = oy + v[4];
            break;
        case 'Z':
            cairo_close_path (cr);
            x = sx;
            y = sy;
            break;
        default:
            return FALSE;
        }
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/*  Icons                                                              */
/* ------------------------------------------------------------------ */

gboolean
pn_icon_is_vector (const gchar *icon)
{
    return icon != NULL && g_str_has_prefix (icon, PN_ICON_TABLER_PREFIX);
}

static const gchar *
lookup_path (const gchar *icon)
{
    const gchar *name;
    guint        i;

    if (!pn_icon_is_vector (icon))
        return NULL;

    name = icon + strlen (PN_ICON_TABLER_PREFIX);
    for (i = 0; i < G_N_ELEMENTS (pn_icon_tabler); i++)
        if (strcmp (pn_icon_tabler[i].name, name) == 0)
            return pn_icon_tabler[i].path;
    return NULL;
}

void
pn_icon_paint (
        cairo_t     *cr,
        const gchar *icon,
        gdouble      x,
        gdouble      y,
        gdouble      size)
{
    const gchar *path = lookup_path (icon);

    g_return_if_fail (cr != NULL);

    cairo_save (cr);
    cairo_translate (cr, x, y);
    cairo_scale     (cr, size / PN_ICON_BOX, size / PN_ICON_BOX);
    cairo_set_line_width (cr, PN_ICON_LINE_WIDTH);
    cairo_set_line_cap   (cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join  (cr, CAIRO_LINE_JOIN_ROUND);

    cairo_new_path (cr);
    if (path != NULL)
        pn_icon_append_svg_path (cr, path);
    else
        cairo_rectangle (cr, 4.0, 4.0, 16.0, 16.0);
    /* One stroke for the whole icon, so that a translucent source does
     * not get darker where the parts touch. */
    cairo_stroke (cr);
    cairo_restore (cr);
}
