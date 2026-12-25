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

/* Unit tests for the geometry of a sheet: what the worksheet finds under
 * the pointer, and where it puts a node that is added without a place. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-sheet-geometry.h"
#include "pn-filedrop.h"
#include "pn-flow.h"
#include "pn-inverter.h"

#define SHEET "Worksheet"

/* ---- a node with a plot and as many ports as wanted ---- */

#define PLOT_HEIGHT 100.0

typedef struct { PnNode parent; }           TestNode;
typedef struct { PnNodeClass parent_class; } TestNodeClass;

GType test_node_get_type (void);
G_DEFINE_TYPE (TestNode, test_node, PN_TYPE_NODE)

static void
test_node_paint_plot (PnNode *node, cairo_t *cr,
                      double x, double y, double w, double h)
{
    (void) node; (void) cr; (void) x; (void) y; (void) w; (void) h;
}

static void
test_node_get_size (PnNode *node, double *w, double *h)
{
    if (w != NULL)
        *w = 140.0;
    if (h != NULL)
        *h = pn_sheet_body_height (node) + PLOT_HEIGHT;
}

static gboolean
test_node_get_client_area (PnNode *node, double *x, double *y,
                           double *w, double *h)
{
    *x = 0.0;
    *y = pn_sheet_body_height (node);
    *w = 140.0;
    *h = PLOT_HEIGHT;
    return TRUE;
}

static void
test_node_class_init (TestNodeClass *klass)
{
    PnNodeClass *node_class = PN_NODE_CLASS (klass);

    node_class->paint_plot      = test_node_paint_plot;
    node_class->get_size        = test_node_get_size;
    node_class->get_client_area = test_node_get_client_area;
}

static void
test_node_init (TestNode *self)
{
    pn_node_set_has_input  (PN_NODE (self), TRUE);
    pn_node_set_has_output (PN_NODE (self), TRUE);
}

/* ---- the document ---- */

static PnFlow      *flow;
static PnNodeStore *nodes;
static PnWireStore *wires;

static void
setup (void)
{
    flow  = pn_flow_new ();
    nodes = pn_flow_get_nodes (flow);
    wires = pn_flow_get_wires (flow);
}

static void
teardown (void)
{
    g_clear_object (&flow);
}

static PnNode *
add_on (const gchar *sheet, GType type, double x, double y)
{
    const PnPoint  at   = { x, y };
    PnNode        *node = g_object_new (type, NULL);

    pn_node_set_position  (node, &at);
    pn_node_set_worksheet (node, sheet);
    pn_flow_add_node (flow, node);
    g_object_unref (node);      /* the store holds it */
    return node;
}

static PnNode *
add (GType type, double x, double y)
{
    return add_on (SHEET, type, x, y);
}

static PnWire *
join (PnNode *source, gint output, PnNode *target, gint input)
{
    PnWire *wire = pn_wire_new_ports (source, output, target, input);

    pn_wire_store_add (wires, wire);
    g_object_unref (wire);
    return wire;
}

static PnNode *
node_at (double x, double y)
{
    return pn_sheet_hit_node (nodes, SHEET, x, y);
}

static PnWire *
wire_at (double x, double y)
{
    return pn_sheet_hit_wire (wires, SHEET, x, y);
}

/* ---- nodes ---- */

static void
test_node (void)
{
    PnNode *a, *b, *other;
    double  w, h;

    setup ();
    PN_CHECK (node_at (100.0, 100.0) == NULL);
    a = add (PN_TYPE_INVERTER, 100.0, 100.0);
    pn_node_get_size (a, &w, &h);

    /* The left and top edges belong to it, the others do not. */
    PN_CHECK (node_at (100.0, 100.0) == a);
    PN_CHECK (node_at (99.9, 110.0) == NULL);
    PN_CHECK (node_at (110.0, 99.9) == NULL);
    PN_CHECK (node_at (99.9 + w, 99.9 + h) == a);
    PN_CHECK (node_at (100.0 + w, 110.0) == NULL);
    PN_CHECK (node_at (110.0, 100.0 + h) == NULL);

    /* The later one is on top; one of another sheet is not there. */
    b     = add (PN_TYPE_INVERTER, 140.0, 100.0);
    other = add_on ("Other", PN_TYPE_INVERTER, 100.0, 100.0);
    PN_CHECK (node_at (150.0, 110.0) == b);
    PN_CHECK (node_at (110.0, 110.0) == a);
    PN_CHECK (pn_sheet_hit_node (nodes, "Other", 150.0, 110.0) == other);
    PN_CHECK (pn_sheet_hit_node (nodes, NULL, 150.0, 110.0) == other);
    teardown ();
}

