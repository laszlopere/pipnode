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

#ifndef PN_PLACEHOLDER_H
#define PN_PLACEHOLDER_H

#include "pn-node.h"

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  PnPlaceholder                                                      */
/*                                                                     */
/*  Stands in for a node of a type this pipnode does not know: its     */
/*  plugin is not installed, or the worksheet comes from another       */
/*  program.  It does nothing with messages.  Its only purpose is that */
/*  the document around it can be opened, edited and saved without     */
/*  losing the node: the node's JSON entry is kept and written back.   */
/*                                                                     */
/*  Made by the PnFlow loader only.  The type is not registered with   */
/*  the node factory, so the palette does not offer it.                */
/* ------------------------------------------------------------------ */

#define PN_TYPE_PLACEHOLDER (pn_placeholder_get_type ())

G_DECLARE_FINAL_TYPE (PnPlaceholder, pn_placeholder, PN, PLACEHOLDER, PnNode)

/* The most inputs, and the most outputs, a placeholder can have. */
#define PN_PLACEHOLDER_MAX_PORTS 64

/**
 * pn_placeholder_new:
 * @entry: the node's entry in the document; must have a string "type"
 *
 * The placeholder keeps a reference on @entry, which nobody may change
 * from then on.  It has no ports until pn_placeholder_need_input() and
 * pn_placeholder_need_output() ask for them.
 */
PnPlaceholder *pn_placeholder_new           (JsonObject *entry);

/**
 * pn_placeholder_get_type_name:
 *
 * Returns: (transfer none): the type name the document gives the node.
 */
const gchar   *pn_placeholder_get_type_name (PnPlaceholder *self);

/**
 * pn_placeholder_need_input:
 * @input: 0-based input index a wire goes to
 *
 * Gives the placeholder enough inputs to have @input among them.  Does
 * nothing for an index of %PN_PLACEHOLDER_MAX_PORTS or more.
 */
void           pn_placeholder_need_input    (PnPlaceholder *self,
                                             gint           input);

/**
 * pn_placeholder_need_output:
 * @output: 0-based output index a wire comes from
 *
 * The same for the outputs.
 */
void           pn_placeholder_need_output   (PnPlaceholder *self,
                                             gint           output);

/**
 * pn_placeholder_to_json:
 *
 * The node's entry for saving: the original one, in which only what has
 * changed since (position, name, uuid, sheet, disabled, topic, input
 * names) is replaced.
 *
 * Returns: (transfer full): a new object.
 */
JsonObject    *pn_placeholder_to_json       (PnPlaceholder *self);

G_END_DECLS

#endif /* PN_PLACEHOLDER_H */
