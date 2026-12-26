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

/* Unit tests for PnVault — the host's 0600 store of provisioned profile
 * instances (plugin ABI v5).  Covers: create / set / read; resolution
 * precedence (env override > stored value > schema default); the file is
 * created 0600; load/save round-trip; the per-type primary ("default")
 * profile; and the node bridge pn_node_get_profile() (empty ref follows the
 * primary, a set ref overrides it).  Headless — never opens a display. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-vault.h"
#include "pn-profile-schema.h"
#include "pn-node.h"
#include "pn-node-factory.h"

#include <glib/gstdio.h>
#include <string.h>

/* --- a throwaway node with a profile-ref property -------------------- */

#define TEST_TYPE_NODE (test_node_get_type ())
G_DECLARE_FINAL_TYPE (TestNode, test_node, TEST, NODE, PnNode)

struct _TestNode
{
    PnNode  parent_instance;
    gchar  *broker;
    gchar  *creds;    /* a profile-ref that offers "No credentials" */
};

G_DEFINE_TYPE (TestNode, test_node, PN_TYPE_NODE)

enum { PROP_0, PROP_BROKER, PROP_CREDS, N_PROPS };
static GParamSpec *test_node_props[N_PROPS];

static void
test_node_get_property (GObject *o, guint id, GValue *v, GParamSpec *p)
{
    TestNode *self = TEST_NODE (o);
    if (id == PROP_BROKER)
        g_value_set_string (v, self->broker);
    else if (id == PROP_CREDS)
        g_value_set_string (v, self->creds);
    else
        G_OBJECT_WARN_INVALID_PROPERTY_ID (o, id, p);
}

static void
test_node_set_property (GObject *o, guint id, const GValue *v, GParamSpec *p)
{
    TestNode *self = TEST_NODE (o);
    if (id == PROP_BROKER)
    {
        g_free (self->broker);
        self->broker = g_value_dup_string (v);
    }
    else if (id == PROP_CREDS)
    {
        g_free (self->creds);
        self->creds = g_value_dup_string (v);
    }
    else
        G_OBJECT_WARN_INVALID_PROPERTY_ID (o, id, p);
}

static void
test_node_finalize (GObject *o)
{
    g_free (TEST_NODE (o)->broker);
    g_free (TEST_NODE (o)->creds);
    G_OBJECT_CLASS (test_node_parent_class)->finalize (o);
}

