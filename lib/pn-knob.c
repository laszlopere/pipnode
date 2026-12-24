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
/*  PnKnob — logic tier (headless core).                               */
/*                                                                     */
/*  This file holds the GTK-free half of the Knob node: the GType, its  */
/*  range + value properties, the wheel-rotation emit, the input, the  */
/*  startup-announce one-shot, get_size, the knob hit-test and the     */
/*  read seam                                                          */
/*  the GUI tier paints from.  The cairo dial drawing lives in the      */
/*  companion gui-tier file pn-knob-gui.c, which installs the paint      */
/*  vfunc slots onto this class at editor startup (see                  */
/*  pn_knob_gui_install).  The headless runtime registers and runs this */
/*  node without ever pulling GTK.                                      */
/* ------------------------------------------------------------------ */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pn-knob.h"
#include "pn-message.h"

#include <json-glib/json-glib.h>
#include <math.h>

/* fa-dot-circle U+F192 -- a ringed disc that reads as a rotary knob,
 * pinned across the palette / inspector / icon panel (the dial widget
 * in the header is the live position indicator, so the side glyph
 * stays put). */
#define PN_KNOB_ICON  "\xef\x86\x92"

/* ------------------------------------------------------------------ */
/*  Geometry                                                           */
/*                                                                     */
/*  The knob decoration sits on the right edge of the node header,    */
/*  mirroring PnSwitch's right-decoration approach so the standard     */
/*  Node-RED header (icon panel + centred label) stays untouched and  */
/*  the output port keeps its usual position on the right.            */
/*                                                                     */
/*  The node's intrinsic size and the knob hit-test geometry live      */
/*  here (both GTK-free); the cairo painter, the pointer sweep angles   */
/*  and the reserved label margin live with the painter in the gui     */
/*  companion pn-knob-gui.c.                                            */
/* ------------------------------------------------------------------ */

#define PN_KNOB_NODE_WIDTH      170.0
#define PN_KNOB_NODE_HEIGHT      40.0

#define PN_KNOB_RIGHT_PAD        12.0
#define PN_KNOB_RADIUS           13.0

/* Wheel detents required to drive the knob across the whole range while
 * no "step" is set.  One scroll notch then moves the value by
 * (max-min)/TICKS. */
#define PN_KNOB_SCROLL_TICKS     24.0

#define PN_KNOB_DEFAULT_MIN       0.0
#define PN_KNOB_DEFAULT_MAX       1.0
#define PN_KNOB_DEFAULT_STEP      0.0

/* A position this close to a grid point, in steps, is on it. */
#define PN_KNOB_GRID_EPSILON      1e-9

/* How long after the last turn by hand the knob still counts as being
 * turned.  Long enough for a device to report the positions it was sent
 * on the way. */
#define PN_KNOB_TURNING_MS        1000

/* Most decimals the value is shown with. */
#define PN_KNOB_MAX_DECIMALS      9

struct _PnKnob
{
    PnNode parent_instance;

    /* Range bounds and the current value.  @value is always kept
     * clamped into [min, max] (whichever bound is lower / higher, so
     * an inverted range still behaves).  The knob's visual angle is
     * derived from these on every paint. */
    gdouble min_value;
    gdouble max_value;
    gdouble value;

    /* What one wheel notch moves the value by; 0: a fixed fraction of
     * the range. */
    gdouble step;

    /* Part of a notch turned but not yet acted on, as a touchpad scrolls
     * in fractions.  Only used while @step is set. */
    gdouble scroll_rest;

    /* Shown after the value; never NULL. */
    gchar  *unit;

    /* A drag of the dial, and the value it started from. */
    gboolean dragging;
    gdouble  drag_from;

    /* Timeout that ends the turning by hand; 0 when not running. */
    guint    turning_id;

    /* The last number that came in while the knob was turned by hand. */
    gboolean has_held;
    gdouble  held_value;

    /* Main-loop source id of the one-shot "announce my initial value"
     * idle scheduled in constructed(); 0 once it has fired or been
     * cancelled.  Tracked so dispose() can pull it if the node dies
     * before the idle runs. */
    guint   startup_emit_id;
};

