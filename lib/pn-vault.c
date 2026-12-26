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

#include "pn-vault.h"
#include "pn-node-factory.h"
#include "pn-profile-schema.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <string.h>

/* On-disk format version of the credentials file. */
#define PN_VAULT_FILE_VERSION 1

/* ------------------------------------------------------------------ */
/*  PnProfile — one provisioned instance                               */
/* ------------------------------------------------------------------ */

struct _PnProfile
{
    gchar      *id;
    gchar      *type_id;
    gchar      *name;
    GHashTable *fields;   /* str -> str (both owned)                  */
    PnVault    *vault;    /* borrowed back-pointer for save scheduling */
};

static PnProfile *
profile_new (PnVault     *vault,
             const gchar *id,
             const gchar *type_id,
             const gchar *name)
{
    PnProfile *p = g_new0 (PnProfile, 1);

    p->id      = g_strdup (id);
    p->type_id = g_strdup (type_id);
    p->name    = g_strdup (name != NULL ? name : id);
    p->fields  = g_hash_table_new_full (g_str_hash, g_str_equal,
                                        g_free, g_free);
    p->vault   = vault;
    return p;
}

static void
profile_free (PnProfile *p)
{
    if (p == NULL)
        return;
    g_free (p->id);
    g_free (p->type_id);
    g_free (p->name);
    g_hash_table_unref (p->fields);
    g_free (p);
}

/* ------------------------------------------------------------------ */
/*  PnVault                                                            */
/* ------------------------------------------------------------------ */

struct _PnVault
{
    GObject parent_instance;

    gchar      *config_path;
    GHashTable *profiles;   /* id -> PnProfile* (owned)               */
    GHashTable *defaults;   /* type_id -> profile id (both owned str) */

    /* Held while load_from_file() populates the object so the mutators
     * it calls do not write the file back out under us. */
    gboolean    loading;

    /* Why the file could not be loaded, or, when @partial is set, which
     * parts of it were left out; %NULL when all is well.  While @load_error is set
     * and @kept_path is not, the file still holds credentials that are not
     * in memory, so it must not be written over.  @kept_path is where it
     * went, @keep_error why it could not be moved there. */
    gchar      *load_error;
    gboolean    partial;
    gchar      *kept_path;
    gchar      *keep_error;
};

G_DEFINE_TYPE (PnVault, pn_vault, G_TYPE_OBJECT)

