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

#ifndef PN_AUTO_SWITCH_H
#define PN_AUTO_SWITCH_H

#include "pn-node.h"

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  PnAutoSwitch                                                       */
/*                                                                     */
/*  Three-way switch, Off / Auto / On: the hand-off-auto selector of a */
/*  control cabinet, between an automatic flow and what it drives.     */
/*                                                                     */
/*  Turned to Off or On it sends one message with a "value" of 0.0 or  */
/*  1.0 and then blocks its input.  Turned to Auto it sends the last   */
/*  message that came in, also one that was blocked, and from then on  */
/*  passes every message on unchanged.                                 */
/* ------------------------------------------------------------------ */

/**
 * PnAutoSwitchMode:
 * @PN_AUTO_SWITCH_OFF:  sent 0, the input is blocked
 * @PN_AUTO_SWITCH_AUTO: the input is passed on
 * @PN_AUTO_SWITCH_ON:   sent 1, the input is blocked
 *
 * The positions, numbered from left to right.
 */
typedef enum
{
    PN_AUTO_SWITCH_OFF,
    PN_AUTO_SWITCH_AUTO,
    PN_AUTO_SWITCH_ON,
} PnAutoSwitchMode;

#define PN_AUTO_SWITCH_N_MODES 3

/* The control on the header: one box per position, at the right edge. */
#define PN_AUTO_SWITCH_MODE_WIDTH  32.0
#define PN_AUTO_SWITCH_RIGHT_PAD   10.0

#define PN_TYPE_AUTO_SWITCH_MODE (pn_auto_switch_mode_get_type ())
GType pn_auto_switch_mode_get_type (void);

#define PN_TYPE_AUTO_SWITCH (pn_auto_switch_get_type ())

G_DECLARE_FINAL_TYPE (PnAutoSwitch, pn_auto_switch, PN, AUTO_SWITCH, PnNode)

PnAutoSwitch     *pn_auto_switch_new      (void);

PnAutoSwitchMode  pn_auto_switch_get_mode (PnAutoSwitch *self);

/**
 * pn_auto_switch_turn_to:
 * @self: the switch
 * @mode: the position to turn to
 *
 * Turn the switch as the user's click does, and send what it sends on
 * coming to that position.  It sends also when it stands there already.
 * Writing the "mode" property moves the switch without sending.
 */
void              pn_auto_switch_turn_to  (PnAutoSwitch     *self,
                                           PnAutoSwitchMode  mode);

/**
 * pn_auto_switch_get_mode_rect:
 * @self: the switch
 * @mode: a position
 * @out_x: (out): left edge, from the left edge of the node
 * @out_y: (out): top edge, from the top edge of the node
 * @out_w: (out): width
 * @out_h: (out): height
 *
 * Where the node shows @mode.  The painter and the hit-test both use it.
 */
void              pn_auto_switch_get_mode_rect (PnAutoSwitch     *self,
                                                PnAutoSwitchMode  mode,
                                                double           *out_x,
                                                double           *out_y,
                                                double           *out_w,
                                                double           *out_h);

/**
 * pn_auto_switch_hit_mode:
 * @self: the switch
 * @px:   x in worksheet coordinates
 * @py:   y in worksheet coordinates
 *
 * Returns: the #PnAutoSwitchMode shown at (@px, @py), or -1.
 */
gint              pn_auto_switch_hit_mode (PnAutoSwitch *self,
                                           double        px,
                                           double        py);

G_END_DECLS

#endif /* PN_AUTO_SWITCH_H */
