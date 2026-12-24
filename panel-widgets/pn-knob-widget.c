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

/* ------------------------------------------------------------------ */
/*  PnKnobWidget — a rotary dial                                       */
/*                                                                     */
/*  The painter is a port of pn-knob-gui.c's paint_knob, restated with */
/*  plain GTK/cairo so a viewer never links a pipnode library.  The    */
/*  length and threshold of a drag are the worksheet's, so the knob    */
/*  feels the same in both places.                                     */
/* ------------------------------------------------------------------ */

#include "pn-knob-widget.h"

#include <math.h>

/* The dial is drawn at the radius it has on the node, and scaled. */
#define KNOB_RADIUS          13.0
#define KNOB_TRACK_GAP        2.0
#define KNOB_OUTER_RADIUS   (KNOB_RADIUS + KNOB_TRACK_GAP + 1.0)

/* 270 degrees, with the dead zone at the bottom. */
#define KNOB_SWEEP_START    (0.75 * G_PI)
#define KNOB_SWEEP_EXTENT   (1.5  * G_PI)

/* How far, in pixels, the pointer has to go to turn the knob through its
 * whole range, and how far before the knob starts to turn at all. */
#define KNOB_DRAG_LENGTH    150.0
#define KNOB_DRAG_THRESHOLD   3.0

/* Text size as a part of the widget's height, and how far it may shrink
 * to fit before it is ellipsized. */
#define KNOB_TEXT_SCALE      0.25
#define KNOB_TEXT_MIN_SHRINK 0.65

enum
{
    SIGNAL_TURN,
    N_SIGNALS
};

static guint signals[N_SIGNALS];

struct _PnKnobWidget
{
    GtkDrawingArea parent_instance;

    gdouble  fraction;
    gchar   *text;        /* never NULL */
    gboolean turning;
    gint     height;
    gboolean interactive;

    /* The mouse button is held on the dial since @press_y; @dragging once
     * the pointer went past the threshold. */
    gboolean pressed;
    gboolean dragging;
    gdouble  press_y;
};

G_DEFINE_TYPE (PnKnobWidget, pn_knob_widget, GTK_TYPE_DRAWING_AREA)

/* ------------------------------------------------------------------ */
/*  Painting                                                           */
/* ------------------------------------------------------------------ */

/** Paint the dial around the origin, with the pointer at @t in [0, 1]. */
static void
paint_dial (cairo_t *cr, double t)
{
    const double     r     = KNOB_RADIUS;
    const double     angle = KNOB_SWEEP_START + t * KNOB_SWEEP_EXTENT;
    cairo_pattern_t *grad;

    /* Sweep track, open at the dead zone. */
    cairo_set_line_width (cr, 2.0);
    cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, 0.35);
    cairo_new_sub_path (cr);
    cairo_arc (cr, 0.0, 0.0, r + KNOB_TRACK_GAP,
               KNOB_SWEEP_START, KNOB_SWEEP_START + KNOB_SWEEP_EXTENT);
    cairo_stroke (cr);

    /* Domed body, lit from the upper left. */
    grad = cairo_pattern_create_radial (-r * 0.30, -r * 0.30, r * 0.10,
                                        0.0, 0.0, r);
    cairo_pattern_add_color_stop_rgb (grad, 0.0, 1.00, 1.00, 1.00);
    cairo_pattern_add_color_stop_rgb (grad, 1.0, 0.78, 0.78, 0.80);
    cairo_set_source (cr, grad);
    cairo_arc (cr, 0.0, 0.0, r, 0.0, 2.0 * G_PI);
    cairo_fill (cr);
    cairo_pattern_destroy (grad);

    /* Rim. */
    cairo_set_source_rgba (cr, 0.0, 0.0, 0.0, 0.45);
    cairo_set_line_width (cr, 0.8);
    cairo_arc (cr, 0.0, 0.0, r - 0.4, 0.0, 2.0 * G_PI);
    cairo_stroke (cr);

    /* Pointer. */
    cairo_set_source_rgb (cr, 0.16, 0.18, 0.20);
    cairo_set_line_width (cr, 2.4);
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to (cr, cos (angle) * r * 0.30, sin (angle) * r * 0.30);
    cairo_line_to (cr, cos (angle) * (r - 3.0), sin (angle) * (r - 3.0));
    cairo_stroke (cr);
}

/** Paint the value on a dark plate along the bottom of the dial, where the
 *  dead zone is, so the pointer stays in sight. */
