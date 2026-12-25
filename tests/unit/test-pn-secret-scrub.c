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

/* Guards the credentials feature's core promise (plugin ABI v5): a property
 * tagged with pn_param_spec_set_secret() is NEVER written to the workflow
 * file, to the clipboard or to a snapshot of the undo history, while ordinary
 * properties still round-trip.  Uses a throwaway PnNode
 * subclass so the test stays in libpipnode-core (the bundled nodes that carry
 * real secrets live in plugins, out of the unit-test link). */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-flow.h"
#include "pn-history.h"
#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-node-store.h"

#include <glib/gstdio.h>
#include <string.h>

/* --- a throwaway node with one ordinary and one secret string prop --- */

#define SECRET_TYPE_NODE (secret_node_get_type ())
G_DECLARE_FINAL_TYPE (SecretNode, secret_node, SECRET, NODE, PnNode)

struct _SecretNode
{
    PnNode  parent_instance;
    gchar  *label;
    gchar  *password;
};

G_DEFINE_TYPE (SecretNode, secret_node, PN_TYPE_NODE)

enum { PROP_0, PROP_LABEL, PROP_PASSWORD, N_PROPS };
static GParamSpec *secret_node_props[N_PROPS];

static void
secret_node_get_property (GObject *o, guint id, GValue *v, GParamSpec *p)
{
    SecretNode *self = SECRET_NODE (o);
    switch (id)
    {
    case PROP_LABEL:    g_value_set_string (v, self->label);    break;
    case PROP_PASSWORD: g_value_set_string (v, self->password); break;
    default: G_OBJECT_WARN_INVALID_PROPERTY_ID (o, id, p);
    }
}

static void
secret_node_set_property (GObject *o, guint id, const GValue *v, GParamSpec *p)
{
    SecretNode *self = SECRET_NODE (o);
    switch (id)
    {
    case PROP_LABEL:
        g_free (self->label);
        self->label = g_value_dup_string (v);
        break;
    case PROP_PASSWORD:
        g_free (self->password);
        self->password = g_value_dup_string (v);
        break;
    default: G_OBJECT_WARN_INVALID_PROPERTY_ID (o, id, p);
    }
}

static void
secret_node_finalize (GObject *o)
{
    SecretNode *self = SECRET_NODE (o);
    g_free (self->label);
    g_free (self->password);
    G_OBJECT_CLASS (secret_node_parent_class)->finalize (o);
}

static void
secret_node_class_init (SecretNodeClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS (klass);
    PnNodeClass  *nc = PN_NODE_CLASS (klass);

    oc->get_property = secret_node_get_property;
    oc->set_property = secret_node_set_property;
    oc->finalize     = secret_node_finalize;

    nc->class_name = "Secret Node";
    nc->category   = "Test";

    secret_node_props[PROP_LABEL] = g_param_spec_string (
            "label", "Label", "Ordinary serialised property.",
            "", G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
    secret_node_props[PROP_PASSWORD] = g_param_spec_string (
            "password", "Password", "Secret — must not be serialised.",
            "", G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    g_object_class_install_properties (oc, N_PROPS, secret_node_props);

    pn_param_spec_set_secret (secret_node_props[PROP_PASSWORD]);
}

static void
secret_node_init (SecretNode *self)
{
    self->label    = g_strdup ("");
    self->password = g_strdup ("");
    pn_node_set_class_name (PN_NODE (self), "Secret Node");
}

/* --- the test ------------------------------------------------------- */

static void
test_secret_not_serialized (void)
{
    PnFlow     *flow = pn_flow_new ();
    SecretNode *n    = g_object_new (SECRET_TYPE_NODE, NULL);
    gchar      *dir  = g_dir_make_tmp ("pn-scrub-XXXXXX", NULL);
    gchar      *path = g_build_filename (dir, "flow.json", NULL);
    gchar      *contents = NULL;

    g_object_set (n,
                  "label",    "VISIBLE-LABEL-VALUE",
                  "password", "TOP-SECRET-PASSWORD",
                  NULL);
    pn_flow_add_node (flow, PN_NODE (n));

    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));
    PN_CHECK (g_file_get_contents (path, &contents, NULL, NULL));

    if (contents != NULL)
    {
        /* The ordinary property round-trips... */
        PN_CHECK (strstr (contents, "VISIBLE-LABEL-VALUE") != NULL);
        /* ...the secret is scrubbed, both value and key. */
        PN_CHECK (strstr (contents, "TOP-SECRET-PASSWORD") == NULL);
        PN_CHECK (strstr (contents, "password") == NULL);
    }

    g_free (contents);
    g_unlink (path);
    g_rmdir (dir);
    g_free (path);
    g_free (dir);
    g_object_unref (flow);
}

