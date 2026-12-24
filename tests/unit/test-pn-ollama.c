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

/* Unit tests for PnOllama.  receive() POSTs to a local Ollama server,
 * but only once a model is configured; with no model it returns before
 * touching the network, which is the only receive path these headless
 * tests drive.  What is covered: the property defaults (empty hostname,
 * port 11434, empty model, "5m" keep-alive) and round-trips; that the
 * empty hostname is the intended default and is NOT coerced to a
 * literal at the property layer (the loopback fallback lives in the
 * internal URL builder); the model-governs-only has-error gating; the
 * filter contract (one input, one output); that a message received
 * with no model set emits nothing and makes no request; the request
 * body; and the parsing of the /api/generate and /api/tags replies,
 * including malformed ones.  The builder and the parsers are static, so
 * both halves of the plugin are included; no widget is created. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"

/* Both translation units, static helpers and all. */
#include "pn-ollama.c"
#include "pn-ollama-gui.c"

/* Warnings and criticals logged since the last reset: a malformed reply
 * must end in an error, not in a failed GLib or json-glib assertion. */
static guint n_complaints;

static void
count_complaints (const gchar    *domain,
                  GLogLevelFlags  level,
                  const gchar    *message,
                  gpointer        user_data)
{
    (void) user_data;

    if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING))
        n_complaints++;
    g_log_default_handler (domain, level, message, NULL);
}

static void
test_property_defaults (void)
{
    PnOllama *o        = pn_ollama_new ();
    gchar    *hostname = NULL;
    gint      port     = 0;
    gchar    *model    = NULL;
    gchar    *keep     = NULL;
    gchar    *prefix   = NULL;
    gchar    *suffix   = NULL;

    g_object_get (o,
                  "hostname",   &hostname,
                  "port",       &port,
                  "model",      &model,
                  "keep-alive", &keep,
                  "prefix",     &prefix,
                  "suffix",     &suffix,
                  NULL);

    /* Empty hostname is the documented default -- it resolves to the
     * loopback only deep inside the URL builder, never at this layer. */
    PN_CHECK (hostname == NULL || *hostname == '\0');
    PN_CHECK_CMPSTR (hostname, !=, "localhost");
    PN_CHECK_CMPINT (port, ==, 11434);
    PN_CHECK (model == NULL || *model == '\0');
    PN_CHECK_CMPSTR (keep, ==, "5m");
    PN_CHECK (prefix == NULL || *prefix == '\0');
    PN_CHECK (suffix == NULL || *suffix == '\0');

    g_free (hostname);
    g_free (model);
    g_free (keep);
    g_free (prefix);
    g_free (suffix);
    g_object_unref (o);
}

static void
test_string_round_trips (void)
{
    PnOllama *o   = pn_ollama_new ();
    gchar    *got = NULL;

    g_object_set (o, "hostname", "gpu.lan", NULL);
    g_object_get (o, "hostname", &got, NULL);
    PN_CHECK_CMPSTR (got, ==, "gpu.lan");
    g_clear_pointer (&got, g_free);

    g_object_set (o, "model", "llama3.2:latest", NULL);
    g_object_get (o, "model", &got, NULL);
    PN_CHECK_CMPSTR (got, ==, "llama3.2:latest");
    g_clear_pointer (&got, g_free);

    g_object_set (o, "keep-alive", "1h", NULL);
    g_object_get (o, "keep-alive", &got, NULL);
    PN_CHECK_CMPSTR (got, ==, "1h");
    g_clear_pointer (&got, g_free);

    g_object_set (o, "prefix", "You are terse.\n", NULL);
    g_object_get (o, "prefix", &got, NULL);
    PN_CHECK_CMPSTR (got, ==, "You are terse.\n");
    g_clear_pointer (&got, g_free);

    g_object_set (o, "suffix", "\nAnswer:", NULL);
    g_object_get (o, "suffix", &got, NULL);
    PN_CHECK_CMPSTR (got, ==, "\nAnswer:");
    g_clear_pointer (&got, g_free);

    g_object_unref (o);
}

static void
test_port_round_trip (void)
{
    PnOllama *o    = pn_ollama_new ();
    gint      port = 0;

    g_object_set (o, "port", 11500, NULL);
    g_object_get (o, "port", &port, NULL);
    PN_CHECK_CMPINT (port, ==, 11500);

    g_object_unref (o);
}

