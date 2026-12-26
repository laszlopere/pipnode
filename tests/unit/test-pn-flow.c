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

/* Unit tests for PnFlow's modified flag.  The flag must track only the
 * parts of a node that round-trip to disk: a runtime self-update of a
 * cosmetic field (icon, body colour) — such as the one a PnMqtt node
 * performs when a delayed CONNACK lands after the file finished loading
 * — must NOT make a freshly-loaded flow report as dirty, while a change
 * to a persisted field (name, position, disabled, or a subclass
 * property) must. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-flow.h"
#include "pn-history.h"
#include "pn-node.h"
#include "pn-inject.h"
#include "pn-auto-injector.h"
#include "pn-graph.h"
#include "pn-subst.h"
#include "pn-expression2.h"
#include "pn-shift-register.h"
#include "pn-delay.h"
#include "pn-wire.h"
#include "pn-wire-store.h"
#include "pn-node-store.h"
#include "pn-placeholder.h"
#include "pn-node-factory.h"
#include "pn-desktop-geometry.h"

#include <json-glib/json-glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Build a flow holding a single node and clear the dirty flag the add
 * itself raised, leaving a clean baseline for the caller to perturb. */
static PnFlow *
make_clean_flow (PnNode **out_node)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *node = PN_NODE (pn_inject_new ());

    pn_flow_add_node (flow, node);
    pn_flow_set_modified (flow, FALSE);

    PN_CHECK_FALSE (pn_flow_is_modified (flow));
    if (out_node != NULL)
        *out_node = node;
    return flow;
}