static void
test_node_class_init (TestNodeClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS (klass);

    oc->get_property = test_node_get_property;
    oc->set_property = test_node_set_property;
    oc->finalize     = test_node_finalize;

    test_node_props[PROP_BROKER] = g_param_spec_string (
            "broker", "Broker", "Referenced mqtt-broker profile id.",
            "", G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
    g_object_class_install_property (oc, PROP_BROKER,
                                    test_node_props[PROP_BROKER]);

    pn_param_spec_set_profile_ref (test_node_props[PROP_BROKER], "test-broker");

    test_node_props[PROP_CREDS] = g_param_spec_string (
            "creds", "Creds", "Referenced test-broker profile id, none-capable.",
            "", G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
    g_object_class_install_property (oc, PROP_CREDS,
                                    test_node_props[PROP_CREDS]);

    pn_param_spec_set_profile_ref (test_node_props[PROP_CREDS], "test-broker");
    pn_param_spec_set_profile_ref_allow_none (test_node_props[PROP_CREDS]);
}

static void
test_node_init (TestNode *self)
{
    self->broker = g_strdup ("");
    self->creds  = g_strdup ("");
}

/* --- shared temp store ---------------------------------------------- */

static gchar *tmp_dir = NULL;

static gchar *
tmp_file (const gchar *name)
{
    return g_build_filename (tmp_dir, name, NULL);
}

/* --- tests ---------------------------------------------------------- */

static void
test_create_and_read (void)
{
    gchar     *path = tmp_file ("create.json");
    PnVault   *v    = pn_vault_new_for_path (path);
    PnProfile *p    = pn_vault_create_profile (v, "test-broker", "Home");
    gchar     *url;

    PN_CHECK (p != NULL);
    PN_CHECK_CMPSTR (pn_profile_get_type_id (p), ==, "test-broker");
    PN_CHECK_CMPSTR (pn_profile_get_name (p), ==, "Home");
    PN_CHECK_CMPSTR (pn_profile_get_id (p), ==, "home");   /* slugified */

    pn_profile_set_field (p, "url", "tcp://broker:1883");
    url = pn_profile_get_string (p, "url");
    PN_CHECK_CMPSTR (url, ==, "tcp://broker:1883");
    g_free (url);

    /* lookup by id */
    PN_CHECK (pn_vault_get_profile (v, "home") == p);
    PN_CHECK (pn_vault_get_profile (v, "nope") == NULL);

    g_object_unref (v);
    g_free (path);
}

static void
test_resolution_precedence (void)
{
    gchar     *path = tmp_file ("resolve.json");
    PnVault   *v    = pn_vault_new_for_path (path);
    PnProfile *p    = pn_vault_create_profile (v, "test-broker", "Home");
    gchar     *s;

    /* (1) nothing stored -> schema default */
    s = pn_profile_get_string (p, "scheme");
    PN_CHECK_CMPSTR (s, ==, "tcp");
    g_free (s);
    PN_CHECK_CMPINT (pn_profile_get_int (p, "port"), ==, 1883);

    /* (2) stored value beats the schema default */
    pn_profile_set_field (p, "scheme", "ssl");
    s = pn_profile_get_string (p, "scheme");
    PN_CHECK_CMPSTR (s, ==, "ssl");
    g_free (s);

    /* (3) env override beats the stored value */
    pn_profile_set_field (p, "password", "stored-pw");
    g_setenv ("PIPNODE_PROFILE_HOME_PASSWORD", "env-pw", TRUE);
    s = pn_profile_get_secret (p, "password");
    PN_CHECK_CMPSTR (s, ==, "env-pw");
    g_free (s);
    g_unsetenv ("PIPNODE_PROFILE_HOME_PASSWORD");
    s = pn_profile_get_secret (p, "password");
    PN_CHECK_CMPSTR (s, ==, "stored-pw");
    g_free (s);

    /* unknown field with no default -> "" / 0 */
    s = pn_profile_get_string (p, "nope");
    PN_CHECK_CMPSTR (s, ==, "");
    g_free (s);
    PN_CHECK_CMPINT (pn_profile_get_int (p, "nope"), ==, 0);

    g_object_unref (v);
    g_free (path);
}

static void
test_bool_and_permission (void)
{
    gchar     *path = tmp_file ("bool.json");
    PnVault   *v    = pn_vault_new_for_path (path);
    PnProfile *p    = pn_vault_create_profile (v, "test-broker", "Home");

    /* a permission is denied until explicitly granted */
    PN_CHECK_FALSE (pn_profile_get_permission (p, "control"));
    pn_profile_set_field (p, "control", "true");
    PN_CHECK (pn_profile_get_permission (p, "control"));
    pn_profile_set_field (p, "control", "0");
    PN_CHECK_FALSE (pn_profile_get_permission (p, "control"));

    /* truthy spellings */
    pn_profile_set_field (p, "flag", "yes");
    PN_CHECK (pn_profile_get_bool (p, "flag"));
    pn_profile_set_field (p, "flag", "off");
    PN_CHECK_FALSE (pn_profile_get_bool (p, "flag"));

    g_object_unref (v);
    g_free (path);
}

static void
test_file_is_0600 (void)
{
    gchar    *path = tmp_file ("perm.json");
    PnVault  *v    = pn_vault_new_for_path (path);
    GStatBuf  st;

    pn_vault_create_profile (v, "test-broker", "Home");   /* triggers a save */

    PN_CHECK_CMPINT (g_stat (path, &st), ==, 0);
    PN_CHECK_CMPINT ((gint) (st.st_mode & 0777), ==, 0600);

    g_object_unref (v);
    g_free (path);
}

static void
test_roundtrip (void)
{
    gchar *path = tmp_file ("roundtrip.json");

    {
        PnVault   *v = pn_vault_new_for_path (path);
        PnProfile *p = pn_vault_create_profile (v, "test-broker", "Home");
        pn_profile_set_field (p, "url", "tcp://x:1883");
        pn_profile_set_field (p, "password", "s3cr3t");
        g_object_unref (v);
    }
    {
        PnVault   *v = pn_vault_new_for_path (path);
        PnProfile *p = pn_vault_get_profile (v, "home");
        gchar     *u, *pw;

        PN_CHECK (p != NULL);
        u  = pn_profile_get_string (p, "url");
        pw = pn_profile_get_secret (p, "password");
        PN_CHECK_CMPSTR (u, ==, "tcp://x:1883");
        PN_CHECK_CMPSTR (pw, ==, "s3cr3t");
        g_free (u);
        g_free (pw);
        g_object_unref (v);
    }
    g_free (path);
}

static void
test_default_profile (void)
{
    gchar     *path = tmp_file ("default.json");
    PnVault   *v    = pn_vault_new_for_path (path);
    PnProfile *a, *b;

    PN_CHECK (pn_vault_get_default_profile (v, "test-broker") == NULL);

    a = pn_vault_create_profile (v, "test-broker", "Home");   /* first = primary */
    PN_CHECK (pn_vault_get_default_profile (v, "test-broker") == a);

    b = pn_vault_create_profile (v, "test-broker", "Work");
    PN_CHECK (pn_vault_get_default_profile (v, "test-broker") == a); /* unchanged */

    pn_vault_set_default_profile (v, pn_profile_get_id (b));
    PN_CHECK (pn_vault_get_default_profile (v, "test-broker") == b);

    /* deleting the primary clears the mapping; the lone survivor is primary */
    pn_vault_delete_profile (v, pn_profile_get_id (b));
    PN_CHECK (pn_vault_get_default_profile (v, "test-broker") == a);

    g_object_unref (v);
    g_free (path);
}

static void
test_node_ref_resolution (void)
{
    /* The node bridge uses the process-wide singleton, bound in main() to a
     * temp file via PIPNODE_CREDENTIALS_FILE. */
    PnVault   *v    = pn_vault_get_default ();
    PnProfile *home = pn_vault_create_profile (v, "test-broker", "Primary");
    PnProfile *work = pn_vault_create_profile (v, "test-broker", "Other");
    TestNode  *n    = g_object_new (TEST_TYPE_NODE, NULL);

    /* empty ref -> the type's primary */
    PN_CHECK (pn_node_get_profile (PN_NODE (n), "broker") == home);

    /* explicit ref -> that specific profile */
    g_object_set (n, "broker", pn_profile_get_id (work), NULL);
    PN_CHECK (pn_node_get_profile (PN_NODE (n), "broker") == work);

    /* dangling ref -> falls back to the primary */
    g_object_set (n, "broker", "does-not-exist", NULL);
    PN_CHECK (pn_node_get_profile (PN_NODE (n), "broker") == home);

    g_object_unref (n);
}

/* A profile-ref tagged pn_param_spec_set_profile_ref_allow_none() (the SSH
 * "auth-profile" case): "@none" and a dangling reference both resolve to no
 * profile, NOT the primary, so a missing credential becomes "no credentials". */
static void
test_node_ref_allow_none (void)
{
    PnVault   *v    = pn_vault_get_default ();
    PnProfile *home = pn_vault_get_default_profile (v, "test-broker");
    PnProfile *work = pn_vault_create_profile (v, "test-broker", "AllowNone");
    TestNode  *n    = g_object_new (TEST_TYPE_NODE, NULL);

    PN_CHECK (home != NULL);

    /* empty ref still follows the type's primary, like any profile-ref */
    PN_CHECK (pn_node_get_profile (PN_NODE (n), "creds") == home);

    /* explicit, existing ref -> that specific profile */
    g_object_set (n, "creds", pn_profile_get_id (work), NULL);
    PN_CHECK (pn_node_get_profile (PN_NODE (n), "creds") == work);

    /* the "No credentials" sentinel -> NULL, no primary fallback */
    g_object_set (n, "creds", PN_PROFILE_REF_NONE, NULL);
    PN_CHECK (pn_node_get_profile (PN_NODE (n), "creds") == NULL);

    /* a dangling ref -> NULL too (degrades to "no credentials", unlike broker) */
    g_object_set (n, "creds", "does-not-exist", NULL);
    PN_CHECK (pn_node_get_profile (PN_NODE (n), "creds") == NULL);

    g_object_unref (n);
}

/* --- a file that cannot be loaded ------------------------------------ */

/* The vault reports such a file as a warning too; keep it out of the
 * output of the tests. */
static void
drop_warning (const gchar *domain, GLogLevelFlags level,
              const gchar *message, gpointer user_data)
{
    (void) domain;
    (void) level;
    (void) message;
    (void) user_data;
}

static void
check_content (const gchar *path, const gchar *expected)
{
    gchar *text = NULL;

    g_file_get_contents (path, &text, NULL, NULL);
    PN_CHECK_CMPSTR (text, ==, expected);
    g_free (text);
}

static void
check_problem (PnVault *v, const gchar *part)
{
    gchar *text = pn_vault_dup_problem (v);

    PN_CHECK (text != NULL && strstr (text, part) != NULL);
    PN_CHECK (text == NULL || strstr (text, "s3cr3t") == NULL);
    g_free (text);
}

/* Whatever is wrong with the file, it stays as it is until the first change,
 * which keeps it under another name and then saves as usual. */
static void
test_broken_file_kept (void)
{
    static const struct { const gchar *text, *reason; } cases[] = {
        { "{\n  \"profiles\": {\n    \"home\": s3cr3t\n  }\n}\n", "line 3" },
        { "{ \"profiles\": { \"home\": { \"type\": \"te",
          "not valid JSON" },
        { "[ \"s3cr3t\" ]", "JSON object" },
        { "{ \"profiles\": [ \"s3cr3t\" ] }", "profiles" },
        { "{ \"defaults\": 7, \"profiles\": {} }", "defaults" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        gchar     *name = g_strdup_printf ("broken-%u.json", i);
        gchar     *path = tmp_file (name);
        gchar     *kept = g_strconcat (path, ".broken", NULL);
        PnVault   *v;
        PnProfile *p;
        GStatBuf   st;
        gchar     *s;

        g_file_set_contents (path, cases[i].text, -1, NULL);
        v = pn_vault_new_for_path (path);
        PN_CHECK (pn_vault_get_profile (v, "home") == NULL);
        check_problem (v, cases[i].reason);
        check_content (path, cases[i].text);
        PN_CHECK_FALSE (g_file_test (kept, G_FILE_TEST_EXISTS));

        p = pn_vault_create_profile (v, "test-broker", "New");
        pn_profile_set_field (p, "url", "tcp://new:1883");
        check_content (kept, cases[i].text);
        PN_CHECK_CMPINT (g_stat (kept, &st), ==, 0);
        PN_CHECK_CMPINT ((gint) (st.st_mode & 0777), ==, 0600);
        check_problem (v, kept);
        g_object_unref (v);

        v = pn_vault_new_for_path (path);
        s = pn_vault_dup_problem (v);
        PN_CHECK (s == NULL);
        g_free (s);
        p = pn_vault_get_profile (v, "new");
        PN_CHECK (p != NULL);
        if (p != NULL)
        {
            s = pn_profile_get_string (p, "url");
            PN_CHECK_CMPSTR (s, ==, "tcp://new:1883");
            g_free (s);
        }
        g_object_unref (v);

        g_free (kept);
        g_free (path);
        g_free (name);
    }
}

/* A file that was cut off, as by a full disk, is broken wherever the cut is:
 * none of it is taken for the whole, and the rest that is there is kept. */
static void
test_cut_off_file (void)
{
    gchar     *path = tmp_file ("cut.json");
    gchar     *kept = tmp_file ("cut.json.broken");
    PnVault   *v    = pn_vault_new_for_path (path);
    PnProfile *p    = pn_vault_create_profile (v, "test-broker", "Home");
    gchar     *text = NULL;
    gsize      length = 0;
    gsize      cut;

    pn_profile_set_field (p, "password", "s3cr3t");
    g_object_unref (v);
    PN_CHECK (g_file_get_contents (path, &text, &length, NULL));
    g_strchomp (text);
    length = strlen (text);
    PN_CHECK (length > 0);

    for (cut = 1; cut < length; cut++)
    {
        gchar *part = g_strndup (text, cut);

        g_file_set_contents (path, part, -1, NULL);
        v = pn_vault_new_for_path (path);
        PN_CHECK (pn_vault_get_profile (v, "home") == NULL);
        check_problem (v, "not valid JSON");
        pn_vault_create_profile (v, "test-broker", "New");
        g_object_unref (v);
        check_content (kept, part);
        PN_CHECK_CMPINT (g_unlink (kept), ==, 0);
        g_free (part);
    }

    g_free (text);
    g_free (kept);
    g_free (path);
}

/* A second broken file does not replace the one kept before. */
static void
test_broken_file_twice (void)
{
    gchar *path = tmp_file ("twice.json");
    gchar *one  = tmp_file ("twice.json.broken");
    gchar *two  = tmp_file ("twice.json.broken-2");
    guint  i;

    for (i = 0; i < 2; i++)
    {
        PnVault *v;

        g_file_set_contents (path, i == 0 ? "{ first" : "{ second", -1, NULL);
        v = pn_vault_new_for_path (path);
        pn_vault_create_profile (v, "test-broker", "New");
        g_object_unref (v);
    }
    check_content (one, "{ first");
    check_content (two, "{ second");

    g_free (two);
    g_free (one);
    g_free (path);
}

/* What cannot be moved aside is not written over either. */
static void
test_broken_file_stuck (void)
{
    gchar   *path = tmp_file ("stuck.json");
    gchar   *kept = tmp_file ("stuck.json.broken");
    PnVault *v;

    g_mkdir (path, 0700);
    v = pn_vault_new_for_path (path);
    pn_vault_create_profile (v, "test-broker", "New");
    check_problem (v, "not saved");
    PN_CHECK (g_file_test (path, G_FILE_TEST_IS_DIR));
    PN_CHECK_FALSE (g_file_test (kept, G_FILE_TEST_EXISTS));

    g_object_unref (v);
    g_rmdir (path);
    g_free (kept);
    g_free (path);
}

static void
check_field (PnVault *v, const gchar *id, const gchar *field,
             const gchar *expected)
{
    PnProfile *p = pn_vault_get_profile (v, id);
    gchar     *s = p != NULL ? pn_profile_get_string (p, field) : NULL;

    PN_CHECK_CMPSTR (s, ==, expected);
    g_free (s);
}

/* One malformed part does not take the good profile with it.  It is named,
 * without its value, and the first change keeps the file as it was. */
static void
test_malformed_part (void)
{
    static const struct { const gchar *profiles, *defaults, *part; } cases[] = {
        { "\"bad\": \"s3cr3t\"", "", "the profile \"bad\"" },
        { "\"bad\": [ \"s3cr3t\" ]", "", "the profile \"bad\"" },
        { "\"bad\": null", "", "the profile \"bad\"" },
        { "\"bad\": { \"type\": [ \"s3cr3t\" ] }", "",
          "the type of the profile \"bad\"" },
        { "\"bad\": { \"type\": \"test-broker\", \"name\": {} }", "",
          "the name of the profile \"bad\"" },
        { "\"bad\": { \"type\": \"other\", \"fields\": \"s3cr3t\" }", "",
          "the fields of the profile \"bad\"" },
        { "\"bad\": { \"type\": \"other\","
          "  \"fields\": { \"password\": [ \"s3cr3t\" ] } }", "",
          "the field \"password\" of the profile \"bad\"" },
        { "\"bad\": { \"type\": \"other\","
          "  \"fields\": { \"password\": null } }", "",
          "the field \"password\" of the profile \"bad\"" },
        /* Numbers the parser changes. */
        { "\"bad\": { \"type\": \"other\","
          "  \"fields\": { \"pin\": 0123 } }", "",
          "the field \"pin\" of the profile \"bad\"" },
        { "\"bad\": { \"type\": \"other\","
          "  \"fields\": { \"pin\": 12345678901234567890 } }", "",
          "the field \"pin\" of the profile \"bad\"" },
        { "\"bad\": { \"type\": \"other\","
          "  \"fields\": { \"pin\": 1e999 } }", "",
          "the field \"pin\" of the profile \"bad\"" },
        { "\"other\": {}", "\"test-broker\": [ \"s3cr3t\" ]",
          "the primary profile of \"test-broker\"" },
        { "\"other\": {}", "\"test-broker\": 7",
          "the primary profile of \"test-broker\"" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        gchar   *name = g_strdup_printf ("malformed-%u.json", i);
        gchar   *path = tmp_file (name);
        gchar   *kept = g_strconcat (path, ".broken", NULL);
        gchar   *text = g_strdup_printf (
                "{ \"defaults\": { %s }, \"profiles\": { %s, \"home\": {"
                " \"type\": \"test-broker\", \"name\": \"Home\","
                " \"fields\": { \"url\": \"tcp://home\" } } } }",
                cases[i].defaults, cases[i].profiles);
        PnVault *v;
        gchar   *s;

        g_file_set_contents (path, text, -1, NULL);
        v = pn_vault_new_for_path (path);
        check_field (v, "home", "url", "tcp://home");
        check_problem (v, cases[i].part);
        check_content (path, text);
        PN_CHECK_FALSE (g_file_test (kept, G_FILE_TEST_EXISTS));

        pn_vault_create_profile (v, "test-broker", "New");
        check_content (kept, text);
        check_problem (v, cases[i].part);
        check_problem (v, kept);
        g_object_unref (v);

        /* What was saved is a clean file with the good profile in it. */
        v = pn_vault_new_for_path (path);
        s = pn_vault_dup_problem (v);
        PN_CHECK (s == NULL);
        g_free (s);
        check_field (v, "home", "url", "tcp://home");
        PN_CHECK (pn_vault_get_profile (v, "new") != NULL);
        g_object_unref (v);

        g_free (text);
        g_free (kept);
        g_free (path);
        g_free (name);
    }
}

/* All the parts are named, not just the first one. */
static void
test_malformed_parts (void)
{
    gchar   *path = tmp_file ("parts.json");
    PnVault *v;

    g_file_set_contents (path,
            "{ \"profiles\": { \"one\": 1, \"two\": { \"type\": \"other\","
            " \"fields\": { \"a\": [], \"b\": \"good\" } } } }", -1, NULL);
    v = pn_vault_new_for_path (path);
    check_problem (v, "the profile \"one\", "
                      "the field \"a\" of the profile \"two\".");
    check_field (v, "two", "b", "good");
    g_object_unref (v);
    g_free (path);
}

/* A plain number or a boolean is as good as its text, also after a save. */
static void
test_scalar_fields (void)
{
    gchar   *path = tmp_file ("scalar.json");
    gchar   *kept = tmp_file ("scalar.json.broken");
    PnVault *v;
    guint    i;

    g_file_set_contents (path,
            "{ \"profiles\": { \"home\": { \"type\": \"test-broker\","
            " \"name\": 12, \"fields\": { \"port\": 8883, \"tls\": true,"
            " \"retain\":false, \"below\": -5, \"ratio\": 0.1,"
            " \"big\": 9223372036854775807 } } } }", -1, NULL);

    for (i = 0; i < 2; i++)
    {
        PnProfile *p;
        gchar     *s;

        v = pn_vault_new_for_path (path);
        s = pn_vault_dup_problem (v);
        PN_CHECK (s == NULL);
        g_free (s);
        check_field (v, "home", "port",   "8883");
        check_field (v, "home", "tls",    "true");
        check_field (v, "home", "retain", "false");
        check_field (v, "home", "below",  "-5");
        check_field (v, "home", "ratio",  "0.1");
        check_field (v, "home", "big",    "9223372036854775807");

        p = pn_vault_get_profile (v, "home");
        PN_CHECK (p != NULL);
        if (p != NULL)
        {
            PN_CHECK_CMPSTR (pn_profile_get_name (p), ==, "12");
            PN_CHECK_CMPINT ((gint) pn_profile_get_int (p, "port"), ==, 8883);
            PN_CHECK (pn_profile_get_bool (p, "tls"));
            pn_profile_set_field (p, "url", "tcp://home");
        }
        g_object_unref (v);
    }
    PN_CHECK_FALSE (g_file_test (kept, G_FILE_TEST_EXISTS));

    g_free (kept);
    g_free (path);
}

/* No file and an empty file are both just an empty store. */
static void
test_empty_file (void)
{
    gchar   *path = tmp_file ("empty.json");
    gchar   *kept = tmp_file ("empty.json.broken");
    PnVault *v    = pn_vault_new_for_path (path);

    PN_CHECK (pn_vault_dup_problem (v) == NULL);
    g_object_unref (v);

    g_file_set_contents (path, "", -1, NULL);
    v = pn_vault_new_for_path (path);
    PN_CHECK (pn_vault_dup_problem (v) == NULL);
    pn_vault_create_profile (v, "test-broker", "New");
    PN_CHECK_FALSE (g_file_test (kept, G_FILE_TEST_EXISTS));
    g_object_unref (v);

    g_free (kept);
    g_free (path);
}

static void
register_test_schema (void)
{
    PnProfileSchema *s = pn_profile_schema_new ("test-broker", "Test Broker");

    pn_profile_schema_field (s, "url",      "URL",      PN_FIELD_STRING);
    pn_profile_schema_field (s, "username", "Username", PN_FIELD_STRING);
    pn_profile_schema_field (s, "password", "Password", PN_FIELD_SECRET);
    pn_profile_schema_field (s, "scheme",   "Scheme",   PN_FIELD_STRING);
    pn_profile_schema_field_default (s, "scheme", "tcp");
    pn_profile_schema_field (s, "port",     "Port",     PN_FIELD_INT);
    pn_profile_schema_field_default (s, "port", "1883");

    pn_node_factory_register_profile_type (pn_node_factory_get_default (), s);
}

int
main (int argc, char **argv)
{
    gchar *cred;
    int    rc;

    /* Isolate every test from the real ~/.config: a fresh temp store, with
     * the singleton bound to a file inside it BEFORE the first
     * pn_vault_get_default() call. */
    tmp_dir = g_dir_make_tmp ("pn-vault-XXXXXX", NULL);
    cred    = g_build_filename (tmp_dir, "singleton.json", NULL);
    g_setenv ("PIPNODE_CREDENTIALS_FILE", cred, TRUE);
    g_free (cred);

    pn_test_init (&argc, &argv, "pn-vault");
    register_test_schema ();
    g_log_set_handler (NULL, G_LOG_LEVEL_WARNING, drop_warning, NULL);

    pn_test_add ("create_and_read", test_create_and_read);
    pn_test_add ("resolution_precedence", test_resolution_precedence);
    pn_test_add ("bool_and_permission", test_bool_and_permission);
    pn_test_add ("file_is_0600", test_file_is_0600);
    pn_test_add ("roundtrip", test_roundtrip);
    pn_test_add ("default_profile", test_default_profile);
    pn_test_add ("broken_file_kept", test_broken_file_kept);
    pn_test_add ("cut_off_file", test_cut_off_file);
    pn_test_add ("broken_file_twice", test_broken_file_twice);
    pn_test_add ("broken_file_stuck", test_broken_file_stuck);
    pn_test_add ("malformed_part", test_malformed_part);
    pn_test_add ("malformed_parts", test_malformed_parts);
    pn_test_add ("scalar_fields", test_scalar_fields);
    pn_test_add ("empty_file", test_empty_file);
    pn_test_add ("node_ref_resolution", test_node_ref_resolution);
    pn_test_add ("node_ref_allow_none", test_node_ref_allow_none);

    rc = pn_test_run ();

    pn_test_remove_dir (tmp_dir);
    g_free (tmp_dir);
    return rc;
}