G_DEFINE_TYPE (PnKnob, pn_knob, PN_TYPE_NODE)

enum {
    PROP_0,
    PROP_MIN,
    PROP_MAX,
    PROP_VALUE,
    PROP_STEP,
    PROP_UNIT,
    N_PROPS,
};

static GParamSpec *props[N_PROPS];

/* ------------------------------------------------------------------ */
/*  Value helpers                                                       */
/* ------------------------------------------------------------------ */

/** Clamp @v into the closed interval spanned by the knob's bounds,
 *  tolerating an inverted range (max < min) by ordering the limits. */
static gdouble
clamp_to_range (PnKnob *self, gdouble v)
{
    gdouble lo = MIN (self->min_value, self->max_value);
    gdouble hi = MAX (self->min_value, self->max_value);

    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/** Normalised knob position in [0, 1]: 0 at @min_value, 1 at
 *  @max_value.  Collapses to 0 when the range has zero width so the
 *  pointer parks at the minimum rather than dividing by zero. */
static gdouble
value_fraction (PnKnob *self)
{
    gdouble range = self->max_value - self->min_value;
    gdouble t;

    if (range == 0.0)
        return 0.0;

    t = (self->value - self->min_value) / range;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return t;
}

/** The @k-th grid point, counted from min toward higher values. */
static gdouble
grid_point (PnKnob *self, gdouble k)
{
    const gdouble v = self->min_value + k * self->step;
    gchar         buf[G_ASCII_DTOSTR_BUF_SIZE];

    if (fabs (v) < self->step * PN_KNOB_GRID_EPSILON)
        return 0.0;

    /* 0.3, not 0.30000000000000004. */
    g_ascii_formatd (buf, sizeof buf, "%.12g", v);
    return g_ascii_strtod (buf, NULL);
}

/** The position @notches (whole; positive: toward max) away from the
 *  current one on the grid of min plus a whole number of steps.  The
 *  first notch from a position off the grid goes to the next grid point
 *  in that direction.  Not clamped into the range. */
static gdouble
grid_position (PnKnob *self, gdouble notches)
{
    const gdouble k = (self->value - self->min_value) / self->step;
    gdouble       next;

    if (self->max_value < self->min_value)
        notches = -notches;

    if (notches > 0.0)
        next = floor (k + PN_KNOB_GRID_EPSILON) + notches;
    else
        next = ceil (k - PN_KNOB_GRID_EPSILON) + notches;

    return grid_point (self, next);
}

/** How many decimals it takes to write @v. */
static gint
decimals_of (gdouble v)
{
    gint d;

    for (d = 0; d < PN_KNOB_MAX_DECIMALS; d++)
    {
        if (fabs (v - rint (v)) < 1e-6)
            break;
        v *= 10.0;
    }
    return d;
}

/* ------------------------------------------------------------------ */
/*  Message emission                                                    */
/* ------------------------------------------------------------------ */

static void
emit_value_message (PnKnob *self)
{
    PnNode    *node = PN_NODE (self);
    PnMessage *msg  = pn_message_new (node, NULL);

    pn_message_set_double (msg, "value", self->value);

    /* Light the processing glow for the emission.  As a manual source the
     * knob mostly emits when the user turns it (and once on the startup
     * announce), outside the receive and auto-trigger seams that bracket
     * every other node, so without this it would stay dark while its
     * downstream nodes light up.  The emit is synchronous and brief;
     * the minimum-visible linger keeps the blip perceptible. */
    pn_node_processing_begin (node);
    pn_node_emit_message (node, msg);
    pn_node_processing_end (node);

    g_object_unref (msg);
}

/* ------------------------------------------------------------------ */
/*  GUI read seam                                                       */
/*                                                                     */
/*  The cairo painter lives in the gui tier (pn-knob-gui.c) and cannot  */
/*  see this file's private instance struct, so it reads the knob's     */
/*  normalised pointer position through this GTK-free accessor.         */
/* ------------------------------------------------------------------ */

gdouble
pn_knob_get_value_fraction (PnKnob *self)
{
    g_return_val_if_fail (PN_IS_KNOB (self), 0.0);
    return value_fraction (self);
}

gboolean
pn_knob_is_turning (PnKnob *self)
{
    g_return_val_if_fail (PN_IS_KNOB (self), FALSE);
    return self->dragging || self->turning_id != 0;
}

gchar *
pn_knob_dup_value_text (PnKnob *self)
{
    const gchar *space;

    g_return_val_if_fail (PN_IS_KNOB (self), NULL);

    space = self->unit[0] != '\0' ? " " : "";

    if (self->step > 0.0)
        return g_strdup_printf ("%.*f%s%s",
                                MAX (decimals_of (self->step),
                                     decimals_of (self->min_value)),
                                self->value, space, self->unit);

    return g_strdup_printf ("%g%s%s", self->value, space, self->unit);
}

/* ------------------------------------------------------------------ */
/*  Size vfunc                                                          */
/* ------------------------------------------------------------------ */

static void
pn_knob_get_size (PnNode *node, double *out_w, double *out_h)
{
    (void) node;
    if (out_w != NULL) *out_w = PN_KNOB_NODE_WIDTH;
    if (out_h != NULL) *out_h = PN_KNOB_NODE_HEIGHT;
}

/* ------------------------------------------------------------------ */
/*  Hit-test / wheel rotation                                          */
/* ------------------------------------------------------------------ */

gboolean
pn_knob_hit_knob (
        PnKnob *self,
        double  px,
        double  py)
{
    PnNode        *node;
    const PnPoint *pos;
    double         w;
    double         h;
    double         cx;
    double         cy;
    double         dx;
    double         dy;
    double         rr;

    g_return_val_if_fail (PN_IS_KNOB (self), FALSE);

    node = PN_NODE (self);
    pos  = pn_node_get_position (node);
    pn_node_get_size (node, &w, &h);

    cx = pos->x + w - PN_KNOB_RIGHT_PAD - PN_KNOB_RADIUS;
    cy = pos->y + pn_node_get_header_height (node) * 0.5;

    dx = px - cx;
    dy = py - cy;
    rr = PN_KNOB_RADIUS + 2.0;   /* slight slack for comfortable aim */

    return (dx * dx + dy * dy) <= rr * rr;
}

/* Store an already-clamped value and refresh the dial.  Shared by the
 * silent setter and the two emitting operations; emitting is left to
 * the caller. */
static void
apply_value (PnKnob *self, gdouble clamped)
{
    self->value = clamped;
    pn_node_request_repaint (PN_NODE (self));
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_VALUE]);
}