/* The body and the plot are told apart, and the rows of ports are body. */
static void
test_plot (void)
{
    PnNode *node;
    double  body;

    setup ();
    node = add (test_node_get_type (), 100.0, 100.0);
    pn_node_set_n_inputs (node, 3);
    body = pn_sheet_body_height (node);
    PN_CHECK_NEAR (body, pn_node_get_header_height (node)
                         + 3 * PN_NODE_INPUT_ROW_HEIGHT, 0.001);

    PN_CHECK (node_at (150.0, 99.0 + body) == node);
    PN_CHECK (pn_sheet_hit_plot (nodes, SHEET, 150.0, 99.0 + body) == NULL);
    PN_CHECK (node_at (150.0, 101.0 + body) == NULL);
    PN_CHECK (pn_sheet_hit_plot (nodes, SHEET, 150.0, 101.0 + body) == node);
    PN_CHECK (pn_sheet_hit_plot (nodes, "Other", 150.0, 101.0 + body)
              == NULL);
    PN_CHECK (pn_sheet_hit_plot (nodes, SHEET, 150.0,
                                 101.0 + body + PLOT_HEIGHT) == NULL);

    /* Some plots are not enlarged by a click. */
    PN_NODE_GET_CLASS (node)->paint_plot_skip_zoom = TRUE;
    PN_CHECK (pn_sheet_hit_plot (nodes, SHEET, 150.0, 101.0 + body) == NULL);
    PN_NODE_GET_CLASS (node)->paint_plot_skip_zoom = FALSE;
    teardown ();
}

/* A selection rectangle takes a node by its header, not by its plot. */
static void
test_rectangle (void)
{
    PnNode *node;
    double  header;

    setup ();
    node   = add (test_node_get_type (), 100.0, 100.0);
    header = pn_node_get_header_height (node);

    PN_CHECK (pn_sheet_node_in_rect (node, 0.0, 0.0, 500.0, 500.0));
    PN_CHECK (pn_sheet_node_in_rect (node, 150.0, 110.0, 1.0, 1.0));
    PN_CHECK (pn_sheet_node_in_rect (node, 0.0, 0.0, 100.0, 100.0));
    PN_CHECK_FALSE (pn_sheet_node_in_rect (node, 0.0, 0.0, 99.0, 500.0));
    PN_CHECK_FALSE (pn_sheet_node_in_rect (node, 241.0, 0.0, 99.0, 500.0));
    PN_CHECK_FALSE (pn_sheet_node_in_rect (node, 0.0, 0.0, 500.0, 99.0));
    PN_CHECK_FALSE (pn_sheet_node_in_rect (node, 0.0, 101.0 + header,
                                           500.0, 50.0));
    teardown ();
}

/* ---- ports ---- */

static void
check_port (double x, double y, PnNode *node, PnPortKind kind, gint index)
{
    PnPortKind  got_kind  = PN_PORT_NONE;
    gint        got_index = -1;

    PN_CHECK (pn_sheet_hit_port (nodes, SHEET, x, y, &got_kind, &got_index)
              == node);
    PN_CHECK_CMPINT (got_kind,  ==, kind);
    PN_CHECK_CMPINT (got_index, ==, index);
}

