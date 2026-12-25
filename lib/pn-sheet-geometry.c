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

#include "pn-sheet-geometry.h"
#include "pn-filedrop.h"

#include <math.h>

/* ------------------------------------------------------------------ */
/*  Membership                                                        */
/* ------------------------------------------------------------------ */

gboolean
pn_sheet_has_node (const gchar *sheet, PnNode *node)
{
    return sheet == NULL ||
           g_strcmp0 (pn_node_get_worksheet (node), sheet) == 0;
}

gboolean
pn_sheet_has_wire (const gchar *sheet, PnWire *wire)
{
    PnNode *src = pn_wire_get_source (wire);
    PnNode *dst = pn_wire_get_target (wire);
    if (src == NULL || dst == NULL)
        return FALSE;
    return pn_sheet_has_node (sheet, src) && pn_sheet_has_node (sheet, dst);
}

/* ------------------------------------------------------------------ */
/*  Shapes                                                            */
/* ------------------------------------------------------------------ */

/* Axis-aligned rectangle overlap test (inclusive).  Used by the painter
 * to skip wires and nodes that fall outside the current cairo clip, so a
 * small partial redraw (e.g. just around a moving message-flow light)
 * does not pay to lay out and paint the whole sheet. */
gboolean
pn_sheet_rects_overlap (double ax0, double ay0, double ax1, double ay1,
                        double bx0, double by0, double bx1, double by1)
{
    return ax0 <= bx1 && ax1 >= bx0 && ay0 <= by1 && ay1 >= by0;
}

double
pn_sheet_round_to_grid (double v)
{
    return round (v / PN_GRID_STEP) * PN_GRID_STEP;
}

/* World-space y of the centre of input port @index (0-based) of @node.
 *
 * Single-input nodes (N == 1) keep the historical position — the centre
 * of the header edge (header_h/2) — bit-for-bit, so existing nodes
 * (including tall ones like graphs that anchor on the header centreline)
 * do not shift.
 *
 * Multi-input nodes (N >= 2) move their ports off the header into the
 * stacked lower section: port i sits at the centre of row i, header_h +
 * (i + 0.5)·row.  Used by the body painter, the port hit-test, and the
 * wire renderer so all three agree on where a tab is. */
double
pn_sheet_input_port_y (PnNode *node, gint index)
{
    const gint    n  = pn_node_get_n_inputs       (node);
    const double  hh = pn_node_get_header_height   (node);
    const PnPoint *p = pn_node_get_position        (node);

    if (n <= 1)
        return p->y + hh * (double) (index + 1) / (double) (n + 1);

    return p->y + hh
         + ((double) index + 0.5) * PN_NODE_INPUT_ROW_HEIGHT;
}

/* World-space y of the centre of output port @index of @node — the
 * mirror image of pn_sheet_input_port_y(): a lone output sits on the header
 * centreline, 2+ outputs one per row down the stacked port section. */
double
pn_sheet_output_port_y (PnNode *node, gint index)
{
    const gint    n  = pn_node_get_n_outputs      (node);
    const double  hh = pn_node_get_header_height   (node);
    const PnPoint *p = pn_node_get_position        (node);

    if (n <= 1)
        return p->y + hh / 2.0;

    return p->y + hh
         + ((double) index + 0.5) * PN_NODE_INPUT_ROW_HEIGHT;
}

/* Height of a node's solid body — its header plus, for a multi-input
 * or multi-output node, the stacked port-row section fenced off below
 * it.  This is the filled/outlined rectangle and the node's selection
 * target; it deliberately excludes any paint_plot extension (a passive readout that
 * is not a hit target).  Single-input and input-less nodes report just
 * the header, so their footprint is unchanged. */
double
pn_sheet_body_height (PnNode *node)
{
    return pn_node_get_header_height (node)
         + pn_node_get_port_section_height (node);
}

