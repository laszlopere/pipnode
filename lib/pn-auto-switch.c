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

/* Logic half of the three-way switch, without GTK.  The control on its
 * header is painted by pn-auto-switch-gui.c. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pn-auto-switch.h"
#include "pn-message.h"

/* fa-toggle-off U+F204; the Switch has fa-toggle-on. */
#define PN_AUTO_SWITCH_ICON  "\xef\x88\x84"

#define PN_AUTO_SWITCH_NODE_WIDTH   300.0
#define PN_AUTO_SWITCH_NODE_HEIGHT   40.0

#define PN_AUTO_SWITCH_MODE_HEIGHT   22.0

struct _PnAutoSwitch
{
    PnNode parent_instance;

    PnAutoSwitchMode mode;

    /* The last message that came in, whether passed on or blocked, for
     * the next turn to Auto.  A message holds a strong reference on its
     * source node, which would keep a deleted node alive for as long as
     * we store the message (or this node itself, in a loop), so the
     * source is kept apart, weakly. */
    PnMessage *last_input;
    GWeakRef   last_source;

    /* The one-shot startup announce, 0 when done or cancelled. */
    guint startup_emit_id;
};

G_DEFINE_TYPE (PnAutoSwitch, pn_auto_switch, PN_TYPE_NODE)

enum {
    PROP_0,
    PROP_MODE,
    N_PROPS,
};

static GParamSpec *props[N_PROPS];

GType
pn_auto_switch_mode_get_type (void)
{
    static gsize id = 0;

    if (g_once_init_enter (&id))
    {
        /* The nicks are what a worksheet file has, in peth-nodes too. */
        static const GEnumValue values[] = {
            { PN_AUTO_SWITCH_OFF,  "PN_AUTO_SWITCH_OFF",  "off"  },
            { PN_AUTO_SWITCH_AUTO, "PN_AUTO_SWITCH_AUTO", "auto" },
            { PN_AUTO_SWITCH_ON,   "PN_AUTO_SWITCH_ON",   "on"   },
            { 0, NULL, NULL }
        };

        GType type = g_enum_register_static ("PnAutoSwitchMode", values);
        g_once_init_leave (&id, type);
    }

    return id;
}

/* ------------------------------------------------------------------ */
/*  Messages                                                           */
/* ------------------------------------------------------------------ */

static void
keep_input (PnAutoSwitch *self, PnMessage *message)
{
    g_clear_object (&self->last_input);
    self->last_input = pn_message_clone (message);
    g_weak_ref_set (&self->last_source, pn_message_get_source (message));
    pn_message_set_source (self->last_input, NULL);
}

/** Send what the switch sends on coming to its position: 0 or 1, or in
 *  Auto the last input, if there was any. */
static void
announce (PnAutoSwitch *self)
{
    PnNode    *node = PN_NODE (self);
    PnMessage *msg;

    if (self->mode == PN_AUTO_SWITCH_AUTO)
    {
        PnNode *source;

        if (self->last_input == NULL)
            return;

        msg    = pn_message_clone (self->last_input);
        source = g_weak_ref_get (&self->last_source);
        pn_message_set_source (msg, source);
        g_clear_object (&source);
    }
    else
    {
        const gboolean on = self->mode == PN_AUTO_SWITCH_ON;

        msg = pn_message_new (node, NULL);
        pn_message_set_double  (msg, "value",   on ? 1.0 : 0.0);
        pn_message_set_string  (msg, "output",  on ? "on" : "off");
        pn_message_set_boolean (msg, "success", TRUE);
    }

    /* Not sent from receive(), so light the processing glow here. */
    pn_node_processing_begin (node);
    pn_node_emit_message (node, msg);
    pn_node_processing_end (node);

    g_object_unref (msg);
}

static void
pn_auto_switch_receive (PnNode *node, PnMessage *message)
{
    PnAutoSwitch *self = PN_AUTO_SWITCH (node);

    keep_input (self, message);
    if (self->mode == PN_AUTO_SWITCH_AUTO)
        pn_node_emit_message (node, message);
}