static void
test_ports (void)
{
    PnNode *node, *source;
    double  header, w, h;
    gint    i;

    setup ();
    node   = add (test_node_get_type (), 100.0, 100.0);
    header = pn_node_get_header_height (node);

    /* Single ports are in the middle of the header. */
    check_port (100.0, 100.0 + header / 2.0, node, PN_PORT_INPUT,  0);
    check_port (240.0, 100.0 + header / 2.0, node, PN_PORT_OUTPUT, 0);
    check_port (170.0, 100.0 + header / 2.0, NULL, PN_PORT_NONE,   0);

    /* A little beside the tab will do, on every side. */
    check_port (93.0,  100.0 + header / 2.0, node, PN_PORT_INPUT, 0);
    check_port (107.0, 100.0 + header / 2.0, node, PN_PORT_INPUT, 0);
    check_port (92.0,  100.0 + header / 2.0, NULL, PN_PORT_NONE,  0);
    check_port (108.0, 100.0 + header / 2.0, NULL, PN_PORT_NONE,  0);
    check_port (100.0, 108.5 + header / 2.0, node, PN_PORT_INPUT, 0);
    check_port (100.0, 109.5 + header / 2.0, NULL, PN_PORT_NONE,  0);

    /* Several are in rows below the header. */
    pn_node_set_n_inputs  (node, 3);
    pn_node_set_n_outputs (node, 2);
    for (i = 0; i < 3; i++)
        check_port (100.0, pn_sheet_input_port_y (node, i),
                    node, PN_PORT_INPUT, i);
    for (i = 0; i < 2; i++)
        check_port (240.0, pn_sheet_output_port_y (node, i),
                    node, PN_PORT_OUTPUT, i);
    PN_CHECK_NEAR (pn_sheet_input_port_y (node, 2),
                   100.0 + header + 2.5 * PN_NODE_INPUT_ROW_HEIGHT, 0.001);
    check_port (240.0, pn_sheet_input_port_y (node, 2), NULL,
                PN_PORT_NONE, 0);

    /* A node without inputs has no port on that side. */
    source = add (PN_TYPE_INJECT, 500.0, 100.0);
    pn_node_get_size (source, &w, &h);
    check_port (500.0, pn_sheet_output_port_y (source, 0), NULL,
                PN_PORT_NONE, 0);
    check_port (500.0 + w, pn_sheet_output_port_y (source, 0), source,
                PN_PORT_OUTPUT, 0);

    PN_CHECK (pn_sheet_hit_port (nodes, "Other", 500.0 + w,
                                 pn_sheet_output_port_y (source, 0),
                                 NULL, NULL) == NULL);
    teardown ();
}

/* ---- the controls on the nodes ---- */

static void
test_inject_button (void)
{
    PnNode *node;
    double  header;

    setup ();
    node   = add (PN_TYPE_INJECT, 100.0, 100.0);
    header = pn_node_get_header_height (node);

    /* Left of the node, with a gap between them. */
    PN_CHECK_NEAR (pn_sheet_left_extent (node),
                   PN_INJECT_BUTTON_WIDTH + PN_INJECT_BUTTON_GAP, 0.001);
    PN_CHECK (pn_sheet_hit_inject_button (nodes, SHEET, 90.0, 110.0)
              == PN_INJECT (node));
    PN_CHECK (pn_sheet_hit_inject_button (nodes, SHEET, 98.0, 110.0) == NULL);
    PN_CHECK (pn_sheet_hit_inject_button (nodes, SHEET, 80.0, 110.0) == NULL);
    PN_CHECK (pn_sheet_hit_inject_button (nodes, SHEET, 90.0, 101.0 + header)
              == NULL);
    PN_CHECK (pn_sheet_hit_inject_button (nodes, "Other", 90.0, 110.0)
              == NULL);
    PN_CHECK (node_at (90.0, 110.0) == NULL);

    /* With an icon it is a square. */
    g_object_set (node, "button-icon", "media-playback-start", NULL);
    PN_CHECK_NEAR (pn_sheet_inject_button_width (PN_INJECT (node)),
                   header, 0.001);
    PN_CHECK (pn_sheet_hit_inject_button (nodes, SHEET, 80.0, 110.0)
              == PN_INJECT (node));
    teardown ();
}

