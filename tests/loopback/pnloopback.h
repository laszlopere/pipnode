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


#ifndef PN_LOOPBACK_H
#define PN_LOOPBACK_H

#include <glib.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  pnloopback                                                         */
/*                                                                     */
/*  Helpers of the tests that talk to a server on 127.0.0.1.  Every    */
/*  server is one of the test's own, on a port that the kernel chose.  */
/* ------------------------------------------------------------------ */

/* The longest wait for something that should happen, in milliseconds.  Far
 * more than is ever needed, so that a slow machine fails no test. */
#define PN_LOOPBACK_PATIENCE 20000

typedef gboolean (*PnLoopbackCond) (gpointer data);

/* Run the main loop until @cond answers TRUE, but no longer than
 * PN_LOOPBACK_PATIENCE.  Returns the last answer of @cond. */
gboolean pn_loopback_wait      (PnLoopbackCond cond, gpointer data);

/* The same for a counter that has to reach @target. */
gboolean pn_loopback_wait_for  (const guint *counter, guint target);

/* Run the main loop for @ms milliseconds, to see that nothing happens. */
void     pn_loopback_run       (guint ms);

/* A port of 127.0.0.1 that nothing listens on. */
guint16  pn_loopback_free_port (void);

/* ---- a server that accepts connections and never says a word ---- */

typedef struct _PnSilentServer PnSilentServer;

PnSilentServer *pn_silent_server_new    (void);
void            pn_silent_server_free   (PnSilentServer *self);
guint16         pn_silent_server_port   (PnSilentServer *self);

/* The connections accepted that sent something, so whose handshake is on
 * its way, and the ones of these that the client has closed. */
const guint    *pn_silent_server_begun  (PnSilentServer *self);
const guint    *pn_silent_server_closed (PnSilentServer *self);

G_END_DECLS

#endif /* PN_LOOPBACK_H */
