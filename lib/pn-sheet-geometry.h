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

#ifndef PN_SHEET_GEOMETRY_H
#define PN_SHEET_GEOMETRY_H

#include "pn-auto-switch.h"
#include "pn-chat.h"
#include "pn-comment.h"
#include "pn-inject.h"
#include "pn-keypad.h"
#include "pn-knob.h"
#include "pn-node.h"
#include "pn-node-store.h"
#include "pn-switch.h"
#include "pn-wire.h"
#include "pn-wire-store.h"

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  Geometry of a sheet                                               */
/*                                                                    */
/*  Where the parts of the nodes and wires of a sheet are, what lies  */
/*  under a point, and where there is room for one more node.         */
/*  #PnWorksheet paints and handles the mouse with it.  It is free of */
/*  GTK, so that the unit tests reach it without a display.           */
/*                                                                    */
/*  All coordinates are those of the sheet, as in the positions of    */
/*  the nodes: the caller takes zoom and scrolling out.  @sheet is    */
/*  the name of the sheet; nodes of other sheets are passed over, and */
/*  with %NULL none is.                                               */
/* ------------------------------------------------------------------ */

/* Worksheet grid step (in worksheet coordinates).  The reference
 * grid is drawn at this pitch, and node geometry is laid out in
 * whole multiples so rectangles align with grid lines. */
#define PN_GRID_STEP        20.0

/* The tab of a port, centred on the edge of the node. */
#define PN_PORT_WIDTH        7.0
#define PN_PORT_HEIGHT      10.0

/* The "fire" button drawn on the left edge of #PnInject nodes.  Sits
 * outside the node body, the body's left edge being free because
 * inject nodes have no input port.  When the node has no configured
 * button icon the tab keeps the historical compact width with a small
 * cairo-drawn play triangle; once an icon is picked the tab widens to
 * match the header height (i.e. a square) so the chosen icon has room
 * to read and the click target grows with it.
 *
 * PN_INJECT_BUTTON_GAP is the empty space we leave between the tab's
 * right edge and the node body's left edge.  Wide enough to keep the
 * button's own drop shadow (paint_drop_shadow's deepest offset is
 * ~5 px) — and the press-time 2 px down-right translation — clear of
 * the node's outline, so the tab never visually crowds or covers the
 * body. */
#define PN_INJECT_BUTTON_WIDTH         16.0
#define PN_INJECT_BUTTON_GAP            3.0

typedef enum {
    PN_PORT_NONE,
    PN_PORT_INPUT,
    PN_PORT_OUTPUT,
} PnPortKind;

/* Resize-edge bitmask: which box edges a grabbed handle moves. */
enum
{
    PN_RESIZE_NONE   = 0,
    PN_RESIZE_LEFT   = 1 << 0,
    PN_RESIZE_RIGHT  = 1 << 1,
    PN_RESIZE_TOP    = 1 << 2,
    PN_RESIZE_BOTTOM = 1 << 3,
};

gboolean pn_sheet_has_node (const gchar *sheet, PnNode *node);

/* Whether both ends of @wire are on @sheet; a missing end is not. */
gboolean pn_sheet_has_wire (const gchar *sheet, PnWire *wire);

/* ---- shapes ---- */

/* Rectangles that only touch overlap too. */
gboolean pn_sheet_rects_overlap (double ax0, double ay0,
                                 double ax1, double ay1,
                                 double bx0, double by0,
                                 double bx1, double by1);

double   pn_sheet_round_to_grid       (double v);

/* The middle of a port; its x is the left or right edge of the node. */
double   pn_sheet_input_port_y        (PnNode *node, gint index);
double   pn_sheet_output_port_y       (PnNode *node, gint index);

/* The header and the rows of ports, without the plot. */
double   pn_sheet_body_height         (PnNode *node);

double   pn_sheet_inject_button_width (PnInject *inject);

/* How far a node is painted to the left of its position. */
double   pn_sheet_left_extent         (PnNode *node);

/* The client area; only for nodes that have one. */
void     pn_sheet_plot_rect           (PnNode *node,
                                       double *out_x, double *out_y,
                                       double *out_w, double *out_h);

/* The middles of the eight resize handles of a box, and the PN_RESIZE_*
 * edges each one moves. */
void     pn_sheet_comment_handles     (double x, double y,
                                       double w, double h,
                                       double cx[8], double cy[8],
                                       int mask[8]);

/* Where @wire starts and ends.  FALSE when it is not on @sheet. */
gboolean pn_sheet_wire_endpoints      (const gchar *sheet, PnWire *wire,
                                       double *x1, double *y1,
                                       double *x2, double *y2);

/* ---- what is at a point ---- */

/* Each returns the topmost one, or %NULL.  A node covers just others of
 * the kind asked for: the order of the calls decides between kinds. */

/* By its body: not by the plot, the ports or the fire button. */
PnNode *pn_sheet_hit_node (PnNodeStore *nodes, const gchar *sheet,
                           double x, double y);

/* By its plot, if a click there enlarges it. */
PnNode *pn_sheet_hit_plot (PnNodeStore *nodes, const gchar *sheet,
                           double x, double y);

/* A #PnFileDrop, by its body or its drop area. */
PnNode *pn_sheet_hit_filedrop (PnNodeStore *nodes, const gchar *sheet,
                               double x, double y);

/* By a port, or close to it.  @out_index counts from 0 on its side. */
PnNode *pn_sheet_hit_port (PnNodeStore *nodes, const gchar *sheet,
                           double x, double y,
                           PnPortKind *out_kind, gint *out_index);

/* The controls on the nodes. */
PnInject     *pn_sheet_hit_inject_button (PnNodeStore *nodes,
                                          const gchar *sheet,
                                          double x, double y);
PnKeypad     *pn_sheet_hit_keypad_key    (PnNodeStore *nodes,
                                          const gchar *sheet,
                                          double x, double y,
                                          gint *out_key);
PnChat       *pn_sheet_hit_chat_input    (PnNodeStore *nodes,
                                          const gchar *sheet,
                                          double x, double y,
                                          PnChatHit *out_hit);
PnSwitch     *pn_sheet_hit_switch        (PnNodeStore *nodes,
                                          const gchar *sheet,
                                          double x, double y);
PnAutoSwitch *pn_sheet_hit_auto_switch   (PnNodeStore *nodes,
                                          const gchar *sheet,
                                          double x, double y,
                                          gint *out_mode);
PnKnob       *pn_sheet_hit_knob          (PnNodeStore *nodes,
                                          const gchar *sheet,
                                          double x, double y);

/* The PN_RESIZE_* edges of the handle there, whether it is shown or not. */
int     pn_sheet_hit_comment_handle (PnComment *comment, double x, double y);

/* Whether the header of @node touches the rectangle. */
gboolean pn_sheet_node_in_rect (PnNode *node,
                                double x, double y, double w, double h);

/* By its curve, or close to it. */
PnWire *pn_sheet_hit_wire (PnWireStore *wires, const gchar *sheet,
                           double x, double y);

/* ---- a free spot ---- */

/* A spot for @node, which is not on the sheet yet, clear of all others:
 * as near as there is one to the middle of the part in view (@vx, @vy,
 * @vw, @vh), and out of view only when that is full.  With @snap it is on
 * the grid. */
void pn_sheet_find_free_spot (PnNodeStore *nodes, const gchar *sheet,
                              PnNode *node,
                              double vx, double vy, double vw, double vh,
                              gboolean snap, PnPoint *out);

G_END_DECLS

#endif /* PN_SHEET_GEOMETRY_H */