static void
test_cosmetic_change_stays_clean (void)
{
    PnNode *node;
    PnFlow *flow = make_clean_flow (&node);

    /* Icon and colour mirror live state (connection status, configured
     * vs. unconfigured) and never persist, so flipping them must leave
     * the flow unmodified. */
    pn_node_set_icon (node, "\xef\x80\x97");
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    PnColor green = { 0.36, 0.66, 0.36, 1.0 };
    pn_node_set_color (node, &green);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

static void
test_name_change_marks_dirty (void)
{
    PnNode *node;
    PnFlow *flow = make_clean_flow (&node);

    pn_node_set_name (node, "Renamed");
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

static void
test_position_change_marks_dirty (void)
{
    PnNode *node;
    PnFlow *flow = make_clean_flow (&node);

    PnPoint p = { 123.0, 456.0 };
    pn_node_set_position (node, &p);
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

/* JSON has no NaN and no infinity, so one in a coordinate would make the
 * saved document unreadable.  Neither the node nor the layouts take them,
 * not even together with a coordinate that is good. */
static void
test_position_not_finite (void)
{
    static const gdouble bad[] = { NAN, INFINITY, -INFINITY };
    PnNode      *node;
    PnFlow      *flow = make_clean_flow (&node);
    PnPoint      p    = { 12.0, 34.0 };
    const gchar *uuid = pn_node_get_uuid (node);
    gchar       *copy;
    gchar       *text;
    GError      *error = NULL;
    gdouble      x, y, w, h;
    guint        i;

    pn_node_set_position (node, &p);
    pn_flow_set_panel_position   (flow, uuid, 1.0, 2.0);
    pn_flow_set_desktop_position (flow, uuid, 3.0, 4.0);
    pn_flow_set_desktop_size     (flow, uuid, 300.0, 200.0);
    pn_flow_set_modified (flow, FALSE);

    for (i = 0; i < G_N_ELEMENTS (bad); i++)
    {
        PnPoint bad_x = { bad[i], 5.0 };
        PnPoint bad_y = { 5.0, bad[i] };

        pn_node_set_position (node, &bad_x);
        pn_node_set_position (node, &bad_y);
        pn_flow_set_panel_position   (flow, uuid, bad[i], 5.0);
        pn_flow_set_panel_position   (flow, uuid, 5.0, bad[i]);
        pn_flow_set_desktop_position (flow, uuid, bad[i], 5.0);
        pn_flow_set_desktop_position (flow, uuid, 5.0, bad[i]);
        pn_flow_set_desktop_size     (flow, uuid, bad[i], 5.0);
        pn_flow_set_desktop_size     (flow, uuid, 5.0, bad[i]);
        /* One that has no placement yet gets none. */
        pn_flow_set_panel_position   (flow, "other", bad[i], 5.0);
        pn_flow_set_desktop_size     (flow, "other", 5.0, bad[i]);
    }
    PN_CHECK_FALSE (pn_flow_is_modified (flow));
    PN_CHECK_FALSE (pn_flow_get_panel_position (flow, "other", NULL, NULL));
    PN_CHECK_FALSE (pn_flow_get_desktop_position (flow, "other", NULL, NULL));

    copy = g_strdup (uuid);
    text = pn_flow_to_string (flow);
    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_data (flow, text, &error));
    PN_CHECK (error == NULL);
    g_clear_error (&error);
    PN_CHECK (pn_flow_get_load_problems (flow)[0] == NULL);

    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 1);
    node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
    if (node != NULL)
    {
        PN_CHECK (pn_node_get_position (node)->x == 12.0);
        PN_CHECK (pn_node_get_position (node)->y == 34.0);
    }
    PN_CHECK (pn_flow_get_panel_position (flow, copy, &x, &y)
              && x == 1.0 && y == 2.0);
    PN_CHECK (pn_flow_get_desktop_position (flow, copy, &x, &y)
              && x == 3.0 && y == 4.0);
    PN_CHECK (pn_flow_get_desktop_size (flow, copy, &w, &h)
              && w == 300.0 && h == 200.0);

    g_free (copy);
    g_free (text);
    g_object_unref (flow);
}

/* A number too large for a double is read as infinity by the JSON parser:
 * the coordinate is dropped and reported, and the document can be saved
 * and loaded again. */
static void
test_position_overflow_in_file (void)
{
    static const gchar *document =
        "{ \"format\": \"pipnode\", \"version\": 1, \"nodes\": ["
        "  { \"type\": \"PnInject\", \"name\": \"A\", \"uuid\": \"u-1\","
        "    \"position\": { \"x\": 1e999, \"y\": 7.0 } } ],"
        "  \"connections\": [],"
        "  \"panel_layout\":   { \"u-1\": { \"x\": 1e999, \"y\": 1.0 } },"
        "  \"desktop_layout\": { \"u-1\": { \"x\": 1.0, \"y\": 2.0,"
        "                                 \"w\": 1e999, \"h\": 50.0 } } }";
    PnFlow *flow  = pn_flow_new ();
    GError *error = NULL;
    gchar  *text;

    PN_CHECK (pn_flow_load_from_data (flow, document, &error));
    PN_CHECK (error == NULL);
    g_clear_error (&error);
    PN_CHECK_CMPINT (g_strv_length (
            (gchar **) pn_flow_get_load_problems (flow)), ==, 3);
    PN_CHECK_FALSE (pn_flow_get_panel_position (flow, "u-1", NULL, NULL));
    PN_CHECK_FALSE (pn_flow_get_desktop_position (flow, "u-1", NULL, NULL));

    text = pn_flow_to_string (flow);
    PN_CHECK (pn_flow_load_from_data (flow, text, &error));
    PN_CHECK (error == NULL);
    g_clear_error (&error);

    g_free (text);
    g_object_unref (flow);
}

static void
test_disabled_change_marks_dirty (void)
{
    PnNode *node;
    PnFlow *flow = make_clean_flow (&node);

    pn_node_set_disabled (node, TRUE);
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

static void
test_subclass_property_marks_dirty (void)
{
    PnNode *node;
    PnFlow *flow = make_clean_flow (&node);

    /* "text" is a PnInject property that round-trips to disk. */
    g_object_set (node, "text", "boom", NULL);
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Document globals                                                   */
/* ------------------------------------------------------------------ */

/* Define a typed document global on @flow in one expression. */
#define SET_GLOBAL(flow, name, gtype, setter, val)        \
    G_STMT_START {                                         \
        GValue v_ = G_VALUE_INIT;                         \
        g_value_init (&v_, (gtype));                       \
        setter (&v_, (val));                               \
        pn_flow_set_global ((flow), (name), &v_);          \
        g_value_unset (&v_);                              \
    } G_STMT_END

/* Each of the four supported scalar types round-trips through set/get
 * preserving both its GType and its value. */
static void
test_global_typed_roundtrip (void)
{
    PnFlow *flow = pn_flow_new ();
    GValue  v    = G_VALUE_INIT;

    SET_GLOBAL (flow, "s", G_TYPE_STRING,  g_value_set_string,  "prod");
    SET_GLOBAL (flow, "i", G_TYPE_INT64,   g_value_set_int64,   42);
    SET_GLOBAL (flow, "d", G_TYPE_DOUBLE,  g_value_set_double,  1.5);
    SET_GLOBAL (flow, "b", G_TYPE_BOOLEAN, g_value_set_boolean, TRUE);

    PN_CHECK (pn_flow_get_global (flow, "s", &v));
    PN_CHECK (G_VALUE_HOLDS_STRING (&v));
    PN_CHECK_CMPSTR (g_value_get_string (&v), ==, "prod");
    g_value_unset (&v);

    PN_CHECK (pn_flow_get_global (flow, "i", &v));
    PN_CHECK (G_VALUE_HOLDS_INT64 (&v));
    PN_CHECK_CMPINT (g_value_get_int64 (&v), ==, 42);
    g_value_unset (&v);

    PN_CHECK (pn_flow_get_global (flow, "d", &v));
    PN_CHECK (G_VALUE_HOLDS_DOUBLE (&v));
    PN_CHECK_NEAR (g_value_get_double (&v), 1.5, 1e-9);
    g_value_unset (&v);

    PN_CHECK (pn_flow_get_global (flow, "b", &v));
    PN_CHECK (G_VALUE_HOLDS_BOOLEAN (&v));
    PN_CHECK (g_value_get_boolean (&v));
    g_value_unset (&v);

    g_object_unref (flow);
}

/* Getting an unknown name fails and leaves the out-value untouched;
 * removing a global makes a later get fail too. */
static void
test_global_missing_and_remove (void)
{
    PnFlow *flow = pn_flow_new ();
    GValue  v    = G_VALUE_INIT;

    PN_CHECK_FALSE (pn_flow_get_global (flow, "nope", &v));
    PN_CHECK (G_VALUE_TYPE (&v) == G_TYPE_INVALID);   /* untouched */

    SET_GLOBAL (flow, "env", G_TYPE_STRING, g_value_set_string, "prod");
    PN_CHECK (pn_flow_get_global (flow, "env", &v));
    g_value_unset (&v);

    pn_flow_remove_global (flow, "env");
    PN_CHECK_FALSE (pn_flow_get_global (flow, "env", &v));

    g_object_unref (flow);
}

/* The name list is returned in ascending order. */
static void
test_global_list_sorted (void)
{
    PnFlow *flow = pn_flow_new ();
    GList  *names;

    SET_GLOBAL (flow, "zeta",  G_TYPE_INT64, g_value_set_int64, 1);
    SET_GLOBAL (flow, "alpha", G_TYPE_INT64, g_value_set_int64, 2);
    SET_GLOBAL (flow, "mid",   G_TYPE_INT64, g_value_set_int64, 3);

    names = pn_flow_list_globals (flow);
    PN_CHECK_CMPINT (g_list_length (names), ==, 3);
    PN_CHECK_CMPSTR (g_list_nth_data (names, 0), ==, "alpha");
    PN_CHECK_CMPSTR (g_list_nth_data (names, 1), ==, "mid");
    PN_CHECK_CMPSTR (g_list_nth_data (names, 2), ==, "zeta");
    g_list_free_full (names, g_free);

    g_object_unref (flow);
}

/* Defining a global marks the flow modified so the change persists on
 * the next save. */
static void
test_global_set_marks_dirty (void)
{
    PnFlow *flow = make_clean_flow (NULL);

    SET_GLOBAL (flow, "env", G_TYPE_STRING, g_value_set_string, "prod");
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

/* The double global @name of @flow; the test fails when there is none. */
static gdouble
get_double_global (PnFlow *flow, const gchar *name)
{
    GValue  v      = G_VALUE_INIT;
    gdouble number = 0.0;

    if (!pn_flow_get_global (flow, name, &v))
    {
        PN_CHECK (FALSE && "no such global");
        return number;
    }
    PN_CHECK (G_VALUE_HOLDS_DOUBLE (&v));
    if (G_VALUE_HOLDS_DOUBLE (&v))
        number = g_value_get_double (&v);
    g_value_unset (&v);
    return number;
}

/* JSON has no NaN and no infinity.  A document with such a global can be
 * read again all the same, from a file and from an undo snapshot, and the
 * global has its value back. */
static void
test_global_not_finite (void)
{
    PnFlow    *flow = pn_flow_new ();
    PnHistory *history;
    GError    *error = NULL;
    gchar     *dir;
    gchar     *path;

    SET_GLOBAL (flow, "nan",   G_TYPE_DOUBLE, g_value_set_double, NAN);
    SET_GLOBAL (flow, "plus",  G_TYPE_DOUBLE, g_value_set_double, INFINITY);
    SET_GLOBAL (flow, "minus", G_TYPE_DOUBLE, g_value_set_double, -INFINITY);
    SET_GLOBAL (flow, "one",   G_TYPE_DOUBLE, g_value_set_double, 1.5);
    /* A text of the same letters stays a text. */
    SET_GLOBAL (flow, "text",  G_TYPE_STRING, g_value_set_string, "nan");

    dir  = g_dir_make_tmp ("pn-flow-XXXXXX", NULL);
    path = g_build_filename (dir, "sheet.json", NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));
    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_file (flow, path, &error));
    PN_CHECK (error == NULL);
    g_clear_error (&error);
    PN_CHECK (pn_flow_get_load_problems (flow)[0] == NULL);
    PN_CHECK (isnan (get_double_global (flow, "nan")));
    PN_CHECK (get_double_global (flow, "plus")  == INFINITY);
    PN_CHECK (get_double_global (flow, "minus") == -INFINITY);
    PN_CHECK (get_double_global (flow, "one")   == 1.5);
    {
        GValue v = G_VALUE_INIT;

        PN_CHECK (pn_flow_get_global (flow, "text", &v));
        PN_CHECK (G_VALUE_HOLDS_STRING (&v));
        PN_CHECK_CMPSTR (g_value_get_string (&v), ==, "nan");
        g_value_unset (&v);
    }

    history = pn_flow_get_history (flow);
    SET_GLOBAL (flow, "plus", G_TYPE_DOUBLE, g_value_set_double, 2.0);
    pn_history_commit_now (history);
    PN_CHECK (pn_history_can_undo (history));
    pn_history_undo (history);
    PN_CHECK (get_double_global (flow, "plus") == INFINITY);
    PN_CHECK (isnan (get_double_global (flow, "nan")));
    pn_history_redo (history);
    PN_CHECK (get_double_global (flow, "plus") == 2.0);

    g_object_unref (flow);
    pn_test_remove_dir (dir);
    g_free (path);
    g_free (dir);
}

/* The globals resolver feeds ${name} placeholders directly: a defined
 * global renders by type, an undefined one misses and (verbatim policy)
 * leaves the literal in place. */
static void
test_globals_as_subst_source (void)
{
    PnFlow          *flow = pn_flow_new ();
    PnSubstResolver  globals;
    PnSubstResolver *chain[2];
    PnSubstContext   ctx;
    gchar           *out;

    SET_GLOBAL (flow, "env",   G_TYPE_STRING, g_value_set_string, "prod");
    SET_GLOBAL (flow, "build", G_TYPE_INT64,  g_value_set_int64,  42);

    pn_flow_subst_resolver_globals (&globals, flow);
    chain[0] = &globals;
    chain[1] = NULL;
    ctx.resolvers = chain;
    ctx.mode      = PN_SUBST_TEXT;
    ctx.miss      = PN_SUBST_MISS_VERBATIM;

    /* Existing globals resolve; an unknown name stays verbatim. */
    out = pn_subst_expand ("${env}-${build} ${unknown}", &ctx);
    PN_CHECK_CMPSTR (out, ==, "prod-42 ${unknown}");
    g_free (out);

    g_object_unref (flow);
}

/* A NULL flow yields a resolver that always misses — the documented
 * behaviour a node relies on before it is added to any flow. */
static void
test_globals_null_flow_misses (void)
{
    PnSubstResolver  globals;
    PnSubstResolver *chain[2];
    PnSubstContext   ctx;
    gchar           *out;

    pn_flow_subst_resolver_globals (&globals, NULL);
    chain[0] = &globals;
    chain[1] = NULL;
    ctx.resolvers = chain;
    ctx.mode      = PN_SUBST_TEXT;
    ctx.miss      = PN_SUBST_MISS_EMPTY;

    out = pn_subst_expand ("[${env}]", &ctx);
    PN_CHECK_CMPSTR (out, ==, "[]");
    g_free (out);
}

/* A node's topic template resolves through the same node→globals chain:
 * the built-in ${nodeclass}/${nodename} come from the node itself, while
 * an unmatched ${name} falls through to a document global.  Observed via
 * pn_message_new(source, NULL), which stamps the resolved topic, and via
 * a leftover ${unknown} that no source supplies (left verbatim). */
static void
test_topic_template_node_and_globals (void)
{
    PnFlow    *flow = pn_flow_new ();
    PnNode    *node = PN_NODE (pn_inject_new ());
    PnMessage *msg;

    pn_node_set_name  (node, "probe");
    pn_node_set_topic (node, "${nodeclass}/${nodename}/${env}/${unknown}");
    SET_GLOBAL (flow, "env", G_TYPE_STRING, g_value_set_string, "prod");
    pn_flow_add_node (flow, node);   /* wires the node's back-pointer */

    msg = pn_message_new (node, NULL);   /* NULL topic → resolve template */
    PN_CHECK_CMPSTR (pn_message_get_topic (msg), ==,
                     "Injector/probe/prod/${unknown}");

    g_object_unref (msg);
    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Panel-applet layout                                                */
/* ------------------------------------------------------------------ */

/* set/get preserves the placement; an unplaced node misses. */
static void
test_panel_position_roundtrip (void)
{
    PnFlow  *flow = pn_flow_new ();
    gdouble  x = -1, y = -1;

    PN_CHECK_FALSE (pn_flow_get_panel_position (flow, "abc", NULL, NULL));

    pn_flow_set_panel_position (flow, "abc", 120.0, 240.0);
    PN_CHECK (pn_flow_get_panel_position (flow, "abc", &x, &y));
    PN_CHECK_NEAR (x, 120.0, 1e-9);
    PN_CHECK_NEAR (y, 240.0, 1e-9);

    g_object_unref (flow);
}

/* The first placement dirties the flow; re-setting the same coordinates
 * does not, so a click that does not move a widget keeps the file clean. */
static void
test_panel_position_marks_dirty (void)
{
    PnNode *node;
    PnFlow *flow = make_clean_flow (&node);

    pn_flow_set_panel_position (flow, "abc", 10.0, 20.0);
    PN_CHECK (pn_flow_is_modified (flow));

    pn_flow_set_modified (flow, FALSE);
    pn_flow_set_panel_position (flow, "abc", 10.0, 20.0);   /* unchanged */
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    pn_flow_set_panel_position (flow, "abc", 11.0, 20.0);   /* moved */
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

/* Placements survive a save/load to disk, keyed by node UUID; a placement
 * whose node is gone is pruned on save rather than written out. */
static void
test_panel_position_disk_roundtrip (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *node = PN_NODE (pn_inject_new ());
    gchar  *uuid;
    gchar  *path = NULL;
    gint    fd;
    gdouble x = -1, y = -1;

    pn_flow_add_node (flow, node);
    uuid = g_strdup (pn_node_get_uuid (node));

    /* Layout is only persisted while the editor is open. */
    pn_flow_set_panel_editor_open (flow, TRUE);
    pn_flow_set_panel_position (flow, uuid, 150.0, 275.0);
    /* An orphan placement (no such node) must not be serialised. */
    pn_flow_set_panel_position (flow, "no-such-node", 7.0, 9.0);

    fd = g_file_open_tmp ("pn-flow-panel-XXXXXX.json", &path, NULL);
    PN_CHECK (fd >= 0);
    g_close (fd, NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));
    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_file (flow, path, NULL));
    PN_CHECK_FALSE (pn_flow_is_modified (flow));   /* load alone is clean */

    PN_CHECK (pn_flow_get_panel_editor_open (flow));   /* reopens on load */
    PN_CHECK (pn_flow_get_panel_position (flow, uuid, &x, &y));
    PN_CHECK_NEAR (x, 150.0, 1e-9);
    PN_CHECK_NEAR (y, 275.0, 1e-9);
    PN_CHECK_FALSE (pn_flow_get_panel_position (flow, "no-such-node",
                                                NULL, NULL));

    g_remove (path);
    g_free (path);
    g_free (uuid);
    g_object_unref (flow);
}

/* Opening the editor marks the flow dirty; re-opening an already-open
 * editor does not.  Closing it marks dirty too, but the layout outlives
 * the editor tab — it is document data that drives the real panel. */
static void
test_panel_editor_open_flag (void)
{
    PnFlow *flow = make_clean_flow (NULL);

    pn_flow_set_panel_editor_open (flow, TRUE);
    PN_CHECK (pn_flow_get_panel_editor_open (flow));
    PN_CHECK (pn_flow_is_modified (flow));

    pn_flow_set_modified (flow, FALSE);
    pn_flow_set_panel_editor_open (flow, TRUE);          /* already open */
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    pn_flow_set_panel_position (flow, "abc", 10.0, 20.0);
    PN_CHECK (pn_flow_get_panel_position (flow, "abc", NULL, NULL));

    pn_flow_set_panel_editor_open (flow, FALSE);
    PN_CHECK_FALSE (pn_flow_get_panel_editor_open (flow));
    PN_CHECK (pn_flow_is_modified (flow));
    /* Closing the editor keeps the layout. */
    PN_CHECK (pn_flow_get_panel_position (flow, "abc", NULL, NULL));

    g_object_unref (flow);
}

/* A document saved with the editor closed drops the open flag but keeps
 * the panel layout: the placements drive the real panel applet whether or
 * not the editor tab happens to be open. */
static void
test_panel_layout_persists_when_closed (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *node = PN_NODE (pn_inject_new ());
    gchar  *uuid;
    gchar  *path = NULL;
    gdouble x = 0.0, y = 0.0;
    gint    fd;

    pn_flow_add_node (flow, node);
    uuid = g_strdup (pn_node_get_uuid (node));

    /* Arrange a layout, then close the editor before saving. */
    pn_flow_set_panel_editor_open (flow, TRUE);
    pn_flow_set_panel_position (flow, uuid, 30.0, 40.0);
    pn_flow_set_panel_editor_open (flow, FALSE);

    fd = g_file_open_tmp ("pn-flow-panel-XXXXXX.json", &path, NULL);
    PN_CHECK (fd >= 0);
    g_close (fd, NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));
    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_file (flow, path, NULL));
    PN_CHECK_FALSE (pn_flow_get_panel_editor_open (flow));
    PN_CHECK (pn_flow_get_panel_position (flow, uuid, &x, &y));
    PN_CHECK (x == 30.0);
    PN_CHECK (y == 40.0);

    g_remove (path);
    g_free (path);
    g_free (uuid);
    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Desktop-application layout                                         */
/* ------------------------------------------------------------------ */

/* set/get preserves the placement; an unplaced node misses. */
static void
test_desktop_position_roundtrip (void)
{
    PnFlow  *flow = pn_flow_new ();
    gdouble  x = -1, y = -1;

    PN_CHECK_FALSE (pn_flow_get_desktop_position (flow, "abc", NULL, NULL));

    pn_flow_set_desktop_position (flow, "abc", 64.0, 96.0);
    PN_CHECK (pn_flow_get_desktop_position (flow, "abc", &x, &y));
    PN_CHECK_NEAR (x, 64.0, 1e-9);
    PN_CHECK_NEAR (y, 96.0, 1e-9);

    g_object_unref (flow);
}

/* The two layouts are independent maps: the same node holds its own
 * position on each surface, and placing it on one leaves the other
 * untouched. */
static void
test_desktop_and_panel_layouts_independent (void)
{
    PnFlow  *flow = pn_flow_new ();
    gdouble  x = -1, y = -1;

    pn_flow_set_panel_position   (flow, "abc", 10.0, 20.0);
    PN_CHECK_FALSE (pn_flow_get_desktop_position (flow, "abc", NULL, NULL));

    pn_flow_set_desktop_position (flow, "abc", 300.0, 400.0);

    PN_CHECK (pn_flow_get_panel_position (flow, "abc", &x, &y));
    PN_CHECK_NEAR (x, 10.0, 1e-9);
    PN_CHECK_NEAR (y, 20.0, 1e-9);

    PN_CHECK (pn_flow_get_desktop_position (flow, "abc", &x, &y));
    PN_CHECK_NEAR (x, 300.0, 1e-9);
    PN_CHECK_NEAR (y, 400.0, 1e-9);

    g_object_unref (flow);
}

/* The window size defaults, clamps to the supported range, and only
 * dirties the document when it actually changes. */
static void
test_desktop_window_size (void)
{
    PnFlow *flow = make_clean_flow (NULL);
    gint    w = 0, h = 0;

    pn_flow_get_desktop_window (flow, &w, &h);
    PN_CHECK_CMPINT (w, ==, PN_DE_WINDOW_DEFAULT_WIDTH);
    PN_CHECK_CMPINT (h, ==, PN_DE_WINDOW_DEFAULT_HEIGHT);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    pn_flow_set_desktop_window (flow, 800, 500);
    pn_flow_get_desktop_window (flow, &w, &h);
    PN_CHECK_CMPINT (w, ==, 800);
    PN_CHECK_CMPINT (h, ==, 500);
    PN_CHECK (pn_flow_is_modified (flow));

    pn_flow_set_modified (flow, FALSE);
    pn_flow_set_desktop_window (flow, 800, 500);          /* unchanged */
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    /* Out-of-range sizes are clamped rather than rejected. */
    pn_flow_set_desktop_window (flow, 1, 99999);
    pn_flow_get_desktop_window (flow, &w, &h);
    PN_CHECK_CMPINT (w, ==, PN_DE_WINDOW_MIN_WIDTH);
    PN_CHECK_CMPINT (h, ==, PN_DE_WINDOW_MAX_HEIGHT);

    g_object_unref (flow);
}

/* The window title defaults to empty, never reports NULL, and dirties the
 * document only on a real change. */
static void
test_desktop_window_title (void)
{
    PnFlow *flow = make_clean_flow (NULL);

    PN_CHECK_CMPSTR (pn_flow_get_desktop_title (flow), ==, "");
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    pn_flow_set_desktop_title (flow, "Kitchen");
    PN_CHECK_CMPSTR (pn_flow_get_desktop_title (flow), ==, "Kitchen");
    PN_CHECK (pn_flow_is_modified (flow));

    pn_flow_set_modified (flow, FALSE);
    pn_flow_set_desktop_title (flow, "Kitchen");           /* unchanged */
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    pn_flow_set_desktop_title (flow, NULL);                /* NULL = empty */
    PN_CHECK_CMPSTR (pn_flow_get_desktop_title (flow), ==, "");

    g_object_unref (flow);
}

/* The whole desktop layout — placements, window size and title, and the
 * editor-open flag — survives a save/load to disk, and an orphan
 * placement whose node is gone is pruned on save. */
static void
test_desktop_layout_disk_roundtrip (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *node = PN_NODE (pn_inject_new ());
    gchar  *uuid;
    gchar  *path = NULL;
    gint    fd;
    gint    w = 0, h = 0;
    gdouble x = -1, y = -1;

    pn_flow_add_node (flow, node);
    uuid = g_strdup (pn_node_get_uuid (node));

    pn_flow_set_desktop_editor_open (flow, TRUE);
    pn_flow_set_desktop_window (flow, 720, 300);
    pn_flow_set_desktop_title  (flow, "Hallway");
    pn_flow_set_desktop_position (flow, uuid, 12.0, 34.0);
    pn_flow_set_desktop_position (flow, "no-such-node", 7.0, 9.0);

    fd = g_file_open_tmp ("pn-flow-desktop-XXXXXX.json", &path, NULL);
    PN_CHECK (fd >= 0);
    g_close (fd, NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));
    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_file (flow, path, NULL));
    PN_CHECK_FALSE (pn_flow_is_modified (flow));   /* load alone is clean */

    PN_CHECK (pn_flow_get_desktop_editor_open (flow));  /* reopens on load */
    PN_CHECK_CMPSTR (pn_flow_get_desktop_title (flow), ==, "Hallway");
    pn_flow_get_desktop_window (flow, &w, &h);
    PN_CHECK_CMPINT (w, ==, 720);
    PN_CHECK_CMPINT (h, ==, 300);

    PN_CHECK (pn_flow_get_desktop_position (flow, uuid, &x, &y));
    PN_CHECK_NEAR (x, 12.0, 1e-9);
    PN_CHECK_NEAR (y, 34.0, 1e-9);
    PN_CHECK_FALSE (pn_flow_get_desktop_position (flow, "no-such-node",
                                                  NULL, NULL));

    g_remove (path);
    g_free (path);
    g_free (uuid);
    g_object_unref (flow);
}

/* How many times @needle occurs in @haystack.  Used to pin that exactly
 * one layout entry wrote a size. */
static gint
count_occurrences (const gchar *haystack, const gchar *needle)
{
    const gchar *p = haystack;
    gint         n = 0;

    while ((p = strstr (p, needle)) != NULL)
    {
        n++;
        p += strlen (needle);
    }
    return n;
}

/* A widget size is stored beside its placement, is independent of it
 * (either may be set first), and misses until one is actually given —
 * which is what lets a plot fall back to its default size. */