static void
test_model_gates_error (void)
{
    PnOllama *o    = pn_ollama_new ();
    PnNode   *node = PN_NODE (o);

    /* Only the model is mandatory; an empty hostname is fine.  A fresh
     * node has no model and is therefore in the error state. */
    PN_CHECK (pn_node_get_has_error (node));

    /* An empty hostname must not flip the configured state on its own. */
    g_object_set (o, "hostname", "", NULL);
    PN_CHECK (pn_node_get_has_error (node));

    g_object_set (o, "model", "llama3.2:latest", NULL);
    PN_CHECK_FALSE (pn_node_get_has_error (node));

    g_object_set (o, "model", "", NULL);
    PN_CHECK (pn_node_get_has_error (node));

    g_object_unref (o);
}

static void
test_is_filter (void)
{
    PnOllama *o    = pn_ollama_new ();
    PnNode   *node = PN_NODE (o);

    PN_CHECK (pn_node_get_has_input  (node));
    PN_CHECK (pn_node_get_has_output (node));

    g_object_unref (o);
}

static void
test_no_model_no_emit (void)
{
    PnOllama  *o     = pn_ollama_new ();
    PnMessage *msg   = pn_message_new (NULL, NULL);
    guint      emits = 0;

    g_signal_connect (o, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);

    /* With no model set, receive() returns before building any request:
     * a message in (even one carrying data.output) produces nothing
     * downstream and makes no HTTP call. */
    pn_message_set_string (msg, "output", "hello there");
    pn_node_receive_message (PN_NODE (o), msg);
    pn_node_receive_message (PN_NODE (o), msg);

    PN_CHECK_CMPINT (emits, ==, 0);

    g_object_unref (msg);
    g_object_unref (o);
}

/* Parse @body (NULL for an empty reply) and check the text, or with
 * @expected NULL that there is none but a reason containing @reason. */
static void
check_generate_reply (const gchar *body,
                      const gchar *expected,
                      const gchar *reason)
{
    gchar *error = NULL;
    gchar *text;

    n_complaints = 0;
    text = parse_generate_reply (body, body != NULL ? strlen (body) : 0,
                                 &error);

    PN_CHECK_CMPSTR (text, ==, expected);
    if (expected != NULL)
        PN_CHECK (error == NULL);
    else
        PN_CHECK (error != NULL && strstr (error, reason) != NULL);
    PN_CHECK_CMPINT (n_complaints, ==, 0);

    g_free (text);
    g_free (error);
}

static void
test_generate_reply (void)
{
    check_generate_reply (
            "{\"model\":\"llama3.2:latest\","
            "\"created_at\":\"2026-01-01T00:00:00Z\","
            "\"response\":\"Hi \\\"you\\\"\\n\\u00e1\","
            "\"done\":true,\"context\":[1,2,3],\"eval_count\":7}",
            "Hi \"you\"\n\xc3\xa1", NULL);

    /* No text is an empty reply: a request that only loads the model is
     * answered like this. */
    check_generate_reply ("{\"response\":\"\",\"done\":true}", "", NULL);
    check_generate_reply ("{\"response\":null}", "", NULL);
    check_generate_reply ("{\"done\":true}", "", NULL);
}

static void
test_generate_reply_error (void)
{
    check_generate_reply ("{\"error\":\"model 'x' not found\"}",
                          NULL, "model 'x' not found");

    /* An error wins over a text next to it. */
    check_generate_reply ("{\"response\":\"a\",\"error\":\"b\"}",
                          NULL, "b");

    /* Errors that are not a string are shown as they came. */
    check_generate_reply ("{\"error\":{\"message\":\"no route\"}}",
                          NULL, "no route");
    check_generate_reply ("{\"error\":503}", NULL, "503");
}

static void
test_generate_reply_malformed (void)
{
    static const gchar reply[] = "{\"response\":\"hello\",\"done\":true}";
    gsize              i;

    check_generate_reply (NULL,  NULL, "not an object");
    check_generate_reply ("",    NULL, "not an object");
    check_generate_reply (" \n", NULL, "not an object");
    check_generate_reply ("[1]", NULL, "not an object");
    check_generate_reply ("\"response\"", NULL, "not an object");
    check_generate_reply ("<html>502 Bad Gateway</html>", NULL, "");

    check_generate_reply ("{\"response\":5}",       NULL, "not a string");
    check_generate_reply ("{\"response\":[\"a\"]}", NULL, "not a string");
    check_generate_reply ("{\"response\":{}}",      NULL, "not a string");

    /* A reply cut off at any byte is an error, never a shorter text. */
    for (i = 1; i < sizeof reply - 1; i++)
    {
        gchar *cut = g_strndup (reply, i);

        check_generate_reply (cut, NULL, "");
        g_free (cut);
    }
}