static void
paint_text (PnKnobWidget *self, cairo_t *cr, double w, double h)
{
    PangoLayout          *layout = gtk_widget_create_pango_layout (
                                           GTK_WIDGET (self), self->text);
    PangoFontDescription *desc   = pango_font_description_from_string (
                                           "Sans Bold");
    const double          room   = w - 4.0;
    double                size   = h * KNOB_TEXT_SCALE;
    double                r;
    double                y;
    int                   tw, th;

    pango_font_description_set_absolute_size (desc, size * PANGO_SCALE);
    pango_layout_set_font_description (layout, desc);
    pango_layout_get_pixel_size (layout, &tw, &th);

    if (tw > room)
    {
        size *= MAX (KNOB_TEXT_MIN_SHRINK, room / tw);
        pango_font_description_set_absolute_size (desc, size * PANGO_SCALE);
        pango_layout_set_font_description (layout, desc);
    }

    pango_layout_set_width (layout, (int) (room * PANGO_SCALE));
    pango_layout_set_alignment (layout, PANGO_ALIGN_CENTER);
    pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
    pango_layout_get_pixel_size (layout, NULL, &th);

    y = h - th;
    r = MIN (4.0, th * 0.5);

    cairo_new_sub_path (cr);
    cairo_arc (cr, w - r, y + r, r, -G_PI_2, 0.0);
    cairo_arc (cr, w - r, h - r, r, 0.0,     G_PI_2);
    cairo_arc (cr, r,     h - r, r, G_PI_2,  G_PI);
    cairo_arc (cr, r,     y + r, r, G_PI,    3.0 * G_PI_2);
    cairo_close_path (cr);
    cairo_set_source_rgb (cr, 0.13, 0.14, 0.17);
    cairo_fill (cr);

    cairo_set_source_rgb (cr, 1.0, 1.0, 1.0);
    cairo_move_to (cr, 2.0, y);
    pango_cairo_show_layout (cr, layout);

    pango_font_description_free (desc);
    g_object_unref (layout);
}

static gboolean
pn_knob_widget_draw (GtkWidget *widget, cairo_t *cr)
{
    PnKnobWidget *self  = PN_KNOB_WIDGET (widget);
    const double  w     = gtk_widget_get_allocated_width  (widget);
    const double  h     = gtk_widget_get_allocated_height (widget);
    const double  scale = MIN (w, h) * 0.5 / KNOB_OUTER_RADIUS;

    cairo_save (cr);
    cairo_translate (cr, w * 0.5, h * 0.5);
    cairo_scale (cr, scale, scale);
    paint_dial (cr, self->fraction);
    cairo_restore (cr);

    if (self->turning && self->text[0] != '\0')
        paint_text (self, cr, w, h);

    return FALSE;
}

/* ------------------------------------------------------------------ */
/*  Interaction                                                        */
/* ------------------------------------------------------------------ */

static void
emit_turn (PnKnobWidget *self, const gchar *gesture, gdouble amount)
{
    g_signal_emit (self, signals[SIGNAL_TURN], 0, gesture, amount);
}

/* The hand is off the dial. */
static void
let_go (PnKnobWidget *self)
{
    gboolean dragging = self->dragging;

    self->pressed  = FALSE;
    self->dragging = FALSE;

    if (dragging)
        emit_turn (self, "drag-end", 0.0);
}

/* Buttons other than the primary one propagate, for the menu of the
 * window. */
static gboolean
pn_knob_widget_button_press (GtkWidget *widget, GdkEventButton *event)
{
    PnKnobWidget *self = PN_KNOB_WIDGET (widget);

    if (!self->interactive || event->button != GDK_BUTTON_PRIMARY)
        return GDK_EVENT_PROPAGATE;

    if (event->type == GDK_BUTTON_PRESS)
    {
        let_go (self);
        self->pressed = TRUE;
        self->press_y = event->y;
    }
    return GDK_EVENT_STOP;
}

static gboolean
pn_knob_widget_button_release (GtkWidget *widget, GdkEventButton *event)
{
    PnKnobWidget *self = PN_KNOB_WIDGET (widget);

    if (!self->interactive || event->button != GDK_BUTTON_PRIMARY)
        return GDK_EVENT_PROPAGATE;

    let_go (self);
    return GDK_EVENT_STOP;
}

static gboolean
pn_knob_widget_motion_notify (GtkWidget *widget, GdkEventMotion *event)
{
    PnKnobWidget *self = PN_KNOB_WIDGET (widget);

    if (!self->pressed)
        return GDK_EVENT_PROPAGATE;

    /* The release went elsewhere. */
    if ((event->state & GDK_BUTTON1_MASK) == 0)
    {
        let_go (self);
        return GDK_EVENT_STOP;
    }

    if (!self->dragging)
    {
        if (ABS (event->y - self->press_y) < KNOB_DRAG_THRESHOLD)
            return GDK_EVENT_STOP;

        /* Measured from here, so that the knob does not jump. */
        self->dragging = TRUE;
        self->press_y  = event->y;
        emit_turn (self, "drag-begin", 0.0);
        return GDK_EVENT_STOP;
    }

    emit_turn (self, "drag", (self->press_y - event->y) / KNOB_DRAG_LENGTH);
    return GDK_EVENT_STOP;
}

static gboolean
pn_knob_widget_scroll (GtkWidget *widget, GdkEventScroll *event)
{
    PnKnobWidget *self = PN_KNOB_WIDGET (widget);
    gdouble       dy   = 0.0;

    if (!self->interactive)
        return GDK_EVENT_PROPAGATE;

    if (event->direction == GDK_SCROLL_SMOOTH)
        dy = event->delta_y;
    else if (event->direction == GDK_SCROLL_UP)
        dy = -1.0;
    else if (event->direction == GDK_SCROLL_DOWN)
        dy = 1.0;

    if (dy != 0.0)
        emit_turn (self, "scroll", dy);
    return GDK_EVENT_STOP;
}