static void
test_desktop_size_roundtrip (void)
{
    PnFlow  *flow = pn_flow_new ();
    gdouble  w = -1, h = -1;
    gdouble  x = -1, y = -1;

    PN_CHECK_FALSE (pn_flow_get_desktop_size (flow, "abc", NULL, NULL));

    /* Placed but never resized: still no size of its own. */
    pn_flow_set_desktop_position (flow, "abc", 10.0, 20.0);
    PN_CHECK_FALSE (pn_flow_get_desktop_size (flow, "abc", NULL, NULL));

    pn_flow_set_desktop_size (flow, "abc", 320.0, 200.0);
    PN_CHECK (pn_flow_get_desktop_size (flow, "abc", &w, &h));
    PN_CHECK_NEAR (w, 320.0, 1e-9);
    PN_CHECK_NEAR (h, 200.0, 1e-9);

    /* The placement is untouched by the resize. */
    PN_CHECK (pn_flow_get_desktop_position (flow, "abc", &x, &y));
    PN_CHECK_NEAR (x, 10.0, 1e-9);
    PN_CHECK_NEAR (y, 20.0, 1e-9);

    /* Resized before ever being dragged: the entry is created at the
     * origin rather than dropped. */
    pn_flow_set_desktop_size (flow, "def", 100.0, 90.0);
    PN_CHECK (pn_flow_get_desktop_size (flow, "def", &w, &h));
    PN_CHECK_NEAR (w, 100.0, 1e-9);
    PN_CHECK_NEAR (h,  90.0, 1e-9);
    PN_CHECK (pn_flow_get_desktop_position (flow, "def", &x, &y));
    PN_CHECK_NEAR (x, 0.0, 1e-9);
    PN_CHECK_NEAR (y, 0.0, 1e-9);

    g_object_unref (flow);
}

/* A widget size survives a save/load, and a placement with no size of its
 * own writes no w/h at all — so a layout of nothing but row widgets saves
 * byte-identically to one written before sizes existed. */
static void
test_desktop_size_disk_roundtrip (void)
{
    PnFlow *flow  = pn_flow_new ();
    PnNode *sized = PN_NODE (pn_inject_new ());
    PnNode *plain = PN_NODE (pn_inject_new ());
    gchar  *sized_uuid;
    gchar  *plain_uuid;
    gchar  *path = NULL;
    gchar  *json = NULL;
    gint    fd;
    gdouble w = -1, h = -1;

    pn_flow_add_node (flow, sized);
    pn_flow_add_node (flow, plain);
    sized_uuid = g_strdup (pn_node_get_uuid (sized));
    plain_uuid = g_strdup (pn_node_get_uuid (plain));

    pn_flow_set_desktop_position (flow, sized_uuid, 12.0, 34.0);
    pn_flow_set_desktop_size     (flow, sized_uuid, 300.0, 180.0);
    pn_flow_set_desktop_position (flow, plain_uuid, 56.0, 78.0);

    fd = g_file_open_tmp ("pn-flow-desktop-XXXXXX.json", &path, NULL);
    PN_CHECK (fd >= 0);
    g_close (fd, NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));
    PN_CHECK (g_file_get_contents (path, &json, NULL, NULL));

    /* Exactly one entry carries a size. */
    PN_CHECK_CMPINT (count_occurrences (json, "\"w\""), ==, 1);
    g_free (json);
    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_file (flow, path, NULL));

    PN_CHECK (pn_flow_get_desktop_size (flow, sized_uuid, &w, &h));
    PN_CHECK_NEAR (w, 300.0, 1e-9);
    PN_CHECK_NEAR (h, 180.0, 1e-9);
    PN_CHECK_FALSE (pn_flow_get_desktop_size (flow, plain_uuid, NULL, NULL));

    g_remove (path);
    g_free (path);
    g_free (sized_uuid);
    g_free (plain_uuid);
    g_object_unref (flow);
}

/* A document that never touched the desktop layout writes none of its
 * keys, so existing worksheets keep saving exactly as they did. */
static void
test_desktop_layout_absent_when_untouched (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *node = PN_NODE (pn_inject_new ());
    gchar  *path = NULL;
    gchar  *json = NULL;
    gint    fd;

    pn_flow_add_node (flow, node);

    fd = g_file_open_tmp ("pn-flow-desktop-XXXXXX.json", &path, NULL);
    PN_CHECK (fd >= 0);
    g_close (fd, NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));
    PN_CHECK (g_file_get_contents (path, &json, NULL, NULL));

    PN_CHECK (strstr (json, "desktop_layout") == NULL);
    PN_CHECK (strstr (json, "desktop_window") == NULL);
    PN_CHECK (strstr (json, "desktop_editor_open") == NULL);

    g_free (json);
    g_remove (path);
    g_free (path);
    g_object_unref (flow);
}

/* Renaming a multi-input node's inputs dirties the flow: the names are
 * document data that round-trips to disk. */
static void
test_input_names_mark_dirty (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *node = PN_NODE (pn_expression2_new ());

    pn_flow_add_node (flow, node);
    pn_flow_set_modified (flow, FALSE);

    pn_node_set_input_name (node, 0, "price");
    PN_CHECK (pn_flow_is_modified (flow));

    g_object_unref (flow);
}

/* The per-input names of a multi-input node survive a save/load to disk,
 * alongside the input count.  Names left at their "valueN" default are
 * not written, but reload regenerates them, so every input reads back
 * with the right label. */
static void
test_input_names_disk_roundtrip (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *node = PN_NODE (pn_expression2_new ());
    gchar  *path = NULL;
    gint    fd;

    /* Four inputs; rename two and leave the others at their defaults. */
    g_object_set (node, "inputs", 4, NULL);
    pn_node_set_input_name (node, 0, "price");
    pn_node_set_input_name (node, 2, "quantity");

    pn_flow_add_node (flow, node);

    fd = g_file_open_tmp ("pn-flow-inputs-XXXXXX.json", &path, NULL);
    PN_CHECK (fd >= 0);
    g_close (fd, NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));
    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_file (flow, path, NULL));

    {
        PnNodeStore *nodes = pn_flow_get_nodes (flow);
        PnNode      *got;

        PN_CHECK_CMPINT (pn_node_store_get_length (nodes), ==, 1u);
        got = pn_node_store_get_node (nodes, 0);

        /* Input count round-tripped (via the subclass "inputs" prop)... */
        PN_CHECK_CMPINT (pn_node_get_n_inputs (got), ==, 4);

        /* ...and the custom names came back, with untouched inputs still
         * carrying their regenerated "valueN" default. */
        PN_CHECK_CMPSTR (pn_node_get_input_name (got, 0), ==, "price");
        PN_CHECK_CMPSTR (pn_node_get_input_name (got, 1), ==, "value2");
        PN_CHECK_CMPSTR (pn_node_get_input_name (got, 2), ==, "quantity");
        PN_CHECK_CMPSTR (pn_node_get_input_name (got, 3), ==, "value4");
    }

    g_remove (path);
    g_free (path);
    g_object_unref (flow);
}


/* A Graph node with "save-data" on carries its samples through a real
 * document save/load: the store lands in the file as an ordinary
 * property and the reloaded node comes back with the same series and
 * values, so reopening a worksheet no longer starts from a blank plot.
 * With the flag off the property is written empty — the default, and
 * what keeps a document from carrying a data set nobody asked for. */
static void
test_graph_saved_data_disk_roundtrip (void)
{
    PnFlow    *flow  = pn_flow_new ();
    PnGraph   *graph = pn_graph_new ();
    PnMessage *msg;
    gchar     *path  = NULL;
    gchar     *body  = NULL;
    gint       fd;
    guint      i;

    pn_flow_add_node (flow, PN_NODE (graph));
    g_object_set (graph, "save-data", TRUE, NULL);

    for (i = 0; i < 3; i++)
    {
        msg = pn_message_new (NULL, "alpha");
        pn_message_set_double (msg, "value", (gdouble) i + 0.5);
        pn_node_receive_message (PN_NODE (graph), msg);
        g_object_unref (msg);
    }

    fd = g_file_open_tmp ("pn-flow-graph-XXXXXX.json", &path, NULL);
    PN_CHECK (fd >= 0);
    g_close (fd, NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));

    /* The store really is in the file, not just in the object. */
    PN_CHECK (g_file_get_contents (path, &body, NULL, NULL));
    PN_CHECK (strstr (body, "saved-data") != NULL);
    g_free (body);

    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_file (flow, path, NULL));
    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 1u);

    {
        PnNode  *loaded = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
        PnGraph *g      = PN_GRAPH (loaded);
        guint    n_views = 0;
        PnGraphSeriesView *views;
        gboolean save = FALSE;

        g_object_get (g, "save-data", &save, NULL);
        PN_CHECK (save);
        PN_CHECK_CMPINT (pn_graph_get_series_count (g), ==, 1u);

        views = pn_graph_collect_series_sorted (g, &n_views);
        PN_CHECK_CMPINT (n_views, ==, 1u);
        PN_CHECK_CMPSTR (views[0].topic, ==, "alpha");
        PN_CHECK_CMPINT (views[0].series->sample_count, ==, 3u);
        {
            guint first = (views[0].series->sample_head + PN_GRAPH_SAMPLES - 3)
                          % PN_GRAPH_SAMPLES;
            PN_CHECK_NEAR (views[0].series->samples[first].value, 0.5, 1e-9);
        }
        g_free (views);
    }

    g_remove (path);
    g_free (path);
    g_object_unref (flow);
}

/* The same node with the flag left alone writes an empty store, whatever
 * it has collected. */
static void
test_graph_saved_data_off_writes_nothing (void)
{
    PnFlow    *flow  = pn_flow_new ();
    PnGraph   *graph = pn_graph_new ();
    PnMessage *msg;
    gchar     *path  = NULL;
    gchar     *body  = NULL;
    gint       fd;

    pn_flow_add_node (flow, PN_NODE (graph));

    msg = pn_message_new (NULL, "alpha");
    pn_message_set_double (msg, "value", 1.0);
    pn_node_receive_message (PN_NODE (graph), msg);
    g_object_unref (msg);

    fd = g_file_open_tmp ("pn-flow-graph-off-XXXXXX.json", &path, NULL);
    PN_CHECK (fd >= 0);
    g_close (fd, NULL);
    PN_CHECK (pn_flow_save_to_file (flow, path, NULL));

    PN_CHECK (g_file_get_contents (path, &body, NULL, NULL));
    PN_CHECK (strstr (body, "\"saved-data\" : \"\"") != NULL);
    g_free (body);

    g_remove (path);
    g_free (path);
    g_object_unref (flow);
}

/* Return the single wire of @flow whose source is @src, or NULL. */
static PnWire *
wire_from (PnFlow *flow, PnNode *src)
{
    PnWireStore *wires = pn_flow_get_wires (flow);
    guint        i;

    for (i = 0; i < pn_wire_store_get_length (wires); i++)
    {
        PnWire *w = pn_wire_store_get_wire (wires, i);
        if (pn_wire_get_source (w) == src)
            return w;
    }
    return NULL;
}

/* A wire hanging off output 2 of a multi-output node keeps its source
 * port through a save/load and through copy/paste, while a wire off an
 * ordinary output writes no "source_output" member at all, so existing
 * documents stay byte-identical. */
static void
test_source_output_roundtrip (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *sr   = PN_NODE (pn_shift_register_new ());
    PnNode *mid  = PN_NODE (pn_shift_register_new ());
    PnNode *dst  = PN_NODE (pn_expression2_new ());
    PnWire *wire;
    gchar  *json;
    GList  *pasted;

    pn_node_set_name (sr,  "sr");
    pn_node_set_name (mid, "mid");
    pn_node_set_name (dst, "dst");
    pn_flow_add_node (flow, sr);
    pn_flow_add_node (flow, mid);
    pn_flow_add_node (flow, dst);

    wire = pn_wire_new_ports (sr, 2, dst, 1);
    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    g_object_unref (wire);
    wire = pn_wire_new (mid, dst);
    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    g_object_unref (wire);

    json = pn_flow_to_string (flow);
    PN_CHECK (strstr (json, "\"source_output\"") != NULL);
    /* Exactly one wire carries the member. */
    PN_CHECK (strstr (strstr (json, "\"source_output\"") + 1,
                      "\"source_output\"") == NULL);
    g_object_unref (flow);

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    g_free (json);

    {
        PnNodeStore *nodes = pn_flow_get_nodes (flow);
        PnNode      *got_sr = NULL, *got_mid = NULL;
        guint        i;

        for (i = 0; i < pn_node_store_get_length (nodes); i++)
        {
            PnNode *n = pn_node_store_get_node (nodes, i);
            if (g_strcmp0 (pn_node_get_name (n), "sr") == 0)  got_sr  = n;
            if (g_strcmp0 (pn_node_get_name (n), "mid") == 0) got_mid = n;
        }
        PN_CHECK (got_sr != NULL && got_mid != NULL);

        wire = wire_from (flow, got_sr);
        PN_CHECK (wire != NULL);
        PN_CHECK_CMPINT (pn_wire_get_source_output (wire), ==, 2);
        PN_CHECK_CMPINT (pn_wire_get_target_input  (wire), ==, 1);

        wire = wire_from (flow, got_mid);
        PN_CHECK (wire != NULL);
        PN_CHECK_CMPINT (pn_wire_get_source_output (wire), ==, 0);

        /* Copy sr + dst and paste them: the pasted wire keeps port 2. */
        {
            GList *subset = NULL;
            PnNode *got_dst = NULL;

            for (i = 0; i < pn_node_store_get_length (nodes); i++)
            {
                PnNode *n = pn_node_store_get_node (nodes, i);
                if (g_strcmp0 (pn_node_get_name (n), "dst") == 0)
                    got_dst = n;
            }
            subset = g_list_append (subset, got_sr);
            subset = g_list_append (subset, got_dst);
            json   = pn_flow_serialize_nodes (flow, subset);
            g_list_free (subset);
        }
    }

    pasted = pn_flow_paste_from_string (flow, json, 20.0, 20.0, NULL);
    g_free (json);
    PN_CHECK_CMPINT (g_list_length (pasted), ==, 2u);
    {
        GList *l;
        for (l = pasted; l != NULL; l = l->next)
            if (PN_IS_SHIFT_REGISTER (l->data))
            {
                wire = wire_from (flow, l->data);
                PN_CHECK (wire != NULL);
                if (wire != NULL)
                    PN_CHECK_CMPINT (pn_wire_get_source_output (wire), ==, 2);
            }
    }
    g_list_free (pasted);

    g_object_unref (flow);
}

/* Replace the single occurrence of @from in @json with @to (in place,
 * returning the new string). */
static gchar *
json_replace (gchar *json, const gchar *from, const gchar *to)
{
    gchar **parts = g_strsplit (json, from, -1);
    gchar  *out;

    PN_CHECK_CMPINT (g_strv_length (parts), ==, 2u);
    out = g_strjoinv (to, parts);
    g_strfreev (parts);
    g_free (json);
    return out;
}

