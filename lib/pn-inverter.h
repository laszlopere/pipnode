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

#ifndef PN_INVERTER_H
#define PN_INVERTER_H

#include "pn-node.h"

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  PnInverter                                                         */
/*                                                                     */
/*  Logical NOT.  Sends every message on with data.value turned over:  */
/*  0.0 when it was on (over 0.5), 1.0 when it was off.  The rest of   */
/*  the message is left alone.  Booleans and text that is a number     */
/*  count as numbers; a message without a usable value is dropped.     */
/* ------------------------------------------------------------------ */

#define PN_TYPE_INVERTER (pn_inverter_get_type ())

G_DECLARE_FINAL_TYPE (PnInverter, pn_inverter, PN, INVERTER, PnNode)

PnInverter *pn_inverter_new (void);

G_END_DECLS

#endif /* PN_INVERTER_H */