/** Width of the fire-button tab for @inject — narrow when no icon is
 *  configured (legacy play-triangle look) and as wide as the header is
 *  tall when an icon name is set, giving a square hit area with room
 *  for the rendered theme icon. */
double
pn_sheet_inject_button_width (PnInject *inject)
{
    const gchar *icon = pn_inject_get_button_icon (inject);
    if (icon == NULL || *icon == '\0')
        return PN_INJECT_BUTTON_WIDTH;
    return pn_node_get_header_height (PN_NODE (inject));
}

/** How far @node is painted to the left of its position: the fire button
 *  of an Inject, else nothing. */
double
pn_sheet_left_extent (PnNode *node)
{
    return PN_IS_INJECT (node)
           ? pn_sheet_inject_button_width (PN_INJECT (node))
             + PN_INJECT_BUTTON_GAP
           : 0.0;
}

/** Compute the on-canvas plot rectangle for a node that exposes a
 *  #PnNodeClass.paint_plot vfunc — the region under the header where
 *  the painter would normally draw.  Centralised so the zoom
 *  hit-test, the "from" rect of the zoom animation, and the painter
 *  all agree on the same geometry — which is the node's client area
 *  (pn_node_get_client_area, reported in node-local coordinates)
 *  translated by the node's position.  Only ever called for nodes that
 *  do have a client area, so the reported rect is always valid here. */
void
pn_sheet_plot_rect (
        PnNode *node,
        double *out_x,
        double *out_y,
        double *out_w,
        double *out_h)
{
    const PnPoint *p = pn_node_get_position (node);
    double         cx = 0.0, cy = 0.0, cw = 0.0, ch = 0.0;

    pn_node_get_client_area (node, &cx, &cy, &cw, &ch);

    if (out_x) *out_x = p->x + cx;
    if (out_y) *out_y = p->y + cy;
    if (out_w) *out_w = cw;
    if (out_h) *out_h = ch;
}

/* Fill @cx/@cy (length 8) with the world-space centres of a comment
 * box's resize handles and @mask with the edge bitmask each handle
 * drives, for a box at top-left (@x,@y) with size @w×@h.  Order:
 * NW, N, NE, E, SE, S, SW, W. */
void
pn_sheet_comment_handles (double x, double y, double w, double h,
                          double cx[8], double cy[8], int mask[8])
{
    const double mx = x + w * 0.5, my = y + h * 0.5;
    const double rx = x + w,       by = y + h;

    cx[0] = x;  cy[0] = y;  mask[0] = PN_RESIZE_TOP    | PN_RESIZE_LEFT;
    cx[1] = mx; cy[1] = y;  mask[1] = PN_RESIZE_TOP;
    cx[2] = rx; cy[2] = y;  mask[2] = PN_RESIZE_TOP    | PN_RESIZE_RIGHT;
    cx[3] = rx; cy[3] = my; mask[3] = PN_RESIZE_RIGHT;
    cx[4] = rx; cy[4] = by; mask[4] = PN_RESIZE_BOTTOM | PN_RESIZE_RIGHT;
    cx[5] = mx; cy[5] = by; mask[5] = PN_RESIZE_BOTTOM;
    cx[6] = x;  cy[6] = by; mask[6] = PN_RESIZE_BOTTOM | PN_RESIZE_LEFT;
    cx[7] = x;  cy[7] = my; mask[7] = PN_RESIZE_LEFT;
}

/* Resolve a wire's on-canvas endpoints, matching the static wire
 * painter exactly so a light tracks the curve pixel-for-pixel.
 * Returns %FALSE for wires that are off this sheet or have a missing
 * endpoint (a wire removed mid-flight nulls its endpoints), which the
 * callers treat as "skip / expire". */
