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

/* Unit tests of all image filters, looping over the types the plugin
 * registers, so that a new one is covered from the start.
 *
 * The general checks run every filter over tiny images with and without
 * alpha, with rows that are longer in memory than their pixels, and with
 * each property at its limits.  The exact values of the simple filters are
 * worked out by hand from what the filter is documented to do.
 *
 * The nodes do the pixel work on a worker thread, so each run goes through
 * the main loop until the result has arrived. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "pntest.h"
#include "pn-image-message.h"
#include "pn-node-factory.h"
#include "pn-plugin.h"

#define N_FILTERS 55

/* The entry point of the plugin, compiled into this program. */
const PnPluginInfo *pn_plugin_init (PnNodeFactory *factory);

static GType *filters;
static guint  n_filters;

/* ---- pictures ---------------------------------------------------- */

static void
free_pixels (guchar *pixels, gpointer data)
{
    (void) data;
    g_free (pixels);
}

/* An image over a block of its own that ends with the last row, so that a
 * memory checker sees a read past the end.  The last row is rounded up to
 * four bytes, because gdk_pixbuf_flip() reads that much of it. */
static GdkPixbuf *
new_picture (gint width, gint height, gboolean alpha, gint padding)
{
    const gint  nch    = alpha ? 4 : 3;
    const gint  stride = width * nch + padding;
    const gsize size   = (gsize) stride * (height - 1)
                         + ((width * nch + 3) & ~3);
    guchar     *pixels = g_malloc (size);

    memset (pixels, 0xEE, size);
    return gdk_pixbuf_new_from_data (pixels, GDK_COLORSPACE_RGB, alpha, 8,
                                     width, height, stride,
                                     free_pixels, NULL);
}

static guchar *
pixel (GdkPixbuf *pixbuf, gint x, gint y)
{
    return gdk_pixbuf_get_pixels (pixbuf)
           + y * gdk_pixbuf_get_rowstride (pixbuf)
           + x * gdk_pixbuf_get_n_channels (pixbuf);
}

/* A different value in every pixel and channel.  The colours do not depend
 * on @alpha and @padding, only on @seed. */
static GdkPixbuf *
make_picture (gint width, gint height, gboolean alpha, gint padding,
              gint seed)
{
    GdkPixbuf *out = new_picture (width, height, alpha, padding);
    gint       x, y, c;

    for (y = 0; y < height; y++)
        for (x = 0; x < width; x++)
            for (c = 0; c < (alpha ? 4 : 3); c++)
                pixel (out, x, y)[c] =
                        (guchar) (seed + x * 37 + y * 91 + c * 53 + x * y * 7);
    return out;
}

/* Every byte of the block, with those between the rows. */
static GBytes *
snapshot (GdkPixbuf *pixbuf)
{
    return g_bytes_new (gdk_pixbuf_get_pixels (pixbuf),
                        gdk_pixbuf_get_byte_length (pixbuf));
}

static gboolean
is_unchanged (GdkPixbuf *pixbuf, GBytes *before)
{
    GBytes  *now  = snapshot (pixbuf);
    gboolean same = g_bytes_equal (now, before);

    g_bytes_unref (now);
    return same;
}

/* Whether the first @n_channels of all pixels are the same. */
static gboolean
same_picture (GdkPixbuf *a, GdkPixbuf *b, gint n_channels)
{
    gint x, y;

    if (a == NULL || b == NULL
        || gdk_pixbuf_get_width (a) != gdk_pixbuf_get_width (b)
        || gdk_pixbuf_get_height (a) != gdk_pixbuf_get_height (b))
        return FALSE;

    for (y = 0; y < gdk_pixbuf_get_height (a); y++)
        for (x = 0; x < gdk_pixbuf_get_width (a); x++)
            if (memcmp (pixel (a, x, y), pixel (b, x, y), n_channels) != 0)
                return FALSE;
    return TRUE;
}

static gboolean
same_alpha (GdkPixbuf *a, GdkPixbuf *b)
{
    gint x, y;

    for (y = 0; y < gdk_pixbuf_get_height (a); y++)
        for (x = 0; x < gdk_pixbuf_get_width (a); x++)
            if (pixel (a, x, y)[3] != pixel (b, x, y)[3])
                return FALSE;
    return TRUE;
}

