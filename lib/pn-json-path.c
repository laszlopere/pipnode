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

#include <math.h>

#include "pn-json-path.h"

JsonNode *
pn_json_resolve_path (
        JsonObject  *root,
        const gchar *path)
{
    JsonNode  *cur = NULL;
    gchar    **parts;
    guint      i;

    if (root == NULL || path == NULL || *path == '\0')
        return NULL;

    parts = g_strsplit (path, "/", -1);

    for (i = 0; parts[i] != NULL; i++)
    {
        /* Tolerate leading/trailing/double slashes — splits come back
         * with empty segments that should be skipped, not cause the
         * whole resolution to fail. */
        if (*parts[i] == '\0')
            continue;

        if (cur == NULL)
        {
            if (!json_object_has_member (root, parts[i]))
            {
                cur = NULL;
                break;
            }
            cur = json_object_get_member (root, parts[i]);
        }
        else
        {
            JsonObject *obj;

            if (!JSON_NODE_HOLDS_OBJECT (cur))
            {
                cur = NULL;
                break;
            }
            obj = json_node_get_object (cur);
            if (!json_object_has_member (obj, parts[i]))
            {
                cur = NULL;
                break;
            }
            cur = json_object_get_member (obj, parts[i]);
        }
    }

    g_strfreev (parts);
    return cur;
}

gboolean
pn_json_node_get_number (
        JsonNode *node,
        gdouble  *out)
{
    GType vt;

    g_return_val_if_fail (out != NULL, FALSE);

    if (node == NULL || !JSON_NODE_HOLDS_VALUE (node))
        return FALSE;

    vt = json_node_get_value_type (node);
    if (vt == G_TYPE_DOUBLE || vt == G_TYPE_INT64)
    {
        *out = json_node_get_double (node);
        return TRUE;
    }

    if (vt == G_TYPE_STRING)
    {
        const gchar *text = json_node_get_string (node);
        gchar       *end  = NULL;
        gdouble      v    = g_ascii_strtod (text, &end);

        if (end == text || !isfinite (v))
            return FALSE;
        while (g_ascii_isspace (*end))
            end++;
        if (*end != '\0')
            return FALSE;

        *out = v;
        return TRUE;
    }

    return FALSE;
}

static JsonArray *deep_copy_array (JsonArray *arr);

JsonObject *
pn_json_object_deep_copy (JsonObject *obj)
{
    JsonObject *copy = json_object_new ();
    GList      *members;
    GList      *l;

    members = json_object_get_members (obj);
    for (l = members; l != NULL; l = l->next)
    {
        const gchar *name  = l->data;
        JsonNode    *value = json_object_get_member (obj, name);
        json_object_set_member (copy, name, pn_json_node_deep_copy (value));
    }
    g_list_free (members);

    return copy;
}

static JsonArray *
deep_copy_array (JsonArray *arr)
{
    JsonArray *copy = json_array_new ();
    guint      n    = json_array_get_length (arr);
    guint      i;

    for (i = 0; i < n; i++)
    {
        JsonNode *element = json_array_get_element (arr, i);
        json_array_add_element (copy, pn_json_node_deep_copy (element));
    }

    return copy;
}

JsonNode *
pn_json_node_deep_copy (JsonNode *node)
{
    JsonNode *out;

    if (node == NULL)
        return NULL;

    switch (json_node_get_node_type (node))
    {
    case JSON_NODE_OBJECT:
        out = json_node_new (JSON_NODE_OBJECT);
        json_node_take_object (out,
                pn_json_object_deep_copy (json_node_get_object (node)));
        return out;

    case JSON_NODE_ARRAY:
        out = json_node_new (JSON_NODE_ARRAY);
        json_node_take_array (out,
                deep_copy_array (json_node_get_array (node)));
        return out;

    case JSON_NODE_VALUE:
    case JSON_NODE_NULL:
    default:
        /* json_node_copy() is a true copy for value / null nodes
         * because there is no container to share. */
        return json_node_copy (node);
    }
}

JsonObject *
pn_json_lookup_root_for_message (PnMessage *message)
{
    JsonObject  *root    = json_object_new ();
    JsonObject  *data    = pn_message_get_data    (message);
    const gchar *topic   = pn_message_get_topic   (message);
    const gchar *id      = pn_message_get_id      (message);
    const gchar *created = pn_message_get_created (message);
    JsonNode    *data_node;

    json_object_set_string_member (root, "topic",   topic   ? topic   : "");
    json_object_set_string_member (root, "id",      id      ? id      : "");
    json_object_set_string_member (root, "created", created ? created : "");

    /* The data node references — does not copy — the live data bag.
     * That keeps placeholder expansion cheap and means callers see
     * the same object the rest of the pipeline is mutating. */
    data_node = json_node_new (JSON_NODE_OBJECT);
    json_node_set_object   (data_node, data);
    json_object_set_member (root, "data", data_node);

    return root;
}