gboolean
pn_sheet_wire_endpoints (
        const gchar *sheet,
        PnWire      *wire,
        double      *x1,
        double      *y1,
        double      *x2,
        double      *y2)
{
    PnNode        *src;
    PnNode        *dst;
    const PnPoint *ps;
    const PnPoint *pt;
    double         sw, sh;

    if (!pn_sheet_has_wire (sheet, wire))
        return FALSE;

    src = pn_wire_get_source (wire);
    dst = pn_wire_get_target (wire);   /* both non-NULL per pn_sheet_has_wire */

    ps  = pn_node_get_position (src);
    pt  = pn_node_get_position (dst);
    pn_node_get_size (src, &sw, &sh);
    (void) sh;

    *x1 = ps->x + sw;
    *y1 = pn_sheet_output_port_y (src, pn_wire_get_source_output (wire));
    *x2 = pt->x;
    *y2 = pn_sheet_input_port_y (dst, pn_wire_get_target_input (wire));
    return TRUE;
}

/* ------------------------------------------------------------------ */
/*  Hit tests                                                         */
/* ------------------------------------------------------------------ */

/** Return the topmost node whose body contains (@x, @y), or %NULL. */
PnNode *
pn_sheet_hit_node (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y)
{
    const guint count = pn_node_store_get_length (nodes);
    gint i;

    /* Iterate front-to-back so the visually-topmost node wins.  Hit
     * testing intentionally targets only the header rectangle: the
     * graph plot extension below it is a passive readout, not a
     * selection target, so clicking inside the plot misses the node. */
    for (i = (gint) count - 1; i >= 0; i--)
    {
        PnNode        *node = pn_node_store_get_node (nodes, (guint) i);
        const PnPoint *p    = pn_node_get_position   (node);
        double         w, h;

        if (!pn_sheet_has_node (sheet, node))
            continue;

        pn_node_get_size (node, &w, &h);
        /* Select on the solid body — the header plus any multi-input
         * lower section — but not the passive paint_plot extension. */
        h = pn_sheet_body_height (node);

        if (x >= p->x && x < p->x + w &&
            y >= p->y && y < p->y + h)
            return node;
    }

    return NULL;
}

/** Return the topmost node whose plot extension contains (@x, @y),
 *  or %NULL.  Iterates front-to-back so a node stacked on top of
 *  another wins, mirroring #pn_sheet_hit_node's order.  A node is
 *  considered to have a plot extension exactly when its class
 *  exposes a #PnNodeClass.paint_plot vfunc. */
PnNode *
pn_sheet_hit_plot (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y)
{
    const guint count = pn_node_store_get_length (nodes);
    gint        i;

    for (i = (gint) count - 1; i >= 0; i--)
    {
        PnNode      *node  = pn_node_store_get_node (nodes, (guint) i);
        PnNodeClass *klass = PN_NODE_GET_CLASS (node);
        double       px, py, pw, ph;

        if (klass->paint_plot == NULL)
            continue;
        /* Opt-out: meter-style nodes whose at-rest footprint is
         * already the user-facing reading surface (#PnAnalogMeter
         * and its subclasses) pin this so a press selects / drags
         * the node like any other header-only entry instead of
         * lifting it into the centred zoom overlay. */
        if (klass->paint_plot_skip_zoom)
            continue;
        if (!pn_sheet_has_node (sheet, node))
            continue;

        pn_sheet_plot_rect (node, &px, &py, &pw, &ph);

        if (x >= px && x < px + pw &&
            y >= py && y < py + ph)
            return node;
    }

    return NULL;
}

/** Front-to-back search for the #PnFileDrop whose full footprint
 *  (header + drop area) contains (@x, @y), or %NULL when the point
 *  lands on no file-drop node.  Unlike pn_sheet_hit_node (header only)
 *  this tests the whole rectangle so a file can be dropped anywhere on
 *  the node, including its drop area. */
