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

/* Unit tests for PnHttpsTunnelReceiver.
 *
 * This node cannot be instantiated headlessly: pn_https_tunnel_receiver_init()
 * immediately calls restart_server(), which mints (and persists to
 * XDG_DATA_HOME) a self-signed certificate and binds a localhost HTTPS
 * listening socket -- filesystem and network I/O.  Every property setter
 * likewise restarts the server.
 *
 * What is fully I/O-free, and what these tests assert, is the node's
 * GObject class: registering and inspecting the class runs only
 * class_init (pure parameter-spec setup) -- it constructs no instance
 * and therefore opens no socket and writes no files.  Covered: the
 * source contract (no input, one output), the class name, and the
 * property schema -- port default/range, the primary auth-profile
 * default, the secret-tagged password, and the presence of the cert/key
 * path properties.  Also covered is the check of the login that decides
 * whether the server may start, and the parser that turns a request body
 * into a message: both are pure functions. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "pntest.h"
#include "pn-https-tunnel-receiver.h"
#include "pn-node.h"

/* Borrow the class without ever building an instance: g_type_class_ref
 * runs class_init (which only installs param specs) and hands back the
 * shared class struct.  No instance => no init => no server, no cert. */
static void
test_source_contract (void)
{
    PnNodeClass *klass = g_type_class_ref (PN_TYPE_HTTPS_TUNNEL_RECEIVER);

    /* A source: it listens and emits, with no upstream input. */
    PN_CHECK_FALSE (pn_node_class_get_has_input  (klass));
    PN_CHECK       (pn_node_class_get_has_output (klass));
    PN_CHECK_CMPSTR (pn_node_class_get_class_name (klass), ==,
                     "HTTPS Tunnel Receiver");

    g_type_class_unref (klass);
}

static void
test_port_schema (void)
{
    GObjectClass   *oklass = g_type_class_ref (PN_TYPE_HTTPS_TUNNEL_RECEIVER);
    GParamSpec     *pspec  = g_object_class_find_property (oklass, "port");
    GParamSpecUInt *uspec;

    PN_CHECK (pspec != NULL && G_IS_PARAM_SPEC_UINT (pspec));
    if (pspec != NULL && G_IS_PARAM_SPEC_UINT (pspec))
    {
        uspec = G_PARAM_SPEC_UINT (pspec);
        /* Default 8443 (unprivileged HTTPS), full 0..65535 range with 0
         * meaning "disabled". */
        PN_CHECK_CMPINT (uspec->default_value, ==, 8443u);
        PN_CHECK_CMPINT (uspec->minimum,       ==, 0u);
        PN_CHECK_CMPINT (uspec->maximum,       ==, 65535u);
    }

    g_type_class_unref (oklass);
}

static void
test_auth_profile_default (void)
{
    GObjectClass *oklass = g_type_class_ref (PN_TYPE_HTTPS_TUNNEL_RECEIVER);
    GParamSpec   *pspec  = g_object_class_find_property (oklass, "auth-profile");

    /* Empty string => follow the primary http-basic profile. */
    PN_CHECK (pspec != NULL && G_IS_PARAM_SPEC_STRING (pspec));
    if (pspec != NULL && G_IS_PARAM_SPEC_STRING (pspec))
        PN_CHECK_CMPSTR (G_PARAM_SPEC_STRING (pspec)->default_value, ==, "");

    g_type_class_unref (oklass);
}

static void
test_password_is_secret (void)
{
    GObjectClass *oklass = g_type_class_ref (PN_TYPE_HTTPS_TUNNEL_RECEIVER);
    GParamSpec   *pspec  = g_object_class_find_property (oklass, "password");

    /* The password is tagged secret so it is scrubbed from the saved
     * workflow file. */
    PN_CHECK (pspec != NULL && pn_param_spec_get_secret (pspec));

    g_type_class_unref (oklass);
}