/* ---- running a filter -------------------------------------------- */

typedef struct
{
    GMainLoop *loop;
    PnMessage *result;      /* the last one */
    guint      expected;    /* messages still to come */
    gboolean   timed_out;
} Run;

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    Run *run = user_data;

    (void) node;
    g_set_object (&run->result, message);
    if (--run->expected == 0)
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

static void
send_picture (PnNode *node, gint input, GdkPixbuf *pixbuf,
              const gchar *filename)
{
    PnImageMessage *message = pn_image_message_new (NULL, "image", pixbuf);

    pn_message_set_string (PN_MESSAGE (message), "filename", filename);
    pn_node_receive_message_on_input (node, PN_MESSAGE (message), input);
    g_object_unref (message);
}

/* What @node sends for @a, and @b on the second input if it has one: a
 * message the caller owns, or NULL. */
static PnMessage *
run_node (PnNode *node, GdkPixbuf *a, GdkPixbuf *b)
{
    Run    run     = { g_main_loop_new (NULL, FALSE), NULL, 1, FALSE };
    gulong handler = g_signal_connect (node, "message",
                                       G_CALLBACK (on_message), &run);
    guint  timeout = g_timeout_add_seconds (20, on_timeout, &run);

    /* Noise is the same each time. */
    g_random_set_seed (1);

    if (pn_node_get_n_inputs (node) == 2)
    {
        /* From the second run on, @a makes a pair with the last @b, which
         * the node still has, and that gives a message of its own. */
        if (g_object_get_data (G_OBJECT (node), "test-has-pair") != NULL)
            run.expected = 2;
        g_object_set_data (G_OBJECT (node), "test-has-pair", node);

        send_picture (node, 0, a, "first.png");
        send_picture (node, 1, b, "photo.png");
    }
    else
        send_picture (node, 0, a, "photo.png");
    g_main_loop_run (run.loop);

    if (!run.timed_out)
        g_source_remove (timeout);
    g_signal_handler_disconnect (node, handler);
    g_main_loop_unref (run.loop);
    return run.result;
}

static GdkPixbuf *
get_picture (PnMessage *message)
{
    return message != NULL && PN_IS_IMAGE_MESSAGE (message)
           ? pn_image_message_get_pixbuf (PN_IMAGE_MESSAGE (message)) : NULL;
}

/* ---- properties -------------------------------------------------- */

static void
get_limits (GParamSpec *pspec, gdouble *min, gdouble *max)
{
    if (G_IS_PARAM_SPEC_INT (pspec))
    {
        *min = G_PARAM_SPEC_INT (pspec)->minimum;
        *max = G_PARAM_SPEC_INT (pspec)->maximum;
    }
    else
    {
        *min = G_PARAM_SPEC_DOUBLE (pspec)->minimum;
        *max = G_PARAM_SPEC_DOUBLE (pspec)->maximum;
    }
}

static void
set_number (PnNode *node, const gchar *name, gdouble number)
{
    GParamSpec *pspec = g_object_class_find_property (
            G_OBJECT_GET_CLASS (node), name);

    if (G_IS_PARAM_SPEC_INT (pspec))
        g_object_set (node, name, (gint) number, NULL);
    else
        g_object_set (node, name, number, NULL);
}

/* The properties of the filter itself, not those every node has. */
static GPtrArray *
own_properties (PnNode *node)
{
    GPtrArray   *own = g_ptr_array_new ();
    guint        n, i;
    GParamSpec **all = g_object_class_list_properties (
            G_OBJECT_GET_CLASS (node), &n);

    for (i = 0; i < n; i++)
        if (all[i]->owner_type == G_OBJECT_TYPE (node))
            g_ptr_array_add (own, all[i]);
    g_free (all);
    return own;
}

/* ---- the general checks ------------------------------------------ */

static void
check (gboolean ok, const gchar *setting, const gchar *what)
{
    gchar *text = g_strdup_printf ("%s: %s", setting, what);

    pn_test_check_ (ok, text, __FILE__, __LINE__);
    g_free (text);
}

