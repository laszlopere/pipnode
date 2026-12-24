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

#ifndef PN_HTTPS_SERVER_H
#define PN_HTTPS_SERVER_H

#include "pn-node.h"

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  PnHttpsTunnelReceiver                                                      */
/*                                                                     */
/*  Source-only node that hosts an HTTPS endpoint and emits a          */
/*  #PnMessage for every JSON POST it receives.  Designed as the       */
/*  receiver side of a "pipnode-to-pipnode over HTTPS" link: a peer    */
/*  pipnode (or any HTTP client) POSTs a JSON document with the        */
/*  message envelope (`topic`, `data`, ...) to `/`, and this node      */
/*  rebuilds it as a #PnMessage and emits it on its output port.       */
/*                                                                     */
/*  TLS material:                                                      */
/*    - #PnHttpsTunnelReceiver:cert-path and #PnHttpsTunnelReceiver:key-path point at  */
/*      PEM files supplied by the user when they want a real cert.     */
/*    - When either path is empty the node falls back to a freshly     */
/*      minted, in-memory self-signed certificate (RSA 2048, CN=       */
/*      "pipnode") so the node works out of the box; clients have to   */
/*      pin or skip-verify, but no manual setup is required.           */
/*                                                                     */
/*  Optional HTTP Basic auth: when both #PnHttpsTunnelReceiver:username and    */
/*  #PnHttpsTunnelReceiver:password are non-empty the server installs a basic  */
/*  auth domain covering the entire URI space.  Both fields empty      */
/*  leave the endpoint open; with only one of them set the server does */
/*  not start and the node shows an error.                             */
/* ------------------------------------------------------------------ */

#define PN_TYPE_HTTPS_TUNNEL_RECEIVER (pn_https_tunnel_receiver_get_type ())

G_DECLARE_FINAL_TYPE (PnHttpsTunnelReceiver, pn_https_tunnel_receiver, PN, HTTPS_SERVER, PnNode)

PnHttpsTunnelReceiver *pn_https_tunnel_receiver_new (void);

/**
 * pn_https_tunnel_receiver_login_problem:
 * @username: (nullable): the user name required of clients
 * @password: (nullable): the password required of clients
 *
 * Checks a login before the server starts with it.
 *
 * Returns: (transfer none) (nullable): why the server must not start (only
 *   one of the two is set), or %NULL when both are set or both are empty.
 */
const gchar *pn_https_tunnel_receiver_login_problem (const gchar *username,
                                                     const gchar *password);

/**
 * pn_https_tunnel_receiver_parse_body:
 * @source: (nullable): the node the message comes from
 * @body: the text of a request body
 * @error: return location for a #GError
 *
 * Turns a request body into a message.  A body that is not a JSON object,
 * or nests too deep to be parsed safely, is refused.
 *
 * Returns: (transfer full) (nullable): the message, or %NULL with @error set.
 */
PnMessage *pn_https_tunnel_receiver_parse_body (PnNode       *source,
                                                const gchar  *body,
                                                GError      **error);

G_END_DECLS

#endif /* PN_HTTPS_SERVER_H */
