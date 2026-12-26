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

/* Unit tests for PnQuery: run a JMESPath expression against (part of)
 * the incoming message and store the result.  A non-empty result-field
 * writes that one member; an empty result-field replaces the whole data
 * bag (scalars wrapped under "value").  A result that is or contains the
 * data bag must be a copy: a bag inside itself has no end. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-query.h"
#include "jmespath-cases.h"

static PnNode *
make_node (const gchar *expression,
           const gchar *result_field,
           const gchar *source_field,
           guint       *out_emits)
{
    PnNode *node = g_object_new (PN_TYPE_QUERY,
                                 "expression",   expression,
                                 "result-field", result_field,
                                 "source-field", source_field,
                                 NULL);

    *out_emits = 0;
    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), out_emits);
    return node;
}

static void
test_extracts_into_named_field (void)
{
    guint      emits;
    /* Whole-message root (source-field empty) -> data.value -> answer. */
    PnNode    *node = make_node ("data.value", "answer", "", &emits);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", 99.0);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (emits, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (msg, "answer"), 99.0, 1e-9);
    PN_CHECK_FALSE  (pn_test_has (msg, "error"));
    /* The named-field form leaves the original members in place. */
    PN_CHECK_NEAR   (pn_test_num (msg, "value"), 99.0, 1e-9);

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_empty_result_field_replaces_bag (void)
{
    guint      emits;
    /* Empty result-field replaces the bag; a scalar result is wrapped
     * under "value". */
    PnNode    *node = make_node ("data.value", "", "", &emits);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", 99.0);
    pn_message_set_string (msg, "extra", "gone");
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (emits, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (msg, "value"), 99.0, 1e-9);
    PN_CHECK_FALSE  (pn_test_has (msg, "extra"));

    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_source_field_scopes_input (void)
{
    guint      emits;
    /* Run the query against the data bag directly: "value" resolves to
     * data.value, stored back as data.doubled. */
    PnNode    *node = make_node ("value", "doubled", "data", &emits);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", 7.0);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (emits, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (msg, "doubled"), 7.0, 1e-9);
    PN_CHECK_NEAR   (pn_test_num (msg, "value"),   7.0, 1e-9);

    g_object_unref (msg);
    g_object_unref (node);
}

/* Runs @expression on a message with the data
 *   { "value": 7, "list": [1, 2], "sub": { "k": "v" } }
 * and returns the data bag after it as JSON text,.  Free
 * with g_free(). */
static gchar *
query_data (const gchar *expression,
            const gchar *result_field,
            const gchar *source_field)
{
    guint      emits;
    PnNode    *node = make_node (expression, result_field, source_field,
                                 &emits);
    GError    *error = NULL;
    PnMessage *msg   = pn_message_deserialize (
            "{\"value\":7,\"list\":[1,2],\"sub\":{\"k\":\"v\"}}", &error);
    JsonNode  *bag;
    gchar     *text;

    g_assert_no_error (error);
    /* Make the envelope the same in every run. */
    pn_message_set_topic   (msg, "t");
    pn_message_set_id      (msg, "i");
    pn_message_set_created (msg, "c");

    pn_node_receive_message (node, msg);
    PN_CHECK_CMPINT (emits, ==, 1);

    bag = json_node_new (JSON_NODE_OBJECT);
    json_node_set_object (bag, pn_message_get_data (msg));
    text = json_to_string (bag, FALSE);

    json_node_unref (bag);
    g_object_unref (msg);
    g_object_unref (node);
    return text;
}

#define BAG "\"value\":7,\"list\":[1,2],\"sub\":{\"k\":\"v\"}"
#define ENVELOPE "\"topic\":\"t\",\"id\":\"i\",\"created\":\"c\""

/* The whole bag, alone or inside something, stored in a member of it. */
static void
test_bag_into_member (void)
{
    static const struct
    {
        const gchar *expression;
        const gchar *source;
        const gchar *expected;
    } cases[] = {
        { "data",        "",     "{" BAG ",\"result\":{" BAG "}}" },
        { "@",           "data", "{" BAG ",\"result\":{" BAG "}}" },
        { "@",           "",
          "{" BAG ",\"result\":{" ENVELOPE ",\"data\":{" BAG "}}}" },
        { "[data]",      "",     "{" BAG ",\"result\":[{" BAG "}]}" },
        { "{a: data}",   "",     "{" BAG ",\"result\":{\"a\":{" BAG "}}}" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        gchar *text = query_data (cases[i].expression, "result",
                                  cases[i].source);
        PN_CHECK_CMPSTR (text, ==, cases[i].expected);
        g_free (text);
    }
}

/* The whole bag as the new bag: nothing is lost.  "" and "data" mean the
 * same result field. */
static void
test_bag_replaces_itself (void)
{
    static const struct
    {
        const gchar *expression;
        const gchar *source;
        const gchar *expected;
    } cases[] = {
        { "data",      "",     "{" BAG "}" },
        { "@",         "data", "{" BAG "}" },
        { "@",         "",     "{" ENVELOPE ",\"data\":{" BAG "}}" },
        { "[data]",    "",     "{\"value\":[{" BAG "}]}" },
        { "data.sub",  "",     "{\"k\":\"v\"}" },
        { "data.list", "",     "{\"value\":[1,2]}" },
    };
    static const gchar *fields[] = { "", "data" };
    guint i, f;

    for (f = 0; f < G_N_ELEMENTS (fields); f++)
        for (i = 0; i < G_N_ELEMENTS (cases); i++)
        {
            gchar *text = query_data (cases[i].expression, fields[f],
                                      cases[i].source);
            PN_CHECK_CMPSTR (text, ==, cases[i].expected);
            g_free (text);
        }
}

/* A result taken out of the bag is independent of the member it came
 * from: a later change of one does not show in the other. */
static void
test_result_is_independent (void)
{
    guint       emits;
    PnNode     *node = make_node ("data.sub", "result", "", &emits);
    PnMessage  *msg  = pn_message_deserialize (
            "{\"sub\":{\"k\":\"v\"}}", NULL);
    JsonObject *bag  = pn_message_get_data (msg);

    pn_node_receive_message (node, msg);
    PN_CHECK_CMPINT (emits, ==, 1);

    json_object_set_string_member (
            json_object_get_object_member (bag, "sub"), "k", "changed");
    PN_CHECK_CMPSTR (json_object_get_string_member (
                         json_object_get_object_member (bag, "result"), "k"),
                     ==, "v");

    g_object_unref (msg);
    g_object_unref (node);
}

/* Sends the case @c through a node with @result_field, then serialises the
 * message and compares the data bag read back from the text. */
static void
check_case (const JmespathCase *c, const gchar *result_field)
{
    gboolean     replace = *result_field == '\0';
    guint        emits;
    PnNode      *node = make_node (c->expression, result_field, "data/in",
                                   &emits);
    gchar       *json = g_strdup_printf ("{\"in\":%s}", c->input);
    PnMessage   *msg  = pn_message_deserialize (json, NULL);
    JsonParser  *parser = json_parser_new ();
    JsonObject  *bag  = NULL;
    const gchar *want = c->expected != NULL ? c->expected : "null";
    const gchar *error = NULL;
    gchar       *text, *expected, *label;
    gchar       *got  = NULL;
    gboolean     ok;

    g_assert_nonnull (msg);
    pn_node_receive_message (node, msg);
    text = pn_message_serialize (msg, TRUE);

    if (text != NULL && json_parser_load_from_data (parser, text, -1, NULL))
        bag = json_object_get_object_member (
                json_node_get_object (json_parser_get_root (parser)), "data");

    if (bag != NULL)
    {
        JsonNode *n = json_node_new (JSON_NODE_OBJECT);

        /* The text of the error is not compared, only that there is one. */
        if (json_object_has_member (bag, "error"))
        {
            error = json_object_get_string_member (bag, "error");
            error = g_intern_string (error);
            json_object_remove_member (bag, "error");
        }
        json_node_set_object (n, bag);
        got = json_to_string (n, FALSE);
        json_node_unref (n);
    }

    /* An object replaces the bag, anything else goes under "value". */
    if (!replace)
        expected = g_strdup_printf ("{\"in\":%s,\"%s\":%s}",
                                    c->input, result_field, want);
    else if (*want == '{')
        expected = g_strdup (want);
    else
        expected = g_strdup_printf ("{\"value\":%s}", want);

    ok = emits == 1 && g_strcmp0 (got, expected) == 0 &&
         (c->expected != NULL ? error == NULL
                              : error != NULL && *error != '\0');
    label = g_strdup_printf ("%s  into \"%s\": got %s, error %s, expected %s",
                             c->expression, result_field,
                             got != NULL ? got : "no JSON",
                             error != NULL ? error : "none", expected);
    pn_test_check_ (ok, label, __FILE__, __LINE__);

    g_free (label);
    g_free (expected);
    g_free (got);
    g_free (text);
    g_free (json);
    g_object_unref (parser);
    g_object_unref (msg);
    g_object_unref (node);
}

static void
check_all_cases (const gchar *result_field)
{
    guint g, i;

    for (g = 0; g < G_N_ELEMENTS (jmespath_case_groups); g++)
        for (i = 0; i < jmespath_case_groups[g].n_cases; i++)
            check_case (&jmespath_case_groups[g].cases[i], result_field);
}

static void
test_table_into_member (void)
{
    check_all_cases ("result");
}

static void
test_table_replaces_bag (void)
{
    check_all_cases ("");
}

/* A letter that no expression can have, as in an accented name: data.error
 * shows it whole, so the message stays valid UTF-8. */
static void
test_error_shows_whole_letter (void)
{
    guint        emits;
    PnNode      *node = make_node ("data.\xc3\xa9", "answer", "", &emits);
    PnMessage   *msg  = pn_message_new (NULL, NULL);
    const gchar *why;

    pn_message_set_double (msg, "value", 7.0);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (emits, ==, 1);
    why = pn_test_str (msg, "error");
    PN_CHECK (why != NULL && g_utf8_validate (why, -1, NULL));
    PN_CHECK (why != NULL && strstr (why, "'\xc3\xa9'") != NULL);

    g_object_unref (msg);
    g_object_unref (node);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-query");
    pn_test_add ("extracts_into_field",   test_extracts_into_named_field);
    pn_test_add ("empty_field_replaces",  test_empty_result_field_replaces_bag);
    pn_test_add ("source_field_scopes",   test_source_field_scopes_input);
    pn_test_add ("bag_into_member",       test_bag_into_member);
    pn_test_add ("bag_replaces_itself",   test_bag_replaces_itself);
    pn_test_add ("result_is_independent", test_result_is_independent);
    pn_test_add ("table_into_member",     test_table_into_member);
    pn_test_add ("table_replaces_bag",    test_table_replaces_bag);
    pn_test_add ("error_shows_whole_letter", test_error_shows_whole_letter);
    return pn_test_run ();
}