/* ------------------------------------------------------------------ */
/*  Startup announce                                                   */
/*                                                                     */
/*  Off and On are sent once after the worksheet is opened, as if just */
/*  turned there.  Deferred to an idle: at construction the loader has */
/*  neither applied the saved position nor connected the wires.        */
/* ------------------------------------------------------------------ */

static gboolean
emit_startup_state (gpointer data)
{
    PnAutoSwitch *self = PN_AUTO_SWITCH (data);

    self->startup_emit_id = 0;

    /* In Auto, an input that came before this was passed on already. */
    if (self->mode != PN_AUTO_SWITCH_AUTO)
        announce (self);

    return G_SOURCE_REMOVE;
}

static void
cancel_startup_emit (PnAutoSwitch *self)
{
    if (self->startup_emit_id != 0)
    {
        g_source_remove (self->startup_emit_id);
        self->startup_emit_id = 0;
    }
}

/* ------------------------------------------------------------------ */
/*  Geometry                                                           */
/* ------------------------------------------------------------------ */

static void
pn_auto_switch_get_size (PnNode *node, double *out_w, double *out_h)
{
    (void) node;
    if (out_w != NULL) *out_w = PN_AUTO_SWITCH_NODE_WIDTH;
    if (out_h != NULL) *out_h = PN_AUTO_SWITCH_NODE_HEIGHT;
}

void
pn_auto_switch_get_mode_rect (
        PnAutoSwitch     *self,
        PnAutoSwitchMode  mode,
        double           *out_x,
        double           *out_y,
        double           *out_w,
        double           *out_h)
{
    g_return_if_fail (PN_IS_AUTO_SWITCH (self));

    *out_x = PN_AUTO_SWITCH_NODE_WIDTH - PN_AUTO_SWITCH_RIGHT_PAD
             - (PN_AUTO_SWITCH_N_MODES - (int) mode)
               * PN_AUTO_SWITCH_MODE_WIDTH;
    *out_y = (pn_node_get_header_height (PN_NODE (self))
              - PN_AUTO_SWITCH_MODE_HEIGHT) * 0.5;
    *out_w = PN_AUTO_SWITCH_MODE_WIDTH;
    *out_h = PN_AUTO_SWITCH_MODE_HEIGHT;
}

gint
pn_auto_switch_hit_mode (
        PnAutoSwitch *self,
        double        px,
        double        py)
{
    const PnPoint *pos;
    gint           i;

    g_return_val_if_fail (PN_IS_AUTO_SWITCH (self), -1);

    pos = pn_node_get_position (PN_NODE (self));
    px -= pos->x;
    py -= pos->y;

    for (i = 0; i < PN_AUTO_SWITCH_N_MODES; i++)
    {
        double x, y, w, h;

        pn_auto_switch_get_mode_rect (self, i, &x, &y, &w, &h);
        if (px >= x && px < x + w && py >= y && py < y + h)
            return i;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/*  Properties and lifecycle                                           */
/* ------------------------------------------------------------------ */

static void
set_mode (PnAutoSwitch *self, PnAutoSwitchMode mode)
{
    if (self->mode == mode)
        return;

    self->mode = mode;
    pn_node_request_repaint (PN_NODE (self));
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_MODE]);
}

