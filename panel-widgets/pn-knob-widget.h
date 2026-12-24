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

#ifndef PN_KNOB_WIDGET_H
#define PN_KNOB_WIDGET_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  PnKnobWidget — a rotary dial                                       */
/*                                                                     */
/*  The dial of the Knob node as a widget of its own.  It draws the    */
/*  position it is given and, while the knob is being turned, the value */
/*  as a text; it knows neither the range nor the step.                */
/*                                                                     */
/*  When interactive it reports the wheel and the dragging of the dial */
/*  with ::turn and leaves its own position alone: the consumer turns  */
/*  the real node and pushes the new position back.                    */
/*                                                                     */
/*  Depends on GTK / GLib / Cairo only, like every panel widget.       */
/* ------------------------------------------------------------------ */

#define PN_TYPE_KNOB_WIDGET (pn_knob_widget_get_type ())
G_DECLARE_FINAL_TYPE (PnKnobWidget, pn_knob_widget,
                      PN, KNOB_WIDGET, GtkDrawingArea)

/**
 * PnKnobWidget::turn:
 * @self: the dial
 * @gesture: what the user does
 * @amount: how much
 *
 * Emitted when the dial is interactive.  @gesture is one of
 *
 *   "scroll"      @amount is the wheel delta, negative for wheel up
 *   "drag-begin"  the dial starts to be dragged
 *   "drag"        @amount is the way from where the drag began, as a part
 *                 of the whole range, positive toward the maximum
 *   "drag-end"    the dial is let go
 *
 * A "drag-begin" is always followed by a "drag-end", also when the widget
 * goes away meanwhile.
 */

GtkWidget *pn_knob_widget_new (void);

/** pn_knob_widget_set_fraction: the pointer's position, 0 at the minimum
 *  and 1 at the maximum. */
void pn_knob_widget_set_fraction (PnKnobWidget *self, gdouble fraction);

/** pn_knob_widget_set_text: the value as shown to the user, with its unit.
 *  Drawn while turning, and the tooltip of an interactive dial. */
void pn_knob_widget_set_text (PnKnobWidget *self, const gchar *text);

/** pn_knob_widget_set_turning: whether the text is shown on the dial. */
void pn_knob_widget_set_turning (PnKnobWidget *self, gboolean turning);

/** pn_knob_widget_set_height: side of the square widget in pixels. */
void pn_knob_widget_set_height (PnKnobWidget *self, gint height);

/** pn_knob_widget_set_interactive: whether the user can turn the dial.
 *  Off by default; has to be set before the widget is realized. */
void pn_knob_widget_set_interactive (PnKnobWidget *self, gboolean interactive);

G_END_DECLS

#endif /* PN_KNOB_WIDGET_H */