/* One message, and the picture in it. */
static void
check_message (PnMessage *msg, const gchar *setting)
{
    GdkPixbuf *out = get_picture (msg);

    check (out != NULL, setting, "sends an image");
    if (out == NULL)
        return;

    check (g_strcmp0 (pn_test_str (msg, "filename"), "photo.png") == 0,
           setting, "keeps the file name");
    check (pn_test_bool (msg, "success"), setting, "success");
    check (pn_test_num (msg, "width") == gdk_pixbuf_get_width (out)
           && pn_test_num (msg, "height") == gdk_pixbuf_get_height (out),
           setting, "tells the size of the result");
}

/* Runs @node over a picture of one size, in all four layouts. */
static void
check_size (PnNode *node, gint width, gint height, const gchar *setting)
{
    const gboolean geometry = g_str_has_suffix (
            PN_NODE_GET_CLASS (node)->category, "/Geometry");
    const gboolean scaled   = g_str_equal (G_OBJECT_TYPE_NAME (node),
                                           "PnImageResize");
    PnMessage     *plain[2] = { NULL, NULL };
    gint           alpha, padding;

    for (alpha = 0; alpha < 2; alpha++)
        for (padding = 0; padding < 2; padding++)
        {
            /* The second picture is as large, but lies on its side, and has
             * alpha when the first has none. */
            GdkPixbuf *a = make_picture (width, height, alpha,
                                         padding * 29, 0);
            GdkPixbuf *b = make_picture (height, width, !alpha,
                                         padding * 41, 100);
            GBytes    *a_before = snapshot (a);
            GBytes    *b_before = snapshot (b);
            PnMessage *msg = run_node (node, a, b);
            GdkPixbuf *out = get_picture (msg);
            gchar     *name = g_strdup_printf (
                    "%s %dx%d%s%s", setting, width, height,
                    alpha ? " alpha" : "", padding ? " padded" : "");

            check_message (msg, name);
            check (is_unchanged (a, a_before) && is_unchanged (b, b_before),
                   name, "leaves the source alone");

            if (out != NULL)
            {
                check (out != a && out != b, name, "sends a new image");
                check (gdk_pixbuf_get_has_alpha (out) == alpha,
                       name, "has alpha when the source has");

                if (!geometry)
                {
                    const gboolean same_size =
                            gdk_pixbuf_get_width (out) == width
                            && gdk_pixbuf_get_height (out) == height;

                    check (same_size, name, "keeps the size");
                    if (alpha && same_size)
                        check (same_alpha (out, a), name, "keeps the alpha");
                }
            }

            if (padding)
                check (same_picture (out, get_picture (plain[alpha]),
                                     alpha ? 4 : 3),
                       name, "same picture as without padding");
            else
                plain[alpha] = g_steal_pointer (&msg);

            g_free (name);
            g_clear_object (&msg);
            g_bytes_unref (b_before);
            g_bytes_unref (a_before);
            g_object_unref (b);
            g_object_unref (a);
        }

    /* Scaling weighs the colours by their alpha; nothing else does. */
    if (!scaled)
        check (same_picture (get_picture (plain[0]),
                             get_picture (plain[1]), 3),
               setting, "same colours with and without alpha");

    g_clear_object (&plain[0]);
    g_clear_object (&plain[1]);
}

static void
check_sizes (PnNode *node, const gchar *setting)
{
    static const gint sizes[][2] = {
        { 1, 1 }, { 1, 2 }, { 2, 1 }, { 1, 9 }, { 9, 1 }, { 2, 2 }, { 11, 7 }
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (sizes); i++)
        check_size (node, sizes[i][0], sizes[i][1], setting);
}

static void
test_registered (void)
{
    guint i, j;

    PN_CHECK_CMPINT (n_filters, ==, N_FILTERS);
    for (i = 0; i < n_filters; i++)
    {
        for (j = 0; j < i; j++)
            if (filters[i] == filters[j])
                break;
        check (j == i, g_type_name (filters[i]), "registered once");
    }
}

static void
test_defaults (void)
{
    guint i;

    for (i = 0; i < n_filters; i++)
    {
        PnNode *node = g_object_new (filters[i], NULL);

        check_sizes (node, G_OBJECT_TYPE_NAME (node));
        g_object_unref (node);
    }
}

