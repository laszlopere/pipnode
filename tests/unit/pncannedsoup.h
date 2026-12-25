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

#ifndef PN_CANNED_SOUP_H
#define PN_CANNED_SOUP_H

#include <glib.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  Canned HTTP replies                                                */
/*                                                                     */
/*  A test program that links pncannedsoup.c has its own               */
/*  soup_session_send_and_read() and soup_message_get_status(), which  */
/*  win over those of libsoup for the pipnode libraries too.  The code */
/*  under test runs unchanged, but every blocking request is answered  */
/*  from the queue filled here and nothing reaches the network.  With  */
/*  an empty queue a request fails with "no canned reply".             */
/*                                                                     */
/*  Only for requests on the thread of the test.                       */
/* ------------------------------------------------------------------ */

/* Queue a reply: @len bytes at @body (-1: up to its zero byte). */
void         pn_canned_reply    (guint status, const gchar *body, gssize len);

/* Queue a request that gets no reply, with @reason as the error. */
void         pn_canned_failure  (const gchar *reason);

/* Forget the queue and the requests seen. */
void         pn_canned_reset    (void);

/* The number of requests since the last reset. */
guint        pn_canned_requests (void);

/* The URL of the last request, or "". */
const gchar *pn_canned_last_url (void);

G_END_DECLS

#endif /* PN_CANNED_SOUP_H */