/* Turns the knob to a value that came in, and sends it on.  Where the
 * knob stands already nothing is sent: that is what ends the round when
 * the knob and the device it sets, which reports back, are wired in a
 * ring. */
static void
follow_value (PnKnob *self, gdouble value)
{
    value = clamp_to_range (self, value);
    if (value == self->value)
        return;

    /* Before the emit, so that an answer coming back during it finds the
     * knob in its new position. */
    apply_value (self, value);
    emit_value_message (self);
}

static gboolean
on_turning_over (gpointer data)
{
    PnKnob  *self     = PN_KNOB (data);
    gboolean has_held = self->has_held;

    self->turning_id = 0;
    self->has_held   = FALSE;
    pn_node_request_repaint (PN_NODE (self));

    if (has_held)
        follow_value (self, self->held_value);

    return G_SOURCE_REMOVE;
}

/* (Re)starts the time the knob counts as being turned after the hand has
 * moved it or let it go. */
static void
restart_turning (PnKnob *self)
{
    if (self->turning_id != 0)
        g_source_remove (self->turning_id);
    self->turning_id = 0;

    if (!self->dragging)
        self->turning_id = g_timeout_add (PN_KNOB_TURNING_MS,
                                          on_turning_over, self);
}

/* The user's hand moves the knob to @value, already clamped. */
static void
turn_by_hand (PnKnob *self, gdouble value)
{
    /* First, as the answer may come during the emit. */
    restart_turning (self);

    /* What came in before is about an earlier position. */
    self->has_held = FALSE;

    apply_value (self, value);
    emit_value_message (self);
}