/* Every property at its minimum, and each of them at its maximum with the
 * others at their minimum.  Not all at their maximum: Resize would then make
 * an image of 100000 x 100000 pixels. */
static void
test_limits (void)
{
    guint i;

    for (i = 0; i < n_filters; i++)
    {
        PnNode    *node = g_object_new (filters[i], NULL);
        GPtrArray *own  = own_properties (node);
        guint      p, at_max;

        for (p = 0; p < own->len; p++)
            check (G_IS_PARAM_SPEC_INT (own->pdata[p])
                   || G_IS_PARAM_SPEC_DOUBLE (own->pdata[p]),
                   G_OBJECT_TYPE_NAME (node), "has numbers for properties");

        for (at_max = 0; own->len > 0 && at_max <= own->len; at_max++)
        {
            GString *setting = g_string_new (G_OBJECT_TYPE_NAME (node));

            for (p = 0; p < own->len; p++)
            {
                GParamSpec *pspec = own->pdata[p];
                gdouble     min, max;

                get_limits (pspec, &min, &max);
                set_number (node, pspec->name, p == at_max ? max : min);
                g_string_append_printf (setting, " %s=%g", pspec->name,
                                        p == at_max ? max : min);
            }
            check_sizes (node, setting->str);
            g_string_free (setting, TRUE);
        }

        g_ptr_array_unref (own);
        g_object_unref (node);
    }
}

/* A message without an image goes through as it is. */
static void
test_other_messages (void)
{
    guint i;

    for (i = 0; i < n_filters; i++)
    {
        PnNode    *node = g_object_new (filters[i], NULL);
        PnMessage *msg  = pn_message_new (NULL, "text");
        PnMessage *got  = NULL;
        Run        run  = { g_main_loop_new (NULL, FALSE), NULL, 1, FALSE };

        g_signal_connect (node, "message", G_CALLBACK (on_message), &run);
        pn_node_receive_message (node, msg);
        got = run.result;
        check (got == msg, G_OBJECT_TYPE_NAME (node),
               "passes on what is no image");

        g_clear_object (&got);
        g_main_loop_unref (run.loop);
        g_object_unref (msg);
        g_object_unref (node);
    }
}

/* ---- exact values ------------------------------------------------ */

typedef struct
{
    const gchar *name;
    gdouble      value;
} Setting;

static PnNode *
new_filter (const gchar *type, const Setting *settings, guint n_settings)
{
    GType   gtype = g_type_from_name (type);
    PnNode *node  = g_object_new (gtype, NULL);
    guint   i;

    for (i = 0; i < n_settings; i++)
        if (settings[i].name != NULL)
            set_number (node, settings[i].name, settings[i].value);
    return node;
}

typedef struct
{
    const gchar *type;
    Setting      setting[3];
    guchar       expected[3];
} ColourCase;

/* What becomes of the colour 10 100 200, whose luma is 84.49.  The filters
 * with two inputs get 200 50 100 on the second one. */
