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

/* Unit tests for PnImageRotate: at right angles the picture keeps its size
 * and every pixel, and at other angles the canvas grows to hold all of it.
 * The node does the pixel work on a worker thread, so each test runs the
 * main loop until the result has arrived. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "pntest.h"
#include "pn-image-message.h"
#include "pn-image-rotate.h"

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

static GdkPixbuf *
rotate (GdkPixbuf *src, gdouble angle)
{
    PnNode    *node = g_object_new (PN_TYPE_IMAGE_ROTATE, "angle", angle, NULL);
    GdkPixbuf *out  = run_node (node, src);

    g_object_unref (node);
    return out;
}

static void
check_size (gint width, gint height, gdouble angle,
            gint expected_width, gint expected_height)
{
    GdkPixbuf *src = make_picture (width, height, FALSE, 0);
    GdkPixbuf *out = rotate (src, angle);

    PN_CHECK (out != NULL);
    if (out != NULL)
    {
        PN_CHECK_CMPINT (gdk_pixbuf_get_width (out),  ==, expected_width);
        PN_CHECK_CMPINT (gdk_pixbuf_get_height (out), ==, expected_height);
    }

    g_clear_object (&out);
    g_object_unref (src);
}

static void
test_size_right_angles (void)
{
    check_size (640, 480,    0.0, 640, 480);
    check_size (640, 480,   90.0, 480, 640);
    check_size (640, 480,  -90.0, 480, 640);
    check_size (640, 480,  180.0, 640, 480);
    check_size (640, 480, -180.0, 640, 480);
    check_size (641, 479,   90.0, 479, 641);
    check_size (1,   1,     90.0, 1,   1);
    check_size (5,   1,     90.0, 1,   5);
}

static void
test_size_other_angles (void)
{
    /* 100 * sqrt (2) is 141.4. */
    check_size (100, 100,  45.0, 142, 142);
    check_size (100, 100, -45.0, 142, 142);

    /* 200 * cos 60 is 100 and 200 * sin 60 is 173.2. */
    check_size (200, 1, 60.0, 101, 174);

    /* A little more than a right angle does need more room. */
    check_size (640, 480, 90.1, 482, 641);
}

/* Whether the picture arrives in one piece at right angles: every pixel in
 * its place, with nothing blended and no black edge. */
static void
check_pixels (gboolean alpha)
{
    GdkPixbuf *src     = make_picture (13, 8, alpha, 5);
    GdkPixbuf *same    = rotate (src, 0.0);
    GdkPixbuf *half    = rotate (src, 180.0);
    GdkPixbuf *quarter = rotate (src, 90.0);
    GdkPixbuf *back    = quarter != NULL ? rotate (quarter, -90.0) : NULL;
    GdkPixbuf *turned  = quarter != NULL ? rotate (quarter, 90.0) : NULL;
    GdkPixbuf *expected = gdk_pixbuf_rotate_simple (
            src, GDK_PIXBUF_ROTATE_UPSIDEDOWN);

    PN_CHECK (same_picture (same, src));
    PN_CHECK (same_picture (half, expected));
    PN_CHECK (same_picture (back, src));
    PN_CHECK (same_picture (turned, expected));

    g_object_unref (expected);
    g_clear_object (&turned);
    g_clear_object (&back);
    g_clear_object (&quarter);
    g_clear_object (&half);
    g_clear_object (&same);
    g_object_unref (src);
}

static void
test_pixels (void)
{
    check_pixels (FALSE);
}

static void
test_pixels_alpha (void)
{
    check_pixels (TRUE);
}

int
main (int argc, char *argv[])
{
    pn_test_init (&argc, &argv, "pn-image-rotate");

    pn_test_add ("size_right_angles", test_size_right_angles);
    pn_test_add ("size_other_angles", test_size_other_angles);
    pn_test_add ("pixels",            test_pixels);
    pn_test_add ("pixels_alpha",      test_pixels_alpha);

    return pn_test_run ();
}