static void
pn_auto_switch_get_property (
        GObject    *object,
        guint       prop_id,
        GValue     *value,
        GParamSpec *pspec)
{
    switch (prop_id)
    {
    case PROP_MODE:
        g_value_set_enum (value, PN_AUTO_SWITCH (object)->mode);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
pn_auto_switch_set_property (
        GObject      *object,
        guint         prop_id,
        const GValue *value,
        GParamSpec   *pspec)
{
    switch (prop_id)
    {
    case PROP_MODE:
        set_mode (PN_AUTO_SWITCH (object), g_value_get_enum (value));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
pn_auto_switch_constructed (GObject *object)
{
    PnAutoSwitch *self = PN_AUTO_SWITCH (object);

    G_OBJECT_CLASS (pn_auto_switch_parent_class)->constructed (object);

    /* Holds no reference; dispose() cancels it. */
    self->startup_emit_id = g_idle_add (emit_startup_state, self);
}

static void
pn_auto_switch_dispose (GObject *object)
{
    PnAutoSwitch *self = PN_AUTO_SWITCH (object);

    cancel_startup_emit (self);
    g_clear_object (&self->last_input);

    G_OBJECT_CLASS (pn_auto_switch_parent_class)->dispose (object);
}

static void
pn_auto_switch_finalize (GObject *object)
{
    g_weak_ref_clear (&PN_AUTO_SWITCH (object)->last_source);

    G_OBJECT_CLASS (pn_auto_switch_parent_class)->finalize (object);
}

static void
pn_auto_switch_class_init (PnAutoSwitchClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS (klass);
    PnNodeClass  *node_class   = PN_NODE_CLASS (klass);

    object_class->get_property = pn_auto_switch_get_property;
    object_class->set_property = pn_auto_switch_set_property;
    object_class->constructed  = pn_auto_switch_constructed;
    object_class->dispose      = pn_auto_switch_dispose;
    object_class->finalize     = pn_auto_switch_finalize;

    node_class->receive      = pn_auto_switch_receive;
    node_class->get_size     = pn_auto_switch_get_size;

    node_class->class_name   = "Three-way Switch";
    node_class->palette_icon = PN_AUTO_SWITCH_ICON;
    node_class->icon         = PN_AUTO_SWITCH_ICON;
    node_class->color        = (PnColor){ 0.92, 0.78, 0.30, 1.0 };
    node_class->category     = "Filters/Gate";
    node_class->has_input    = TRUE;
    node_class->has_output   = TRUE;

    /* Not named "position", which is where a node stands on its sheet.
     * In a worksheet file it is "position", as in peth-nodes: see
     * property_file_names[] in pn-flow.c. */
    props[PROP_MODE] = g_param_spec_enum (
            "mode", "Position",
            "Where the switch stands.  \"off\" and \"on\" block the "
            "input, \"auto\" passes it on.  Changing it here sends no "
            "message; a click on the switch does.",
            PN_TYPE_AUTO_SWITCH_MODE,
            PN_AUTO_SWITCH_AUTO,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    g_object_class_install_properties (object_class, N_PROPS, props);
}

static void
pn_auto_switch_init (PnAutoSwitch *self)
{
    PnNode  *node   = PN_NODE (self);
    PnColor  yellow = { 0.92, 0.78, 0.30, 1.0 };

    self->mode = PN_AUTO_SWITCH_AUTO;
    g_weak_ref_init (&self->last_source, NULL);

    pn_node_set_class_name (node, "Three-way Switch");
    pn_node_set_icon       (node, PN_AUTO_SWITCH_ICON);
    pn_node_set_color      (node, &yellow);
    pn_node_set_has_input  (node, TRUE);
    pn_node_set_has_output (node, TRUE);
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

PnAutoSwitch *
pn_auto_switch_new (void)
{
    return g_object_new (PN_TYPE_AUTO_SWITCH, NULL);
}

PnAutoSwitchMode
pn_auto_switch_get_mode (PnAutoSwitch *self)
{
    g_return_val_if_fail (PN_IS_AUTO_SWITCH (self), PN_AUTO_SWITCH_AUTO);
    return self->mode;
}

void
pn_auto_switch_turn_to (PnAutoSwitch *self, PnAutoSwitchMode mode)
{
    g_return_if_fail (PN_IS_AUTO_SWITCH (self));
    g_return_if_fail (mode <= PN_AUTO_SWITCH_ON);

    /* The turn itself sends; do not send twice. */
    cancel_startup_emit (self);

    set_mode (self, mode);
    announce (self);
}