static const ColourCase colour_cases[] = {
    { "PnImageGrayscale",  { { NULL, 0 } },           {  84,  84,  84 } },
    { "PnImageBlackWhite", { { "threshold", 84 } },   { 255, 255, 255 } },
    { "PnImageBlackWhite", { { "threshold", 85 } },   {   0,   0,   0 } },
    { "PnImageThreshold",  { { "level", 84 } },       { 255, 255, 255 } },
    { "PnImageThreshold",  { { "level", 85 } },       {   0,   0,   0 } },
    { "PnImageSepia",      { { NULL, 0 } },           { 119, 106,  82 } },
    { "PnImageInvert",     { { NULL, 0 } },           { 245, 155,  55 } },
    { "PnImageBrightness", { { "factor", 1.0 } },     {  10, 100, 200 } },
    { "PnImageBrightness", { { "factor", 0.5 } },     {   5,  50, 100 } },
    { "PnImageBrightness", { { "factor", 1.5 } },     {  15, 150, 255 } },
    { "PnImageContrast",   { { "factor", 0.0 } },     { 128, 128, 128 } },
    { "PnImageContrast",   { { "factor", 0.5 } },     {  69, 114, 164 } },
    { "PnImageContrast",   { { "factor", 2.0 } },     {   0,  72, 255 } },
    { "PnImageSaturation", { { "amount", 0.0 } },     {  84,  84,  84 } },
    { "PnImageSaturation", { { "amount", 1.0 } },     {  10, 100, 200 } },
    { "PnImageSaturation", { { "amount", 2.0 } },     {   0, 116, 255 } },
    { "PnImagePosterize",  { { "levels", 2 } },       {   0,   0, 255 } },
    { "PnImagePosterize",  { { "levels", 4 } },       {   0,  85, 255 } },
    { "PnImageSolarize",   { { "threshold", 0 } },    { 245, 155,  55 } },
    { "PnImageSolarize",   { { "threshold", 100 } },  {  10, 155,  55 } },
    { "PnImageSolarize",   { { "threshold", 128 } },  {  10, 100,  55 } },
    { "PnImageGamma",      { { "gamma", 1.0 } },      {  10, 100, 200 } },
    { "PnImageGamma",      { { "gamma", 0.5 } },      {   0,  39, 157 } },
    { "PnImageLevels",     { { "black", 50 }, { "white", 150 } },
                                                      {   0, 128, 255 } },
    { "PnImageLevels",     { { "gamma", 0.5 } },      {   0,  39, 157 } },
    { "PnImageHueRotate",  { { "degrees", 0 } },      {  10, 100, 200 } },
    { "PnImageHueRotate",  { { "degrees", 120 } },    { 200,  10, 100 } },
    { "PnImageHueRotate",  { { "degrees", -120 } },   { 100, 200,  10 } },
    { "PnImageVibrance",   { { "amount", 0.0 } },     {  10, 100, 200 } },
    { "PnImageVibrance",   { { "amount", 1.0 } },     {   0,  95, 200 } },
    { "PnImageNoise",      { { "amount", 0.0 } },     {  10, 100, 200 } },

    { "PnImageBlend",      { { "opacity", 0.0 } },    {  10, 100, 200 } },
    { "PnImageBlend",      { { "opacity", 0.5 } },    { 105,  75, 150 } },
    { "PnImageBlend",      { { "opacity", 1.0 } },    { 200,  50, 100 } },
    { "PnImageMultiply",   { { "opacity", 1.0 } },    {   7,  19,  78 } },
    { "PnImageMultiply",   { { "opacity", 0.5 } },    {   9,  60, 139 } },
    { "PnImageMultiply",   { { "opacity", 0.0 } },    {  10, 100, 200 } },
    { "PnImageScreen",     { { "opacity", 1.0 } },    { 203, 131, 222 } },
    { "PnImageDifference", { { "opacity", 1.0 } },    { 190,  50, 100 } },
    { "PnImageDarken",     { { "opacity", 1.0 } },    {  10,  50, 100 } },
    { "PnImageLighten",    { { "opacity", 1.0 } },    { 200, 100, 200 } },
    { "PnImageAdd",        { { "opacity", 1.0 } },    { 210, 150, 255 } },
    { "PnImageOverlay",    { { "opacity", 1.0 } },    {  15,  39, 189 } },
    { "PnImageHardLight",  { { "opacity", 1.0 } },    { 150,  39, 156 } },
    { "PnImageSoftLight",  { { "opacity", 1.0 } },    {  15,  63, 191 } },
    { "PnImageColorDodge", { { "opacity", 1.0 } },    {  46, 124, 255 } },
    { "PnImageColorBurn",  { { "opacity", 1.0 } },    {   0,   0, 115 } },
    { "PnImageExclusion",  { { "opacity", 1.0 } },    { 195, 111, 144 } },
};