static guint
n_problems (PnFlow *flow)
{
    return g_strv_length ((gchar **) pn_flow_get_load_problems (flow));
}

/* Does one of the load problems contain @text? */
static gboolean
has_problem (PnFlow *flow, const gchar *text)
{
    const gchar *const *line = pn_flow_get_load_problems (flow);

    for (; *line != NULL; line++)
        if (strstr (*line, text) != NULL)
            return TRUE;
    return FALSE;
}

/* A file saved before port-count pruning can carry wires on outputs /
 * inputs the node no longer has.  Load and paste drop exactly those. */
static void
test_load_drops_stale_port_wires (void)
{
    PnFlow *flow = pn_flow_new ();
    PnNode *sr   = PN_NODE (pn_shift_register_new ());
    PnNode *dst  = PN_NODE (pn_expression2_new ());
    PnWire *wire;
    gchar  *json;
    GList  *pasted;

    g_object_set (sr,  "outputs", 4, NULL);
    g_object_set (dst, "inputs",  3, NULL);
    pn_node_set_name (sr,  "sr");
    pn_node_set_name (dst, "dst");
    pn_flow_add_node (flow, sr);
    pn_flow_add_node (flow, dst);

    wire = pn_wire_new_ports (sr, 1, dst, 1);      /* in range: kept   */
    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    g_object_unref (wire);
    wire = pn_wire_new_ports (sr, 3, dst, 0);      /* stale output 4   */
    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    g_object_unref (wire);
    wire = pn_wire_new_ports (sr, 0, dst, 2);      /* stale input 3    */
    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    g_object_unref (wire);

    json = pn_flow_to_string (flow);
    g_object_unref (flow);

    /* Forge the stale file: lower the counts but keep all three wires. */
    json = json_replace (json, "\"outputs\" : 4", "\"outputs\" : 2");
    json = json_replace (json, "\"inputs\" : 3",  "\"inputs\" : 2");

    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 1u);
    PN_CHECK_CMPINT (n_problems (flow), ==, 2u);
    PN_CHECK (has_problem (flow, "Wire from \"sr\" (PnShiftRegister) to "
                                 "\"dst\" (PnExpression2) dropped: \"sr\" "
                                 "(PnShiftRegister) has no output 4"));
    PN_CHECK (has_problem (flow, "\"dst\" (PnExpression2) has no input 3"));
    wire = pn_wire_store_get_wire (pn_flow_get_wires (flow), 0);
    PN_CHECK_CMPINT (pn_wire_get_source_output (wire), ==, 1);
    PN_CHECK_CMPINT (pn_wire_get_target_input  (wire), ==, 1);

    /* Pasting the same stale document adds only the in-range wire. */
    pasted = pn_flow_paste_from_string (flow, json, 20.0, 20.0, NULL);
    PN_CHECK_CMPINT (g_list_length (pasted), ==, 2u);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 2u);
    g_list_free (pasted);

    g_free (json);
    g_object_unref (flow);
}

/* Names of inputs that the node does not have are dropped and reported,
 * whatever the index is: it must not size an array, nor wrap around to an
 * input that exists. */
static void
test_load_drops_stale_input_names (void)
{
    static const gchar json[] =
        "{\"nodes\": [{\"type\": \"PnExpression2\", \"name\": \"calc\","
        "  \"properties\": {\"inputs\": 3},"
        "  \"input-names\": {\"0\": \"first\", \"2\": \"last\","
        "    \"3\": \"stale\", \"10000000\": \"far\","
        "    \"4294967296\": \"wrapped\","
        "    \"9223372036854775807\": \"huge\"}}]}";
    PnFlow *flow = pn_flow_new ();
    PnNode *node;
    GList  *pasted;

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 1u);
    node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
    PN_CHECK_CMPINT (pn_node_get_n_inputs (node), ==, 3);
    PN_CHECK_CMPSTR (pn_node_get_input_name (node, 0), ==, "first");
    PN_CHECK_CMPSTR (pn_node_get_input_name (node, 1), ==, "value2");
    PN_CHECK_CMPSTR (pn_node_get_input_name (node, 2), ==, "last");

    PN_CHECK_CMPINT (n_problems (flow), ==, 4u);
    PN_CHECK (has_problem (flow, "\"calc\" (PnExpression2): name \"stale\" "
                                 "dropped: there is no input 4"));
    PN_CHECK (has_problem (flow, "there is no input 10000001"));
    PN_CHECK (has_problem (flow, "there is no input 4294967297"));
    PN_CHECK (has_problem (flow, "there is no input 9223372036854775808"));

    /* The name is gone, not waiting for the input to appear. */
    g_object_set (node, "inputs", 4, NULL);
    PN_CHECK_CMPSTR (pn_node_get_input_name (node, 3), ==, "value4");

    pasted = pn_flow_paste_from_string (flow, json, 20.0, 20.0, NULL);
    PN_CHECK_CMPINT (g_list_length (pasted), ==, 1u);
    PN_CHECK_CMPSTR (pn_node_get_input_name (pasted->data, 0), ==, "first");
    PN_CHECK_CMPINT (n_problems (flow), ==, 4u);
    g_list_free (pasted);

    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Members and properties unknown here                                */
/* ------------------------------------------------------------------ */

#define UUID_A "11111111-1111-4111-8111-111111111111"
#define UUID_B "22222222-2222-4222-8222-222222222222"

/* Something unknown at every level that keeps it. */
static const gchar extras_json[] =
    "{\"format\": \"pipnode\", \"version\": 1, \"origin\": {\"app\": [1, 2]},"
    " \"nodes\": ["
    "  {\"type\": \"PnInject\", \"uuid\": \"" UUID_A "\", \"name\": \"a\","
    "   \"note\": \"mine\","
    "   \"properties\": {\"text\": \"hi\", \"zebra\": {\"k\": null},"
    "                    \"icon\": \"x\"}},"
    "  {\"type\": \"PnGraph\", \"uuid\": \"" UUID_B "\", \"name\": \"b\"}],"
    " \"connections\": [{\"source_id\": \"" UUID_A "\","
    "                    \"target_id\": \"" UUID_B "\", \"bend\": 4.5}]}";

/* Are the extras of node a, and of the last wire, in @json? */
static void
check_node_and_wire_extras (const gchar *json, const gchar *uuid)
{
    JsonNode   *root = json_from_string (json, NULL);
    JsonObject *obj  = json_node_get_object (root);
    JsonArray  *arr  = json_object_get_array_member (obj, "nodes");
    guint       seen = 0;
    guint       i;

    for (i = 0; i < json_array_get_length (arr); i++)
    {
        JsonObject *node = json_array_get_object_element (arr, i);
        JsonObject *props;

        if (g_strcmp0 (json_object_get_string_member (node, "uuid"),
                       uuid) != 0)
            continue;
        seen++;
        PN_CHECK_CMPSTR (json_object_get_string_member (node, "note"),
                         ==, "mine");
        props = json_object_get_object_member (node, "properties");
        PN_CHECK (json_object_has_member (props, "zebra"));
        PN_CHECK (json_object_has_member (
                json_object_get_object_member (props, "zebra"), "k"));
        PN_CHECK_CMPSTR (json_object_get_string_member (props, "icon"),
                         ==, "x");
    }
    PN_CHECK_CMPINT (seen, ==, 1u);

    arr = json_object_get_array_member (obj, "connections");
    PN_CHECK_NEAR (json_object_get_double_member (
            json_array_get_object_element (
                    arr, json_array_get_length (arr) - 1), "bend"),
            4.5, 1e-9);
    json_node_unref (root);
}

static void
test_extras_roundtrip (void)
{
    PnFlow    *flow = pn_flow_new ();
    PnHistory *history;
    gchar     *json;
    gchar     *again;

    PN_CHECK (pn_flow_load_from_data (flow, extras_json, NULL));
    json = pn_flow_to_string (flow);
    check_node_and_wire_extras (json, UUID_A);
    PN_CHECK (strstr (json, "\"origin\"") != NULL);

    /* A known value is ours, whatever else is kept. */
    g_object_set (pn_node_store_get_node (pn_flow_get_nodes (flow), 0),
                  "text", "changed", NULL);
    history = pn_flow_get_history (flow);
    pn_history_commit_now (history);
    again = pn_flow_to_string (flow);
    PN_CHECK (strstr (again, "\"changed\"") != NULL);
    check_node_and_wire_extras (again, UUID_A);
    g_free (again);

    pn_history_undo (history);
    again = pn_flow_to_string (flow);
    PN_CHECK_CMPSTR (again, ==, json);
    g_free (again);

    /* The next document has none of them. */
    pn_flow_clear (flow);
    again = pn_flow_to_string (flow);
    PN_CHECK (strstr (again, "\"origin\"") == NULL);
    g_free (again);

    g_free (json);
    g_object_unref (flow);
}

static void
test_extras_paste (void)
{
    PnFlow *flow  = pn_flow_new ();
    PnFlow *other = pn_flow_new ();
    GList  *nodes = NULL;
    GList  *pasted;
    gchar  *json;

    PN_CHECK (pn_flow_load_from_data (flow, extras_json, NULL));
    nodes = g_list_append (nodes, pn_node_store_get_node (
            pn_flow_get_nodes (flow), 0));
    nodes = g_list_append (nodes, pn_node_store_get_node (
            pn_flow_get_nodes (flow), 1));
    json = pn_flow_serialize_nodes (flow, nodes);
    g_list_free (nodes);
    /* The document's own extras are not the nodes'. */
    PN_CHECK (strstr (json, "\"origin\"") == NULL);

    pasted = pn_flow_paste_from_string (other, json, 0.0, 0.0, NULL);
    g_free (json);
    PN_CHECK_CMPINT (g_list_length (pasted), ==, 2u);
    json = pn_flow_to_string (other);
    check_node_and_wire_extras (json, pn_node_get_uuid (pasted->data));
    g_list_free (pasted);

    /* Pasting a whole file does not either. */
    pasted = pn_flow_paste_from_string (other, extras_json, 0.0, 0.0, NULL);
    g_list_free (pasted);
    g_free (json);
    json = pn_flow_to_string (other);
    PN_CHECK (strstr (json, "\"origin\"") == NULL);
    g_free (json);

    g_object_unref (other);
    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Type names of peth-nodes                                           */
/* ------------------------------------------------------------------ */

/* A node we have too is loaded by its peth-nodes name and saved by ours. */
static void
test_type_alias (void)
{
    static const gchar json[] =
        "{\"format\": \"pipnode\", \"version\": 1, \"nodes\": ["
        "  {\"type\": \"PnInject\", \"uuid\": \"" UUID_A "\"},"
        "  {\"type\": \"PethInverter\", \"uuid\": \"" UUID_B "\"}],"
        " \"connections\": [{\"source_id\": \"" UUID_A "\","
        "                    \"target_id\": \"" UUID_B "\"}]}";
    PnFlow *flow = pn_flow_new ();
    gchar  *saved;

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (n_problems (flow), ==, 0u);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 1u);
    PN_CHECK_CMPSTR (G_OBJECT_TYPE_NAME (pn_node_store_get_node (
                             pn_flow_get_nodes (flow), 1)),
                     ==, "PnInverter");

    saved = pn_flow_to_string (flow);
    PN_CHECK (strstr (saved, "\"PnInverter\"") != NULL);
    PN_CHECK (strstr (saved, "PethInverter") == NULL);

    g_free (saved);
    g_object_unref (flow);
}

