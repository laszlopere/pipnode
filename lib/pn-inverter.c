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

#include "pn-inverter.h"
#include "pn-message.h"

#include <math.h>

/* The NOT gate symbol, a vector icon: FontAwesome has none. */
#define PN_INVERTER_ICON "tabler:logic-not"

struct _PnInverter
{
    PnNode parent_instance;
};

G_DEFINE_TYPE (PnInverter, pn_inverter, PN_TYPE_NODE)

/** Read @message's "value" as a number.  Returns %FALSE, leaving @out
 *  alone, when there is none. */
static gboolean
read_value (PnMessage *message, gdouble *out)
{
    JsonNode *node = pn_message_get_member (message, "value");
    GType     vt;
    gdouble   v;

    if (node == NULL || !JSON_NODE_HOLDS_VALUE (node))
        return FALSE;

    vt = json_node_get_value_type (node);
    if (vt == G_TYPE_BOOLEAN)
        v = json_node_get_boolean (node) ? 1.0 : 0.0;
    else if (vt == G_TYPE_DOUBLE || vt == G_TYPE_INT64)
        v = json_node_get_double (node);
    else if (vt == G_TYPE_STRING)
    {
        const gchar *text = json_node_get_string (node);
        gchar       *end  = NULL;

        v = g_ascii_strtod (text, &end);
        if (end == text)
            return FALSE;
        while (g_ascii_isspace (*end))
            end++;
        if (*end != '\0')
            return FALSE;
    }
    else
        return FALSE;

    if (isnan (v))
        return FALSE;

    *out = v;
    return TRUE;
}

static void
pn_inverter_receive (
        PnNode    *node,
        PnMessage *message)
{
    gdouble value;

    if (!read_value (message, &value))
        return;

    pn_message_set_double (message, "value", value > 0.5 ? 0.0 : 1.0);
    pn_node_emit_message (node, message);
}

static void
pn_inverter_class_init (PnInverterClass *klass)
{
    PnNodeClass *node_class = PN_NODE_CLASS (klass);

    node_class->receive    = pn_inverter_receive;

    node_class->class_name = "Inverter";
    node_class->icon       = PN_INVERTER_ICON;
    node_class->color      = (PnColor){ 0.92, 0.78, 0.30, 1.0 };
    node_class->category   = "Filters/Gate";
    node_class->has_input  = TRUE;
    node_class->has_output = TRUE;
}

static void
pn_inverter_init (PnInverter *self)
{
    PnNode  *node   = PN_NODE (self);
    PnColor  yellow = { 0.92, 0.78, 0.30, 1.0 };

    pn_node_set_class_name (node, "Inverter");
    pn_node_set_icon       (node, PN_INVERTER_ICON);
    pn_node_set_color      (node, &yellow);
    pn_node_set_has_input  (node, TRUE);
    pn_node_set_has_output (node, TRUE);
}

PnInverter *
pn_inverter_new (void)
{
    return g_object_new (PN_TYPE_INVERTER, NULL);
}