static void
test_colours (void)
{
    static const guchar first[]  = { 10, 100, 200 };
    static const guchar second[] = { 200, 50, 100 };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (colour_cases); i++)
    {
        const ColourCase *cc   = &colour_cases[i];
        PnNode           *node = new_filter (cc->type, cc->setting,
                                             G_N_ELEMENTS (cc->setting));
        GdkPixbuf        *a    = new_picture (1, 1, FALSE, 0);
        GdkPixbuf        *b    = new_picture (1, 1, FALSE, 0);
        PnMessage        *msg;
        GdkPixbuf        *out;
        gchar            *text;

        memcpy (pixel (a, 0, 0), first, 3);
        memcpy (pixel (b, 0, 0), second, 3);
        msg = run_node (node, a, b);
        out = get_picture (msg);

        if (out != NULL)
            text = g_strdup_printf ("is %d %d %d, not %d %d %d",
                                    cc->expected[0], cc->expected[1],
                                    cc->expected[2], pixel (out, 0, 0)[0],
                                    pixel (out, 0, 0)[1],
                                    pixel (out, 0, 0)[2]);
        else
            text = g_strdup ("sends an image");
        check (out != NULL
               && memcmp (pixel (out, 0, 0), cc->expected, 3) == 0,
               cc->type, text);

        g_free (text);
        g_clear_object (&msg);
        g_object_unref (b);
        g_object_unref (a);
        g_object_unref (node);
    }
}

typedef struct
{
    const gchar *type;
    Setting      setting[4];
    gint         width, height;
    guchar       source[9];
    gint         out_width, out_height;
    guchar       expected[9];
} GreyCase;