enum { SIG_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

/* ------------------------------------------------------------------ */
/*  Paths                                                              */
/* ------------------------------------------------------------------ */

static gchar *
default_config_path (void)
{
    const gchar *env = g_getenv ("PIPNODE_CREDENTIALS_FILE");
    if (env != NULL && *env != '\0')
        return g_strdup (env);

    return g_build_filename (g_get_user_config_dir (), "pipnode",
                             "credentials.json", NULL);
}

/* ------------------------------------------------------------------ */
/*  Persistence                                                        */
/* ------------------------------------------------------------------ */

/* Say on the terminal or in the journal what pn_vault_dup_problem() says;
 * pipnode-run has no other place for it. */
static void
warn_problem (PnVault *self)
{
    gchar *text = pn_vault_dup_problem (self);

    if (text != NULL)
        g_warning ("%s", text);
    g_free (text);
}

/* Create an empty file under the first free name of the form "<path>.broken",
 * "<path>.broken-2", ...  Creating it reserves the name, so that a second
 * process keeping the same file cannot replace the copy of the first. */
static gchar *
reserve_kept_path (const gchar *path)
{
    guint n;

    for (n = 1; n < 1000; n++)
    {
        gchar *name = n == 1 ? g_strdup_printf ("%s.broken", path)
                             : g_strdup_printf ("%s.broken-%u", path, n);
        int    fd   = g_open (name, O_CREAT | O_EXCL | O_WRONLY, 0600);

        if (fd >= 0)
        {
            g_close (fd, NULL);
            return name;
        }
        if (errno != EEXIST)
        {
            int saved = errno;

            g_free (name);
            errno = saved;
            return NULL;
        }
        g_free (name);
    }
    errno = EEXIST;
    return NULL;
}

/* Move a file that could not be loaded, or not all of it, out of the way of the next save.
 * Returns %FALSE when it is still there, and must not be written over. */
static gboolean
keep_broken_file (PnVault *self)
{
    gchar *previous;
    gchar *kept  = NULL;
    int    saved = 0;

    if (self->load_error == NULL || self->kept_path != NULL)
        return TRUE;

    if (!g_file_test (self->config_path, G_FILE_TEST_EXISTS))
    {
        /* Taken away by the user in the meantime. */
        g_clear_pointer (&self->load_error, g_free);
        g_clear_pointer (&self->keep_error, g_free);
        return TRUE;
    }

    /* A directory, say, was never a credentials file: leave it alone. */
    if (!g_file_test (self->config_path, G_FILE_TEST_IS_REGULAR))
        saved = EINVAL;
    else if ((kept = reserve_kept_path (self->config_path)) == NULL)
        saved = errno;
    else if (g_rename (self->config_path, kept) != 0)
    {
        saved = errno;
        g_unlink (kept);
        g_clear_pointer (&kept, g_free);
    }

    previous         = self->keep_error;
    self->keep_error = kept == NULL ? g_strdup (g_strerror (saved)) : NULL;
    self->kept_path  = kept;

    /* Each edit tries again; report the same failure only once. */
    if (kept != NULL || g_strcmp0 (previous, self->keep_error) != 0)
        warn_problem (self);
    g_free (previous);
    return kept != NULL;
}

/* Write the whole store to @self->config_path with the file forced to
 * mode 0600.  Atomic content via g_file_set_contents; the chmod right
 * after closes the permission window the temp-file default would leave.
 * Errors are swallowed — the in-memory state is still valid this run. */
static void
pn_vault_save_now (PnVault *self)
{
    JsonBuilder   *b;
    JsonGenerator *gen;
    JsonNode      *root;
    gchar         *text;
    gchar         *dir;
    GList         *ids, *l;

    if (self->config_path == NULL || !keep_broken_file (self))
        return;

    b = json_builder_new ();
    json_builder_begin_object (b);

    json_builder_set_member_name (b, "version");
    json_builder_add_int_value (b, PN_VAULT_FILE_VERSION);

    /* defaults: type_id -> primary profile id, sorted for stable diffs. */
    json_builder_set_member_name (b, "defaults");
    json_builder_begin_object (b);
    {
        GList *types = g_hash_table_get_keys (self->defaults);
        types = g_list_sort (types, (GCompareFunc) g_strcmp0);
        for (l = types; l != NULL; l = l->next)
        {
            json_builder_set_member_name (b, (const gchar *) l->data);
            json_builder_add_string_value (
                    b, g_hash_table_lookup (self->defaults, l->data));
        }
        g_list_free (types);
    }
    json_builder_end_object (b);

    /* profiles: id -> { type, name, fields }, sorted by id. */
    json_builder_set_member_name (b, "profiles");
    json_builder_begin_object (b);

    ids = g_hash_table_get_keys (self->profiles);
    ids = g_list_sort (ids, (GCompareFunc) g_strcmp0);
    for (l = ids; l != NULL; l = l->next)
    {
        PnProfile *p = g_hash_table_lookup (self->profiles, l->data);
        GList     *fkeys, *fl;

        json_builder_set_member_name (b, p->id);
        json_builder_begin_object (b);

        json_builder_set_member_name (b, "type");
        json_builder_add_string_value (b, p->type_id);

        json_builder_set_member_name (b, "name");
        json_builder_add_string_value (b, p->name);

        json_builder_set_member_name (b, "fields");
        json_builder_begin_object (b);
        fkeys = g_hash_table_get_keys (p->fields);
        fkeys = g_list_sort (fkeys, (GCompareFunc) g_strcmp0);
        for (fl = fkeys; fl != NULL; fl = fl->next)
        {
            json_builder_set_member_name (b, (const gchar *) fl->data);
            json_builder_add_string_value (
                    b, g_hash_table_lookup (p->fields, fl->data));
        }
        g_list_free (fkeys);
        json_builder_end_object (b);

        json_builder_end_object (b);
    }
    g_list_free (ids);

    json_builder_end_object (b);   /* profiles */
    json_builder_end_object (b);   /* root     */

    root = json_builder_get_root (b);
    gen  = json_generator_new ();
    json_generator_set_root   (gen, root);
    json_generator_set_pretty (gen, TRUE);
    text = json_generator_to_data (gen, NULL);

    dir = g_path_get_dirname (self->config_path);
    g_mkdir_with_parents (dir, 0700);
    g_free (dir);

    if (g_file_set_contents (self->config_path, text, -1, NULL))
        g_chmod (self->config_path, 0600);

    g_free (text);
    json_node_free (root);
    g_object_unref (gen);
    g_object_unref (b);
}

static void
pn_vault_schedule_save (PnVault *self)
{
    /* Credential edits are infrequent (the manager dialog) so a direct,
     * synchronous write keeps the on-disk state correct without a running
     * main loop — which also makes the unit tests deterministic. */
    if (self->loading)
        return;
    pn_vault_save_now (self);

    /* Tell live consumers (a placed MQTT/HTTPS node following a profile) to
     * re-resolve, so creating or editing a profile takes effect immediately
     * rather than only after the node's own properties next change. */
    g_signal_emit (self, signals[SIG_CHANGED], 0);
}

/* TRUE when @obj has no member @name, or one that is an object. */
static gboolean
member_is_object_or_absent (JsonObject *obj, const gchar *name)
{
    JsonNode *node = json_object_get_member (obj, name);

    return node == NULL || JSON_NODE_HOLDS_OBJECT (node);
}

/* The parser knows the line only while it is reporting the error. */
static void
on_parse_error (JsonParser *parser, const GError *error, gpointer line)
{
    (void) error;
    *(guint *) line = json_parser_get_current_line (parser);
}

/* Load the text of the store into @parser.  Returns why it is not one, or
 * %NULL when it is fine.  The parser's own message is left out: it may quote
 * a piece of a password. */
static gchar *
parse_store (JsonParser *parser, const gchar *text, gsize length)
{
    JsonNode   *root;
    JsonObject *obj;
    guint       line = 0;
    gulong      handler;
    gboolean    ok;

    handler = g_signal_connect (parser, "error",
                                G_CALLBACK (on_parse_error), &line);
    ok = json_parser_load_from_data (parser, text, (gssize) length, NULL);
    g_signal_handler_disconnect (parser, handler);
    if (!ok)
    {
        return line > 0
            ? g_strdup_printf ("it is not valid JSON, see line %u", line)
            : g_strdup ("it is not valid JSON");
    }

    root = json_parser_get_root (parser);
    if (root == NULL || !JSON_NODE_HOLDS_OBJECT (root))
        return g_strdup ("it does not hold a JSON object");

    obj = json_node_get_object (root);
    if (!member_is_object_or_absent (obj, "profiles"))
        return g_strdup ("its \"profiles\" is not a JSON object");
    if (!member_is_object_or_absent (obj, "defaults"))
        return g_strdup ("its \"defaults\" is not a JSON object");
    return NULL;
}

/* Whether @number is the value of some member in the JSON @text, written
 * just like that. */
static gboolean
number_is_written (const gchar *text, const gchar *number)
{
    gsize        length = strlen (number);
    const gchar *s;

    for (s = strchr (text, ':'); s != NULL; s = strchr (s, ':'))
    {
        s++;
        s += strspn (s, " \t\r\n");
        if (strncmp (s, number, length) == 0
            && strchr (" \t\r\n,}", s[length]) != NULL)
            return TRUE;
    }
    return FALSE;
}

/* The text of a string, a boolean or a plain number; %NULL for the rest.
 * The parser takes 0123 for 83 and wraps a number that is too large, so one
 * that does not read as it does in the @source is refused: it may be a
 * password. */
static gchar *
scalar_to_text (JsonNode *node, const gchar *source)
{
    GType  type = json_node_get_value_type (node);
    gchar *text;

    if (type == G_TYPE_STRING)
        return json_node_dup_string (node);
    if (type == G_TYPE_BOOLEAN)
        return g_strdup (json_node_get_boolean (node) ? "true" : "false");

    if (type == G_TYPE_INT64)
        text = g_strdup_printf ("%" G_GINT64_FORMAT, json_node_get_int (node));
    else if (type == G_TYPE_DOUBLE)
    {
        text = g_malloc (G_ASCII_DTOSTR_BUF_SIZE);
        g_ascii_formatd (text, G_ASCII_DTOSTR_BUF_SIZE, "%.15g",
                         json_node_get_double (node));
    }
    else
        return NULL;

    if (!number_is_written (source, text))
        g_clear_pointer (&text, g_free);
    return text;
}

/* Add the profile @id, stored as @node, to the vault.  Names what is
 * malformed in it, but never the value, in @left_out. */
static void
load_profile (PnVault     *self,
              const gchar *id,
              JsonNode    *node,
              const gchar *source,
              GPtrArray   *left_out)
{
    JsonObject *obj;
    JsonNode   *member;
    PnProfile  *p;
    gchar      *type = NULL;
    gchar      *name = NULL;

    if (!JSON_NODE_HOLDS_OBJECT (node))
    {
        g_ptr_array_add (left_out,
                         g_strdup_printf ("the profile \"%s\"", id));
        return;
    }
    obj = json_node_get_object (node);

    /* A profile without a type is saved with a null. */
    member = json_object_get_member (obj, "type");
    if (member != NULL && !JSON_NODE_HOLDS_NULL (member))
    {
        if (json_node_get_value_type (member) == G_TYPE_STRING)
            type = json_node_dup_string (member);
        else
            g_ptr_array_add (left_out, g_strdup_printf (
                    "the type of the profile \"%s\"", id));
    }

    member = json_object_get_member (obj, "name");
    if (member != NULL && (name = scalar_to_text (member, source)) == NULL)
        g_ptr_array_add (left_out, g_strdup_printf (
                "the name of the profile \"%s\"", id));

    p = profile_new (self, id, type, name);
    g_hash_table_insert (self->profiles, g_strdup (id), p);
    g_free (type);
    g_free (name);

    member = json_object_get_member (obj, "fields");
    if (member != NULL && !JSON_NODE_HOLDS_OBJECT (member))
        g_ptr_array_add (left_out, g_strdup_printf (
                "the fields of the profile \"%s\"", id));
    else if (member != NULL)
    {
        JsonObject *fields = json_node_get_object (member);
        GList      *keys   = json_object_get_members (fields);
        GList      *l;

        for (l = keys; l != NULL; l = l->next)
        {
            const gchar *key   = l->data;
            gchar       *value = scalar_to_text (
                    json_object_get_member (fields, key), source);

            if (value != NULL)
                g_hash_table_insert (p->fields, g_strdup (key), value);
            else
                g_ptr_array_add (left_out, g_strdup_printf (
                        "the field \"%s\" of the profile \"%s\"", key, id));
        }
        g_list_free (keys);
    }
}

static void
pn_vault_load_from_file (PnVault *self)
{
    JsonParser *parser;
    JsonObject *obj;
    GPtrArray  *left_out;
    GError     *error  = NULL;
    gchar      *text   = NULL;
    gsize       length = 0;

    if (self->config_path == NULL)
        return;
    if (!g_file_test (self->config_path, G_FILE_TEST_EXISTS))
        return;

    /* Enforce 0600 on an existing file too: a store created by an older
     * build, restored from backup, or edited by hand may be too open. */
    g_chmod (self->config_path, 0600);

    if (!g_file_get_contents (self->config_path, &text, &length, &error))
    {
        self->load_error = g_strdup (error->message);
        g_error_free (error);
        warn_problem (self);
        return;
    }

    /* An empty file has nothing in it to lose. */
    if (length == 0)
    {
        g_free (text);
        return;
    }

    parser = json_parser_new ();
    self->load_error = parse_store (parser, text, length);
    if (self->load_error != NULL)
    {
        g_free (text);
        g_object_unref (parser);
        warn_problem (self);
        return;
    }
    obj = json_node_get_object (json_parser_get_root (parser));

    self->loading = TRUE;

    left_out = g_ptr_array_new_with_free_func (g_free);

    if (json_object_has_member (obj, "profiles"))
    {
        JsonObject *profs = json_object_get_object_member (obj, "profiles");
        GList      *ids   = json_object_get_members (profs);
        GList      *l;

        for (l = ids; l != NULL; l = l->next)
            load_profile (self, l->data,
                          json_object_get_member (profs, l->data),
                          text, left_out);
        g_list_free (ids);
    }

    if (json_object_has_member (obj, "defaults"))
    {
        JsonObject *defs  = json_object_get_object_member (obj, "defaults");
        GList      *types = json_object_get_members (defs);
        GList      *l;

        for (l = types; l != NULL; l = l->next)
        {
            JsonNode *node = json_object_get_member (defs, l->data);

            if (json_node_get_value_type (node) == G_TYPE_STRING)
                g_hash_table_insert (self->defaults, g_strdup (l->data),
                                     json_node_dup_string (node));
            else
                g_ptr_array_add (left_out, g_strdup_printf (
                        "the primary profile of \"%s\"",
                        (const gchar *) l->data));
        }
        g_list_free (types);
    }

    self->loading = FALSE;
    g_object_unref (parser);
    g_free (text);

    if (left_out->len > 0)
    {
        g_ptr_array_add (left_out, NULL);
        self->load_error = g_strjoinv (", ", (gchar **) left_out->pdata);
        self->partial    = TRUE;
        warn_problem (self);
    }
    g_ptr_array_unref (left_out);
}

/* ------------------------------------------------------------------ */
/*  GObject plumbing                                                   */
/* ------------------------------------------------------------------ */

static void
pn_vault_finalize (GObject *object)
{
    PnVault *self = PN_VAULT (object);

    g_clear_pointer (&self->config_path, g_free);
    g_clear_pointer (&self->load_error, g_free);
    g_clear_pointer (&self->kept_path, g_free);
    g_clear_pointer (&self->keep_error, g_free);
    g_clear_pointer (&self->profiles, g_hash_table_unref);
    g_clear_pointer (&self->defaults, g_hash_table_unref);

    G_OBJECT_CLASS (pn_vault_parent_class)->finalize (object);
}

static void
pn_vault_class_init (PnVaultClass *klass)
{
    G_OBJECT_CLASS (klass)->finalize = pn_vault_finalize;

    /**
     * PnVault::changed:
     *
     * Emitted after any change to the store (a profile created, deleted,
     * renamed, re-pointed as primary, or a field edited).  Consumers that
     * cache resolved values — a placed node holding a live broker
     * connection — reconnect from this rather than polling.
     */
    signals[SIG_CHANGED] = g_signal_new (
            "changed", PN_TYPE_VAULT, G_SIGNAL_RUN_LAST,
            0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
pn_vault_init (PnVault *self)
{
    self->profiles = g_hash_table_new_full (g_str_hash, g_str_equal,
                                            g_free, (GDestroyNotify) profile_free);
    self->defaults = g_hash_table_new_full (g_str_hash, g_str_equal,
                                            g_free, g_free);
    self->loading  = FALSE;
}

/* ------------------------------------------------------------------ */
/*  Construction                                                       */
/* ------------------------------------------------------------------ */

PnVault *
pn_vault_new_for_path (const gchar *path)
{
    PnVault *self = g_object_new (PN_TYPE_VAULT, NULL);

    self->config_path = g_strdup (path);
    pn_vault_load_from_file (self);
    return self;
}

PnVault *
pn_vault_get_default (void)
{
    static PnVault *singleton = NULL;

    if (G_UNLIKELY (singleton == NULL))
    {
        singleton = g_object_new (PN_TYPE_VAULT, NULL);
        singleton->config_path = default_config_path ();
        pn_vault_load_from_file (singleton);
    }
    return singleton;
}

gchar *
pn_vault_dup_problem (PnVault *self)
{
    gchar   *path;
    gchar   *kept;
    GString *text;

    g_return_val_if_fail (PN_IS_VAULT (self), NULL);

    if (self->load_error == NULL)
        return NULL;

    path = g_filename_display_name (self->config_path);
    text = g_string_new (NULL);
    if (self->partial)
        g_string_append_printf (text,
                "Some of the credentials in %s are malformed and could not be "
                "loaded: %s.  ", path, self->load_error);
    else
        g_string_append_printf (text,
                "The credentials in %s could not be loaded: %s.  ",
                path, self->load_error);

    if (self->kept_path != NULL)
    {
        kept = g_filename_display_name (self->kept_path);
        g_string_append_printf (text, "The file was kept as %s.", kept);
        g_free (kept);
    }
    else if (self->keep_error != NULL)
        g_string_append_printf (text,
                "It could not be moved aside (%s), so changes to the "
                "credentials are not saved.", self->keep_error);
    else
        g_string_append (text,
                "Repair the file and restart Pipnode; if the credentials are "
                "changed before that, the file is kept under another name.");

    g_free (path);
    return g_string_free (text, FALSE);
}

/* ------------------------------------------------------------------ */
/*  Lookup / enumeration                                              */
/* ------------------------------------------------------------------ */

static gint
profile_cmp_by_id (gconstpointer a, gconstpointer b)
{
    return g_strcmp0 (pn_profile_get_id ((PnProfile *) a),
                      pn_profile_get_id ((PnProfile *) b));
}

GList *
pn_vault_list_profiles (PnVault *self, const gchar *type_id)
{
    GList         *out = NULL;
    GHashTableIter it;
    gpointer       v;

    g_return_val_if_fail (PN_IS_VAULT (self), NULL);

    g_hash_table_iter_init (&it, self->profiles);
    while (g_hash_table_iter_next (&it, NULL, &v))
    {
        PnProfile *p = v;
        if (type_id == NULL || g_strcmp0 (p->type_id, type_id) == 0)
            out = g_list_prepend (out, p);
    }
    return g_list_sort (out, profile_cmp_by_id);
}

PnProfile *
pn_vault_get_profile (PnVault *self, const gchar *id)
{
    g_return_val_if_fail (PN_IS_VAULT (self), NULL);
    if (id == NULL || *id == '\0')
        return NULL;
    return g_hash_table_lookup (self->profiles, id);
}

PnProfile *
pn_vault_get_default_profile (PnVault *self, const gchar *type_id)
{
    const gchar *pid;
    PnProfile   *only = NULL;
    guint        count = 0;
    GHashTableIter it;
    gpointer       v;

    g_return_val_if_fail (PN_IS_VAULT (self), NULL);
    g_return_val_if_fail (type_id != NULL, NULL);

    /* An explicit primary wins. */
    pid = g_hash_table_lookup (self->defaults, type_id);
    if (pid != NULL)
    {
        PnProfile *p = g_hash_table_lookup (self->profiles, pid);
        if (p != NULL)
            return p;
    }

    /* Otherwise, if the type has exactly one profile, treat it as primary. */
    g_hash_table_iter_init (&it, self->profiles);
    while (g_hash_table_iter_next (&it, NULL, &v))
    {
        PnProfile *p = v;
        if (g_strcmp0 (p->type_id, type_id) == 0)
        {
            only = p;
            count += 1;
        }
    }
    return count == 1 ? only : NULL;
}

void
pn_vault_set_default_profile (PnVault *self, const gchar *id)
{
    PnProfile *p;

    g_return_if_fail (PN_IS_VAULT (self));
    g_return_if_fail (id != NULL);

    p = g_hash_table_lookup (self->profiles, id);
    if (p == NULL)
    {
        g_warning ("pn_vault_set_default_profile: no profile '%s'", id);
        return;
    }

    g_hash_table_insert (self->defaults, g_strdup (p->type_id),
                         g_strdup (id));
    pn_vault_schedule_save (self);
}

/* ------------------------------------------------------------------ */
/*  Mutation                                                          */
/* ------------------------------------------------------------------ */

/* Turn a human name into a stable, file-friendly id (lowercase, dashes). */
static gchar *
slugify (const gchar *s)
{
    GString    *out = g_string_new (NULL);
    const gchar *p;
    gboolean     last_dash = TRUE;   /* trims a leading dash */

    for (p = s; p != NULL && *p != '\0'; p++)
    {
        gchar c = *p;
        if (g_ascii_isalnum (c))
        {
            g_string_append_c (out, g_ascii_tolower (c));
            last_dash = FALSE;
        }
        else if (!last_dash)
        {
            g_string_append_c (out, '-');
            last_dash = TRUE;
        }
    }
    /* trim trailing dash */
    while (out->len > 0 && out->str[out->len - 1] == '-')
        g_string_truncate (out, out->len - 1);

    if (out->len == 0)
        g_string_append (out, "profile");
    return g_string_free (out, FALSE);
}

PnProfile *
pn_vault_create_profile (PnVault     *self,
                         const gchar *type_id,
                         const gchar *name)
{
    gchar     *base;
    gchar     *id;
    guint      n = 1;
    PnProfile *p;
    gboolean   first_of_type;

    g_return_val_if_fail (PN_IS_VAULT (self), NULL);
    g_return_val_if_fail (type_id != NULL, NULL);

    base = slugify (name != NULL && *name != '\0' ? name : type_id);
    id   = g_strdup (base);
    while (g_hash_table_contains (self->profiles, id))
    {
        g_free (id);
        id = g_strdup_printf ("%s-%u", base, ++n);
    }
    g_free (base);

    first_of_type = (pn_vault_get_default_profile (self, type_id) == NULL) &&
                    (g_hash_table_lookup (self->defaults, type_id) == NULL);

    p = profile_new (self, id, type_id, name);
    g_hash_table_insert (self->profiles, g_strdup (id), p);

    /* The first profile of a type becomes its primary, so a node with an
     * empty reference immediately resolves to it. */
    if (first_of_type)
        g_hash_table_insert (self->defaults, g_strdup (type_id),
                             g_strdup (id));

    g_free (id);
    pn_vault_schedule_save (self);
    return p;
}

void
pn_vault_delete_profile (PnVault *self, const gchar *id)
{
    PnProfile *p;

    g_return_if_fail (PN_IS_VAULT (self));
    g_return_if_fail (id != NULL);

    p = g_hash_table_lookup (self->profiles, id);
    if (p == NULL)
        return;

    /* Drop a primary mapping that pointed here. */
    {
        const gchar *cur = g_hash_table_lookup (self->defaults, p->type_id);
        if (g_strcmp0 (cur, id) == 0)
            g_hash_table_remove (self->defaults, p->type_id);
    }

    g_hash_table_remove (self->profiles, id);
    pn_vault_schedule_save (self);
}

/* TRUE when @p already stores exactly the @n (@names,@values) pairs. */
static gboolean
inline_profile_matches (PnProfile          *p,
                        const gchar *const *names,
                        const gchar *const *values,
                        guint               n)
{
    guint i;

    for (i = 0; i < n; i++)
    {
        gchar       *cur  = pn_profile_get_string (p, names[i]);
        const gchar *want = values[i] != NULL ? values[i] : "";
        gboolean     eq   = g_strcmp0 (cur, want) == 0;
        g_free (cur);
        if (!eq)
            return FALSE;
    }
    return TRUE;
}

gchar *
pn_vault_import_inline_profile (const gchar        *type_id,
                                const gchar        *suggested_name,
                                const gchar *const *names,
                                const gchar *const *values,
                                guint               n)
{
    PnVault   *vault = pn_vault_get_default ();
    GList     *existing, *l;
    PnProfile *p;
    guint      i;

    g_return_val_if_fail (type_id != NULL, NULL);

    /* Reuse a profile that already carries these exact values so repeated
     * opens of the same legacy file do not pile up duplicates. */
    existing = pn_vault_list_profiles (vault, type_id);
    for (l = existing; l != NULL; l = l->next)
    {
        if (inline_profile_matches (l->data, names, values, n))
        {
            gchar *id = g_strdup (pn_profile_get_id (l->data));
            g_list_free (existing);
            return id;
        }
    }
    g_list_free (existing);

    p = pn_vault_create_profile (vault, type_id, suggested_name);
    if (p == NULL)
        return NULL;

    for (i = 0; i < n; i++)
        if (values[i] != NULL && *values[i] != '\0')
            pn_profile_set_field (p, names[i], values[i]);

    return g_strdup (pn_profile_get_id (p));
}

/* ------------------------------------------------------------------ */
/*  Profile identity                                                  */
/* ------------------------------------------------------------------ */

const gchar *
pn_profile_get_id (PnProfile *self)
{
    g_return_val_if_fail (self != NULL, NULL);
    return self->id;
}

const gchar *
pn_profile_get_type_id (PnProfile *self)
{
    g_return_val_if_fail (self != NULL, NULL);
    return self->type_id;
}

const gchar *
pn_profile_get_name (PnProfile *self)
{
    g_return_val_if_fail (self != NULL, NULL);
    return self->name;
}

void
pn_profile_set_name (PnProfile *self, const gchar *name)
{
    g_return_if_fail (self != NULL);

    if (g_strcmp0 (self->name, name) == 0)
        return;
    g_free (self->name);
    self->name = g_strdup (name != NULL ? name : self->id);
    if (self->vault != NULL)
        pn_vault_schedule_save (self->vault);
}

/* ------------------------------------------------------------------ */
/*  Field resolution                                                  */
/* ------------------------------------------------------------------ */

/* PIPNODE_PROFILE_<ID>_<FIELD>, with every non-alphanumeric byte folded
 * to '_' and the whole thing upper-cased. */
static gchar *
env_var_name (const gchar *id, const gchar *field)
{
    gchar *raw = g_strdup_printf ("PIPNODE_PROFILE_%s_%s", id, field);
    gchar *p;

    for (p = raw; *p != '\0'; p++)
    {
        if (g_ascii_isalnum (*p))
            *p = g_ascii_toupper (*p);
        else
            *p = '_';
    }
    /* keep the leading "PIPNODE_PROFILE_" intact (it already is alnum/_) */
    return raw;
}

static const gchar *
schema_default_for (const gchar *type_id, const gchar *field)
{
    PnNodeFactory   *factory = pn_node_factory_get_default ();
    PnProfileSchema *schema;
    gint             idx;

    schema = pn_node_factory_lookup_profile_type (factory, type_id);
    if (schema == NULL)
        return NULL;
    idx = pn_profile_schema_find_field (schema, field);
    if (idx < 0)
        return NULL;
    return pn_profile_schema_field_get_default (schema, (guint) idx);
}

/* Resolve env override > stored value > schema default.  Returns a newly
 * allocated string, or %NULL when none of the three is present. */
static gchar *
profile_resolve (PnProfile *self, const gchar *field)
{
    gchar       *env_name;
    const gchar *env_val;
    const gchar *stored;
    const gchar *def;

    env_name = env_var_name (self->id, field);
    env_val  = g_getenv (env_name);
    g_free (env_name);
    if (env_val != NULL)
        return g_strdup (env_val);

    stored = g_hash_table_lookup (self->fields, field);
    if (stored != NULL)
        return g_strdup (stored);

    def = schema_default_for (self->type_id, field);
    if (def != NULL)
        return g_strdup (def);

    return NULL;
}

static gboolean
parse_truthy (const gchar *s)
{
    if (s == NULL)
        return FALSE;
    return g_ascii_strcasecmp (s, "1") == 0 ||
           g_ascii_strcasecmp (s, "true") == 0 ||
           g_ascii_strcasecmp (s, "on") == 0 ||
           g_ascii_strcasecmp (s, "yes") == 0;
}

gchar *
pn_profile_get_string (PnProfile *self, const gchar *field)
{
    gchar *v;

    g_return_val_if_fail (self != NULL, g_strdup (""));
    g_return_val_if_fail (field != NULL, g_strdup (""));

    v = profile_resolve (self, field);
    return v != NULL ? v : g_strdup ("");
}

gchar *
pn_profile_get_secret (PnProfile *self, const gchar *field)
{
    return pn_profile_get_string (self, field);
}

gint64
pn_profile_get_int (PnProfile *self, const gchar *field)
{
    gchar  *v;
    gint64  out = 0;

    g_return_val_if_fail (self != NULL, 0);
    g_return_val_if_fail (field != NULL, 0);

    v = profile_resolve (self, field);
    if (v != NULL && *v != '\0')
        out = g_ascii_strtoll (v, NULL, 10);
    g_free (v);
    return out;
}

gboolean
pn_profile_get_bool (PnProfile *self, const gchar *field)
{
    gchar    *v;
    gboolean  out;

    g_return_val_if_fail (self != NULL, FALSE);
    g_return_val_if_fail (field != NULL, FALSE);

    v   = profile_resolve (self, field);
    out = parse_truthy (v);
    g_free (v);
    return out;
}

gboolean
pn_profile_get_permission (PnProfile *self, const gchar *field)
{
    /* A permission defaults to denied; same truthy parse as a bool. */
    return pn_profile_get_bool (self, field);
}

void
pn_profile_set_field (PnProfile   *self,
                      const gchar *field,
                      const gchar *value)
{
    g_return_if_fail (self != NULL);
    g_return_if_fail (field != NULL);

    if (value == NULL)
        g_hash_table_remove (self->fields, field);
    else
        g_hash_table_insert (self->fields, g_strdup (field),
                             g_strdup (value));

    if (self->vault != NULL)
        pn_vault_schedule_save (self->vault);
}

/* ------------------------------------------------------------------ */
/*  Node bridge                                                       */
/* ------------------------------------------------------------------ */

PnProfile *
pn_node_get_profile (PnNode *self, const gchar *ref_prop_name)
{
    GObjectClass *oc;
    GParamSpec   *pspec;
    gchar        *ref = NULL;
    PnVault      *vault;
    PnProfile    *profile = NULL;

    g_return_val_if_fail (PN_IS_NODE (self), NULL);
    g_return_val_if_fail (ref_prop_name != NULL, NULL);

    oc    = G_OBJECT_GET_CLASS (self);
    pspec = g_object_class_find_property (oc, ref_prop_name);
    if (pspec == NULL || !G_IS_PARAM_SPEC_STRING (pspec))
    {
        g_warning ("pn_node_get_profile: '%s' is not a string property on %s",
                   ref_prop_name, G_OBJECT_TYPE_NAME (self));
        return NULL;
    }

    g_object_get (self, ref_prop_name, &ref, NULL);
    vault = pn_vault_get_default ();

    /* The "Custom settings" and "No credentials" sentinels both mean "no
     * profile" with no primary fallback: @custom resolves to the node's inline
     * settings, @none to a credential-less connection. */
    if (g_strcmp0 (ref, PN_PROFILE_REF_CUSTOM) == 0 ||
        g_strcmp0 (ref, PN_PROFILE_REF_NONE) == 0)
    {
        g_free (ref);
        return NULL;
    }

    if (ref != NULL && *ref != '\0')
    {
        profile = pn_vault_get_profile (vault, ref);

        /* A non-empty reference that names no vault profile is dangling — e.g. a
         * worksheet authored on another machine.  On a property that offers "No
         * credentials" this degrades to exactly that (no primary fallback): the
         * named-but-missing credential becomes credential-less rather than
         * silently borrowing the type's primary profile. */
        if (profile == NULL && pn_param_spec_get_profile_ref_allow_none (pspec))
        {
            g_free (ref);
            return NULL;
        }
    }

    /* Empty reference — or a dangling one on a property without "No credentials"
     * — follows the type's primary. */
    if (profile == NULL)
    {
        const gchar *type_id = pn_param_spec_get_profile_ref (pspec);
        if (type_id != NULL)
            profile = pn_vault_get_default_profile (vault, type_id);
    }

    g_free (ref);
    return profile;
}