/* A node only peth-nodes has keeps its name, the old one with Pn too. */
static void
test_type_foreign (void)
{
    static const gchar json[] =
        "{\"format\": \"pipnode\", \"version\": 1, \"nodes\": ["
        "  {\"type\": \"PnZigbeeEvent\", \"uuid\": \"" UUID_A "\"},"
        "  {\"type\": \"PethZigbeeEvent\", \"uuid\": \"" UUID_B "\"}],"
        " \"connections\": []}";
    PnFlow *flow = pn_flow_new ();
    gchar  *saved;
    guint   i;

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (n_problems (flow), ==, 2u);
    PN_CHECK (has_problem (flow, "unknown node type \"PnZigbeeEvent\""));
    PN_CHECK (has_problem (flow, "unknown node type \"PethZigbeeEvent\""));
    for (i = 0; i < 2; i++)
        PN_CHECK (PN_IS_PLACEHOLDER (pn_node_store_get_node (
                pn_flow_get_nodes (flow), i)));

    saved = pn_flow_to_string (flow);
    PN_CHECK (strstr (saved, "\"PnZigbeeEvent\"") != NULL);
    PN_CHECK (strstr (saved, "\"PethZigbeeEvent\"") != NULL);

    g_free (saved);
    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Zigbee nodes without a Source and Sink                             */
/* ------------------------------------------------------------------ */

/* Stands in for the Zigbee plugin's switch, which is not loaded here. */
typedef struct { PnNode parent_instance; gchar *device; } PnZigbeeSwitch;
typedef struct { PnNodeClass parent_class; } PnZigbeeSwitchClass;

GType pn_zigbee_switch_get_type (void);
G_DEFINE_TYPE (PnZigbeeSwitch, pn_zigbee_switch, PN_TYPE_NODE)

static void
pn_zigbee_switch_get_property (GObject *object, guint id, GValue *value,
                               GParamSpec *pspec)
{
    (void) id;
    (void) pspec;
    g_value_set_string (value, ((PnZigbeeSwitch *) object)->device);
}

static void
pn_zigbee_switch_set_property (GObject *object, guint id, const GValue *value,
                               GParamSpec *pspec)
{
    PnZigbeeSwitch *self = (PnZigbeeSwitch *) object;

    (void) id;
    (void) pspec;
    g_free (self->device);
    self->device = g_value_dup_string (value);
}

static void
pn_zigbee_switch_finalize (GObject *object)
{
    g_free (((PnZigbeeSwitch *) object)->device);
    G_OBJECT_CLASS (pn_zigbee_switch_parent_class)->finalize (object);
}

static void
pn_zigbee_switch_class_init (PnZigbeeSwitchClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS (klass);

    object_class->get_property = pn_zigbee_switch_get_property;
    object_class->set_property = pn_zigbee_switch_set_property;
    object_class->finalize     = pn_zigbee_switch_finalize;
    PN_NODE_CLASS (klass)->class_name = "Zigbee Switch";
    g_object_class_install_property (object_class, 1, g_param_spec_string (
            "device", "Device", "Device", NULL,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
}

static void
pn_zigbee_switch_init (PnZigbeeSwitch *self)
{
    pn_node_set_has_input  (PN_NODE (self), TRUE);
    pn_node_set_has_output (PN_NODE (self), TRUE);
}

#define UUID_C "33333333-3333-4333-8333-333333333333"
#define UUID_D "44444444-4444-4444-8444-444444444444"

/* An @upstream node, an inverter, the switch with @props, a @downstream
 * node, wired in this order. */
static gchar *
zigbee_sheet (const gchar *format, const gchar *upstream, const gchar *props,
              const gchar *downstream)
{
    return g_strdup_printf (
        "{\"format\": \"%s\", \"version\": 1, \"nodes\": ["
        " {\"type\": \"%s\", \"uuid\": \"" UUID_A "\"},"
        " {\"type\": \"PnInverter\", \"uuid\": \"" UUID_B "\"},"
        " {\"type\": \"PnZigbeeSwitch\", \"uuid\": \"" UUID_C "\","
        "  \"name\": \"lamp\", \"properties\": {%s}},"
        " {\"type\": \"%s\", \"uuid\": \"" UUID_D "\"}],"
        " \"connections\": ["
        " {\"source_id\": \"" UUID_A "\", \"target_id\": \"" UUID_B "\"},"
        " {\"source_id\": \"" UUID_B "\", \"target_id\": \"" UUID_C "\"},"
        " {\"source_id\": \"" UUID_C "\", \"target_id\": \"" UUID_D "\"}]}",
        format, upstream, props, downstream);
}

static void
check_zigbee_sheet (const gchar *upstream, const gchar *props,
                    const gchar *downstream, gboolean no_source,
                    gboolean no_sink)
{
    PnFlow *flow = pn_flow_new ();
    gchar  *json = zigbee_sheet ("pipnode", upstream, props, downstream);

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (n_problems (flow), ==,
                     (no_source ? 1u : 0u) + (no_sink ? 1u : 0u));
    PN_CHECK (has_problem (flow, "\"lamp\" (PnZigbeeSwitch) hears nothing")
              == no_source);
    PN_CHECK (has_problem (flow, "\"lamp\" (PnZigbeeSwitch) cannot switch")
              == no_sink);
    g_free (json);
    g_object_unref (flow);
}

static void
test_zigbee_wiring (void)
{
    static const gchar device[] = "\"device\": \"0xa4c13860befb28ec\"";
    PnFlow *flow = pn_flow_new ();
    gchar  *json;

    pn_node_factory_register (pn_node_factory_get_default (),
                              pn_zigbee_switch_get_type ());

    check_zigbee_sheet ("PnInject", device, "PnDebug",    TRUE,  TRUE);
    check_zigbee_sheet ("PnMqtt",   device, "PnDebug",    FALSE, TRUE);
    check_zigbee_sheet ("PnInject", device, "PnMqttSink", TRUE,  FALSE);
    check_zigbee_sheet ("PnMqtt",   device, "PnMqttSink", FALSE, FALSE);

    /* Where a jump leads is not followed, so nothing is claimed. */
    check_zigbee_sheet ("PnJumpOut", device, "PnJumpIn",  FALSE, FALSE);

    /* Not from peth-nodes. */
    check_zigbee_sheet ("PnInject", "",               "PnDebug", FALSE, FALSE);
    check_zigbee_sheet ("PnInject", "\"device\": \"\"", "PnDebug",
                        FALSE, FALSE);

    /* A pasted worksheet is told about, nodes copied in pipnode are not. */
    json = zigbee_sheet ("pipnode", "PnInject", device, "PnDebug");
    g_list_free (pn_flow_paste_from_string (flow, json, 0.0, 0.0, NULL));
    PN_CHECK_CMPINT (n_problems (flow), ==, 2u);
    g_free (json);
    g_object_unref (flow);

    flow = pn_flow_new ();
    json = zigbee_sheet ("pipnode-clipboard", "PnInject", device, "PnDebug");
    g_list_free (pn_flow_paste_from_string (flow, json, 0.0, 0.0, NULL));
    PN_CHECK_CMPINT (n_problems (flow), ==, 0u);
    g_free (json);
    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Sensor nodes of peth-nodes                                         */
/* ------------------------------------------------------------------ */

/* Stands in for the Zigbee plugin's sensor, which is not loaded here. */
typedef struct { PnNode parent_instance; gchar *text[5]; } PnZigbeeSensor;
typedef struct { PnNodeClass parent_class; } PnZigbeeSensorClass;

GType pn_zigbee_sensor_get_type (void);
G_DEFINE_TYPE (PnZigbeeSensor, pn_zigbee_sensor, PN_TYPE_NODE)

static void
pn_zigbee_sensor_get_property (GObject *object, guint id, GValue *value,
                               GParamSpec *pspec)
{
    (void) pspec;
    g_value_set_string (value, ((PnZigbeeSensor *) object)->text[id]);
}

static void
pn_zigbee_sensor_set_property (GObject *object, guint id, const GValue *value,
                               GParamSpec *pspec)
{
    PnZigbeeSensor *self = (PnZigbeeSensor *) object;

    (void) pspec;
    g_free (self->text[id]);
    self->text[id] = g_value_dup_string (value);
}

static void
pn_zigbee_sensor_finalize (GObject *object)
{
    guint i;

    for (i = 0; i < 5; i++)
        g_free (((PnZigbeeSensor *) object)->text[i]);
    G_OBJECT_CLASS (pn_zigbee_sensor_parent_class)->finalize (object);
}

static void
pn_zigbee_sensor_class_init (PnZigbeeSensorClass *klass)
{
    static const gchar *const names[] = {
        NULL, "friendly-name", "device", "property", "mode",
    };
    GObjectClass *object_class = G_OBJECT_CLASS (klass);
    guint         i;

    object_class->get_property = pn_zigbee_sensor_get_property;
    object_class->set_property = pn_zigbee_sensor_set_property;
    object_class->finalize     = pn_zigbee_sensor_finalize;
    PN_NODE_CLASS (klass)->class_name = "Zigbee Sensor";
    for (i = 1; i < G_N_ELEMENTS (names); i++)
        g_object_class_install_property (object_class, i, g_param_spec_string (
                names[i], names[i], names[i], NULL,
                G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
}

static void
pn_zigbee_sensor_init (PnZigbeeSensor *self)
{
    pn_node_set_has_input  (PN_NODE (self), TRUE);
    pn_node_set_has_output (PN_NODE (self), TRUE);
}

/* A sheet of one @type node with @props, wired to a debug node. */
static PnFlow *
load_sensor (const gchar *type, const gchar *props)
{
    PnFlow *flow = pn_flow_new ();
    gchar  *json = g_strdup_printf (
        "{\"format\": \"pipnode\", \"version\": 1, \"nodes\": ["
        " {\"type\": \"%s\", \"uuid\": \"" UUID_A "\", \"name\": \"s\","
        "  \"position\": {\"x\": 7, \"y\": 8}, \"later\": 1%s},"
        " {\"type\": \"PnDebug\", \"uuid\": \"" UUID_B "\"}],"
        " \"connections\": [{\"source_id\": \"" UUID_A "\","
        "                    \"target_id\": \"" UUID_B "\"}]}", type, props);

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 1u);
    g_free (json);
    return flow;
}

static void
check_sensor (const gchar *type, const gchar *props, const gchar *device,
              const gchar *property, const gchar *mode)
{
    PnFlow         *flow = load_sensor (type, props);
    PnNode         *node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
    gchar          *saved;

    PN_CHECK_CMPSTR (G_OBJECT_TYPE_NAME (node), ==, "PnZigbeeSensor");
    PN_CHECK_CMPSTR (pn_node_get_uuid (node), ==, UUID_A);
    PN_CHECK_CMPSTR (pn_node_get_name (node), ==, "s");
    if (G_OBJECT_TYPE (node) == pn_zigbee_sensor_get_type ())
    {
        PnZigbeeSensor *sensor = (PnZigbeeSensor *) node;

        PN_CHECK_CMPSTR (sensor->text[2], ==, device);
        PN_CHECK_CMPSTR (sensor->text[3], ==, property);
        PN_CHECK_CMPSTR (sensor->text[4], ==, mode);
    }

    /* It has no source there, with or without a device. */
    PN_CHECK_CMPINT (n_problems (flow), ==, 1u);
    PN_CHECK (has_problem (flow, "\"s\" (PnZigbeeSensor) hears nothing"));

    /* Saved as ours, with what we do not know kept. */
    saved = pn_flow_to_string (flow);
    PN_CHECK (strstr (saved, "\"PnZigbeeSensor\"") != NULL);
    PN_CHECK (strstr (saved, "PethZigbee") == NULL);
    PN_CHECK (strstr (saved, "\"reading\"") == NULL);
    PN_CHECK (strstr (saved, "\"later\"") != NULL);

    g_free (saved);
    g_object_unref (flow);
}

static void
test_foreign_sensors (void)
{
    static const gchar device[] =
        ", \"properties\": {\"device\": \"0x01\", \"mode\": \"Opens\"}";
    PnFlow *flow;
    gchar  *saved;

    /* Without the plugin the entry is kept as it is. */
    flow = load_sensor ("PethZigbeeContact", device);
    PN_CHECK (PN_IS_PLACEHOLDER (pn_node_store_get_node (
            pn_flow_get_nodes (flow), 0)));
    saved = pn_flow_to_string (flow);
    PN_CHECK (strstr (saved, "\"PethZigbeeContact\"") != NULL);
    PN_CHECK (strstr (saved, "\"Opens\"") != NULL);
    g_free (saved);
    g_object_unref (flow);

    pn_node_factory_register (pn_node_factory_get_default (),
                              pn_zigbee_sensor_get_type ());

    check_sensor ("PethZigbeeContact", device, "0x01", "contact", "Begins");
    check_sensor ("PethZigbeeContact",
                  ", \"properties\": {\"mode\": \"Closes\"}",
                  NULL, "contact", "Ends");
    check_sensor ("PethZigbeeMotion",
                  ", \"properties\": {\"mode\": \"Motion begins\"}",
                  NULL, "occupancy, presence", "Begins");
    check_sensor ("PethZigbeeSmoke",
                  ", \"properties\": {\"mode\": \"Smoke ends\"}",
                  NULL, "smoke", "Ends");
    check_sensor ("PethZigbeeGas",
                  ", \"properties\": {\"mode\": \"Both\"}",
                  NULL, "gas", "Both");
    check_sensor ("PethZigbeeGas", "", NULL, "gas", "Both");
    check_sensor ("PethZigbeeSensor",
                  ", \"properties\": {\"device\": \"0x02\","
                  " \"reading\": \"humidity\"}",
                  "0x02", "humidity", NULL);
    check_sensor ("PethZigbeeSensor", "", NULL, "temperature", NULL);

    /* One of our own, for every device, is told nothing about. */
    flow = load_sensor ("PnZigbeeSensor", "");
    PN_CHECK_CMPINT (n_problems (flow), ==, 0u);
    g_object_unref (flow);
}

/* Stands in for the Zigbee plugin's offline alarm. */
typedef struct { PnNode parent_instance; } PnZigbeeSilence;
typedef struct { PnNodeClass parent_class; } PnZigbeeSilenceClass;

GType pn_zigbee_silence_get_type (void);
G_DEFINE_TYPE (PnZigbeeSilence, pn_zigbee_silence, PN_TYPE_NODE)

static void
pn_zigbee_silence_class_init (PnZigbeeSilenceClass *klass)
{
    PN_NODE_CLASS (klass)->class_name = "Zigbee Offline Alarm";
}

static void
pn_zigbee_silence_init (PnZigbeeSilence *self)
{
    pn_node_set_has_input (PN_NODE (self), TRUE);
    pn_node_set_n_outputs (PN_NODE (self), 2);
}

/* The name of a plugin's node is known only while the plugin is there. */
static void
test_type_alias_plugin (void)
{
    PnFlow *flow = load_sensor ("PethZigbeeSilence", "");
    gchar  *saved;

    PN_CHECK (PN_IS_PLACEHOLDER (pn_node_store_get_node (
            pn_flow_get_nodes (flow), 0)));
    saved = pn_flow_to_string (flow);
    PN_CHECK (strstr (saved, "\"PethZigbeeSilence\"") != NULL);
    g_free (saved);
    g_object_unref (flow);

    pn_node_factory_register (pn_node_factory_get_default (),
                              pn_zigbee_silence_get_type ());

    flow = load_sensor ("PethZigbeeSilence", "");
    PN_CHECK_CMPSTR (G_OBJECT_TYPE_NAME (pn_node_store_get_node (
                             pn_flow_get_nodes (flow), 0)),
                     ==, "PnZigbeeSilence");
    saved = pn_flow_to_string (flow);
    PN_CHECK (strstr (saved, "\"PnZigbeeSilence\"") != NULL);
    PN_CHECK (strstr (saved, "PethZigbeeSilence") == NULL);
    g_free (saved);
    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Load problems                                                      */
/* ------------------------------------------------------------------ */

static void
on_load_problems (PnFlow *flow, const gchar *const *lines, gpointer data)
{
    gint *last = data;
    (void) flow;
    *last = (gint) g_strv_length ((gchar **) lines);
}

static void
test_problem_kinds (void)
{
    static const gchar json[] =
        "{\"nodes\": [7,"
        "  {\"type\": \"PnNoSuchNode\", \"name\": \"lost\"},"
        "  {\"type\": \"PnDebug\", \"name\": \"dbg\","
        "   \"properties\": {\"format\": \"no-such-format\"}},"
        "  {\"type\": \"PnInject\", \"name\": \"inj\"},"
        "  {\"type\": \"PnInject\", \"name\": \"far\", \"worksheet\": \"S2\"}],"
        " \"connections\": [\"x\","
        "  {\"source\": \"inj\", \"target\": \"dbg\"},"
        "  {\"source\": \"inj\", \"target\": \"nobody\"},"
        "  {\"source\": \"far\", \"target\": \"dbg\"},"
        "  {\"source\": \"inj\", \"target\": \"dbg\", \"target_input\": 1}],"
        " \"globals\": {\"g1\": 5, \"g2\": {\"type\": \"date\", \"value\": 1}},"
        " \"panel_layout\": {\"p1\": {\"x\": 1}}}";
    PnFlow *flow = pn_flow_new ();
    gint    last = -1;

    g_signal_connect (flow, "load-problems",
                      G_CALLBACK (on_load_problems), &last);
    PN_CHECK_CMPINT (n_problems (flow), ==, 0u);

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK (has_problem (flow, "Node entry 1 dropped"));
    PN_CHECK (has_problem (flow, "\"lost\": unknown node type "
                                 "\"PnNoSuchNode\""));
    PN_CHECK (has_problem (flow, "\"dbg\" (PnDebug): \"no-such-format\" is no "
                                 "value for \"format\""));
    PN_CHECK (has_problem (flow, "Wire entry 1 dropped"));
    PN_CHECK (has_problem (flow, "from inj to nobody"));
    PN_CHECK (has_problem (flow, "different sheets"));
    PN_CHECK (has_problem (flow, "has no input 2"));
    PN_CHECK (has_problem (flow, "global \"g1\""));
    PN_CHECK (has_problem (flow, "global \"g2\""));
    PN_CHECK (has_problem (flow, "\"p1\" in \"panel_layout\""));
    PN_CHECK_CMPINT (n_problems (flow), ==, 10u);
    PN_CHECK_CMPINT (last, ==, 10);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 1u);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));
    g_object_unref (flow);
}

/* A part of the document that has the wrong JSON type is told, not just
 * left out, and what is around it still loads. */
static void
test_wrong_types (void)
{
#define INJECT "\"nodes\": [{\"type\": \"PnInject\", \"name\": \"inj\""
#define DEBUG  "{\"type\": \"PnDebug\", \"name\": \"dbg\"}"
    static const struct {
        const gchar *json;
        const gchar *problem;
        guint        n_nodes;
    } cases[] = {
        { "{" INJECT "}], \"connections\": {\"a\": 1}}",
          "\"connections\" dropped: not a list", 1 },
        { "{" INJECT ", \"properties\": [1]}]}",
          "\"inj\" (PnInject): \"properties\" dropped: not an object", 1 },
        { "{" INJECT ", \"position\": 5}]}",
          "\"inj\" (PnInject): \"position\" dropped", 1 },
        { "{" INJECT ", \"position\": {\"x\": [], \"y\": 1}}]}",
          "[] is no value for \"x\"", 1 },
        { "{" INJECT ", \"disabled\": \"maybe\"}]}",
          "\"maybe\" is no value for \"disabled\"", 1 },
        { "{" INJECT ", \"uuid\": {}}]}",
          "{} is no value for \"uuid\"", 1 },
        { "{" INJECT ", \"worksheet\": [\"S\"]}]}",
          "[\"S\"] is no value for \"worksheet\"", 1 },
        { "{" INJECT ", \"topic\": {}}]}",
          "{} is no value for \"topic\"", 1 },
        { "{\"nodes\": [{\"type\": \"PnInject\", \"name\": []}]}",
          "PnInject: [] is no value for \"name\"", 1 },
        { "{" INJECT ", \"input-names\": []}]}",
          "\"input-names\" dropped: not an object", 1 },
        { "{" INJECT ", \"input-names\": {\"first\": \"a\"}}]}",
          "malformed entry \"first\" in \"input-names\"", 1 },
        { "{" INJECT "}, " DEBUG "], \"connections\": [{\"source\": \"inj\","
          " \"target\": \"dbg\", \"target_input\": \"x\"}]}",
          "Wire entry 1 dropped: \"x\" is no value for \"target_input\"",
          2 },
        { "{" INJECT "}, " DEBUG "], \"connections\": [{\"source\": \"inj\","
          " \"target\": \"dbg\", \"source_output\": 4294967296}]}",
          "4294967296 is no value for \"source_output\"", 2 },
        { "{" INJECT "}, " DEBUG "], \"connections\": [{\"source\": {},"
          " \"target\": \"dbg\"}]}",
          "from ? to dbg", 2 },
        { "{" INJECT "}], \"sheets\": \"S\"}",
          "\"sheets\" dropped: not a list", 1 },
        { "{" INJECT "}], \"sheets\": [\"S\", {}]}",
          "Sheet entry 2 dropped", 1 },
        { "{" INJECT "}], \"active_sheet\": []}",
          "[] is no value for \"active_sheet\"", 1 },
        { "{" INJECT "}], \"globals\": [1]}",
          "\"globals\" dropped: not an object", 1 },
        { "{" INJECT "}], \"globals\": {\"g\": {\"type\": \"integer\","
          " \"value\": \"seven\"}}}",
          "global \"g\" dropped: \"seven\" is no value of type integer", 1 },
        { "{" INJECT "}], \"globals\": {\"g\": {\"type\": 3,"
          " \"value\": 1}}}",
          "global \"g\" dropped", 1 },
        { "{" INJECT "}], \"panel_layout\": []}",
          "\"panel_layout\" dropped: not an object", 1 },
        { "{" INJECT "}], \"desktop_layout\": {\"u\": {\"x\": 1,"
          " \"y\": \"low\"}}}",
          "\"u\" in \"desktop_layout\"", 1 },
        { "{" INJECT "}], \"desktop_window\": 5}",
          "\"desktop_window\" dropped: not an object", 1 },
        { "{" INJECT "}], \"desktop_window\": {\"width\": \"wide\"}}",
          "The desktop window: \"wide\" is no value for \"width\"", 1 },
        { "{" INJECT "}], \"panel_editor_open\": {}}",
          "{} is no value for \"panel_editor_open\"", 1 },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        PnFlow *flow = pn_flow_new ();

        PN_CHECK (pn_flow_load_from_data (flow, cases[i].json, NULL));
        PN_CHECK (has_problem (flow, cases[i].problem));
        PN_CHECK_CMPINT (n_problems (flow), ==, 1u);
        PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                         ==, cases[i].n_nodes);
        PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                         ==, 0u);
        g_object_unref (flow);
    }

    /* The same for a paste. */
    {
        PnFlow *flow = pn_flow_new ();

        g_list_free (pn_flow_paste_from_string (flow, cases[0].json,
                                                0.0, 0.0, NULL));
        PN_CHECK (has_problem (flow, cases[0].problem));
        g_object_unref (flow);
    }
#undef INJECT
#undef DEBUG
}

/* Without a list of nodes nothing is left of the document: it is refused,
 * so that no empty one can be saved over it. */
static void
test_nodes_not_a_list (void)
{
    static const gchar bad[] =
        "{\"nodes\": {\"0\": {\"type\": \"PnInject\"}}}";
    PnFlow *flow  = pn_flow_new ();
    GError *error = NULL;
    PnNode *node  = PN_NODE (pn_inject_new ());

    pn_flow_add_node (flow, node);

    PN_CHECK_FALSE (pn_flow_load_from_data (flow, bad, &error));
    PN_CHECK (error != NULL && strstr (error->message, "\"nodes\"") != NULL);
    g_clear_error (&error);
    PN_CHECK (pn_flow_paste_from_string (flow, bad, 0.0, 0.0, &error) == NULL);
    PN_CHECK (error != NULL);
    g_clear_error (&error);
    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 1u);

    /* None at all is an empty document. */
    PN_CHECK (pn_flow_load_from_data (flow, "{\"nodes\": null}", NULL));
    PN_CHECK_CMPINT (n_problems (flow), ==, 0u);
    g_object_unref (node);
    g_object_unref (flow);
}