/* Goes over the area of two overlapping nodes of @type.  At each point the
 * upper one must be found where @hits says it has the control, else the
 * lower one, else none.  Returns how often there was one. */
static guint
sweep (GType type,
       gpointer (*find) (const gchar *sheet, double x, double y, gint *part),
       gint     (*hits) (PnNode *node, double x, double y))
{
    PnNode *lower = add (type, 100.0, 100.0);
    PnNode *upper = add (type, 107.0, 105.0);
    guint   count = 0, wrong = 0;
    double  w, h, x, y;

    add_on ("Other", type, 103.0, 103.0);
    pn_node_get_size (upper, &w, &h);

    for (y = 95.0; y < 110.0 + h; y += 2.0)
        for (x = 75.0; x < 135.0 + w; x += 2.0)
        {
            PnNode   *expected = NULL;
            gint      part = -1, expected_part;
            gpointer  found;

            expected_part = hits (upper, x, y);
            if (expected_part >= 0)
                expected = upper;
            else if ((expected_part = hits (lower, x, y)) >= 0)
                expected = lower;

            found = find (SHEET, x, y, &part);
            if (found != (gpointer) expected || part != expected_part)
                wrong++;
            if (find ("Nowhere", x, y, &part) != NULL)
                wrong++;
            if (expected != NULL)
                count++;
        }
    PN_CHECK_CMPINT (wrong, ==, 0);
    return count;
}

static gpointer
find_key (const gchar *sheet, double x, double y, gint *part)
{
    return pn_sheet_hit_keypad_key (nodes, sheet, x, y, part);
}

static gint
hits_key (PnNode *node, double x, double y)
{
    return pn_keypad_hit_key (PN_KEYPAD (node), x, y);
}

static gpointer
find_chat (const gchar *sheet, double x, double y, gint *part)
{
    PnChatHit  hit;
    PnChat    *chat = pn_sheet_hit_chat_input (nodes, sheet, x, y, &hit);

    *part = hit == PN_CHAT_HIT_NONE ? -1 : (gint) hit;
    return chat;
}

static gint
hits_chat (PnNode *node, double x, double y)
{
    const PnChatHit hit = pn_chat_hit_input (PN_CHAT (node), x, y);

    return hit == PN_CHAT_HIT_NONE ? -1 : (gint) hit;
}

static gpointer
find_switch (const gchar *sheet, double x, double y, gint *part)
{
    PnSwitch *found = pn_sheet_hit_switch (nodes, sheet, x, y);

    *part = found != NULL ? 0 : -1;
    return found;
}

static gint
hits_switch (PnNode *node, double x, double y)
{
    return pn_switch_hit_slider (PN_SWITCH (node), x, y) ? 0 : -1;
}

static gpointer
find_auto_switch (const gchar *sheet, double x, double y, gint *part)
{
    return pn_sheet_hit_auto_switch (nodes, sheet, x, y, part);
}

static gint
hits_auto_switch (PnNode *node, double x, double y)
{
    return pn_auto_switch_hit_mode (PN_AUTO_SWITCH (node), x, y);
}

static gpointer
find_knob (const gchar *sheet, double x, double y, gint *part)
{
    PnKnob *found = pn_sheet_hit_knob (nodes, sheet, x, y);

    *part = found != NULL ? 0 : -1;
    return found;
}

static gint
hits_knob (PnNode *node, double x, double y)
{
    return pn_knob_hit_knob (PN_KNOB (node), x, y) ? 0 : -1;
}

