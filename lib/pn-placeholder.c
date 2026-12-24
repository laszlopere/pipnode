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

#include "pn-placeholder.h"

/* FontAwesome "question-circle".  Only seen while the node is disabled:
 * otherwise its error state puts the warning glyph there. */
#define PN_PLACEHOLDER_ICON "\xef\x81\x99"

struct _PnPlaceholder
{
    PnNode parent_instance;

    JsonObject *entry;      /* as read from the document; never changed */
};

G_DEFINE_TYPE (PnPlaceholder, pn_placeholder, PN_TYPE_NODE)

/* ------------------------------------------------------------------ */
/*  Reading the original entry                                         */
/* ------------------------------------------------------------------ */

/** String member @key of @obj, or %NULL when absent or not a string. */
static const gchar *
entry_string (JsonObject *obj, const gchar *key)
{
    JsonNode *node = json_object_get_member (obj, key);

    if (node == NULL || !JSON_NODE_HOLDS_VALUE (node) ||
        json_node_get_value_type (node) != G_TYPE_STRING)
        return NULL;
    return json_node_get_string (node);
}

/** Object member @key of @obj, or %NULL when absent or not an object. */
static JsonObject *
entry_object (JsonObject *obj, const gchar *key)
{
    JsonNode *node = json_object_get_member (obj, key);

    if (node == NULL || !JSON_NODE_HOLDS_OBJECT (node))
        return NULL;
    return json_node_get_object (node);
}

/** Number member @key of @obj, 0.0 when absent or not a number. */
static gdouble
entry_number (JsonObject *obj, const gchar *key)
{
    JsonNode *node = obj != NULL ? json_object_get_member (obj, key) : NULL;

    if (node == NULL || !JSON_NODE_HOLDS_VALUE (node))
        return 0.0;
    return json_node_get_double (node);
}

/** A new object with the members of @obj (may be %NULL), in the same
 *  order.  Nested objects are shared with @obj, so only the members of
 *  the copy itself may be replaced. */
static JsonObject *
copy_members (JsonObject *obj)
{
    JsonObject *copy = json_object_new ();
    GList      *members;
    GList      *l;

    if (obj == NULL)
        return copy;

    members = json_object_get_members (obj);
    for (l = members; l != NULL; l = l->next)
        json_object_set_member (copy, l->data,
                                json_node_copy (json_object_get_member (
                                        obj, l->data)));
    g_list_free (members);
    return copy;
}

/* ------------------------------------------------------------------ */
/*  Writing it back                                                    */
/* ------------------------------------------------------------------ */

/** Put @value under @key unless the entry says the same already.
 *  @fallback is what a loader takes the member to be when absent.  An
 *  empty or %NULL @value removes the member. */
static void
update_string (
        JsonObject  *out,
        const gchar *key,
        const gchar *value,
        const gchar *fallback)
{
    const gchar *old = entry_string (out, key);

    if (old == NULL)
        old = fallback;
    if (value == NULL)
        value = "";
    if (g_strcmp0 (old != NULL ? old : "", value) == 0)
        return;

    if (*value != '\0')
        json_object_set_string_member (out, key, value);
    else if (json_object_has_member (out, key))
        json_object_remove_member (out, key);
}

/** PnNode takes a topic that spells out the default as "no topic", so
 *  one read as such has not changed. */
static void
update_topic (PnNode *node, JsonObject *out)
{
    const gchar *topic = pn_node_get_topic (node);
    gchar       *deflt = pn_node_default_topic_template (node);

    if (topic != NULL || g_strcmp0 (entry_string (out, "topic"), deflt) != 0)
        update_string (out, "topic", topic, NULL);
    g_free (deflt);
}

static void
update_position (PnNode *node, JsonObject *out)
{
    const PnPoint *p   = pn_node_get_position (node);
    JsonObject    *old = entry_object (out, "position");
    JsonObject    *pos;

    if (p == NULL ||
        (entry_number (old, "x") == p->x && entry_number (old, "y") == p->y))
        return;

    pos = copy_members (old);
    json_object_set_double_member (pos, "x", p->x);
    json_object_set_double_member (pos, "y", p->y);
    json_object_set_object_member (out, "position", pos);
}

/** Names of inputs the placeholder does not have are left as they are. */
static void
update_input_names (PnNode *node, JsonObject *out)
{
    JsonObject *old   = entry_object (out, "input-names");
    JsonObject *names = NULL;
    gint        n     = pn_node_get_n_inputs (node);
    gint        i;

    for (i = 0; i < n; i++)
    {
        gchar       *key   = g_strdup_printf ("%d", i);
        gchar       *deflt = g_strdup_printf ("value%d", i + 1);
        const gchar *name  = pn_node_get_input_name (node, i);
        const gchar *was   = old != NULL ? entry_string (old, key) : NULL;

        if (was == NULL || *was == '\0')
            was = deflt;
        if (g_strcmp0 (was, name) != 0)
        {
            if (names == NULL)
                names = copy_members (old);
            if (g_strcmp0 (name, deflt) != 0)
                json_object_set_string_member (names, key, name);
            else
                json_object_remove_member (names, key);
        }
        g_free (key);
        g_free (deflt);
    }

    if (names != NULL)
        json_object_set_object_member (out, "input-names", names);
}