/* What is no worksheet at all is refused with an error, from a string, from a
 * file and as a paste, and leaves the document that is open as it was. */
static void
test_malformed_documents (void)
{
    static const gchar *const cases[] = {
        "",
        " \n",
        "null",
        "7",
        "\"nodes\"",
        "[]",
        "[{\"nodes\": []}]",
        "nodes",
        "{",
        "{\"nodes\"}",
        "{\"nodes\": [}",
        "{\"nodes\": [{\"type\": \"PnInject\", \"name\": \"cut o",
        "{\"nodes\": [{\"type\": \"PnInject\"}]",
        "{\"nodes\": [{\"type\": \"PnInject\"}]} trailing",
        "{\"nodes\": [{\"type\": \"PnInject\", \"name\": \"\xff\xfe\"}]}",
        "{\"nodes\": \"PnInject\"}",
        "{\"nodes\": 1}",
        "{\"nodes\": true}",
        "{\"nodes\": [{\"name\": \"no type\"}]}",
        "{\"nodes\": [{\"type\": \"PnInject\"}, {\"type\": 5}]}",
    };
    PnFlow *flow = pn_flow_new ();
    PnNode *node = PN_NODE (pn_inject_new ());
    gchar  *dir  = g_dir_make_tmp ("pn-flow-XXXXXX", NULL);
    gchar  *path = g_build_filename (dir, "malformed.json", NULL);
    gchar  *before;
    guint   i;

    pn_flow_add_node (flow, node);
    before = pn_flow_to_string (flow);
    pn_history_mark_saved (pn_flow_get_history (flow));

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        GError *error = NULL;
        gchar  *after;

        PN_CHECK_FALSE (pn_flow_load_from_data (flow, cases[i], &error));
        PN_CHECK (error != NULL);
        g_clear_error (&error);

        PN_CHECK (g_file_set_contents (path, cases[i], -1, NULL));
        PN_CHECK_FALSE (pn_flow_load_from_file (flow, path, &error));
        PN_CHECK (error != NULL);
        g_clear_error (&error);

        PN_CHECK (pn_flow_paste_from_string (flow, cases[i], 0.0, 0.0, &error)
                  == NULL);
        PN_CHECK (error != NULL);
        g_clear_error (&error);

        after = pn_flow_to_string (flow);
        PN_CHECK_CMPSTR (after, ==, before);
        PN_CHECK (pn_node_store_get_node (pn_flow_get_nodes (flow), 0)
                  == node);
        PN_CHECK_FALSE (pn_flow_is_modified (flow));
        g_free (after);
    }

    g_free (before);
    pn_test_remove_dir (dir);
    g_free (path);
    g_free (dir);
    g_object_unref (node);
    g_object_unref (flow);
}

/* A paste that fails on a later node adds none of those before it. */
static void
test_failed_paste_adds_nothing (void)
{
    static const gchar bad[] =
        "{\"nodes\": [{\"type\": \"PnInject\"}, {\"type\": \"PnDebug\"},"
        "             {\"name\": \"no type\"}]}";
    static const gchar good[] =
        "{\"nodes\": [{\"type\": \"PnInject\"}, {\"type\": \"PnInject\"}]}";
    PnFlow *flow  = pn_flow_new ();
    GError *error = NULL;
    GList  *pasted;

    PN_CHECK (pn_flow_paste_from_string (flow, bad, 0.0, 0.0, &error) == NULL);
    PN_CHECK (error != NULL);
    g_clear_error (&error);
    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 0u);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));

    /* Nodes without a name still get different ones. */
    pasted = pn_flow_paste_from_string (flow, good, 0.0, 0.0, NULL);
    PN_CHECK_CMPINT (g_list_length (pasted), ==, 2u);
    PN_CHECK (g_strcmp0 (pn_node_get_name (pasted->data),
                         pn_node_get_name (pasted->next->data)) != 0);
    PN_CHECK (pn_node_store_get_node (pn_flow_get_nodes (flow), 0)
              == pasted->data);
    g_list_free (pasted);
    g_object_unref (flow);
}

/* What can be converted without a loss is taken without a word. */
static void
test_scalars_converted (void)
{
    static const gchar json[] =
        "{\"nodes\": [{\"type\": \"PnInject\", \"name\": 7,"
        "  \"position\": {\"x\": \"12.5\", \"y\": 3}}],"
        " \"desktop_window\": {\"width\": \"700\"},"
        " \"globals\": {"
        "  \"i\": {\"type\": \"integer\", \"value\": \"7\"},"
        "  \"d\": {\"type\": \"double\",  \"value\": \"2.5\"},"
        "  \"b\": {\"type\": \"boolean\", \"value\": \"true\"},"
        "  \"s\": {\"type\": \"string\",  \"value\": 42}}}";
    PnFlow *flow = pn_flow_new ();
    PnNode *node;
    GValue  v    = G_VALUE_INIT;
    gint    width;

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (n_problems (flow), ==, 0u);

    node = pn_node_store_get_node (pn_flow_get_nodes (flow), 0);
    PN_CHECK_CMPSTR (pn_node_get_name (node), ==, "7");
    PN_CHECK (pn_node_get_position (node)->x == 12.5);
    pn_flow_get_desktop_window (flow, &width, NULL);
    PN_CHECK_CMPINT (width, ==, 700);

    PN_CHECK (pn_flow_get_global (flow, "i", &v));
    PN_CHECK_CMPINT (g_value_get_int64 (&v), ==, 7);
    g_value_unset (&v);
    PN_CHECK (pn_flow_get_global (flow, "d", &v));
    PN_CHECK (g_value_get_double (&v) == 2.5);
    g_value_unset (&v);
    PN_CHECK (pn_flow_get_global (flow, "b", &v));
    PN_CHECK (g_value_get_boolean (&v));
    g_value_unset (&v);
    PN_CHECK (pn_flow_get_global (flow, "s", &v));
    PN_CHECK_CMPSTR (g_value_get_string (&v), ==, "42");
    g_value_unset (&v);
    g_object_unref (flow);
}

static void
test_problems_lifetime (void)
{
    static const gchar bad[] =
        "{\"nodes\": [{\"type\": \"PnNoSuchNode\"}]}";
    static const gchar good[] =
        "{\"nodes\": [{\"type\": \"PnInject\", \"x-unknown\": 1,"
        "              \"properties\": {\"zebra\": 2}}]}";
    PnFlow    *flow    = pn_flow_new ();
    PnHistory *history = pn_flow_get_history (flow);
    gint       last    = -1;

    g_signal_connect (flow, "load-problems",
                      G_CALLBACK (on_load_problems), &last);

    PN_CHECK (pn_flow_load_from_data (flow, bad, NULL));
    PN_CHECK_CMPINT (last, ==, 1);

    /* A failed load changes nothing. */
    last = -1;
    PN_CHECK_FALSE (pn_flow_load_from_data (flow, "{ nope", NULL));
    PN_CHECK_CMPINT (last, ==, -1);
    PN_CHECK_CMPINT (n_problems (flow), ==, 1u);

    /* Undo reloads the unknown node without telling about it again. */
    pn_node_store_remove (pn_flow_get_nodes (flow),
                          pn_node_store_get_node (pn_flow_get_nodes (flow), 0));
    pn_history_commit_now (history);
    pn_history_undo (history);
    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 1u);
    PN_CHECK_CMPINT (last, ==, -1);

    /* A paste speaks up only with a problem. */
    g_list_free (pn_flow_paste_from_string (flow, good, 0.0, 0.0, NULL));
    PN_CHECK_CMPINT (last, ==, -1);
    g_list_free (pn_flow_paste_from_string (flow, bad, 0.0, 0.0, NULL));
    PN_CHECK_CMPINT (last, ==, 1);

    /* What is kept is no problem; a clean load says so. */
    PN_CHECK (pn_flow_load_from_data (flow, good, NULL));
    PN_CHECK_CMPINT (last, ==, 0);
    PN_CHECK_CMPINT (n_problems (flow), ==, 0u);
    g_object_unref (flow);
}

/* ------------------------------------------------------------------ */
/*  Scalar types of property values                                     */
/* ------------------------------------------------------------------ */

/* Load a lone @type node with @property set to the JSON text @value. */
static PnFlow *
load_with_property (const gchar *type, const gchar *property,
                    const gchar *value)
{
    PnFlow *flow = pn_flow_new ();
    gchar  *json = g_strdup_printf (
            "{\"nodes\": [{\"type\": \"%s\", \"properties\": "
            "{\"%s\": %s}}]}", type, property, value);

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    g_free (json);
    return flow;
}

/* @value must be taken silently and read back as @expected, or, with a
 * %NULL @expected, be reported and leave the property at its default. */