static void
test_generate_body (void)
{
    PnOllama   *o      = pn_ollama_new ();
    JsonParser *parser = json_parser_new ();
    JsonObject *root;
    gchar      *body;
    gsize       len    = 0;

    g_object_set (o, "model", "llama3.2:latest", "keep-alive", "1h", NULL);
    body = build_generate_body (o, "say \"hi\"\n", &len);
    PN_CHECK_CMPINT (len, ==, strlen (body));
    PN_CHECK (json_parser_load_from_data (parser, body, (gssize) len, NULL));
    root = json_node_get_object (json_parser_get_root (parser));
    PN_CHECK_CMPSTR (json_object_get_string_member (root, "model"),
                     ==, "llama3.2:latest");
    PN_CHECK_CMPSTR (json_object_get_string_member (root, "prompt"),
                     ==, "say \"hi\"\n");
    PN_CHECK_CMPSTR (json_object_get_string_member (root, "keep_alive"),
                     ==, "1h");
    /* The reply parser expects one object, so never a stream. */
    PN_CHECK (json_object_has_member (root, "stream"));
    PN_CHECK_FALSE (json_object_get_boolean_member (root, "stream"));
    g_free (body);

    /* An empty keep-alive leaves the choice to the server. */
    g_object_set (o, "keep-alive", "", NULL);
    body = build_generate_body (o, "x", &len);
    PN_CHECK (json_parser_load_from_data (parser, body, (gssize) len, NULL));
    root = json_node_get_object (json_parser_get_root (parser));
    PN_CHECK_FALSE (json_object_has_member (root, "keep_alive"));
    g_free (body);

    g_object_unref (parser);
    g_object_unref (o);
}

/* Parse @body as a /api/tags reply; @expected is the names joined with
 * "|". */
static void
check_model_list (const gchar *body, const gchar *expected)
{
    GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
    gchar     *joined;

    n_complaints = 0;
    parse_model_list (body, body != NULL ? strlen (body) : 0, names);
    PN_CHECK_CMPINT (n_complaints, ==, 0);

    g_ptr_array_add (names, NULL);
    joined = g_strjoinv ("|", (gchar **) names->pdata);
    PN_CHECK_CMPSTR (joined, ==, expected);

    g_free (joined);
    g_ptr_array_unref (names);
}

static void
test_model_list (void)
{
    check_model_list ("{\"models\":["
                      "{\"name\":\"mistral:7b\",\"size\":4,"
                      "\"details\":{\"family\":\"llama\"}},"
                      "{\"name\":\"llama3.2:latest\"}]}",
                      "mistral:7b|llama3.2:latest");
    check_model_list ("{\"models\":[]}", "");

    /* Entries without a usable name do not hide the others. */
    check_model_list ("{\"models\":[null,5,\"a\",[],{},"
                      "{\"name\":null},{\"name\":7},{\"name\":{}},"
                      "{\"name\":\"\"},{\"name\":\"ok\"}]}", "ok");
}

static void
test_model_list_malformed (void)
{
    check_model_list (NULL, "");
    check_model_list ("", "");
    check_model_list ("[]", "");
    check_model_list ("null", "");
    check_model_list ("{}", "");
    check_model_list ("{\"models\":null}", "");
    check_model_list ("{\"models\":{\"name\":\"a\"}}", "");
    check_model_list ("{\"models\":\"a\"}", "");
    check_model_list ("{\"models\":[{\"name\":\"a\"}", "");
    check_model_list ("<html></html>", "");
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-ollama");
    g_log_set_default_handler (count_complaints, NULL);
    pn_test_add ("property_defaults",   test_property_defaults);
    pn_test_add ("string_round_trips",  test_string_round_trips);
    pn_test_add ("port_round_trip",     test_port_round_trip);
    pn_test_add ("model_gates_error",   test_model_gates_error);
    pn_test_add ("is_filter",           test_is_filter);
    pn_test_add ("no_model_no_emit",    test_no_model_no_emit);
    pn_test_add ("generate_body",       test_generate_body);
    pn_test_add ("generate_reply",      test_generate_reply);
    pn_test_add ("generate_reply_error", test_generate_reply_error);
    pn_test_add ("generate_reply_malformed", test_generate_reply_malformed);
    pn_test_add ("model_list",          test_model_list);
    pn_test_add ("model_list_malformed", test_model_list_malformed);
    return pn_test_run ();
}