PnNode *
pn_sheet_hit_filedrop (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y)
{
    const guint count = pn_node_store_get_length (nodes);
    gint        i;

    for (i = (gint) count - 1; i >= 0; i--)
    {
        PnNode        *node = pn_node_store_get_node (nodes, (guint) i);
        const PnPoint *p;
        double         w, h;

        if (!PN_IS_FILEDROP (node))
            continue;
        if (!pn_sheet_has_node (sheet, node))
            continue;

        p = pn_node_get_position (node);
        pn_node_get_size (node, &w, &h);

        if (x >= p->x && x < p->x + w &&
            y >= p->y && y < p->y + h)
            return node;
    }

    return NULL;
}

/** Return the topmost node whose input or output port contains
 *  (@x, @y), or %NULL.  The hit area is enlarged by a small slop so
 *  the user does not have to land exactly on the 7×10 px tab.  When
 *  @out_index is non-%NULL it receives the 0-based index of the port
 *  hit on its side — which input, or which output (relevant only for
 *  multi-input / multi-output nodes; 0 for ordinary ones). */
PnNode *
pn_sheet_hit_port (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y,
        PnPortKind  *out_kind,
        gint        *out_index)
{
    const guint  count = pn_node_store_get_length (nodes);
    const double slop  = 4.0;
    gint i;

    if (out_index) *out_index = 0;

    for (i = (gint) count - 1; i >= 0; i--)
    {
        PnNode        *node = pn_node_store_get_node (nodes, (guint) i);
        const PnPoint *p    = pn_node_get_position   (node);
        double         nw, nh;

        if (!pn_sheet_has_node (sheet, node))
            continue;

        pn_node_get_size (node, &nw, &nh);
        (void) nh;

        if (pn_node_get_has_output (node))
        {
            const gint   n_outputs = pn_node_get_n_outputs (node);
            const double ox        = p->x + nw - PN_PORT_WIDTH / 2.0;
            gint         k;

            for (k = 0; k < n_outputs; k++)
            {
                const double oy = pn_sheet_output_port_y (node, k)
                                  - PN_PORT_HEIGHT / 2.0;

                if (x >= ox - slop && x < ox + PN_PORT_WIDTH  + slop &&
                    y >= oy - slop && y < oy + PN_PORT_HEIGHT + slop)
                {
                    if (out_kind)  *out_kind  = PN_PORT_OUTPUT;
                    if (out_index) *out_index = k;
                    return node;
                }
            }
        }

        if (pn_node_get_has_input (node))
        {
            const gint   n_inputs = pn_node_get_n_inputs (node);
            const double ix       = p->x - PN_PORT_WIDTH / 2.0;
            gint         k;

            for (k = 0; k < n_inputs; k++)
            {
                const double iy = pn_sheet_input_port_y (node, k)
                                  - PN_PORT_HEIGHT / 2.0;

                if (x >= ix - slop && x < ix + PN_PORT_WIDTH  + slop &&
                    y >= iy - slop && y < iy + PN_PORT_HEIGHT + slop)
                {
                    if (out_kind)  *out_kind  = PN_PORT_INPUT;
                    if (out_index) *out_index = k;
                    return node;
                }
            }
        }
    }

    if (out_kind) *out_kind = PN_PORT_NONE;
    return NULL;
}

/** Return the topmost #PnInject whose left-edge fire button contains
 *  (@x, @y), or %NULL when no inject node's button was hit. */
PnInject *
pn_sheet_hit_inject_button (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y)
{
    const guint count = pn_node_store_get_length (nodes);
    gint i;

    for (i = (gint) count - 1; i >= 0; i--)
    {
        PnNode        *node = pn_node_store_get_node (nodes, (guint) i);
        const PnPoint *p;
        double         bw;

        if (!PN_IS_INJECT (node))
            continue;
        if (!pn_sheet_has_node (sheet, node))
            continue;

        p  = pn_node_get_position (node);
        bw = pn_sheet_inject_button_width (PN_INJECT (node));
        if (x >= p->x - bw - PN_INJECT_BUTTON_GAP &&
            x <  p->x - PN_INJECT_BUTTON_GAP &&
            y >= p->y && y < p->y + pn_node_get_header_height (node))
            return PN_INJECT (node);
    }

    return NULL;
}

