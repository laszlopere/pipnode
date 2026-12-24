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

/* Unit tests for the vector node icons.  Draws to in-memory cairo
 * surfaces, so no display is needed. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-icon.h"
#include "pn-icon-tabler.h"

#define SIZE   48
#define MARGIN 12

static cairo_t *
new_context (void)
{
    cairo_surface_t *s = cairo_image_surface_create (
            CAIRO_FORMAT_A8, SIZE + 2 * MARGIN, SIZE + 2 * MARGIN);
    cairo_t *cr = cairo_create (s);

    cairo_surface_destroy (s);
    return cr;
}

/* Paint @icon with a margin around it; count the touched pixels inside
 * its square and in the margin. */
static void
count_ink (const gchar *icon, guint *inside, guint *outside)
{
    cairo_t         *cr = new_context ();
    cairo_surface_t *s  = cairo_get_target (cr);
    const guchar    *data;
    int              stride, x, y;

    pn_icon_paint (cr, icon, MARGIN, MARGIN, SIZE);
    cairo_surface_flush (s);
    data   = cairo_image_surface_get_data (s);
    stride = cairo_image_surface_get_stride (s);

    *inside = *outside = 0;
    for (y = 0; y < SIZE + 2 * MARGIN; y++)
        for (x = 0; x < SIZE + 2 * MARGIN; x++)
            if (data[y * stride + x] != 0)
            {
                if (x >= MARGIN && x < MARGIN + SIZE &&
                    y >= MARGIN && y < MARGIN + SIZE)
                    (*inside)++;
                else
                    (*outside)++;
            }
    cairo_destroy (cr);
}

static void
test_is_vector (void)
{
    PN_CHECK       (pn_icon_is_vector ("tabler:logic-not"));
    PN_CHECK       (pn_icon_is_vector ("tabler:no-such-icon"));
    PN_CHECK_FALSE (pn_icon_is_vector ("\xef\x85\x88"));
    PN_CHECK_FALSE (pn_icon_is_vector (""));
    PN_CHECK_FALSE (pn_icon_is_vector (NULL));
}

static void
test_table (void)
{
    guint i;

    for (i = 0; i < G_N_ELEMENTS (pn_icon_tabler); i++)
    {
        cairo_t *cr   = new_context ();
        gchar   *icon = g_strconcat ("tabler:", pn_icon_tabler[i].name, NULL);
        guint    inside, outside;

        PN_CHECK (pn_icon_append_svg_path (cr, pn_icon_tabler[i].path));
        PN_CHECK_CMPINT (cairo_status (cr), ==, CAIRO_STATUS_SUCCESS);
        count_ink (icon, &inside, &outside);
        PN_CHECK_CMPINT (inside,  >,  0);
        PN_CHECK_CMPINT (outside, ==, 0);
        g_free (icon);
        cairo_destroy (cr);
    }
}

static void
test_unknown_icon (void)
{
    guint inside, outside;

    count_ink ("tabler:no-such-icon", &inside, &outside);
    PN_CHECK_CMPINT (inside,  >,  0);
    PN_CHECK_CMPINT (outside, ==, 0);
}

static void
check_path (const gchar *d,
            gdouble x0, gdouble y0, gdouble x1, gdouble y1,
            gdouble end_x, gdouble end_y)
{
    cairo_t *cr = new_context ();
    gdouble  ax, ay, bx, by, x, y;

    PN_CHECK (pn_icon_append_svg_path (cr, d));
    cairo_get_current_point (cr, &x, &y);
    cairo_path_extents (cr, &ax, &ay, &bx, &by);
    PN_CHECK_NEAR (x,  end_x, 0.02);
    PN_CHECK_NEAR (y,  end_y, 0.02);
    PN_CHECK_NEAR (ax, x0, 0.02);
    PN_CHECK_NEAR (ay, y0, 0.02);
    PN_CHECK_NEAR (bx, x1, 0.02);
    PN_CHECK_NEAR (by, y1, 0.02);
    cairo_destroy (cr);
}

static void
test_path_commands (void)
{
    check_path ("M1 2L5 6H9V1",       1, 1, 9, 6,   9, 1);
    check_path ("m1 2l4 4h4v-5",      1, 1, 9, 6,   9, 1);
    /* Pairs after a move are lines; numbers may touch. */
    check_path ("m1,2 4,4 4-5",       1, 1, 9, 6,   9, 1);
    check_path ("M1 1h4v4zl1 1",      1, 1, 5, 5,   2, 2);
    check_path ("M0 0c0 0 6 6 6 6",   0, 0, 6, 6,   6, 6);
}

static void
test_path_arcs (void)
{
    /* Half circles: the sweep flag picks the side. */
    check_path ("M0 5a5 5 0 0 1 10 0",  0, 0, 10, 5,   10, 5);
    check_path ("M0 5a5 5 0 0 0 10 0",  0, 5, 10, 10,  10, 5);
    /* Flags running into the next number. */
    check_path ("M0 5a5 5 0 0110 0",    0, 0, 10, 5,   10, 5);
    /* Three quarters against one quarter of the same circle. */
    check_path ("M5 0A5 5 0 1 1 0 5",   0, 0, 10, 10,  0, 5);
    check_path ("M5 0A5 5 0 0 0 0 5",   0, 0, 5, 5,    0, 5);
    /* Radii too small are grown; none at all is a line. */
    check_path ("M0 5a1 1 0 0 1 10 0",  0, 0, 10, 5,   10, 5);
    check_path ("M0 0A0 0 0 0 1 4 4",   0, 0, 4, 4,    4, 4);
}

static void
test_path_errors (void)
{
    static const gchar *const bad[] = {
        "L1 1", "1 1", "M1", "M1 x", "M1 1 q1 1 2 2", "M1 1a2 2 0 2 0 4 0",
        "M1 1h2z3 3", "Mnan 1",
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (bad); i++)
    {
        cairo_t *cr = new_context ();

        PN_CHECK_FALSE (pn_icon_append_svg_path (cr, bad[i]));
        PN_CHECK_CMPINT (cairo_status (cr), ==, CAIRO_STATUS_SUCCESS);
        cairo_destroy (cr);
    }
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-icon");
    pn_test_add ("is_vector",     test_is_vector);
    pn_test_add ("table",         test_table);
    pn_test_add ("unknown_icon",  test_unknown_icon);
    pn_test_add ("path_commands", test_path_commands);
    pn_test_add ("path_arcs",     test_path_arcs);
    pn_test_add ("path_errors",   test_path_errors);
    return pn_test_run ();
}