static void
test_controls (void)
{
    setup ();
    PN_CHECK_CMPINT (sweep (PN_TYPE_KEYPAD, find_key, hits_key), >, 0);
    teardown ();
    setup ();
    PN_CHECK_CMPINT (sweep (PN_TYPE_CHAT, find_chat, hits_chat), >, 0);
    teardown ();
    setup ();
    PN_CHECK_CMPINT (sweep (PN_TYPE_SWITCH, find_switch, hits_switch), >, 0);
    teardown ();
    setup ();
    PN_CHECK_CMPINT (sweep (PN_TYPE_AUTO_SWITCH, find_auto_switch,
                            hits_auto_switch), >, 0);
    teardown ();
    setup ();
    PN_CHECK_CMPINT (sweep (PN_TYPE_KNOB, find_knob, hits_knob), >, 0);
    teardown ();
}

/* A file may be dropped on all of the node, and on no other kind. */
static void
test_filedrop (void)
{
    PnNode *node;
    double  w, h;

    setup ();
    node = add (PN_TYPE_FILEDROP, 100.0, 100.0);
    add (PN_TYPE_INVERTER, 100.0, 100.0);
    pn_node_get_size (node, &w, &h);
    PN_CHECK (h > pn_sheet_body_height (node));
    PN_CHECK (pn_sheet_hit_filedrop (nodes, SHEET, 101.0, 101.0) == node);
    PN_CHECK (pn_sheet_hit_filedrop (nodes, SHEET, 99.0 + w, 99.0 + h)
              == node);
    PN_CHECK (pn_sheet_hit_filedrop (nodes, SHEET, 101.0 + w, 101.0) == NULL);
    PN_CHECK (pn_sheet_hit_filedrop (nodes, "Other", 101.0, 101.0) == NULL);
    teardown ();
}

static void
test_comment_handles (void)
{
    PnNode    *node;
    PnComment *comment;
    double     w, h;

    setup ();
    node    = add (PN_TYPE_COMMENT, 100.0, 100.0);
    comment = PN_COMMENT (node);
    pn_node_get_size (node, &w, &h);

#define HANDLE(x, y) pn_sheet_hit_comment_handle (comment, x, y)
    PN_CHECK_CMPINT (HANDLE (100.0, 100.0), ==,
                     PN_RESIZE_LEFT | PN_RESIZE_TOP);
    PN_CHECK_CMPINT (HANDLE (100.0 + w / 2, 100.0), ==, PN_RESIZE_TOP);
    PN_CHECK_CMPINT (HANDLE (100.0 + w, 100.0), ==,
                     PN_RESIZE_RIGHT | PN_RESIZE_TOP);
    PN_CHECK_CMPINT (HANDLE (100.0 + w, 100.0 + h / 2), ==, PN_RESIZE_RIGHT);
    PN_CHECK_CMPINT (HANDLE (100.0 + w, 100.0 + h), ==,
                     PN_RESIZE_RIGHT | PN_RESIZE_BOTTOM);
    PN_CHECK_CMPINT (HANDLE (100.0 + w / 2, 100.0 + h), ==,
                     PN_RESIZE_BOTTOM);
    PN_CHECK_CMPINT (HANDLE (100.0, 100.0 + h), ==,
                     PN_RESIZE_LEFT | PN_RESIZE_BOTTOM);
    PN_CHECK_CMPINT (HANDLE (100.0, 100.0 + h / 2), ==, PN_RESIZE_LEFT);
    PN_CHECK_CMPINT (HANDLE (100.0 + w / 2, 100.0 + h / 2), ==,
                     PN_RESIZE_NONE);
    PN_CHECK_CMPINT (HANDLE (100.0 + PN_COMMENT_HANDLE_SIZE, 100.0), ==,
                     PN_RESIZE_NONE);
#undef HANDLE
    teardown ();
}

/* ---- wires ---- */

