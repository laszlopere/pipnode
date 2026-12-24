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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pn-recovery.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gio/gio.h>
#include <glib/gstdio.h>

#define DOCUMENT_SUFFIX ".json"
#define LOCK_SUFFIX     ".lock"

struct _PnRecovery
{
    gchar  *json_path;
    gchar  *lock_path;
    int     lock_fd;
    gchar  *document_path;   /* %NULL for a never saved document */
    gchar  *written;         /* what "<id>.json" holds, %NULL if unknown */
    gint64  time;
};

static void
set_error_from_errno (GError **error, const gchar *path, int code)
{
    g_set_error (error, G_IO_ERROR, g_io_error_from_errno (code),
                 "%s: %s", path, g_strerror (code));
}

gchar *
pn_recovery_get_dir (void)
{
    const gchar *dir = g_getenv ("PIPNODE_RECOVERY_DIR");

    if (dir != NULL && *dir != '\0')
        return g_strdup (dir);
    return g_build_filename (g_get_user_data_dir (), "pipnode", "recovery",
                             NULL);
}

/** Open and lock @path, creating it if needed.  Returns -1 with errno set
 *  when that fails, EWOULDBLOCK meaning that somebody else holds it. */
static int
open_locked (const gchar *path)
{
    struct stat held;
    struct stat named;
    int         code;
    int         fd;

    /* Close-on-exec: a command started by a node would otherwise keep
     * the lock after the editor is gone. */
    fd = open (path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;

    if (flock (fd, LOCK_EX | LOCK_NB) != 0)
    {
        code = errno;
        close (fd);
        errno = code;
        return -1;
    }

    /* The former owner may have deleted the file between the open and the
     * lock, and then this lock is on a file nobody else can see. */
    if (fstat (fd, &held) != 0 || stat (path, &named) != 0 ||
        held.st_dev != named.st_dev || held.st_ino != named.st_ino)
    {
        close (fd);
        errno = EWOULDBLOCK;
        return -1;
    }

    return fd;
}

static PnRecovery *
recovery_open (const gchar *dir, const gchar *id)
{
    PnRecovery *self = g_new0 (PnRecovery, 1);
    gchar      *name;

    name = g_strconcat (id, DOCUMENT_SUFFIX, NULL);
    self->json_path = g_build_filename (dir, name, NULL);
    g_free (name);
    name = g_strconcat (id, LOCK_SUFFIX, NULL);
    self->lock_path = g_build_filename (dir, name, NULL);
    g_free (name);

    self->lock_fd = open_locked (self->lock_path);
    return self;
}

PnRecovery *
pn_recovery_new (const gchar *document_path, GError **error)
{
    PnRecovery *self;
    gchar      *dir = pn_recovery_get_dir ();
    gchar      *id;
    gsize       len = document_path != NULL ? strlen (document_path) : 0;

    /* The documents may be private, whatever the umask says. */
    if (g_mkdir_with_parents (dir, 0700) != 0)
    {
        set_error_from_errno (error, dir, errno);
        g_free (dir);
        return NULL;
    }

    id   = g_strdup_printf ("%08x%08x", g_random_int (), g_random_int ());
    self = recovery_open (dir, id);
    g_free (id);
    g_free (dir);

    if (self->lock_fd < 0)
    {
        set_error_from_errno (error, self->lock_path, errno);
        pn_recovery_release (self);
        return NULL;
    }

    if (len > 0)
    {
        gssize n = write (self->lock_fd, document_path, len);

        if (n < 0 || (gsize) n != len)
        {
            set_error_from_errno (error, self->lock_path,
                                  n < 0 ? errno : ENOSPC);
            pn_recovery_discard (self);
            return NULL;
        }
        self->document_path = g_strdup (document_path);
    }

    return self;
}

static gint
compare_newest_first (gconstpointer a, gconstpointer b)
{
    const PnRecovery *ra = a;
    const PnRecovery *rb = b;

    return (ra->time < rb->time) - (ra->time > rb->time);
}

GList *
pn_recovery_claim_orphans (void)
{
    GHashTable     *ids;
    GHashTableIter  it;
    gpointer        id;
    const gchar    *name;
    GList          *found = NULL;
    gchar          *path  = pn_recovery_get_dir ();
    GDir           *dir   = g_dir_open (path, 0, NULL);

    if (dir == NULL)
    {
        g_free (path);
        return NULL;
    }

    /* Both suffixes count: a lock file alone is the rest of an editor that
     * died before its first write, and is cleaned up below. */
    ids = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    while ((name = g_dir_read_name (dir)) != NULL)
    {
        if (g_str_has_suffix (name, DOCUMENT_SUFFIX) ||
            g_str_has_suffix (name, LOCK_SUFFIX))
            g_hash_table_add (ids, g_strndup (name, strlen (name) - 5));
    }
    g_dir_close (dir);

    g_hash_table_iter_init (&it, ids);
    while (g_hash_table_iter_next (&it, &id, NULL))
    {
        PnRecovery *self = recovery_open (path, id);
        GStatBuf    st;

        if (self->lock_fd < 0)
        {
            pn_recovery_release (self);
            continue;
        }

        /* Looked at only now that the lock is held: the owner may have
         * deleted it since the directory was read. */
        if (g_stat (self->json_path, &st) != 0)
        {
            if (errno == ENOENT)
                pn_recovery_discard (self);
            else
                pn_recovery_release (self);
            continue;
        }

        self->time = st.st_mtime;
        g_file_get_contents (self->lock_path, &self->document_path,
                             NULL, NULL);
        if (self->document_path != NULL && *self->document_path == '\0')
            g_clear_pointer (&self->document_path, g_free);
        found = g_list_prepend (found, self);
    }

    g_hash_table_destroy (ids);
    g_free (path);
    return g_list_sort (found, compare_newest_first);
}

gboolean
pn_recovery_write (PnRecovery *self, const gchar *json, GError **error)
{
    g_return_val_if_fail (self != NULL, FALSE);
    g_return_val_if_fail (json != NULL, FALSE);

    if (g_strcmp0 (self->written, json) == 0)
        return TRUE;

    /* Writes a temporary file and renames it over the old one. */
    if (!g_file_set_contents (self->json_path, json, -1, error))
        return FALSE;

    g_free (self->written);
    self->written = g_strdup (json);
    self->time    = g_get_real_time () / G_USEC_PER_SEC;
    return TRUE;
}

gchar *
pn_recovery_read (PnRecovery *self, GError **error)
{
    gchar *json = NULL;

    g_return_val_if_fail (self != NULL, NULL);

    g_file_get_contents (self->json_path, &json, NULL, error);
    return json;
}

const gchar *
pn_recovery_get_document_path (PnRecovery *self)
{
    g_return_val_if_fail (self != NULL, NULL);
    return self->document_path;
}

gint64
pn_recovery_get_time (PnRecovery *self)
{
    g_return_val_if_fail (self != NULL, 0);
    return self->time;
}

void
pn_recovery_release (PnRecovery *self)
{
    if (self == NULL)
        return;

    if (self->lock_fd >= 0)
        close (self->lock_fd);
    g_free (self->json_path);
    g_free (self->lock_path);
    g_free (self->document_path);
    g_free (self->written);
    g_free (self);
}

void
pn_recovery_discard (PnRecovery *self)
{
    if (self == NULL)
        return;

    /* The lock file goes last, and while still locked, so nobody can take
     * the document for an orphan in between. */
    g_unlink (self->json_path);
    g_unlink (self->lock_path);
    pn_recovery_release (self);
}