static void
test_cert_key_path_props (void)
{
    GObjectClass *oklass = g_type_class_ref (PN_TYPE_HTTPS_TUNNEL_RECEIVER);

    /* The TLS identity is configurable through these two paths. */
    PN_CHECK (g_object_class_find_property (oklass, "cert-path") != NULL);
    PN_CHECK (g_object_class_find_property (oklass, "key-path")  != NULL);

    g_type_class_unref (oklass);
}

static void
test_login_problem (void)
{
    const gchar *no_pass = pn_https_tunnel_receiver_login_problem ("joe", "");
    const gchar *no_user = pn_https_tunnel_receiver_login_problem ("", "pw");

    /* Complete, or none at all: the server may start. */
    PN_CHECK (pn_https_tunnel_receiver_login_problem ("joe", "pw") == NULL);
    PN_CHECK (pn_https_tunnel_receiver_login_problem ("", "")      == NULL);
    PN_CHECK (pn_https_tunnel_receiver_login_problem (NULL, NULL)  == NULL);

    /* Only one of the two: refused, and the text names what is missing. */
    PN_CHECK (no_pass != NULL && strstr (no_pass, "no password") != NULL);
    PN_CHECK (no_user != NULL && strstr (no_user, "no user name") != NULL);
    PN_CHECK_CMPSTR (pn_https_tunnel_receiver_login_problem ("joe", NULL), ==,
                     no_pass);
    PN_CHECK_CMPSTR (pn_https_tunnel_receiver_login_problem (NULL, "pw"), ==,
                     no_user);
}

static void
test_body_envelope (void)
{
    PnMessage *m = pn_https_tunnel_receiver_parse_body (NULL,
            "{\"topic\":\"t\",\"id\":\"i\",\"data\":{\"value\":2.5}}", NULL);

    PN_CHECK (m != NULL);
    PN_CHECK_CMPSTR (pn_message_get_topic (m), ==, "t");
    PN_CHECK_CMPSTR (pn_message_get_id (m),    ==, "i");
    PN_CHECK_NEAR (pn_test_num (m, "value"), 2.5, 1e-9);
    g_clear_object (&m);

    /* No wrapper: the members are the data, the envelope is not. */
    m = pn_https_tunnel_receiver_parse_body (NULL,
            "{\"topic\":\"t\",\"value\":1.5}", NULL);
    PN_CHECK_NEAR (pn_test_num (m, "value"), 1.5, 1e-9);
    PN_CHECK_FALSE (pn_test_has (m, "topic"));
    g_clear_object (&m);
}

static void
test_body_data_not_object (void)
{
    PnMessage *m = pn_https_tunnel_receiver_parse_body (NULL,
            "{\"topic\":\"t\",\"data\":[1,2],\"unit\":\"C\"}", NULL);
    JsonNode  *n = pn_test_member (m, "data");

    /* Nothing of the content is lost. */
    PN_CHECK (n != NULL && JSON_NODE_HOLDS_ARRAY (n));
    if (n != NULL && JSON_NODE_HOLDS_ARRAY (n))
        PN_CHECK_CMPINT (json_array_get_length (json_node_get_array (n)),
                         ==, 2u);
    PN_CHECK_CMPSTR (pn_test_str (m, "unit"), ==, "C");
    PN_CHECK_CMPSTR (pn_message_get_topic (m), ==, "t");
    g_clear_object (&m);

    m = pn_https_tunnel_receiver_parse_body (NULL, "{\"data\":7.5}", NULL);
    PN_CHECK_NEAR (pn_test_num (m, "data"), 7.5, 1e-9);
    g_clear_object (&m);
}

static void
test_body_invalid (void)
{
    const gchar *bad[] = { "", "{", "[1]", "{\"a\":[1}" };
    guint        i;

    for (i = 0; i < G_N_ELEMENTS (bad); i++)
    {
        GError    *error = NULL;
        PnMessage *m = pn_https_tunnel_receiver_parse_body (NULL, bad[i],
                                                            &error);
        PN_CHECK (m == NULL && error != NULL);
        g_clear_object (&m);
        g_clear_error (&error);
    }
}