static void
pn_knob_widget_unmap (GtkWidget *widget)
{
    let_go (PN_KNOB_WIDGET (widget));

    GTK_WIDGET_CLASS (pn_knob_widget_parent_class)->unmap (widget);
}

/* ------------------------------------------------------------------ */
/*  GtkWidget size vfuncs                                              */
/* ------------------------------------------------------------------ */

static void
pn_knob_widget_get_preferred_size (GtkWidget *widget,
                                   gint      *minimum,
                                   gint      *natural)
{
    *minimum = *natural = PN_KNOB_WIDGET (widget)->height;
}

/* ------------------------------------------------------------------ */
/*  GObject lifecycle                                                  */
/* ------------------------------------------------------------------ */

static void
pn_knob_widget_finalize (GObject *object)
{
    g_free (PN_KNOB_WIDGET (object)->text);

    G_OBJECT_CLASS (pn_knob_widget_parent_class)->finalize (object);
}

static void
pn_knob_widget_class_init (PnKnobWidgetClass *klass)
{
    GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

    G_OBJECT_CLASS (klass)->finalize = pn_knob_widget_finalize;

    widget_class->draw                 = pn_knob_widget_draw;
    widget_class->button_press_event   = pn_knob_widget_button_press;
    widget_class->button_release_event = pn_knob_widget_button_release;
    widget_class->motion_notify_event  = pn_knob_widget_motion_notify;
    widget_class->scroll_event         = pn_knob_widget_scroll;
    widget_class->unmap                = pn_knob_widget_unmap;
    widget_class->get_preferred_width  = pn_knob_widget_get_preferred_size;
    widget_class->get_preferred_height = pn_knob_widget_get_preferred_size;

    signals[SIGNAL_TURN] =
            g_signal_new ("turn",
                          G_TYPE_FROM_CLASS (klass),
                          G_SIGNAL_RUN_LAST,
                          0, NULL, NULL, NULL,
                          G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_DOUBLE);
}

static void
pn_knob_widget_init (PnKnobWidget *self)
{
    self->text   = g_strdup ("");
    self->height = 24;

    /* Windowless until interactive, so that clicks fall through to the
     * parent (the layout editor's drag handle). */
    gtk_widget_set_has_window (GTK_WIDGET (self), FALSE);
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

GtkWidget *
pn_knob_widget_new (void)
{
    return g_object_new (PN_TYPE_KNOB_WIDGET, NULL);
}

void
pn_knob_widget_set_fraction (PnKnobWidget *self, gdouble fraction)
{
    g_return_if_fail (PN_IS_KNOB_WIDGET (self));

    fraction = CLAMP (fraction, 0.0, 1.0);
    if (fraction == self->fraction)
        return;

    self->fraction = fraction;
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
pn_knob_widget_set_text (PnKnobWidget *self, const gchar *text)
{
    g_return_if_fail (PN_IS_KNOB_WIDGET (self));

    if (text == NULL)
        text = "";
    if (g_str_equal (text, self->text))
        return;

    g_free (self->text);
    self->text = g_strdup (text);

    if (self->interactive)
        gtk_widget_set_tooltip_text (GTK_WIDGET (self), self->text);
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
pn_knob_widget_set_turning (PnKnobWidget *self, gboolean turning)
{
    g_return_if_fail (PN_IS_KNOB_WIDGET (self));

    turning = !!turning;
    if (turning == self->turning)
        return;

    self->turning = turning;
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
pn_knob_widget_set_height (PnKnobWidget *self, gint height)
{
    g_return_if_fail (PN_IS_KNOB_WIDGET (self));

    height = MAX (height, 8);
    if (height == self->height)
        return;

    self->height = height;
    gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
pn_knob_widget_set_interactive (PnKnobWidget *self, gboolean interactive)
{
    GtkWidget *widget;

    g_return_if_fail (PN_IS_KNOB_WIDGET (self));

    interactive = !!interactive;
    if (interactive == self->interactive)
        return;

    widget = GTK_WIDGET (self);
    self->interactive = interactive;

    /* Input needs a window of its own, which can only be chosen before
     * the widget is realized. */
    if (!gtk_widget_get_realized (widget))
        gtk_widget_set_has_window (widget, interactive);

    if (interactive)
        gtk_widget_add_events (widget, GDK_BUTTON_PRESS_MASK
                                       | GDK_BUTTON_RELEASE_MASK
                                       | GDK_BUTTON1_MOTION_MASK
                                       | GDK_SCROLL_MASK
                                       | GDK_SMOOTH_SCROLL_MASK);

    gtk_widget_set_tooltip_text (widget,
                                 interactive && self->text[0] != '\0'
                                 ? self->text : NULL);
}