static void
test_wire (void)
{
    PnNode *a, *b, *other;
    PnWire *wire, *second;
    double  x1, y1, x2, y2;

    setup ();
    a    = add (test_node_get_type (), 100.0, 100.0);
    b    = add (test_node_get_type (), 2100.0, 500.0);
    wire = join (a, 0, b, 0);
    PN_CHECK (pn_sheet_wire_endpoints (SHEET, wire, &x1, &y1, &x2, &y2));
    PN_CHECK_NEAR (x1, 240.0, 0.001);
    PN_CHECK_NEAR (y1, pn_sheet_output_port_y (a, 0), 0.001);
    PN_CHECK_NEAR (x2, 2100.0, 0.001);
    PN_CHECK_NEAR (y2, pn_sheet_input_port_y (b, 0), 0.001);

    /* Both ends, and the middle, which is halfway for the S it makes. */
    PN_CHECK (wire_at (x1, y1) == wire);
    PN_CHECK (wire_at (x2, y2) == wire);
    PN_CHECK (wire_at ((x1 + x2) / 2, (y1 + y2) / 2) == wire);
    PN_CHECK (wire_at (x1 + 5.0, y1 + 4.0) == wire);
    PN_CHECK (wire_at (x1 + 5.0, y1 + 6.0) == NULL);
    /* It leaves level, so a quarter of the way it is off the diagonal. */
    PN_CHECK (wire_at (x1 + (x2 - x1) / 4, y1 + (y2 - y1) / 4) == NULL);

    /* The later of two on one path, unless it is of another sheet. */
    second = join (a, 0, b, 0);
    PN_CHECK (wire_at (x1, y1) == second);
    pn_wire_store_remove (wires, second);
    PN_CHECK (wire_at (x1, y1) == wire);
    PN_CHECK (pn_sheet_hit_wire (wires, "Other", x1, y1) == NULL);

    /* A wire between sheets is on neither. */
    other  = add_on ("Other", test_node_get_type (), 600.0, 100.0);
    second = join (a, 0, other, 0);
    PN_CHECK_FALSE (pn_sheet_has_wire (SHEET, second));
    PN_CHECK_FALSE (pn_sheet_has_wire ("Other", second));
    PN_CHECK (pn_sheet_has_wire (NULL, second));
    PN_CHECK_FALSE (pn_sheet_wire_endpoints (SHEET, second,
                                             &x1, &y1, &x2, &y2));
    PN_CHECK (wire_at (600.0, pn_sheet_input_port_y (other, 0)) == NULL);
    teardown ();
}

/* It goes to the port it feeds, and is found everywhere along a line. */
static void
test_wire_ports (void)
{
    PnNode *a, *b;
    PnWire *wires_in[3];
    double  x;
    guint   missed = 0;
    gint    i;

    setup ();
    a = add (test_node_get_type (), 100.0, 100.0);
    b = add (test_node_get_type (), 600.0, 300.0);
    pn_node_set_n_outputs (a, 3);
    pn_node_set_n_inputs  (b, 3);
    for (i = 0; i < 3; i++)
        wires_in[i] = join (a, i, b, 2 - i);
    for (i = 0; i < 3; i++)
    {
        PN_CHECK (wire_at (240.0, pn_sheet_output_port_y (a, i))
                  == wires_in[i]);
        PN_CHECK (wire_at (600.0, pn_sheet_input_port_y (b, 2 - i))
                  == wires_in[i]);
    }
    teardown ();

    /* Much longer than the pieces the curve is taken in. */
    setup ();
    a = add (test_node_get_type (), 100.0, 100.0);
    b = add (test_node_get_type (), 20000.0, 100.0);
    join (a, 0, b, 0);
    for (x = 240.0; x <= 20000.0; x += 7.0)
        if (wire_at (x, pn_sheet_output_port_y (a, 0)) == NULL)
            missed++;
    PN_CHECK_CMPINT (missed, ==, 0);
    teardown ();
}

/* ---- shapes ---- */

static void
test_shapes (void)
{
    PN_CHECK (pn_sheet_rects_overlap (0, 0, 10, 10, 5, 5, 15, 15));
    PN_CHECK (pn_sheet_rects_overlap (0, 0, 10, 10, 2, 2, 3, 3));
    PN_CHECK (pn_sheet_rects_overlap (0, 0, 10, 10, 10, 10, 20, 20));
    PN_CHECK_FALSE (pn_sheet_rects_overlap (0, 0, 10, 10, 11, 0, 20, 10));
    PN_CHECK_FALSE (pn_sheet_rects_overlap (0, 0, 10, 10, 0, 11, 10, 20));

    PN_CHECK_NEAR (pn_sheet_round_to_grid (29.9),  20.0,  0.001);
    PN_CHECK_NEAR (pn_sheet_round_to_grid (30.1),  40.0,  0.001);
    PN_CHECK_NEAR (pn_sheet_round_to_grid (-29.0), -20.0, 0.001);
}