/* ------------------------------------------------------------------ */
/*  GObject boilerplate                                                */
/* ------------------------------------------------------------------ */

static void
pn_placeholder_finalize (GObject *object)
{
    PnPlaceholder *self = PN_PLACEHOLDER (object);

    g_clear_pointer (&self->entry, json_object_unref);

    G_OBJECT_CLASS (pn_placeholder_parent_class)->finalize (object);
}

static void
pn_placeholder_class_init (PnPlaceholderClass *klass)
{
    PnNodeClass *node_class = PN_NODE_CLASS (klass);

    G_OBJECT_CLASS (klass)->finalize = pn_placeholder_finalize;

    node_class->class_name = "Placeholder";
    node_class->icon       = PN_PLACEHOLDER_ICON;
    node_class->color      = (PnColor){ 0.80, 0.80, 0.82, 1.0 };
    node_class->has_input  = FALSE;
    node_class->has_output = FALSE;
}

static void
pn_placeholder_init (PnPlaceholder *self)
{
    PnNode *node = PN_NODE (self);

    pn_node_set_icon       (node, PN_PLACEHOLDER_ICON);
    pn_node_set_has_input  (node, FALSE);
    pn_node_set_has_output (node, FALSE);
    pn_node_set_has_error  (node, TRUE);
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

PnPlaceholder *
pn_placeholder_new (JsonObject *entry)
{
    PnPlaceholder *self;

    g_return_val_if_fail (entry != NULL, NULL);
    g_return_val_if_fail (entry_string (entry, "type") != NULL, NULL);

    self = g_object_new (PN_TYPE_PLACEHOLDER, NULL);
    self->entry = json_object_ref (entry);
    pn_node_set_class_name (PN_NODE (self),
                            pn_placeholder_get_type_name (self));
    {
        gchar *text = g_strdup_printf ("Unknown node type \"%s\": the node "
                                       "does nothing, its settings are kept.",
                                       pn_placeholder_get_type_name (self));

        pn_node_set_error (PN_NODE (self), text);
        g_free (text);
    }
    pn_node_log_error (PN_NODE (self),
                       "unknown node type \"%s\": the node does nothing, "
                       "its settings are kept",
                       pn_placeholder_get_type_name (self));
    return self;
}

const gchar *
pn_placeholder_get_type_name (PnPlaceholder *self)
{
    g_return_val_if_fail (PN_IS_PLACEHOLDER (self), NULL);
    return entry_string (self->entry, "type");
}

void
pn_placeholder_need_input (PnPlaceholder *self, gint input)
{
    g_return_if_fail (PN_IS_PLACEHOLDER (self));

    if (input < PN_PLACEHOLDER_MAX_PORTS &&
        input >= pn_node_get_n_inputs (PN_NODE (self)))
        pn_node_set_n_inputs (PN_NODE (self), input + 1);
}

void
pn_placeholder_need_output (PnPlaceholder *self, gint output)
{
    g_return_if_fail (PN_IS_PLACEHOLDER (self));

    if (output < PN_PLACEHOLDER_MAX_PORTS &&
        output >= pn_node_get_n_outputs (PN_NODE (self)))
        pn_node_set_n_outputs (PN_NODE (self), output + 1);
}

JsonObject *
pn_placeholder_to_json (PnPlaceholder *self)
{
    PnNode     *node;
    JsonObject *out;
    JsonNode   *disabled;
    gboolean    was_disabled;

    g_return_val_if_fail (PN_IS_PLACEHOLDER (self), NULL);

    node = PN_NODE (self);
    out  = copy_members (self->entry);

    update_string (out, "uuid",  pn_node_get_uuid  (node), NULL);
    update_string (out, "name",  pn_node_get_name  (node), NULL);
    update_topic  (node, out);
    update_string (out, "worksheet",
                   pn_node_get_worksheet (node), "Worksheet");

    disabled     = json_object_get_member (out, "disabled");
    was_disabled = disabled != NULL && JSON_NODE_HOLDS_VALUE (disabled) &&
                   json_node_get_boolean (disabled);
    if (was_disabled != pn_node_get_disabled (node))
        json_object_set_boolean_member (out, "disabled", !was_disabled);

    update_position    (node, out);
    update_input_names (node, out);

    return out;
}