void
pn_knob_scroll (
        PnKnob *self,
        double  dy)
{
    gdouble range;
    gdouble next;

    g_return_if_fail (PN_IS_KNOB (self));

    range = self->max_value - self->min_value;
    if (range == 0.0)
        return;   /* zero-width range: nothing to rotate through */

    /* Wheel up (dy < 0) turns the knob toward max. */
    if (self->step > 0.0)
    {
        gdouble notches;

        /* Turning back starts anew. */
        if (self->scroll_rest * dy > 0.0)
            self->scroll_rest = 0.0;

        self->scroll_rest -= dy;
        notches = trunc (self->scroll_rest);
        if (notches == 0.0)
            return;
        self->scroll_rest -= notches;

        next = clamp_to_range (self, grid_position (self, notches));
    }
    else
        next = clamp_to_range (self, self->value
                                     - dy * range / PN_KNOB_SCROLL_TICKS);

    if (next == self->value)
        return;   /* already parked at the end stop */

    turn_by_hand (self, next);
}

void
pn_knob_drag_begin (PnKnob *self)
{
    g_return_if_fail (PN_IS_KNOB (self));

    self->dragging  = TRUE;
    self->drag_from = self->value;
    restart_turning (self);
    pn_node_request_repaint (PN_NODE (self));
}

void
pn_knob_drag (
        PnKnob *self,
        double  travel)
{
    gdouble wanted;
    gdouble next;

    g_return_if_fail (PN_IS_KNOB (self));

    if (!self->dragging)
        return;

    wanted = self->drag_from + travel * (self->max_value - self->min_value);
    next   = clamp_to_range (self, wanted);

    /* The nearest grid point; the ends of the range stay in reach when
     * they are off the grid. */
    if (self->step > 0.0 && next == wanted)
        next = clamp_to_range (self, grid_point (self,
                       rint ((next - self->min_value) / self->step)));

    if (next == self->value)
        return;

    turn_by_hand (self, next);
}

void
pn_knob_drag_end (PnKnob *self)
{
    g_return_if_fail (PN_IS_KNOB (self));

    if (!self->dragging)
        return;

    self->dragging = FALSE;
    restart_turning (self);
}

void
pn_knob_turn_to (
        PnKnob  *self,
        gdouble  value)
{
    gdouble clamped;

    g_return_if_fail (PN_IS_KNOB (self));

    clamped = clamp_to_range (self, value);
    if (clamped != self->value)
        apply_value (self, clamped);

    /* Unlike the wheel, emit even when the value did not move: one
     * call is one message, so a caller can always wait for it. */
    emit_value_message (self);
}

/* A number on the input turns the knob and is sent on.
 *
 * While the user turns the knob it waits, and only the last one counts:
 * a device wired in a ring with the knob reports the positions on the
 * way one after the other, late, and following them would send each of
 * them to the device again, round and round. */
static void
pn_knob_receive (
        PnNode    *node,
        PnMessage *message)
{
    PnKnob *self = PN_KNOB (node);
    gdouble value;

    if (!pn_message_get_number (message, "value", &value) || !isfinite (value))
        return;

    if (pn_knob_is_turning (self))
    {
        self->has_held   = TRUE;
        self->held_value = value;
        return;
    }

    follow_value (self, value);
}

/* ------------------------------------------------------------------ */
/*  Property plumbing                                                   */
/* ------------------------------------------------------------------ */