/* ---- a free spot ---- */

/* The part of the sheet in view. */
typedef struct { double x, y, w, h; } View;

/* Finds a spot for a new node of @type, and adds the node there. */
static PnNode *
place (GType type, const View *view, gboolean snap)
{
    PnNode  *node = g_object_new (type, NULL);
    PnPoint  at   = { -1.0, -1.0 };

    pn_sheet_find_free_spot (nodes, SHEET, node,
                             view->x, view->y, view->w, view->h, snap, &at);
    g_object_unref (node);
    return add (type, at.x, at.y);
}

static gboolean
in_view (PnNode *node, const View *view)
{
    const PnPoint *p    = pn_node_get_position (node);
    const double   left = pn_sheet_left_extent (node);
    double         w, h;

    pn_node_get_size (node, &w, &h);
    return p->x - left >= view->x && p->x + w <= view->x + view->w &&
           p->y >= view->y && p->y + h <= view->y + view->h;
}

/* Pairs of nodes on the sheet that overlap, fire buttons included. */
static guint
count_overlaps (void)
{
    guint i, j, count = 0;

    for (i = 0; i < pn_node_store_get_length (nodes); i++)
        for (j = 0; j < i; j++)
        {
            PnNode        *a = pn_node_store_get_node (nodes, i);
            PnNode        *b = pn_node_store_get_node (nodes, j);
            const PnPoint *p = pn_node_get_position (a);
            const PnPoint *q = pn_node_get_position (b);
            double         aw, ah, bw, bh;

            if (!pn_sheet_has_node (SHEET, a) || !pn_sheet_has_node (SHEET, b))
                continue;
            pn_node_get_size (a, &aw, &ah);
            pn_node_get_size (b, &bw, &bh);
            if (pn_sheet_rects_overlap (p->x - pn_sheet_left_extent (a), p->y,
                                        p->x + aw, p->y + ah,
                                        q->x - pn_sheet_left_extent (b), q->y,
                                        q->x + bw, q->y + bh))
                count++;
        }
    return count;
}

static void
test_free_middle (void)
{
    const View     view = { 1003.0, 507.0, 700.0, 400.0 };
    const PnPoint *p;
    PnNode        *node;
    double         w, h;

    setup ();
    add_on ("Other", PN_TYPE_INVERTER, 1283.0, 687.0);   /* in the way */
    node = place (PN_TYPE_INVERTER, &view, FALSE);
    p    = pn_node_get_position (node);
    pn_node_get_size (node, &w, &h);
    PN_CHECK_NEAR (p->x + w / 2, 1353.0, 0.001);
    PN_CHECK_NEAR (p->y + h / 2, 707.0, 0.001);
    teardown ();

    setup ();
    node = place (PN_TYPE_INVERTER, &view, TRUE);
    p    = pn_node_get_position (node);
    PN_CHECK_NEAR (p->x, pn_sheet_round_to_grid (p->x), 0.001);
    PN_CHECK_NEAR (p->y, pn_sheet_round_to_grid (p->y), 0.001);
    PN_CHECK_NEAR (p->x + w / 2, 1353.0, PN_GRID_STEP / 2);
    PN_CHECK_NEAR (p->y + h / 2, 707.0, PN_GRID_STEP / 2);
    teardown ();
}

