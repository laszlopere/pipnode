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

#ifndef PN_RECOVERY_H
#define PN_RECOVERY_H

#include <glib.h>

G_BEGIN_DECLS

/* ------------------------------------------------------------------ */
/*  PnRecovery — a copy of unsaved work, kept beside the document       */
/*                                                                     */
/*  The editor writes the document here every few seconds while it has  */
/*  unsaved changes, and deletes the copy once they are saved or        */
/*  thrown away.  A copy nobody holds any more was left behind by an    */
/*  editor that crashed or was killed, and is offered at the next       */
/*  start.  The user's own file is never written.                       */
/*                                                                     */
/*  Each copy is two files in pn_recovery_get_dir(): "<id>.json", an    */
/*  ordinary worksheet, and "<id>.lock", which holds the path of the    */
/*  user's file (empty for a never saved document) and is flock()ed by  */
/*  the owner.  The kernel drops the lock with the process, so a dead   */
/*  owner needs no PID guessing to detect.                              */
/* ------------------------------------------------------------------ */

typedef struct _PnRecovery PnRecovery;

/**
 * pn_recovery_get_dir:
 *
 * Returns: (transfer full): $PIPNODE_RECOVERY_DIR, or
 * "pipnode/recovery" in the user's data directory.
 */
gchar       *pn_recovery_get_dir       (void);

/**
 * pn_recovery_new:
 * @document_path: (nullable): the user's file, %NULL if never saved
 *
 * Starts a new, still empty copy owned by the caller.
 */
PnRecovery  *pn_recovery_new           (const gchar  *document_path,
                                        GError      **error);

/**
 * pn_recovery_claim_orphans:
 *
 * Returns: (transfer full) (element-type PnRecovery): the copies left
 * behind by editors that are gone, newest first, now owned by the caller.
 * Another process does not get them until they are released.
 */
GList       *pn_recovery_claim_orphans (void);

/**
 * pn_recovery_write:
 *
 * Replaces the copy with @json in one step, so a crash halfway leaves the
 * former copy.  Does nothing when @json is what was written last.
 */
gboolean     pn_recovery_write         (PnRecovery   *self,
                                        const gchar  *json,
                                        GError      **error);

/** The content of the copy; free with g_free(). */
gchar       *pn_recovery_read          (PnRecovery   *self,
                                        GError      **error);

/** The user's file, or %NULL if the document was never saved. */
const gchar *pn_recovery_get_document_path (PnRecovery *self);

/** When the copy was last written, in seconds since the epoch. */
gint64       pn_recovery_get_time      (PnRecovery   *self);

/** Gives the copy up and frees @self; the files stay to be claimed. */
void         pn_recovery_release       (PnRecovery   *self);

/** Deletes the copy and frees @self. */
void         pn_recovery_discard       (PnRecovery   *self);

G_END_DECLS

#endif /* PN_RECOVERY_H */