/* Small grey pictures, most of them with a single bright pixel. */
static const GreyCase grey_cases[] = {
    /* Edges and relief. */
    { "PnImageSharpen", { { NULL, 0 } },
      3, 3, { 0, 0, 0,  0, 10, 0,  0, 0, 0 },
      3, 3, { 0, 0, 0,  0, 50, 0,  0, 0, 0 } },
    { "PnImageEdgeEnhance", { { NULL, 0 } },
      3, 3, { 0, 0, 0,  0, 10, 0,  0, 0, 0 },
      3, 3, { 0, 0, 0,  0, 90, 0,  0, 0, 0 } },
    { "PnImageFindEdges", { { NULL, 0 } },
      3, 3, { 0, 0, 0,  0, 10, 0,  0, 0, 0 },
      3, 3, { 0, 0, 0,  0, 80, 0,  0, 0, 0 } },
    { "PnImageLaplacian", { { NULL, 0 } },
      3, 3, { 0, 0, 0,  0, 10, 0,  0, 0, 0 },
      3, 3, { 0, 10, 0,  10, 0, 10,  0, 10, 0 } },
    { "PnImageSobel", { { NULL, 0 } },
      3, 3, { 0, 0, 0,  0, 10, 0,  0, 0, 0 },
      3, 3, { 14, 20, 14,  20, 0, 20,  14, 20, 14 } },
    { "PnImagePrewitt", { { NULL, 0 } },
      3, 3, { 0, 0, 0,  0, 10, 0,  0, 0, 0 },
      3, 3, { 14, 10, 14,  10, 0, 10,  14, 10, 14 } },
    { "PnImageEmboss", { { NULL, 0 } },
      3, 3, { 0, 0, 0,  0, 10, 0,  0, 0, 0 },
      3, 3, { 148, 138, 128,  138, 138, 118,  128, 118, 108 } },

    /* Blurs. */
    { "PnImageBoxBlur", { { "radius", 1 } },
      3, 3, { 0, 0, 0,  0, 90, 0,  0, 0, 0 },
      3, 3, { 10, 10, 10,  10, 10, 10,  10, 10, 10 } },
    { "PnImageGaussianBlur", { { "radius", 0 } },
      3, 3, { 0, 0, 0,  0, 200, 0,  0, 0, 0 },
      3, 3, { 0, 0, 0,  0, 200, 0,  0, 0, 0 } },
    { "PnImageGaussianBlur", { { "radius", 1 } },
      3, 3, { 0, 0, 0,  0, 200, 0,  0, 0, 0 },
      3, 3, { 2, 17, 2,  17, 124, 17,  2, 17, 2 } },
    { "PnImageMotionBlur", { { "length", 1 } },
      3, 3, { 0, 0, 0,  0, 90, 0,  0, 0, 0 },
      3, 3, { 0, 0, 0,  0, 90, 0,  0, 0, 0 } },
    { "PnImageMotionBlur", { { "length", 3 } },
      3, 3, { 0, 0, 0,  0, 90, 0,  0, 0, 0 },
      3, 3, { 30, 0, 0,  0, 30, 0,  0, 0, 30 } },
    { "PnImageMedian", { { "radius", 1 } },
      3, 3, { 7, 7, 7,  7, 200, 7,  7, 7, 7 },
      3, 3, { 7, 7, 7,  7, 7, 7,  7, 7, 7 } },
    { "PnImageBilateral", { { "radius", 1 }, { "sigma", 1 } },
      3, 3, { 7, 7, 7,  7, 200, 7,  7, 7, 7 },
      3, 3, { 7, 7, 7,  7, 200, 7,  7, 7, 7 } },

    /* Stylize and tone. */
    { "PnImageOilPaint", { { "radius", 1 }, { "levels", 2 } },
      3, 3, { 7, 7, 7,  7, 200, 7,  7, 7, 7 },
      3, 3, { 7, 7, 7,  7, 7, 7,  7, 7, 7 } },
    { "PnImagePixelate", { { "block", 2 } },
      3, 3, { 0, 0, 0,  0, 90, 0,  0, 0, 60 },
      3, 3, { 22, 22, 0,  22, 22, 0,  0, 0, 60 } },
    { "PnImageVignette", { { "strength", 0 } },
      3, 3, { 1, 2, 3,  4, 5, 6,  7, 8, 9 },
      3, 3, { 1, 2, 3,  4, 5, 6,  7, 8, 9 } },
    { "PnImageVignette", { { "strength", 1 } },
      3, 3, { 100, 100, 100,  100, 100, 100,  100, 100, 100 },
      3, 3, { 56, 78, 56,  78, 100, 78,  56, 78, 56 } },
    { "PnImageCrosshatch", { { NULL, 0 } },
      3, 3, { 0, 0, 0,  0, 0, 0,  0, 0, 0 },
      3, 3, { 0, 255, 255,  255, 0, 255,  255, 255, 0 } },
    { "PnImageCrosshatch", { { NULL, 0 } },
      3, 1, { 170, 200, 255 },
      3, 1, { 255, 255, 255 } },
    { "PnImageDither", { { NULL, 0 } },
      3, 1, { 100, 100, 100 },
      3, 1, { 0, 255, 0 } },
    { "PnImageHistEqualize", { { NULL, 0 } },
      3, 1, { 50, 100, 200 },
      3, 1, { 0, 128, 255 } },

    /* Geometry. */
    { "PnImageFlipH", { { NULL, 0 } },
      3, 2, { 1, 2, 3,  4, 5, 6 },
      3, 2, { 3, 2, 1,  6, 5, 4 } },
    { "PnImageFlipV", { { NULL, 0 } },
      3, 2, { 1, 2, 3,  4, 5, 6 },
      3, 2, { 4, 5, 6,  1, 2, 3 } },
    { "PnImageRotate90", { { NULL, 0 } },
      3, 2, { 1, 2, 3,  4, 5, 6 },
      2, 3, { 4, 1,  5, 2,  6, 3 } },
    { "PnImageRotate180", { { NULL, 0 } },
      3, 2, { 1, 2, 3,  4, 5, 6 },
      3, 2, { 6, 5, 4,  3, 2, 1 } },
    { "PnImageRotate270", { { NULL, 0 } },
      3, 2, { 1, 2, 3,  4, 5, 6 },
      2, 3, { 3, 6,  2, 5,  1, 4 } },
    { "PnImageCrop", { { "x", 1 }, { "y", 1 }, { "width", 2 },
                       { "height", 1 } },
      3, 3, { 1, 2, 3,  4, 5, 6,  7, 8, 9 },
      2, 1, { 5, 6 } },
    { "PnImageCrop", { { "x", 2 }, { "y", 1 }, { "width", 50 },
                       { "height", 50 } },
      3, 3, { 1, 2, 3,  4, 5, 6,  7, 8, 9 },
      1, 2, { 6, 9 } },
    { "PnImageResize", { { "width", 3 }, { "height", 2 } },
      3, 2, { 1, 2, 3,  4, 5, 6 },
      3, 2, { 1, 2, 3,  4, 5, 6 } },
    { "PnImageResize", { { "width", 3 }, { "height", 3 } },
      1, 1, { 77 },
      3, 3, { 77, 77, 77,  77, 77, 77,  77, 77, 77 } },
};