static void
check_property_load (const gchar *type, const gchar *property,
                     const gchar *value, const gchar *expected)
{
    PnFlow     *flow  = load_with_property (type, property, value);
    GObject    *node  = G_OBJECT (pn_node_store_get_node (
                                pn_flow_get_nodes (flow), 0));
    GParamSpec *pspec = g_object_class_find_property (
                                G_OBJECT_GET_CLASS (node), property);
    GValue      is    = G_VALUE_INIT;
    gchar      *text;

    g_value_init (&is, G_PARAM_SPEC_VALUE_TYPE (pspec));
    g_object_get_property (node, property, &is);

    if (expected == NULL)
    {
        gchar   *line   = g_strdup_printf ("is no value for \"%s\"",
                                           property);
        GObject *fresh  = g_object_new (G_OBJECT_TYPE (node), NULL);
        GValue   deflt  = G_VALUE_INIT;

        g_value_init (&deflt, G_PARAM_SPEC_VALUE_TYPE (pspec));
        g_object_get_property (fresh, property, &deflt);

        PN_CHECK_CMPINT (n_problems (flow), ==, 1u);
        PN_CHECK (has_problem (flow, line));
        PN_CHECK_CMPINT (g_param_values_cmp (pspec, &is, &deflt), ==, 0);
        g_value_unset (&deflt);
        g_object_unref (fresh);
        g_free (line);
    }
    else
    {
        if (G_VALUE_HOLDS_STRING (&is))
            text = g_value_dup_string (&is);
        else
        {
            /* GLib prints a number in the format of the locale. */
            text     = g_strdup_value_contents (&is);
            expected = pn_test_localized (expected);
        }
        PN_CHECK_CMPINT (n_problems (flow), ==, 0u);
        PN_CHECK_CMPSTR (text, ==, expected);
        g_free (text);
    }

    g_value_unset (&is);
    g_object_unref (flow);
}

static void
test_property_string (void)
{
    check_property_load ("PnInject", "text", "\"7\"",  "7");
    check_property_load ("PnInject", "text", "7",      "7");
    check_property_load ("PnInject", "text", "-7.25",  "-7.25");
    check_property_load ("PnInject", "text", "0.1",    "0.1");
    check_property_load ("PnInject", "text", "true",   "true");
    check_property_load ("PnInject", "text", "[1]",    NULL);
    check_property_load ("PnInject", "text", "null",   NULL);
}

static void
test_property_integer (void)
{
    /* A signed one ... */
    check_property_load ("PnShiftRegister", "outputs", "3",       "3");
    check_property_load ("PnShiftRegister", "outputs", "3.0",     "3");
    check_property_load ("PnShiftRegister", "outputs", "\"3\"",   "3");
    check_property_load ("PnShiftRegister", "outputs", "3.5",     NULL);
    check_property_load ("PnShiftRegister", "outputs", "\"3x\"",  NULL);
    check_property_load ("PnShiftRegister", "outputs", "\"\"",    NULL);
    check_property_load ("PnShiftRegister", "outputs", "-1",      NULL);
    check_property_load ("PnShiftRegister", "outputs", "4294967299", NULL);
    check_property_load ("PnShiftRegister", "outputs", "1e30",    NULL);

    /* ... and an unsigned one. */
    check_property_load ("PnDelay", "delay-ms", "\"250\"",       "250");
    check_property_load ("PnDelay", "delay-ms", "-250",          NULL);
    check_property_load ("PnDelay", "delay-ms", "4294967546",    NULL);
}

static void
test_property_double (void)
{
    check_property_load ("PnInject", "value", "7",         "7.000000");
    check_property_load ("PnInject", "value", "\"7.5\"",   "7.500000");
    check_property_load ("PnInject", "value", "\"-1e3\"",  "-1000.000000");
    check_property_load ("PnInject", "value", "\"7,5\"",   NULL);
    check_property_load ("PnInject", "value", "\"nan\"",   NULL);
    check_property_load ("PnInject", "value", "\"0x10\"",  NULL);
    check_property_load ("PnInject", "value", "\"1e999\"", NULL);
    check_property_load ("PnInject", "value", "\"\"",      NULL);
}

static void
test_property_boolean (void)
{
    check_property_load ("PnInject", "success", "true",       "TRUE");
    check_property_load ("PnInject", "success", "false",      "FALSE");
    check_property_load ("PnInject", "success", "0",          "FALSE");
    check_property_load ("PnInject", "success", "1.0",        "TRUE");
    check_property_load ("PnInject", "success", "\"False\"",  "FALSE");
    check_property_load ("PnInject", "success", "2",          NULL);
    check_property_load ("PnInject", "success", "\"maybe\"",  NULL);
}

/* ------------------------------------------------------------------ */
/*  Format and version of the document                                 */
/* ------------------------------------------------------------------ */

/* Load, then paste, a node under the root members @head.  Both must work
 * and report a line with @problem, or nothing when that is %NULL. */
static void
check_document_head (const gchar *head, const gchar *problem)
{
    PnFlow *flow = pn_flow_new ();
    PnFlow *dest = pn_flow_new ();
    gchar  *json = g_strdup_printf (
            "{%s \"nodes\": [{\"type\": \"PnInject\"}]}", head);
    GList  *pasted;

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 1u);
    pasted = pn_flow_paste_from_string (dest, json, 0.0, 0.0, NULL);
    PN_CHECK_CMPINT (g_list_length (pasted), ==, 1u);

    PN_CHECK_CMPINT (n_problems (flow), ==, problem != NULL ? 1u : 0u);
    PN_CHECK_CMPINT (n_problems (dest), ==, problem != NULL ? 1u : 0u);
    if (problem != NULL)
    {
        PN_CHECK (has_problem (flow, problem));
        PN_CHECK (has_problem (dest, problem));
    }

    g_list_free (pasted);
    g_free (json);
    g_object_unref (dest);
    g_object_unref (flow);
}

static void
test_document_format (void)
{
    check_document_head ("", NULL);
    check_document_head ("\"format\": \"pipnode\",", NULL);
    check_document_head ("\"format\": \"pipnode-clipboard\",", NULL);
    check_document_head ("\"format\": \"other\", \"version\": 9,",
                         "its format is \"other\", not \"pipnode\"");
    check_document_head ("\"format\": 5,",    "its format is 5,");
    check_document_head ("\"format\": null,", "its format is null,");
}

static void
test_document_version (void)
{
    check_document_head ("\"version\": 1,",       NULL);
    check_document_head ("\"version\": \"1\",",   NULL);
    check_document_head ("\"version\": 2,",       "has format version 2, from "
                                                "a newer pipnode");
    check_document_head ("\"version\": 1.5,",     "version is 1.5, not a whole");
    check_document_head ("\"version\": \"new\",", "version is \"new\", not a");
    check_document_head ("\"version\": [2],",     "version is [2], not a whole");
}

/* ---- the file that is written ------------------------------------- */

/* Saves a changed flow to @dir/@name and checks that this went well. */
static void
check_save (const gchar *dir, const gchar *name)
{
    PnFlow *flow = make_clean_flow (NULL);
    gchar  *path = g_build_filename (dir, name, NULL);
    GError *err  = NULL;

    pn_flow_set_modified (flow, TRUE);
    PN_CHECK (pn_flow_save_to_file (flow, path, &err));
    PN_CHECK (err == NULL);
    PN_CHECK_FALSE (pn_flow_is_modified (flow));
    g_clear_error (&err);
    g_object_unref (flow);

    /* What was written is the document, read through @name. */
    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_file (flow, path, NULL));
    PN_CHECK (pn_node_store_get_node (pn_flow_get_nodes (flow), 0) != NULL);
    g_object_unref (flow);
    g_free (path);
}

/* The permissions of @dir/@name itself, -1 when it is no regular file. */
static gint
file_mode (const gchar *dir, const gchar *name)
{
    gchar   *path = g_build_filename (dir, name, NULL);
    GStatBuf st;
    gint     mode = -1;

    if (g_lstat (path, &st) == 0 && S_ISREG (st.st_mode))
        mode = st.st_mode & 07777;
    g_free (path);
    return mode;
}

static void
check_link (const gchar *dir, const gchar *name, const gchar *target)
{
    gchar *path = g_build_filename (dir, name, NULL);
    gchar *is   = g_file_read_link (path, NULL);

    PN_CHECK_CMPSTR (is, ==, target);
    g_free (is);
    g_free (path);
}

static void
make_link (const gchar *dir, const gchar *name, const gchar *target)
{
    gchar *path = g_build_filename (dir, name, NULL);

    PN_CHECK_CMPINT (symlink (target, path), ==, 0);
    g_free (path);
}

static void
remove_all (const gchar *dir, const gchar *const *names)
{
    for (; *names != NULL; names++)
    {
        gchar *path = g_build_filename (dir, *names, NULL);

        g_remove (path);
        g_free (path);
    }
    /* Fails when something was left behind, such as a temporary file. */
    PN_CHECK_CMPINT (g_rmdir (dir), ==, 0);
}

static void
test_save_keeps_mode (void)
{
    static const gchar *const names[] = { "a.json", NULL };
    static const gint         modes[] = { 0600, 0640, 0664, 0755 };
    gchar  *dir  = g_dir_make_tmp ("pn-flow-save-XXXXXX", NULL);
    gchar  *path = g_build_filename (dir, "a.json", NULL);
    mode_t  mask = umask (0002);
    guint   i;

    /* A new file follows the umask. */
    check_save (dir, "a.json");
    PN_CHECK_CMPINT (file_mode (dir, "a.json"), ==, 0664);

    for (i = 0; i < G_N_ELEMENTS (modes); i++)
    {
        g_chmod (path, modes[i]);
        check_save (dir, "a.json");
        PN_CHECK_CMPINT (file_mode (dir, "a.json"), ==, modes[i]);
    }

    umask (mask);
    remove_all (dir, names);
    g_free (path);
    g_free (dir);
}

static void
test_save_through_links (void)
{
    static const gchar *const names[] = {
        "abs.json", "rel.json", "chain.json", "new.json",
        "sub/real.json", "sub/new.json", "sub", NULL
    };
    gchar *dir  = g_dir_make_tmp ("pn-flow-save-XXXXXX", NULL);
    gchar *sub  = g_build_filename (dir, "sub", NULL);
    gchar *real = g_build_filename (sub, "real.json", NULL);

    g_mkdir (sub, 0700);
    check_save (sub, "real.json");
    g_chmod (real, 0600);

    make_link (dir, "abs.json",   real);
    make_link (dir, "rel.json",   "sub/real.json");
    make_link (dir, "chain.json", "rel.json");
    make_link (dir, "new.json",   "sub/new.json");

    /* The real file is emptied each time: it is the one written to. */
    PN_CHECK_CMPINT (truncate (real, 0), ==, 0);
    check_save (dir, "abs.json");
    check_link (dir, "abs.json", real);
    PN_CHECK_CMPINT (file_mode (sub, "real.json"), ==, 0600);

    PN_CHECK_CMPINT (truncate (real, 0), ==, 0);
    check_save (dir, "chain.json");
    check_link (dir, "chain.json", "rel.json");
    check_link (dir, "rel.json",   "sub/real.json");
    PN_CHECK_CMPINT (file_mode (sub, "real.json"), ==, 0600);

    /* A link to a file that is not there yet makes that file. */
    check_save (dir, "new.json");
    check_link (dir, "new.json", "sub/new.json");
    PN_CHECK (file_mode (sub, "new.json") != -1);

    remove_all (dir, names);
    g_free (real);
    g_free (sub);
    g_free (dir);
}

static void
test_save_link_loop (void)
{
    static const gchar *const names[] = { "a.json", "b.json", NULL };
    gchar  *dir  = g_dir_make_tmp ("pn-flow-save-XXXXXX", NULL);
    gchar  *path = g_build_filename (dir, "a.json", NULL);
    PnFlow *flow = make_clean_flow (NULL);
    GError *err  = NULL;

    make_link (dir, "a.json", "b.json");
    make_link (dir, "b.json", "a.json");

    pn_flow_set_modified (flow, TRUE);
    PN_CHECK_FALSE (pn_flow_save_to_file (flow, path, &err));
    PN_CHECK (g_error_matches (err, G_FILE_ERROR, G_FILE_ERROR_LOOP));
    PN_CHECK (pn_flow_is_modified (flow));
    check_link (dir, "a.json", "b.json");

    g_clear_error (&err);
    g_object_unref (flow);
    remove_all (dir, names);
    g_free (path);
    g_free (dir);
}

/* Put the new @node on @sheet of @flow.  The flow holds the only
 * reference; @out is cleared when the node is freed. */
static void
add_watched (PnFlow *flow, const gchar *sheet, PnNode *node, PnNode **out)
{
    pn_node_set_worksheet (node, sheet);
    pn_flow_add_node (flow, node);
    *out = node;
    g_object_add_weak_pointer (G_OBJECT (node), (gpointer *) out);
    g_object_unref (node);
}

static void
add_wire (PnFlow *flow, PnNode *source, PnNode *target)
{
    PnWire *wire = pn_wire_new (source, target);

    pn_wire_store_add (pn_flow_get_wires (flow), wire);
    g_object_unref (wire);
}

/* A sheet takes its nodes and all their wires with it, also a wire that
 * leads to another sheet or comes from there; the nodes are freed, so
 * their timers stop.  What is on the other sheets stays. */
static void
test_remove_sheet_drops_wires (void)
{
    PnFlow      *flow = pn_flow_new ();
    PnWireStore *wires = pn_flow_get_wires (flow);
    const gchar *first = pn_flow_get_sheets (flow, NULL)[0];
    PnNode      *kept_a, *kept_b, *gone_a, *gone_b;
    gchar       *json;

    PN_CHECK (pn_flow_add_sheet (flow, "Extra"));
    add_watched (flow, first,   PN_NODE (pn_auto_injector_new ()), &kept_a);
    add_watched (flow, "Extra", PN_NODE (pn_auto_injector_new ()), &gone_a);
    add_watched (flow, first,   PN_NODE (pn_delay_new ()), &kept_b);
    add_watched (flow, "Extra", PN_NODE (pn_delay_new ()), &gone_b);

    add_wire (flow, gone_a, gone_b);
    add_wire (flow, kept_a, kept_b);
    add_wire (flow, gone_a, kept_b);
    add_wire (flow, kept_a, gone_b);
    add_wire (flow, gone_b, gone_b);

    PN_CHECK (pn_flow_remove_sheet (flow, "Extra"));

    PN_CHECK (gone_a == NULL);
    PN_CHECK (gone_b == NULL);
    PN_CHECK (kept_a != NULL);
    PN_CHECK (kept_b != NULL);
    PN_CHECK_CMPINT (pn_node_store_get_length (pn_flow_get_nodes (flow)),
                     ==, 2u);
    PN_CHECK_CMPINT (pn_wire_store_get_length (wires), ==, 1u);
    PN_CHECK (pn_wire_get_source (pn_wire_store_get_wire (wires, 0))
              == kept_a);
    PN_CHECK (pn_wire_get_target (pn_wire_store_get_wire (wires, 0))
              == kept_b);

    /* What is saved loads again without a complaint. */
    json = pn_flow_to_string (flow);
    g_object_unref (flow);
    flow = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    PN_CHECK_CMPINT (n_problems (flow), ==, 0u);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 1u);
    g_free (json);
    g_object_unref (flow);
}

