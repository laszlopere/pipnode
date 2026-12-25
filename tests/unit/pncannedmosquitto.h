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


#ifndef PN_CANNED_MOSQUITTO_H
#define PN_CANNED_MOSQUITTO_H

#include <glib.h>
#include <mosquitto.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  A canned MQTT broker                                               */
/*                                                                     */
/*  A test program that links pncannedmosquitto.c has its own versions */
/*  of the libmosquitto functions that take a client; they win over    */
/*  those of the library for the pipnode libraries too.  The code      */
/*  under test runs unchanged, but there is no network and no network  */
/*  thread: the test plays the broker, and the functions below call    */
/*  the callbacks that the node has set on its client, on the thread   */
/*  of the test.                                                       */
/*                                                                     */
/*  For one node with a client at a time: "the client" is the one      */
/*  created last.  Without a client the functions do nothing.          */
/* ------------------------------------------------------------------ */

/* The broker's answer to the connection: 0 accepts it. */
void         pn_canned_connack        (int rc);

/* The broker's answer to the subscription: the granted QoS, or 0x80. */
void         pn_canned_suback         (int granted_qos);

/* The connection is gone, with a MOSQ_ERR_* code as the reason. */
void         pn_canned_disconnected   (int rc);

/* A message from the broker. */
void         pn_canned_incoming       (const gchar *topic,
                                       const gchar *payload);

/* Call @func once, while the node next waits for the network thread to
 * end: the last moment at which a callback of the old client can run. */
void         pn_canned_at_loop_stop   (void (*func) (void));

/* Queue the result of a publish, a MOSQ_ERR_* code.  With an empty queue a
 * publish succeeds. */
void         pn_canned_publish_result (int err);

/* The successful publishes since the last reset, in order, as
 * "topic=payload" separated by spaces. */
const gchar *pn_canned_published      (void);

/* The number of clients created since the last reset. */
guint        pn_canned_clients        (void);

/* Whether there is a client now. */
gboolean     pn_canned_has_client     (void);

/* Forget everything but the client. */
void         pn_canned_broker_reset   (void);

G_END_DECLS

#endif /* PN_CANNED_MOSQUITTO_H */
