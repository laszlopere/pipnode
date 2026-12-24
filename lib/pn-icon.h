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

#ifndef PN_ICON_H
#define PN_ICON_H

#include <cairo.h>
#include <glib.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  Vector node icons                                                  */
/*                                                                     */
/*  A node's icon string is one of two things: text, normally a single */
/*  FontAwesome 4.7 glyph that the caller lays out with Pango, or the  */
/*  name of a vector icon, "tabler:<name>", for symbols the font does  */
/*  not have.  The functions here handle the second kind.  They need   */
/*  cairo only, no GTK and no font.                                    */
/* ------------------------------------------------------------------ */

/** %TRUE when @icon names a vector icon rather than being text to lay
 *  out.  True for unknown names too, so that a caller never shows the
 *  raw name.  @icon may be %NULL. */
gboolean pn_icon_is_vector (const gchar *icon);

/** Stroke the vector icon @icon in @cr's current source, filling the
 *  square of @size units whose top-left corner is (@x, @y).  A name we
 *  have no drawing for gives an empty square.  Leaves @cr's state as it
 *  was, except for the current path. */
void     pn_icon_paint     (cairo_t     *cr,
                            const gchar *icon,
                            gdouble      x,
                            gdouble      y,
                            gdouble      size);

/** Append SVG path data (the commands M L H V C A Z, absolute and
 *  relative) to @cr's current path.  Returns %FALSE at the first thing it
 *  cannot read; what came before it stays in the path. */
gboolean pn_icon_append_svg_path (cairo_t     *cr,
                                  const gchar *data);

G_END_DECLS

#endif /* PN_ICON_H */
