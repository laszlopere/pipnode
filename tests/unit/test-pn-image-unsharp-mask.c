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

/* Unit tests for PnImageUnsharpMask: the exact values around an edge, and
 * images whose rows are longer in memory than their pixels, as the ones the
 * Crop node sends.  The nodes do the pixel work on a worker thread, so each
 * test runs the main loop until the result has arrived. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "pntest.h"
#include "pn-image-message.h"
#include "pn-image-crop.h"
#include "pn-image-unsharp-mask.h"

/* ---- helpers ----------------------------------------------------- */

typedef struct
{
    GMainLoop *loop;
    GdkPixbuf *result;
    gboolean   timed_out;
} Run;

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    Run *run = user_data;

    (void) node;
    if (PN_IS_IMAGE_MESSAGE (message))
        g_set_object (&run->result,
                      pn_image_message_get_pixbuf (PN_IMAGE_MESSAGE (message)));
    g_main_loop_quit (run->loop);
}

static gboolean
on_timeout (gpointer user_data)
{
    Run *run = user_data;

    run->timed_out = TRUE;
    g_main_loop_quit (run->loop);
    return G_SOURCE_REMOVE;
}

/* Sends @src through @node and returns the image that comes out, or NULL
 * when none does.  The caller owns it. */
static GdkPixbuf *
run_node (PnNode *node, GdkPixbuf *src)
{
    Run             run     = { g_main_loop_new (NULL, FALSE), NULL, FALSE };
    PnImageMessage *message = pn_image_message_new (NULL, "image", src);
    gulong          handler = g_signal_connect (node, "message",
                                                G_CALLBACK (on_message), &run);
    guint           timeout = g_timeout_add_seconds (10, on_timeout, &run);

    pn_node_receive_message (node, PN_MESSAGE (message));
    g_main_loop_run (run.loop);

    if (!run.timed_out)
        g_source_remove (timeout);
    g_signal_handler_disconnect (node, handler);
    g_object_unref (message);
    g_main_loop_unref (run.loop);
    return run.result;
}

static void
free_pixels (guchar *pixels, gpointer data)
{
    (void) data;
    g_free (pixels);
}

/* A picture with a different value in every pixel and channel, its rows
 * @padding bytes longer than the pixels need. */
static GdkPixbuf *
make_picture (gint width, gint height, gboolean alpha, gint padding)
{
    const gint nch    = alpha ? 4 : 3;
    const gint stride = width * nch + padding;
    guchar    *pixels = g_malloc ((gsize) stride * height);
    gint       x, y, c;

    memset (pixels, 0xEE, (gsize) stride * height);
    for (y = 0; y < height; y++)
        for (x = 0; x < width; x++)
            for (c = 0; c < nch; c++)
                pixels[y * stride + x * nch + c] =
                        (guchar) (x * 37 + y * 91 + c * 53 + x * y * 7);

    return gdk_pixbuf_new_from_data (pixels, GDK_COLORSPACE_RGB, alpha, 8,
                                     width, height, stride,
                                     free_pixels, NULL);
}

static guchar
channel (GdkPixbuf *pixbuf, gint x, gint y, gint c)
{
    return gdk_pixbuf_get_pixels (pixbuf)
            [y * gdk_pixbuf_get_rowstride (pixbuf)
             + x * gdk_pixbuf_get_n_channels (pixbuf) + c];
}

/* Whether both show the same picture, whatever the size of their rows. */
static gboolean
same_picture (GdkPixbuf *a, GdkPixbuf *b)
{
    gint x, y, c;

    if (a == NULL || b == NULL
        || gdk_pixbuf_get_width (a) != gdk_pixbuf_get_width (b)
        || gdk_pixbuf_get_height (a) != gdk_pixbuf_get_height (b)
        || gdk_pixbuf_get_n_channels (a) != gdk_pixbuf_get_n_channels (b))
        return FALSE;

    for (y = 0; y < gdk_pixbuf_get_height (a); y++)
        for (x = 0; x < gdk_pixbuf_get_width (a); x++)
            for (c = 0; c < gdk_pixbuf_get_n_channels (a); c++)
                if (channel (a, x, y, c) != channel (b, x, y, c))
                    return FALSE;
    return TRUE;
}