/* Which sheet takes over when the active one goes, and what is refused. */
static void
test_remove_sheet_active (void)
{
    PnFlow      *flow  = pn_flow_new ();
    const gchar *first = pn_flow_get_sheets (flow, NULL)[0];
    gchar       *name  = g_strdup (first);
    PnNode      *node;
    guint        n;

    pn_flow_add_sheet (flow, "Two");
    pn_flow_add_sheet (flow, "Three");
    add_watched (flow, "Three", PN_NODE (pn_auto_injector_new ()), &node);

    PN_CHECK_FALSE (pn_flow_remove_sheet (flow, "Four"));

    /* The next one, or the one before when there is no next. */
    pn_flow_set_active_sheet (flow, "Two");
    PN_CHECK (pn_flow_remove_sheet (flow, "Two"));
    PN_CHECK_CMPSTR (pn_flow_get_active_sheet (flow), ==, "Three");
    PN_CHECK (node != NULL);
    PN_CHECK (pn_flow_remove_sheet (flow, "Three"));
    PN_CHECK_CMPSTR (pn_flow_get_active_sheet (flow), ==, name);
    PN_CHECK (node == NULL);

    /* The last sheet stays, with its nodes. */
    add_watched (flow, name, PN_NODE (pn_auto_injector_new ()), &node);
    PN_CHECK_FALSE (pn_flow_remove_sheet (flow, name));
    PN_CHECK (node != NULL);
    pn_flow_get_sheets (flow, &n);
    PN_CHECK_CMPINT (n, ==, 1u);

    g_object_unref (flow);
    PN_CHECK (node == NULL);
    g_free (name);
}

/* The sheets of @flow in order, separated by commas.  Free the result. */
static gchar *
sheet_names (PnFlow *flow)
{
    GString            *names = g_string_new (NULL);
    const gchar *const *sheets;
    guint               n, i;

    sheets = (const gchar *const *) pn_flow_get_sheets (flow, &n);
    for (i = 0; i < n; i++)
        g_string_append_printf (names, "%s%s", i > 0 ? "," : "", sheets[i]);
    return g_string_free (names, FALSE);
}

static void
check_sheets (PnFlow *flow, const gchar *expected)
{
    gchar *names = sheet_names (flow);

    PN_CHECK_CMPSTR (names, ==, expected);
    g_free (names);
}

/* A renamed sheet keeps its nodes and their wires; a node that was left
 * behind with the old name would be on no sheet, and never be freed. */
static void
test_rename_sheet_keeps_nodes (void)
{
    PnFlow      *flow  = pn_flow_new ();
    PnWireStore *wires = pn_flow_get_wires (flow);
    PnNode      *a, *b, *other;
    PnWire      *wire;
    gchar       *json;

    PN_CHECK (pn_flow_rename_sheet (flow, pn_flow_get_sheets (flow, NULL)[0],
                                    "One"));
    pn_flow_add_sheet (flow, "Two");
    pn_flow_add_sheet (flow, "Three");
    pn_flow_set_active_sheet (flow, "Two");
    add_watched (flow, "Two", PN_NODE (pn_auto_injector_new ()), &a);
    add_watched (flow, "Two", PN_NODE (pn_delay_new ()), &b);
    add_watched (flow, "One", PN_NODE (pn_delay_new ()), &other);
    add_wire (flow, a, b);
    wire = pn_wire_store_get_wire (wires, 0);

    /* Refused: a name that is taken, none at all, and no such sheet. */
    PN_CHECK_FALSE (pn_flow_rename_sheet (flow, "Two", "One"));
    PN_CHECK_FALSE (pn_flow_rename_sheet (flow, "Two", ""));
    PN_CHECK_FALSE (pn_flow_rename_sheet (flow, "Two", NULL));
    PN_CHECK_FALSE (pn_flow_rename_sheet (flow, "Four", "Five"));
    check_sheets (flow, "One,Two,Three");
    PN_CHECK_CMPSTR (pn_node_get_worksheet (a), ==, "Two");

    PN_CHECK (pn_flow_rename_sheet (flow, "Two", "Zwei"));
    check_sheets (flow, "One,Zwei,Three");
    PN_CHECK_CMPSTR (pn_flow_get_active_sheet (flow), ==, "Zwei");
    PN_CHECK_CMPSTR (pn_node_get_worksheet (a), ==, "Zwei");
    PN_CHECK_CMPSTR (pn_node_get_worksheet (b), ==, "Zwei");
    PN_CHECK_CMPSTR (pn_node_get_worksheet (other), ==, "One");
    PN_CHECK_CMPINT (pn_wire_store_get_length (wires), ==, 1u);
    PN_CHECK (pn_wire_store_get_wire (wires, 0) == wire);
    PN_CHECK (pn_wire_get_source (wire) == a);
    PN_CHECK (pn_wire_get_target (wire) == b);

    /* The file says the same. */
    json = pn_flow_to_string (flow);
    {
        PnFlow *copy = pn_flow_new ();

        PN_CHECK (pn_flow_load_from_data (copy, json, NULL));
        PN_CHECK_CMPINT (n_problems (copy), ==, 0u);
        check_sheets (copy, "One,Zwei,Three");
        PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (copy)),
                         ==, 1u);
        g_object_unref (copy);
    }
    g_free (json);

    /* It goes by the new name only, with all that is on it. */
    PN_CHECK_FALSE (pn_flow_remove_sheet (flow, "Two"));
    PN_CHECK (pn_flow_remove_sheet (flow, "Zwei"));
    PN_CHECK (a == NULL);
    PN_CHECK (b == NULL);
    PN_CHECK (other != NULL);
    PN_CHECK_CMPINT (pn_wire_store_get_length (wires), ==, 0u);

    g_object_unref (flow);
}

/* Only the order of the sheets changes; an index beyond the end means the
 * end. */
static void
test_reorder_sheet_keeps_nodes (void)
{
    PnFlow      *flow  = pn_flow_new ();
    PnWireStore *wires = pn_flow_get_wires (flow);
    PnNode      *a, *b;

    pn_flow_rename_sheet (flow, pn_flow_get_sheets (flow, NULL)[0], "One");
    pn_flow_add_sheet (flow, "Two");
    pn_flow_add_sheet (flow, "Three");
    pn_flow_set_active_sheet (flow, "Two");
    add_watched (flow, "Two", PN_NODE (pn_auto_injector_new ()), &a);
    add_watched (flow, "Two", PN_NODE (pn_delay_new ()), &b);
    add_wire (flow, a, b);

    pn_flow_reorder_sheet (flow, "Two", 0);
    check_sheets (flow, "Two,One,Three");
    pn_flow_reorder_sheet (flow, "Two", 99);
    check_sheets (flow, "One,Three,Two");
    pn_flow_reorder_sheet (flow, "Two", 1);
    check_sheets (flow, "One,Two,Three");
    pn_flow_reorder_sheet (flow, "Four", 0);
    check_sheets (flow, "One,Two,Three");
    pn_flow_reorder_sheet (flow, "Three", 0);
    check_sheets (flow, "Three,One,Two");

    PN_CHECK_CMPSTR (pn_flow_get_active_sheet (flow), ==, "Two");
    PN_CHECK_CMPSTR (pn_node_get_worksheet (a), ==, "Two");
    PN_CHECK_CMPSTR (pn_node_get_worksheet (b), ==, "Two");
    PN_CHECK_CMPINT (pn_wire_store_get_length (wires), ==, 1u);

    /* The sheet that goes is the one of that name, not of an old index. */
    PN_CHECK (pn_flow_remove_sheet (flow, "One"));
    PN_CHECK (a != NULL);
    PN_CHECK (pn_flow_remove_sheet (flow, "Two"));
    PN_CHECK (a == NULL);
    PN_CHECK (b == NULL);
    PN_CHECK_CMPINT (pn_wire_store_get_length (wires), ==, 0u);
    check_sheets (flow, "Three");

    g_object_unref (flow);
}

/* A list of the sheets kept with the signals alone, as the tabs are. */
static void
on_sheet_added (PnFlow *flow G_GNUC_UNUSED, const gchar *name, GPtrArray *tabs)
{
    g_ptr_array_add (tabs, g_strdup (name));
}

static void
on_sheet_removed (PnFlow      *flow G_GNUC_UNUSED,
                  const gchar *name,
                  GPtrArray   *tabs)
{
    guint index;

    PN_CHECK (g_ptr_array_find_with_equal_func (tabs, name, g_str_equal,
                                                &index));
    g_ptr_array_remove_index (tabs, index);
}

/* The default sheet comes back, whether or not a sheet has its name, and is
 * announced only if there was none. */
static void
test_clear_sheets (void)
{
    static const gchar *const first[] = { "Main", "Worksheet" };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (first); i++)
    {
        PnFlow    *flow = pn_flow_new ();
        GPtrArray *tabs = g_ptr_array_new_with_free_func (g_free);
        guint      n;

        pn_flow_rename_sheet (flow, "Worksheet", first[i]);
        g_ptr_array_add (tabs, g_strdup (first[i]));
        g_signal_connect (flow, "sheet-added",
                          G_CALLBACK (on_sheet_added), tabs);
        g_signal_connect (flow, "sheet-removed",
                          G_CALLBACK (on_sheet_removed), tabs);
        pn_flow_add_sheet (flow, "Second");

        pn_flow_clear (flow);
        PN_CHECK_CMPSTR (pn_flow_get_sheets (flow, &n)[0], ==, "Worksheet");
        PN_CHECK_CMPINT (n, ==, 1u);
        PN_CHECK_CMPSTR (pn_flow_get_active_sheet (flow), ==, "Worksheet");
        PN_CHECK_FALSE (pn_flow_is_modified (flow));
        PN_CHECK_CMPINT (tabs->len, ==, 1u);
        PN_CHECK (tabs->len == 1
                  && g_str_equal (tabs->pdata[0], "Worksheet"));

        g_object_unref (flow);
        g_ptr_array_unref (tabs);
    }
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-flow");
    pn_test_add ("cosmetic_stays_clean",  test_cosmetic_change_stays_clean);
    pn_test_add ("name_marks_dirty",      test_name_change_marks_dirty);
    pn_test_add ("position_marks_dirty",  test_position_change_marks_dirty);
    pn_test_add ("position_not_finite",   test_position_not_finite);
    pn_test_add ("position_overflow",     test_position_overflow_in_file);
    pn_test_add ("disabled_marks_dirty",  test_disabled_change_marks_dirty);
    pn_test_add ("subclass_marks_dirty",  test_subclass_property_marks_dirty);
    pn_test_add ("global_roundtrip",      test_global_typed_roundtrip);
    pn_test_add ("global_miss_remove",    test_global_missing_and_remove);
    pn_test_add ("global_list_sorted",    test_global_list_sorted);
    pn_test_add ("global_marks_dirty",    test_global_set_marks_dirty);
    pn_test_add ("global_not_finite",     test_global_not_finite);
    pn_test_add ("globals_subst_source",  test_globals_as_subst_source);
    pn_test_add ("globals_null_flow",     test_globals_null_flow_misses);
    pn_test_add ("topic_node_globals",    test_topic_template_node_and_globals);
    pn_test_add ("panel_pos_roundtrip",   test_panel_position_roundtrip);
    pn_test_add ("panel_pos_marks_dirty", test_panel_position_marks_dirty);
    pn_test_add ("panel_pos_disk",        test_panel_position_disk_roundtrip);
    pn_test_add ("panel_editor_open_flag", test_panel_editor_open_flag);
    pn_test_add ("panel_layout_persists", test_panel_layout_persists_when_closed);
    pn_test_add ("desktop_pos_roundtrip", test_desktop_position_roundtrip);
    pn_test_add ("desktop_pos_separate",  test_desktop_and_panel_layouts_independent);
    pn_test_add ("desktop_window_size",   test_desktop_window_size);
    pn_test_add ("desktop_window_title",  test_desktop_window_title);
    pn_test_add ("desktop_layout_disk",   test_desktop_layout_disk_roundtrip);
    pn_test_add ("desktop_size_roundtrip", test_desktop_size_roundtrip);
    pn_test_add ("desktop_size_disk",     test_desktop_size_disk_roundtrip);
    pn_test_add ("desktop_layout_absent", test_desktop_layout_absent_when_untouched);
    pn_test_add ("input_names_dirty",     test_input_names_mark_dirty);
    pn_test_add ("input_names_disk",      test_input_names_disk_roundtrip);
    pn_test_add ("source_output_roundtrip", test_source_output_roundtrip);
    pn_test_add ("graph_saved_data_roundtrip",
                 test_graph_saved_data_disk_roundtrip);
    pn_test_add ("graph_saved_data_off",
                 test_graph_saved_data_off_writes_nothing);
    pn_test_add ("load_drops_stale_ports", test_load_drops_stale_port_wires);
    pn_test_add ("load_drops_stale_names", test_load_drops_stale_input_names);
    pn_test_add ("extras_roundtrip",      test_extras_roundtrip);
    pn_test_add ("extras_paste",          test_extras_paste);
    pn_test_add ("type_alias",            test_type_alias);
    pn_test_add ("type_foreign",          test_type_foreign);
    pn_test_add ("zigbee_wiring",         test_zigbee_wiring);
    pn_test_add ("foreign_sensors",       test_foreign_sensors);
    pn_test_add ("type_alias_plugin",     test_type_alias_plugin);
    pn_test_add ("problem_kinds",         test_problem_kinds);
    pn_test_add ("wrong_types",           test_wrong_types);
    pn_test_add ("nodes_not_a_list",      test_nodes_not_a_list);
    pn_test_add ("malformed_documents",   test_malformed_documents);
    pn_test_add ("failed_paste",          test_failed_paste_adds_nothing);
    pn_test_add ("scalars_converted",     test_scalars_converted);
    pn_test_add ("problems_lifetime",     test_problems_lifetime);
    pn_test_add ("property_string",       test_property_string);
    pn_test_add ("property_integer",      test_property_integer);
    pn_test_add ("property_double",       test_property_double);
    pn_test_add ("property_boolean",      test_property_boolean);
    pn_test_add ("document_format",       test_document_format);
    pn_test_add ("document_version",      test_document_version);
    pn_test_add ("save_keeps_mode",       test_save_keeps_mode);
    pn_test_add ("save_through_links",    test_save_through_links);
    pn_test_add ("save_link_loop",        test_save_link_loop);
    pn_test_add ("clear_sheets",          test_clear_sheets);
    pn_test_add ("remove_sheet_wires",    test_remove_sheet_drops_wires);
    pn_test_add ("remove_sheet_active",   test_remove_sheet_active);
    pn_test_add ("rename_sheet_nodes",    test_rename_sheet_keeps_nodes);
    pn_test_add ("reorder_sheet_nodes",   test_reorder_sheet_keeps_nodes);
    return pn_test_run ();
}