/** Topmost #PnKeypad with a key under (@x, @y), or %NULL when the
 *  point hits no key.  @out_key receives the index into the keypad's
 *  key table.  The keypad's client area is a grid of buttons rather
 *  than a readout, so — like the inject fire button and the switch
 *  slider — a press on it is routed to the control instead of to the
 *  generic plot / marquee handling. */
PnKeypad *
pn_sheet_hit_keypad_key (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y,
        gint        *out_key)
{
    const guint count = pn_node_store_get_length (nodes);
    gint i;

    if (out_key != NULL)
        *out_key = -1;

    for (i = (gint) count - 1; i >= 0; i--)
    {
        PnNode *node = pn_node_store_get_node (nodes, (guint) i);
        gint    key;

        if (!PN_IS_KEYPAD (node))
            continue;
        if (!pn_sheet_has_node (sheet, node))
            continue;

        key = pn_keypad_hit_key (PN_KEYPAD (node), x, y);
        if (key >= 0)
        {
            if (out_key != NULL)
                *out_key = key;
            return PN_KEYPAD (node);
        }
    }

    return NULL;
}

/** Topmost #PnChat whose entry strip or inline Send button contains
 *  (@x, @y).  @out_hit reports which of the two regions was hit.
 *  Returns %NULL (with @*out_hit == #PN_CHAT_HIT_NONE) when no chat's
 *  bottom-row controls were hit.  Routed before the generic plot
 *  hit-test in on_button_press so the entry / Send rectangles win
 *  over the surrounding bubbles area. */
PnChat *
pn_sheet_hit_chat_input (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y,
        PnChatHit   *out_hit)
{
    const guint count = pn_node_store_get_length (nodes);
    gint i;

    if (out_hit != NULL)
        *out_hit = PN_CHAT_HIT_NONE;

    for (i = (gint) count - 1; i >= 0; i--)
    {
        PnNode *node = pn_node_store_get_node (nodes, (guint) i);
        PnChatHit hit;

        if (!PN_IS_CHAT (node))
            continue;
        if (!pn_sheet_has_node (sheet, node))
            continue;

        hit = pn_chat_hit_input (PN_CHAT (node), x, y);
        if (hit != PN_CHAT_HIT_NONE)
        {
            if (out_hit != NULL)
                *out_hit = hit;
            return PN_CHAT (node);
        }
    }

    return NULL;
}

PnSwitch *
pn_sheet_hit_switch (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y)
{
    gint i;

    for (i = (gint) pn_node_store_get_length (nodes) - 1; i >= 0; i--)
    {
        PnNode *node = pn_node_store_get_node (nodes, (guint) i);

        if (PN_IS_SWITCH (node) && pn_sheet_has_node (sheet, node) &&
            pn_switch_hit_slider (PN_SWITCH (node), x, y))
            return PN_SWITCH (node);
    }
    return NULL;
}

PnAutoSwitch *
pn_sheet_hit_auto_switch (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y,
        gint        *out_mode)
{
    gint i;

    if (out_mode != NULL)
        *out_mode = -1;

    for (i = (gint) pn_node_store_get_length (nodes) - 1; i >= 0; i--)
    {
        PnNode *node = pn_node_store_get_node (nodes, (guint) i);
        gint    mode;

        if (!PN_IS_AUTO_SWITCH (node) || !pn_sheet_has_node (sheet, node))
            continue;

        mode = pn_auto_switch_hit_mode (PN_AUTO_SWITCH (node), x, y);
        if (mode >= 0)
        {
            if (out_mode != NULL)
                *out_mode = mode;
            return PN_AUTO_SWITCH (node);
        }
    }
    return NULL;
}