/* The second goes right below the first. */
static void
test_free_below (void)
{
    const View     view = { 0.0, 0.0, 700.0, 400.0 };
    const PnPoint *p, *q;
    PnNode        *a, *b;
    double         w, h;

    setup ();
    a = place (PN_TYPE_INVERTER, &view, TRUE);
    b = place (PN_TYPE_INVERTER, &view, TRUE);
    p = pn_node_get_position (a);
    q = pn_node_get_position (b);
    pn_node_get_size (a, &w, &h);
    PN_CHECK_NEAR (q->x, p->x, 0.001);
    PN_CHECK_NEAR (q->y, p->y + h + PN_GRID_STEP, 0.001);
    teardown ();
}

/* In a low view the second goes beside the first, although there is a
 * nearer spot below, out of view. */
static void
test_free_beside (void)
{
    const View view = { 400.0, 300.0, 700.0, 100.0 };
    PnNode    *a, *b;

    setup ();
    a = place (PN_TYPE_INVERTER, &view, TRUE);
    b = place (PN_TYPE_INVERTER, &view, TRUE);
    PN_CHECK (in_view (a, &view));
    PN_CHECK (in_view (b, &view));
    PN_CHECK_CMPINT (count_overlaps (), ==, 0);
    teardown ();
}

/* In view as long as there is room, then outside of it. */
static void
test_free_full (void)
{
    const GType types[] = { PN_TYPE_INVERTER, PN_TYPE_INJECT,
                            test_node_get_type () };
    const View  view = { 400.0, 300.0, 700.0, 400.0 };
    guint       i, n_seen = 0;
    gboolean    left_view = FALSE, back = FALSE;

    setup ();
    for (i = 0; i < 40; i++)
    {
        PnNode        *node = place (types[i % G_N_ELEMENTS (types)],
                                     &view, TRUE);
        const PnPoint *p    = pn_node_get_position (node);

        PN_CHECK (p->x - pn_sheet_left_extent (node) >= 0.0 && p->y >= 0.0);
        if (in_view (node, &view))
            n_seen++;
    }
    PN_CHECK_CMPINT (n_seen, >=, 6);
    PN_CHECK_CMPINT (n_seen, <, 40);
    PN_CHECK_CMPINT (count_overlaps (), ==, 0);
    teardown ();

    /* Of one kind: once one is outside, all that follow are. */
    setup ();
    for (i = 0; i < 30; i++)
    {
        if (in_view (place (PN_TYPE_INVERTER, &view, TRUE), &view))
            back = back || left_view;
        else
            left_view = TRUE;
    }
    PN_CHECK (left_view);
    PN_CHECK_FALSE (back);
    PN_CHECK_CMPINT (count_overlaps (), ==, 0);
    teardown ();
}

/* A view smaller than the node, at the corner of the sheet. */
static void
test_free_small_view (void)
{
    const View view = { 0.0, 0.0, 50.0, 30.0 };
    guint      i;

    setup ();
    for (i = 0; i < 8; i++)
    {
        PnNode        *node = place (PN_TYPE_INJECT, &view, TRUE);
        const PnPoint *p    = pn_node_get_position (node);

        PN_CHECK (p->x - pn_sheet_left_extent (node) >= 0.0 && p->y >= 0.0);
    }
    PN_CHECK_CMPINT (count_overlaps (), ==, 0);
    teardown ();
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-sheet-geometry");

    pn_test_add ("node",            test_node);
    pn_test_add ("plot",            test_plot);
    pn_test_add ("rectangle",       test_rectangle);
    pn_test_add ("ports",           test_ports);
    pn_test_add ("inject_button",   test_inject_button);
    pn_test_add ("controls",        test_controls);
    pn_test_add ("filedrop",        test_filedrop);
    pn_test_add ("comment_handles", test_comment_handles);
    pn_test_add ("wire",            test_wire);
    pn_test_add ("wire_ports",      test_wire_ports);
    pn_test_add ("shapes",          test_shapes);
    pn_test_add ("free_middle",     test_free_middle);
    pn_test_add ("free_below",      test_free_below);
    pn_test_add ("free_beside",     test_free_beside);
    pn_test_add ("free_full",       test_free_full);
    pn_test_add ("free_small_view", test_free_small_view);
    return pn_test_run ();
}