/* Parse `<before>[[[...]]]}` with @levels arrays, inside the one object that
 * @before opens; TRUE when it was accepted.  *@too_deep tells whether the
 * depth was the reason for a refusal. */
static gboolean
accepts_nested (const gchar *before, guint levels, gboolean *too_deep)
{
    GString   *s     = g_string_new (before);
    GError    *error = NULL;
    PnMessage *m;
    gboolean   ok;
    guint      i;

    for (i = 0; i < levels; i++)
        g_string_append_c (s, '[');
    for (i = 0; i < levels; i++)
        g_string_append_c (s, ']');
    g_string_append_c (s, '}');

    m  = pn_https_tunnel_receiver_parse_body (NULL, s->str, &error);
    ok = m != NULL;
    *too_deep = error != NULL && strstr (error->message, "too deep") != NULL;

    g_clear_object (&m);
    g_clear_error (&error);
    g_string_free (s, TRUE);
    return ok;
}

static void
test_body_depth (void)
{
    gboolean deep;

    /* The object is a level too: 128 in all are allowed. */
    PN_CHECK (accepts_nested ("{\"a\":", 127, &deep));
    PN_CHECK_FALSE (accepts_nested ("{\"a\":", 128, &deep));
    PN_CHECK (deep);
    PN_CHECK_FALSE (accepts_nested ("{\"a\":", 100000, &deep));
    PN_CHECK (deep);

    /* Quotes the parser does not see as the start of a string hide
     * nothing. */
    PN_CHECK_FALSE (accepts_nested ("{/* \" */\"a\":", 100000, &deep));
    PN_CHECK (deep);
    PN_CHECK_FALSE (accepts_nested ("{'\"':", 100000, &deep));
    PN_CHECK (deep);
}

static void
test_body_brackets_in_string (void)
{
    gchar     *many = g_strnfill (1000, '[');
    gchar     *body = g_strdup_printf ("{\"a\":\"\\\"%s\"}", many);
    PnMessage *m    = pn_https_tunnel_receiver_parse_body (NULL, body, NULL);

    /* Brackets in a string are text, also after an escaped quote. */
    PN_CHECK (m != NULL);
    PN_CHECK (pn_test_str (m, "a") != NULL &&
              strlen (pn_test_str (m, "a")) == 1001);

    g_clear_object (&m);
    g_free (body);
    g_free (many);
}

static void
test_body_many_siblings (void)
{
    GString   *s = g_string_new ("{\"a\":[[]");
    PnMessage *m;
    guint      i;

    /* Many arrays next to each other are not deep. */
    for (i = 0; i < 1000; i++)
        g_string_append (s, ",[]");
    g_string_append (s, "]}");
    m = pn_https_tunnel_receiver_parse_body (NULL, s->str, NULL);
    PN_CHECK (m != NULL);

    g_clear_object (&m);
    g_string_free (s, TRUE);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-https-tunnel-receiver");
    pn_test_add ("source_contract",       test_source_contract);
    pn_test_add ("port_schema",           test_port_schema);
    pn_test_add ("auth_profile_default",  test_auth_profile_default);
    pn_test_add ("password_is_secret",    test_password_is_secret);
    pn_test_add ("cert_key_path_props",   test_cert_key_path_props);
    pn_test_add ("login_problem",         test_login_problem);
    pn_test_add ("body_envelope",         test_body_envelope);
    pn_test_add ("body_data_not_object",  test_body_data_not_object);
    pn_test_add ("body_invalid",          test_body_invalid);
    pn_test_add ("body_depth",            test_body_depth);
    pn_test_add ("body_brackets_in_string", test_body_brackets_in_string);
    pn_test_add ("body_many_siblings",    test_body_many_siblings);
    return pn_test_run ();
}