static GdkPixbuf *
make_grey (gint width, gint height, const guchar *values)
{
    GdkPixbuf *out = new_picture (width, height, FALSE, 0);
    gint       x, y;

    for (y = 0; y < height; y++)
        for (x = 0; x < width; x++)
            memset (pixel (out, x, y), values[y * width + x], 3);
    return out;
}

/* The values of the first channel, for the message of a failed check. */
static gchar *
describe (GdkPixbuf *pixbuf)
{
    GString *text = g_string_new (NULL);
    gint     x, y;

    if (pixbuf == NULL)
        return g_string_free (g_string_new ("no image"), FALSE);
    for (y = 0; y < gdk_pixbuf_get_height (pixbuf); y++)
        for (x = 0; x < gdk_pixbuf_get_width (pixbuf); x++)
            g_string_append_printf (text, "%s%d",
                                    x > 0 ? " " : y > 0 ? " / " : "",
                                    pixel (pixbuf, x, y)[0]);
    return g_string_free (text, FALSE);
}

static void
test_greys (void)
{
    guint i;

    for (i = 0; i < G_N_ELEMENTS (grey_cases); i++)
    {
        const GreyCase *gc   = &grey_cases[i];
        PnNode         *node = new_filter (gc->type, gc->setting,
                                           G_N_ELEMENTS (gc->setting));
        GdkPixbuf      *src  = make_grey (gc->width, gc->height, gc->source);
        GdkPixbuf      *expected = make_grey (gc->out_width, gc->out_height,
                                              gc->expected);
        PnMessage      *msg  = run_node (node, src, NULL);
        gchar          *want = describe (expected);
        gchar          *got  = describe (get_picture (msg));
        gchar          *text = g_strdup_printf ("is %s, not %s", want, got);

        check (same_picture (get_picture (msg), expected, 3),
               gc->type, text);

        g_free (text);
        g_free (got);
        g_free (want);
        g_clear_object (&msg);
        g_object_unref (expected);
        g_object_unref (src);
        g_object_unref (node);
    }
}

/* The larger picture is the base, on whichever input it comes; the smaller
 * one covers its top left corner only. */
static void
test_blend_sizes (void)
{
    static const guchar large[] = { 100, 100, 100,  100, 100, 100 };
    static const guchar small[] = { 50, 60 };
    static const guchar mixed[] = { 50, 100, 100,  60, 100, 100 };
    GdkPixbuf *base     = make_grey (3, 2, large);
    GdkPixbuf *over     = make_grey (1, 2, small);
    GdkPixbuf *expected = make_grey (3, 2, mixed);
    PnNode    *node     = g_object_new (g_type_from_name ("PnImageDarken"),
                                        NULL);
    PnMessage *msg;

    msg = run_node (node, base, over);
    PN_CHECK (same_picture (get_picture (msg), expected, 3));
    g_clear_object (&msg);
    g_object_unref (node);

    node = g_object_new (g_type_from_name ("PnImageDarken"), NULL);
    msg  = run_node (node, over, base);
    PN_CHECK (same_picture (get_picture (msg), expected, 3));
    g_clear_object (&msg);
    g_object_unref (node);

    g_object_unref (expected);
    g_object_unref (over);
    g_object_unref (base);
}

int
main (int argc, char *argv[])
{
    PnNodeFactory *factory;
    guint          before, i;
    int            rc;

    pn_test_init (&argc, &argv, "pn-image-filters");

    factory = pn_node_factory_get_default ();
    before  = pn_node_factory_get_n_types (factory);
    pn_plugin_init (factory);
    n_filters = pn_node_factory_get_n_types (factory) - before;
    filters = g_new (GType, n_filters);
    for (i = 0; i < n_filters; i++)
        filters[i] = pn_node_factory_get_type_at (factory, before + i);

    pn_test_add ("registered",     test_registered);
    pn_test_add ("defaults",       test_defaults);
    pn_test_add ("limits",         test_limits);
    pn_test_add ("other_messages", test_other_messages);
    pn_test_add ("colours",        test_colours);
    pn_test_add ("greys",          test_greys);
    pn_test_add ("blend_sizes",    test_blend_sizes);
    rc = pn_test_run ();

    g_free (filters);
    return rc;
}