PnKnob *
pn_sheet_hit_knob (
        PnNodeStore *nodes,
        const gchar *sheet,
        double       x,
        double       y)
{
    gint i;

    for (i = (gint) pn_node_store_get_length (nodes) - 1; i >= 0; i--)
    {
        PnNode *node = pn_node_store_get_node (nodes, (guint) i);

        if (PN_IS_KNOB (node) && pn_sheet_has_node (sheet, node) &&
            pn_knob_hit_knob (PN_KNOB (node), x, y))
            return PN_KNOB (node);
    }
    return NULL;
}

/* Return the resize-edge bitmask of the comment handle at (@wx,@wy), or
 * %PN_RESIZE_NONE.  Only meaningful while @comment is selected. */
int
pn_sheet_hit_comment_handle (PnComment *comment, double wx, double wy)
{
    const PnPoint        *p = pn_node_get_position (PN_NODE (comment));
    PnCommentPaintState   st;
    double                cx[8], cy[8];
    int                   mask[8], i;
    const double          hs = PN_COMMENT_HANDLE_SIZE;

    pn_comment_get_paint_state (comment, &st);
    pn_sheet_comment_handles (p->x, p->y, st.width, st.height, cx, cy, mask);
    for (i = 0; i < 8; i++)
        if (fabs (wx - cx[i]) <= hs * 0.5 && fabs (wy - cy[i]) <= hs * 0.5)
            return mask[i];
    return PN_RESIZE_NONE;
}

gboolean
pn_sheet_node_in_rect (PnNode *node, double x, double y, double w, double h)
{
    const PnPoint *p = pn_node_get_position (node);
    double         nw, nh;

    /* The header only: plots are not part of the selectable surface. */
    pn_node_get_size (node, &nw, &nh);
    nh = pn_node_get_header_height (node);

    return x <= p->x + nw && x + w >= p->x &&
           y <= p->y + nh && y + h >= p->y;
}

/** Evaluate a cubic Bézier coordinate at parameter @t. */
static double
bezier_eval (double a, double b, double c, double d, double t)
{
    const double u  = 1.0 - t;
    return u * u * u * a
         + 3 * u * u * t * b
         + 3 * u * t * t * c
         + t * t * t * d;
}

/** The square of the distance from (@x, @y) to the line segment
 *  (@x1, @y1) – (@x2, @y2). */
static double
segment_distance2 (double x, double y,
                   double x1, double y1, double x2, double y2)
{
    const double dx   = x2 - x1;
    const double dy   = y2 - y1;
    const double len2 = dx * dx + dy * dy;
    double       t    = 0.0;

    if (len2 > 0.0)
        t = CLAMP (((x - x1) * dx + (y - y1) * dy) / len2, 0.0, 1.0);

    x -= x1 + t * dx;
    y -= y1 + t * dy;
    return x * x + y * y;
}

/** Return the topmost wire whose curve passes within a few pixels of
 *  (@x, @y), or %NULL.  The curve is taken as a chain of short straight
 *  segments, so a long wire is hit between its sample points too. */
PnWire *
pn_sheet_hit_wire (
        PnWireStore *wires,
        const gchar *sheet,
        double       x,
        double       y)
{
    const guint  count = pn_wire_store_get_length (wires);
    const double slop  = 5.0;
    const double slop2 = slop * slop;
    gint         i;

    for (i = (gint) count - 1; i >= 0; i--)
    {
        PnWire        *wire = pn_wire_store_get_wire (wires, (guint) i);
        double         x1, y1, x2, y2, cx1, cx2, dx;
        double         last_x, last_y;
        guint          step;

        if (!pn_sheet_wire_endpoints (sheet, wire, &x1, &y1, &x2, &y2))
            continue;

        dx = fabs (x2 - x1) * 0.5;
        if (dx < 30.0)
            dx = 30.0;
        cx1 = x1 + dx;
        cx2 = x2 - dx;

        last_x = x1;
        last_y = y1;
        for (step = 1; step <= 64; step++)
        {
            const double t  = step / 64.0;
            const double bx = bezier_eval (x1, cx1, cx2, x2, t);
            const double by = bezier_eval (y1, y1,  y2,  y2, t);

            if (segment_distance2 (x, y, last_x, last_y, bx, by) <= slop2)
                return wire;
            last_x = bx;
            last_y = by;
        }
    }

    return NULL;
}