static void
pn_knob_get_property (
        GObject    *object,
        guint       prop_id,
        GValue     *value,
        GParamSpec *pspec)
{
    PnKnob *self = PN_KNOB (object);

    switch (prop_id)
    {
    case PROP_MIN:
        g_value_set_double (value, self->min_value);
        break;
    case PROP_MAX:
        g_value_set_double (value, self->max_value);
        break;
    case PROP_VALUE:
        g_value_set_double (value, self->value);
        break;
    case PROP_STEP:
        g_value_set_double (value, self->step);
        break;
    case PROP_UNIT:
        g_value_set_string (value, self->unit);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
pn_knob_set_property (
        GObject      *object,
        guint         prop_id,
        const GValue *value,
        GParamSpec   *pspec)
{
    PnKnob *self = PN_KNOB (object);

    switch (prop_id)
    {
    case PROP_MIN:
        {
            gdouble v = g_value_get_double (value);
            if (self->min_value != v)
            {
                gdouble clamped;
                self->min_value = v;
                /* Re-clamp the value into the new range; notify only
                 * if it actually shifted. */
                clamped = clamp_to_range (self, self->value);
                if (clamped != self->value)
                {
                    self->value = clamped;
                    g_object_notify_by_pspec (object, props[PROP_VALUE]);
                }
                pn_node_request_repaint (PN_NODE (self));
                g_object_notify_by_pspec (object, props[PROP_MIN]);
            }
        }
        break;
    case PROP_MAX:
        {
            gdouble v = g_value_get_double (value);
            if (self->max_value != v)
            {
                gdouble clamped;
                self->max_value = v;
                clamped = clamp_to_range (self, self->value);
                if (clamped != self->value)
                {
                    self->value = clamped;
                    g_object_notify_by_pspec (object, props[PROP_VALUE]);
                }
                pn_node_request_repaint (PN_NODE (self));
                g_object_notify_by_pspec (object, props[PROP_MAX]);
            }
        }
        break;
    case PROP_VALUE:
        pn_knob_set_value (self, g_value_get_double (value));
        break;
    case PROP_STEP:
        {
            gdouble v = g_value_get_double (value);
            if (self->step != v)
            {
                self->step        = v;
                self->scroll_rest = 0.0;
                /* It decides the decimals of the value's text. */
                pn_node_request_repaint (PN_NODE (self));
                g_object_notify_by_pspec (object, props[PROP_STEP]);
            }
        }
        break;
    case PROP_UNIT:
        {
            const gchar *v = g_value_get_string (value);
            if (v == NULL)
                v = "";
            if (g_strcmp0 (self->unit, v) != 0)
            {
                g_free (self->unit);
                self->unit = g_strdup (v);
                pn_node_request_repaint (PN_NODE (self));
                g_object_notify_by_pspec (object, props[PROP_UNIT]);
            }
        }
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

/* ------------------------------------------------------------------ */
/*  Startup announce                                                    */
/*                                                                      */
/*  A knob is a manual source: otherwise it only sends a message when  */
/*  the user or a message on its input turns it.  Without a one-shot   */
/*  announce a                                                         */
/*  freshly-loaded (or freshly-dropped) knob would leave every          */
/*  downstream node ignorant of its position until the first manual     */
/*  turn -- exactly the gap the periodic data sources avoid by firing   */
/*  once shortly after the worksheet loads.  The knob wants the same    */
/*  "report on startup" behaviour but, unlike a PnAutoTrigger data      */
/*  collector, it must fire only once and never on a recurring timer.   */
/* ------------------------------------------------------------------ */

static gboolean
emit_startup_value (gpointer data)
{
    PnKnob *self = PN_KNOB (data);

    self->startup_emit_id = 0;
    emit_value_message (self);

    return G_SOURCE_REMOVE;
}

/* ------------------------------------------------------------------ */
/*  GObject lifecycle                                                   */
/* ------------------------------------------------------------------ */

static void
pn_knob_constructed (GObject *object)
{
    PnKnob *self = PN_KNOB (object);

    G_OBJECT_CLASS (pn_knob_parent_class)->constructed (object);

    /* Defer the announce to a main-loop idle rather than emitting here:
     * at construction time the load path has built this node but not yet
     * attached its output wires (node_from_json creates every node first,
     * applies their properties, and only then connects the wires), so an
     * emit now would reach nobody.  By the time the idle runs the load
     * call has returned to the main loop, the graph is fully wired, and
     * self->value holds the position restored from the file.  The idle
     * holds no reference on @self; dispose() pulls it if the node dies
     * first. */
    self->startup_emit_id = g_idle_add (emit_startup_value, self);
}

static void
pn_knob_dispose (GObject *object)
{
    PnKnob *self = PN_KNOB (object);

    if (self->startup_emit_id != 0)
    {
        g_source_remove (self->startup_emit_id);
        self->startup_emit_id = 0;
    }

    if (self->turning_id != 0)
    {
        g_source_remove (self->turning_id);
        self->turning_id = 0;
    }

    G_OBJECT_CLASS (pn_knob_parent_class)->dispose (object);
}

static void
pn_knob_finalize (GObject *object)
{
    g_free (PN_KNOB (object)->unit);

    G_OBJECT_CLASS (pn_knob_parent_class)->finalize (object);
}

static void
pn_knob_class_init (PnKnobClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS (klass);
    PnNodeClass  *node_class   = PN_NODE_CLASS (klass);

    object_class->get_property = pn_knob_get_property;
    object_class->set_property = pn_knob_set_property;
    object_class->constructed  = pn_knob_constructed;
    object_class->dispose      = pn_knob_dispose;
    object_class->finalize     = pn_knob_finalize;

    /* Logic + intrinsic geometry stay in the core class.  The cairo
     * dial decoration (paint_header_overlay) and its reserved label
     * margin (paint_right_decoration_width) are installed by the gui
     * tier — see pn_knob_gui_install() in pn-knob-gui.c. */
    node_class->get_size = pn_knob_get_size;
    node_class->receive  = pn_knob_receive;

    node_class->palette_icon = PN_KNOB_ICON;
    node_class->class_name   = "Knob";
    node_class->icon         = PN_KNOB_ICON;
    node_class->color        = (PnColor){ 0.50, 0.45, 0.72, 1.0 };
    node_class->category     = "Sources";
    node_class->has_input    = TRUE;
    node_class->has_output   = TRUE;

    props[PROP_MIN] = g_param_spec_double (
            "min", "Min",
            "Value emitted when the knob is turned fully left.",
            -G_MAXDOUBLE, G_MAXDOUBLE,
            PN_KNOB_DEFAULT_MIN,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_MAX] = g_param_spec_double (
            "max", "Max",
            "Value emitted when the knob is turned fully right.",
            -G_MAXDOUBLE, G_MAXDOUBLE,
            PN_KNOB_DEFAULT_MAX,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_VALUE] = g_param_spec_double (
            "value", "Value",
            "Current knob position, in [min, max].  Writing this turns "
            "the dial without emitting; spin the mouse wheel over the "
            "knob or drag it up or down to turn it and emit.",
            -G_MAXDOUBLE, G_MAXDOUBLE,
            PN_KNOB_DEFAULT_MIN,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_STEP] = g_param_spec_double (
            "step", "Step",
            "How far one notch of the mouse wheel moves the value.  Every "
            "turn lands on min plus a whole number of steps, or on the end "
            "of the range.  0: a notch is 1/24 of the range.",
            0.0, G_MAXDOUBLE,
            PN_KNOB_DEFAULT_STEP,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_UNIT] = g_param_spec_string (
            "unit", "Unit",
            "Shown after the value (\"°C\", \"%\") while the knob is "
            "turned and in its tooltip.  Not part of the message.",
            "",
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    g_object_class_install_properties (object_class, N_PROPS, props);
}

static void
pn_knob_init (PnKnob *self)
{
    PnNode *node = PN_NODE (self);

    self->min_value = PN_KNOB_DEFAULT_MIN;
    self->max_value = PN_KNOB_DEFAULT_MAX;
    self->value     = PN_KNOB_DEFAULT_MIN;
    self->step      = PN_KNOB_DEFAULT_STEP;
    self->unit      = g_strdup ("");
    self->startup_emit_id = 0;

    pn_node_set_class_name (node, "Knob");
    pn_node_set_icon       (node, PN_KNOB_ICON);
    pn_node_set_has_input  (node, TRUE);
    pn_node_set_has_output (node, TRUE);

    {
        PnColor indigo = { 0.50, 0.45, 0.72, 1.0 };
        pn_node_set_color (node, &indigo);
    }
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

PnKnob *
pn_knob_new (void)
{
    return g_object_new (PN_TYPE_KNOB, NULL);
}

gdouble
pn_knob_get_value (PnKnob *self)
{
    g_return_val_if_fail (PN_IS_KNOB (self), 0.0);
    return self->value;
}

void
pn_knob_set_value (PnKnob *self, gdouble value)
{
    gdouble clamped;

    g_return_if_fail (PN_IS_KNOB (self));

    clamped = clamp_to_range (self, value);
    if (clamped == self->value)
        return;

    apply_value (self, clamped);
}