/* ---- tests ------------------------------------------------------- */

/* One row of 100 100 100 160 160 160 with radius 1: the blur is
 * 100 100 120 140 160 160, and each pixel moves away from it. */
static void
test_edge_values (void)
{
    static const guchar expected[] = { 100, 100, 80, 180, 160, 160 };
    PnNode    *node = g_object_new (PN_TYPE_IMAGE_UNSHARP_MASK,
                                    "radius", 1, "amount", 1.0, NULL);
    GdkPixbuf *src  = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 6, 1);
    GdkPixbuf *out;
    gint       x;

    memset (gdk_pixbuf_get_pixels (src), 100, 9);
    memset (gdk_pixbuf_get_pixels (src) + 9, 160, 9);

    out = run_node (node, src);
    PN_CHECK (out != NULL);
    for (x = 0; out != NULL && x < 6; x++)
        PN_CHECK_CMPINT (channel (out, x, 0, 1), ==, expected[x]);

    g_clear_object (&out);
    g_object_unref (src);
    g_object_unref (node);
}

/* The size of the rows in memory makes no difference to the picture. */
static void
check_padded (gboolean alpha)
{
    PnNode    *node     = g_object_new (PN_TYPE_IMAGE_UNSHARP_MASK, NULL);
    GdkPixbuf *plain    = make_picture (13, 11, alpha, 0);
    GdkPixbuf *padded   = make_picture (13, 11, alpha, 400);
    GdkPixbuf *expected = run_node (node, plain);
    GdkPixbuf *out      = run_node (node, padded);

    PN_CHECK (expected != NULL);
    PN_CHECK_FALSE (same_picture (expected, plain));
    PN_CHECK (same_picture (out, expected));
    PN_CHECK (same_picture (padded, plain));

    g_clear_object (&out);
    g_clear_object (&expected);
    g_object_unref (padded);
    g_object_unref (plain);
    g_object_unref (node);
}

static void
test_padded_rows (void)
{
    check_padded (FALSE);
}

static void
test_padded_rows_alpha (void)
{
    check_padded (TRUE);
}

/* What Crop sends is sharpened as the same picture with rows of its own. */
static void
test_after_crop (void)
{
    PnNode    *crop    = g_object_new (PN_TYPE_IMAGE_CROP,
                                       "x", 20, "y", 10,
                                       "width", 16, "height", 12, NULL);
    PnNode    *unsharp = g_object_new (PN_TYPE_IMAGE_UNSHARP_MASK, NULL);
    GdkPixbuf *src     = make_picture (200, 40, FALSE, 0);
    GdkPixbuf *cropped = run_node (crop, src);
    GdkPixbuf *compact = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 16, 12);
    GdkPixbuf *expected, *out;

    gdk_pixbuf_copy_area (src, 20, 10, 16, 12, compact, 0, 0);
    PN_CHECK (same_picture (cropped, compact));

    expected = run_node (unsharp, compact);
    out      = cropped != NULL ? run_node (unsharp, cropped) : NULL;
    PN_CHECK (same_picture (out, expected));

    g_clear_object (&out);
    g_clear_object (&expected);
    g_object_unref (compact);
    g_clear_object (&cropped);
    g_object_unref (src);
    g_object_unref (unsharp);
    g_object_unref (crop);
}

int
main (int argc, char *argv[])
{
    pn_test_init (&argc, &argv, "pn-image-unsharp-mask");

    pn_test_add ("edge_values",       test_edge_values);
    pn_test_add ("padded_rows",       test_padded_rows);
    pn_test_add ("padded_rows_alpha", test_padded_rows_alpha);
    pn_test_add ("after_crop",        test_after_crop);

    return pn_test_run ();
}