/* ------------------------------------------------------------------ */
/*  A free spot for a new node                                        */
/* ------------------------------------------------------------------ */

/** Whether @node, put at (@x, @y), would stay clear of every node on the
 *  sheet by about a grid step, plots and fire buttons included. */
static gboolean
spot_is_free (PnNodeStore *nodes, const gchar *sheet, PnNode *node,
              double x, double y)
{
    /* pn_sheet_rects_overlap() takes touching for overlap, hence the 1. */
    const double gap   = PN_GRID_STEP - 1.0;
    const guint  count = pn_node_store_get_length (nodes);
    double       w, h;
    guint        i;

    pn_node_get_size (node, &w, &h);

    for (i = 0; i < count; i++)
    {
        PnNode        *other = pn_node_store_get_node (nodes, i);
        const PnPoint *p     = pn_node_get_position (other);
        double         ow, oh;

        if (!pn_sheet_has_node (sheet, other))
            continue;

        pn_node_get_size (other, &ow, &oh);
        if (pn_sheet_rects_overlap (
                    x - pn_sheet_left_extent (node) - gap, y - gap,
                    x + w + gap, y + h + gap,
                    p->x - pn_sheet_left_extent (other), p->y,
                    p->x + ow, p->y + oh))
            return FALSE;
    }
    return TRUE;
}

/** Find a free spot for @node, as near the middle of the visible part of
 *  the sheet as there is one.  Spots where the whole node is in view come
 *  first; when those are all taken, any other spot on the sheet will do. */
void
pn_sheet_find_free_spot (
        PnNodeStore *nodes,
        const gchar *sheet,
        PnNode      *node,
        double       vx,
        double       vy,
        double       vw,
        double       vh,
        gboolean     snap,
        PnPoint     *out)
{
    const double left = pn_sheet_left_extent (node);
    double       w, h, x0, y0;
    int          in_view;

    pn_node_get_size (node, &w, &h);
    x0 = vx + (vw - w) / 2.0;
    y0 = vy + (vh - h) / 2.0;
    if (snap)
    {
        x0 = pn_sheet_round_to_grid (x0);
        y0 = pn_sheet_round_to_grid (y0);
    }
    x0 = MAX (x0, PN_GRID_STEP);
    y0 = MAX (y0, PN_GRID_STEP);

    for (in_view = 1; in_view >= 0; in_view--)
    {
        /* Square rings around the middle, one grid step apart.  The
         * second pass has no limit: past the last node all is free. */
        const int n_rings = in_view
                ? (int) (MAX (vw, vh) / PN_GRID_STEP) + 1 : G_MAXINT;
        int       r;

        for (r = 0; r < n_rings; r++)
        {
            gint64 best = G_MAXINT64;
            int    i, j;

            /* From the bottom up, so that of two spots equally near the
             * one below is taken and new nodes line up downwards. */
            for (j = r; j >= -r; j--)
            {
                /* Whole rows at the top and bottom, else the two ends. */
                const int step = (ABS (j) == r || r == 0) ? 1 : 2 * r;

                for (i = -r; i <= r; i += step)
                {
                    const double x  = x0 + i * PN_GRID_STEP;
                    const double y  = y0 + j * PN_GRID_STEP;
                    const gint64 d2 = (gint64) i * i + (gint64) j * j;

                    if (d2 >= best || x - left < 0.0 || y < 0.0)
                        continue;
                    if (in_view && (x - left < vx || x + w > vx + vw ||
                                    y < vy || y + h > vy + vh))
                        continue;
                    if (!spot_is_free (nodes, sheet, node, x, y))
                        continue;

                    best   = d2;
                    out->x = x;
                    out->y = y;
                }
            }
            if (best != G_MAXINT64)
                return;
        }
    }
}