/* TRUE if @json has the label but nothing of the password, and frees it. */
static gboolean
is_scrubbed (gchar *json)
{
    gboolean ok = json != NULL &&
                  strstr (json, "VISIBLE-LABEL-VALUE") != NULL &&
                  strstr (json, "TOP-SECRET-PASSWORD") == NULL &&
                  strstr (json, "password") == NULL;

    g_free (json);
    return ok;
}

static PnFlow *
make_flow (SecretNode **out)
{
    PnFlow     *flow = pn_flow_new ();
    SecretNode *n    = g_object_new (SECRET_TYPE_NODE, NULL);

    g_object_set (n,
                  "label",    "VISIBLE-LABEL-VALUE",
                  "password", "TOP-SECRET-PASSWORD",
                  NULL);
    pn_flow_add_node (flow, PN_NODE (n));
    g_object_unref (n);     /* the flow holds it */
    *out = n;
    return flow;
}

/* What a copy puts on the clipboard, any program can read. */
static void
test_secret_not_copied (void)
{
    SecretNode *n;
    PnFlow     *flow  = make_flow (&n);
    GList      *nodes = g_list_prepend (NULL, n);
    GList      *pasted;
    gchar      *json;

    PN_CHECK (is_scrubbed (pn_flow_serialize_nodes (flow, nodes)));

    json   = pn_flow_serialize_nodes (flow, nodes);
    pasted = pn_flow_paste_from_string (flow, json, 0.0, 0.0, NULL);
    PN_CHECK_CMPINT (g_list_length (pasted), ==, 1u);
    if (pasted != NULL)
    {
        PN_CHECK_CMPSTR (SECRET_NODE (pasted->data)->label, ==,
                         "VISIBLE-LABEL-VALUE");
        PN_CHECK_CMPSTR (SECRET_NODE (pasted->data)->password, ==, "");
    }
    PN_CHECK_CMPSTR (n->password, ==, "TOP-SECRET-PASSWORD");

    g_list_free (pasted);
    g_list_free (nodes);
    g_free (json);
    g_object_unref (flow);
}

/* A snapshot is the text of the document, which recovery copies hold as
 * well.  The history shows that there is no secret in its own: a change of
 * the password alone is no difference between two of them, and a node that
 * comes back from one has none. */
static void
test_secret_not_in_history (void)
{
    SecretNode *n;
    PnFlow     *flow = make_flow (&n);
    PnHistory  *h    = pn_flow_get_history (flow);
    PnNode     *back;

    PN_CHECK (is_scrubbed (pn_flow_to_string (flow)));

    pn_history_clear (h);
    g_object_set (n, "password", "TOP-SECRET-PASSWORD-2", NULL);
    pn_history_commit_now (h);
    PN_CHECK_FALSE (pn_history_can_undo (h));
    g_object_set (n, "label", "other", NULL);
    pn_history_commit_now (h);
    PN_CHECK (pn_history_can_undo (h));

    pn_history_clear (h);
    g_object_set (n, "label", "VISIBLE-LABEL-VALUE", NULL);
    pn_history_commit_now (h);
    pn_flow_remove_node (flow, PN_NODE (n));
    pn_history_commit_now (h);
    pn_history_undo (h);
    PN_CHECK (is_scrubbed (pn_flow_to_string (flow)));
    back = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
    PN_CHECK (SECRET_IS_NODE (back));
    PN_CHECK_CMPSTR (SECRET_NODE (back)->label, ==, "VISIBLE-LABEL-VALUE");
    PN_CHECK_CMPSTR (SECRET_NODE (back)->password, ==, "");

    g_object_unref (flow);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-secret-scrub");
    pn_node_factory_register (pn_node_factory_get_default (),
                              SECRET_TYPE_NODE);

    pn_test_add ("secret_not_serialized", test_secret_not_serialized);
    pn_test_add ("secret_not_copied",     test_secret_not_copied);
    pn_test_add ("secret_not_in_history", test_secret_not_in_history);
    return pn_test_run ();
}
