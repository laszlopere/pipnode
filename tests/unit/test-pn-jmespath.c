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

/* Unit tests for the self-contained JMESPath engine (pn_jmespath_search).
 * Each case evaluates an expression against canned JSON input and
 * compares a canonical serialisation of the result.  A successful
 * "no match" yields a JSON-null node; only genuine parse/eval errors
 * return NULL with a GError set.  Pure: no filesystem/network/GUI. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-jmespath.h"
#include "jmespath-cases.h"

#include <json-glib/json-glib.h>

/* Canonical, compact JSON for a result node.  Scalars are formatted by
 * hand so the helper works regardless of whether the json-glib in use
 * lets the generator serialise a non-container root; arrays and objects
 * go through the generator (compact, since pretty defaults off). */
static gchar *
node_to_json (JsonNode *n)
{
    if (n == NULL || JSON_NODE_HOLDS_NULL (n))
        return g_strdup ("null");

    if (JSON_NODE_HOLDS_VALUE (n))
    {
        GType vt = json_node_get_value_type (n);
        if (vt == G_TYPE_STRING)
            return g_strdup_printf ("\"%s\"", json_node_get_string (n));
        if (vt == G_TYPE_INT64)
            return g_strdup_printf ("%" G_GINT64_FORMAT, json_node_get_int (n));
        if (vt == G_TYPE_DOUBLE)
        {
            gchar buf[G_ASCII_DTOSTR_BUF_SIZE];
            return g_strdup (g_ascii_formatd (buf, sizeof buf, "%g",
                                              json_node_get_double (n)));
        }
        if (vt == G_TYPE_BOOLEAN)
            return g_strdup (json_node_get_boolean (n) ? "true" : "false");
    }

    {
        JsonGenerator *g = json_generator_new ();
        gchar         *s;
        json_generator_set_root (g, n);
        s = json_generator_to_data (g, NULL);
        g_object_unref (g);
        return s != NULL ? s : g_strdup ("");
    }
}

static JsonNode *
parse_input (const gchar *input_json)
{
    JsonParser *p;
    JsonNode   *copy;

    if (input_json == NULL)
        return NULL;

    p = json_parser_new ();
    g_assert (json_parser_load_from_data (p, input_json, -1, NULL));
    copy = json_node_copy (json_parser_get_root (p));
    g_object_unref (p);
    return copy;
}

/* Run @expr against @input_json and return the canonical result string.
 * pn_jmespath_search does not take ownership of the input. */
static gchar *
search_json (const gchar *expr, const gchar *input_json)
{
    JsonNode *input = parse_input (input_json);
    GError   *err   = NULL;
    JsonNode *res   = pn_jmespath_search (expr, input, &err);
    gchar    *out   = (res != NULL) ? node_to_json (res) : g_strdup ("<error>");

    if (res != NULL)
        json_node_unref (res);
    g_clear_error (&err);
    if (input != NULL)
        json_node_unref (input);
    return out;
}

/* Assert @expr over @input evaluates to the canonical string @want. */
static void
check_eq (const gchar *expr, const gchar *input_json, const gchar *want)
{
    gchar *got = search_json (expr, input_json);
    PN_CHECK_CMPSTR (got, ==, want);
    g_free (got);
}

/* Assert @expr is a hard error with the given @code: NULL result with the
 * GError set. */
static void
check_error_code (const gchar *expr, const gchar *input_json, gint code)
{
    JsonNode *input = parse_input (input_json);
    GError   *err   = NULL;
    JsonNode *res   = pn_jmespath_search (expr, input, &err);

    PN_CHECK (res == NULL);
    PN_CHECK (g_error_matches (err, PN_JMESPATH_ERROR, code));

    if (res != NULL)
        json_node_unref (res);
    g_clear_error (&err);
    if (input != NULL)
        json_node_unref (input);
}

/* Assert @expr is a hard error: NULL result with the GError set. */
static void
check_error (const gchar *expr, const gchar *input_json)
{
    JsonNode *input = parse_input (input_json);
    GError   *err   = NULL;
    JsonNode *res   = pn_jmespath_search (expr, input, &err);

    PN_CHECK (res == NULL);
    PN_CHECK (err != NULL);

    if (res != NULL)
        json_node_unref (res);
    g_clear_error (&err);
    if (input != NULL)
        json_node_unref (input);
}

static void
test_paths (void)
{
    check_eq ("a",       "{\"a\":1}",                "1");
    check_eq ("a.b",     "{\"a\":{\"b\":\"hi\"}}",   "\"hi\"");
    check_eq ("a[1]",    "{\"a\":[10,20,30]}",       "20");
    check_eq ("a[-1]",   "{\"a\":[10,20,30]}",       "30");
    check_eq ("a[0:2]",  "{\"a\":[1,2,3,4]}",        "[1,2]");
}

static void
test_projections (void)
{
    check_eq ("a[*].b",  "{\"a\":[{\"b\":1},{\"b\":2}]}", "[1,2]");
    check_eq ("a[]",     "{\"a\":[[1,2],[3]]}",           "[1,2,3]");
    check_eq ("[a, b]",  "{\"a\":1,\"b\":2}",             "[1,2]");
    check_eq ("a[*].b | [0]",
              "{\"a\":[{\"b\":5},{\"b\":6}]}",            "5");
}

static void
test_filter_and_compare (void)
{
    check_eq ("people[?age >= `18`].name",
              "{\"people\":[{\"name\":\"A\",\"age\":20},"
              "{\"name\":\"B\",\"age\":10}]}",
              "[\"A\"]");
    check_eq ("a == `1`", "{\"a\":1}", "true");
    check_eq ("a != `1`", "{\"a\":2}", "true");
}

static void
test_functions (void)
{
    check_eq ("length(a)",    "{\"a\":[1,2,3]}",        "3");
    check_eq ("sort(a)",      "{\"a\":[3,1,2]}",        "[1,2,3]");
    check_eq ("join('-', a)", "{\"a\":[\"x\",\"y\",\"z\"]}", "\"x-y-z\"");
    check_eq ("to_number(a)", "{\"a\":\"42\"}",         "42");
    check_eq ("max_by(a, &age).name",
              "{\"a\":[{\"name\":\"A\",\"age\":5},"
              "{\"name\":\"B\",\"age\":9}]}",
              "\"B\"");
}

static void
test_no_match_is_null (void)
{
    /* No match is a JSON-null result, never an error. */
    check_eq ("z",        "{\"a\":1}",      "null");
    check_eq ("a.b.c",    "{\"a\":{}}",     "null");
    /* Empty / NULL expression yields null too. */
    check_eq ("",         "{\"a\":1}",      "null");
    check_eq (NULL,       "{\"a\":1}",      "null");
}

static void
test_errors (void)
{
    check_error ("a |",          "{\"a\":1}");   /* parse: dangling pipe   */
    check_error ("a b",          "{\"a\":1}");   /* parse: trailing tokens */
    check_error ("length(`5`)",  "{\"a\":1}");   /* type: number to length */
    check_error ("bogus(a)",     "{\"a\":1}");   /* unknown function       */
}

/* The message names the whole character that does not belong there, not its
 * first byte, and is valid UTF-8 even when the expression is not. */
static void
test_error_non_ascii (void)
{
    static const struct
    {
        const gchar *expression;
        const gchar *message;
    } cases[] = {
        { "\xc3\xa9",            "unexpected character '\xc3\xa9'" },
        { "a.b\xc3\xa9",         "unexpected character '\xc3\xa9'" },
        { "a[\xe2\x82\xac]",     "unexpected character '\xe2\x82\xac'" },
        { "\xf0\x9f\x98\x80",    "unexpected character '\xf0\x9f\x98\x80'" },
        { "a#",                  "unexpected character '#'" },
        { "a.\xc3",              "invalid UTF-8 in the expression" },
        { "\xe2\x82.a",          "invalid UTF-8 in the expression" },
        { "\xff",                "invalid UTF-8 in the expression" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        JsonNode *input = parse_input ("{\"a\":1}");
        GError   *err   = NULL;
        JsonNode *res   = pn_jmespath_search (cases[i].expression, input,
                                              &err);

        PN_CHECK (res == NULL);
        PN_CHECK (g_error_matches (err, PN_JMESPATH_ERROR,
                                   PN_JMESPATH_ERROR_PARSE));
        PN_CHECK_CMPSTR (err != NULL ? err->message : NULL, ==,
                         cases[i].message);

        g_clear_error (&err);
        g_clear_pointer (&res, json_node_unref);
        json_node_unref (input);
    }
}

/* A `[]` ends the projections to the left of it and flattens the whole
 * result.  Expected values from the specification and from the reference
 * implementation. */
static void
test_flatten_ends_projection (void)
{
    static const gchar *r =
        "{\"r\":[{\"i\":[1,2]},{\"i\":[3,[4]]},{\"x\":0}],"
        "\"o\":{\"p\":{\"i\":[1]},\"q\":{\"i\":[2]}}}";

    check_eq ("r[].i[]",           r, "[1,2,3,[4]]");
    check_eq ("r[*].i[]",          r, "[1,2,3,[4]]");
    check_eq ("r[*].i[][]",        r, "[1,2,3,4]");
    check_eq ("r[0:2].i[]",        r, "[1,2,3,[4]]");
    check_eq ("r[?i].i[]",         r, "[1,2,3,[4]]");
    check_eq ("o.*.i[]",           r, "[1,2]");
    /* Without the flatten the lists stay apart, and an index is taken
     * from each of them. */
    check_eq ("r[*].i",            r, "[[1,2],[3,[4]]]");
    check_eq ("r[*].i[0]",         r, "[1,3]");
    check_eq ("r[*].i[*]",         r, "[[1,2],[3,[4]]]");
    /* The projection at the start of an expression. */
    check_eq ("[*].i[]",  "[{\"i\":[1]},{\"i\":[2]}]", "[1,2]");
    check_eq ("[].i[]",   "[{\"i\":[1]},{\"i\":[2]}]", "[1,2]");
    check_eq ("*.i[]",    "{\"a\":{\"i\":[1]},\"b\":{\"i\":[2]}}", "[1,2]");
    /* What follows the flatten applies to each element of it. */
    check_eq ("[].i[].n", "[{\"i\":[{\"n\":1}]},{\"i\":[{\"n\":2}]}]",
              "[1,2]");
}

/* `!` binds tighter than a comparison, looser than a path. */
static void
test_not_precedence (void)
{
    check_eq ("!a == b",      "{\"a\":true,\"b\":false}",  "true");
    check_eq ("!a == b",      "{\"a\":1,\"b\":2}",         "false");
    check_eq ("!(a == b)",    "{\"a\":1,\"b\":2}",         "true");
    check_eq ("a == !b",      "{\"a\":true,\"b\":false}",  "true");
    check_eq ("!!a == a",     "{\"a\":true}",              "true");
    check_eq ("!a.b",         "{\"a\":{\"b\":true}}",      "false");
    check_eq ("!a[0]",        "{\"a\":[false]}",           "true");
    check_eq ("!a && b",      "{\"a\":false,\"b\":5}",     "5");
}

/* to_string() keeps every digit of a number, in every locale. */
static void
test_to_string_numbers (void)
{
    check_eq ("to_string(a)", "{\"a\":1234567.891}",   "\"1234567.891\"");
    check_eq ("to_string(a)", "{\"a\":21.3}",          "\"21.3\"");
    check_eq ("to_string(a)", "{\"a\":0.30000000000000004}",
              "\"0.30000000000000004\"");
    check_eq ("to_string(a)", "{\"a\":123456789012}",  "\"123456789012\"");
    check_eq ("to_number(to_string(a)) == a", "{\"a\":0.1234567890123}",
              "true");
}

/* A wrong number of arguments, none included, and an unknown function are
 * errors. */
static void
test_function_call_errors (void)
{
    check_error_code ("length()",     "[1]", PN_JMESPATH_ERROR_ARITY);
    check_error_code ("length(@, @)", "[1]", PN_JMESPATH_ERROR_ARITY);
    check_error_code ("not_null()",   "[1]", PN_JMESPATH_ERROR_ARITY);
    check_error_code ("merge()",      "[1]", PN_JMESPATH_ERROR_ARITY);
    check_error_code ("a.length()",   "{}",  PN_JMESPATH_ERROR_ARITY);
    check_error_code ("bogus()",      "[1]",
                      PN_JMESPATH_ERROR_UNKNOWN_FUNCTION);
    check_error_code ("bogus(@)",     "[1]",
                      PN_JMESPATH_ERROR_UNKNOWN_FUNCTION);
    /* The error of an argument is the error of the call. */
    check_error_code ("length(bogus())", "[1]",
                      PN_JMESPATH_ERROR_UNKNOWN_FUNCTION);
}

/* The slices of Python: a step of any size but 0. */
static void
test_slice_steps (void)
{
    static const gchar *a = "[0,1,2,3,4]";

    check_eq ("[::2]",                     a, "[0,2,4]");
    check_eq ("[::-2]",                    a, "[4,2,0]");
    check_eq ("[1:4:3]",                   a, "[1]");
    check_eq ("[3:0:-3]",                  a, "[3]");
    check_eq ("[::9223372036854775807]",   a, "[0]");
    check_eq ("[2::9223372036854775807]",  a, "[2]");
    check_eq ("[::-9223372036854775807]",  a, "[4]");
    check_eq ("[2::-9223372036854775808]", a, "[2]");
    check_eq ("[-9223372036854775808:9223372036854775807]", a, a);
    check_eq ("[5::9223372036854775807]",  a, "[]");

    check_error_code ("[::0]",      a,    PN_JMESPATH_ERROR_VALUE);
    check_error_code ("a[8:2:0].b", "{}", PN_JMESPATH_ERROR_VALUE);
}

/* @n times @part between @head and @tail.  Free with g_free(). */
static gchar *
repeat (const gchar *head, const gchar *part, guint n, const gchar *tail)
{
    GString *s = g_string_new (head);
    guint    i;

    for (i = 0; i < n; i++)
        g_string_append (s, part);
    g_string_append (s, tail);
    return g_string_free (s, FALSE);
}

/* An expression that is too deep or too long is an error, not a stack
 * overflow, whatever it consists of. */
static void
test_too_deep_or_long (void)
{
    static const struct
    {
        const gchar *head, *part, *tail;
    } cases[] = {
        /* What the parser recurses into. */
        { "",  "(",         "a" },
        { "",  "!",         "a" },
        { "",  "[",         "a" },
        { "",  "{a:",       "a" },
        { "",  "abs(",      "a" },
        { "",  "@.abs(",    "a" },
        { "",  "&",         "a" },
        { "",  "[?",        "a" },
        { "",  "a[?",       "a" },
        { "a", "[*]",       ""  },
        { "a", ".*",        ""  },
        { "a", "[::1]",     ""  },
        { "a", "[?a]",      ""  },
        /* Chains, which make a high tree. */
        { "a", ".a",        ""  },
        { "a", "[0]",       ""  },
        { "a", "[]",        ""  },
        { "a", " | a",      ""  },
        { "a", " || a",     ""  },
        { "a", " && a",     ""  },
        /* The JSON of a literal. */
        { "`", "[",         "`" },
        { "`", "{\"a\":",   "`" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        gchar *expr = repeat (cases[i].head, cases[i].part, 100000,
                              cases[i].tail);
        check_error_code (expr, "{\"a\":[1]}", PN_JMESPATH_ERROR_PARSE);
        g_free (expr);
    }
}

/* Below the limits, long and deep expressions work. */
static void
test_deep_and_long_work (void)
{
    gchar *open  = repeat ("",  "(",      200,  "a");
    gchar *deep  = repeat (open, ")",     200,  "");
    gchar *ors   = repeat ("b", " || b",  2000, " || a");
    gchar *flat  = repeat ("c", "[]",     4900, "");
    gchar *quote = repeat ("`\"", "[",   1000, "\"`");
    gchar *text  = repeat ("\"",  "[",   1000, "\"");

    check_eq (deep,  "{\"a\":7}",         "7");
    check_eq (ors,   "{\"a\":7}",         "7");
    check_eq (flat,  "{\"c\":[[1],2]}",   "[1,2]");
    /* Brackets in a string do not nest. */
    check_eq (quote, "{}",                text);

    g_free (open);
    g_free (deep);
    g_free (ors);
    g_free (flat);
    g_free (quote);
    g_free (text);
}

/* One check for each case of the shared table; its text names the
 * expression, the input, and what came instead of the expected result. */
static void
check_case (const JmespathCase *c)
{
    JsonNode *input = parse_input (c->input);
    GError   *err   = NULL;
    JsonNode *res   = pn_jmespath_search (c->expression, input, &err);
    gchar    *got   = (res != NULL) ? json_to_string (res, FALSE) : NULL;
    gchar    *label;
    gboolean  ok;

    if (c->expected != NULL)
        ok = err == NULL && g_strcmp0 (got, c->expected) == 0;
    else
        ok = res == NULL &&
             g_error_matches (err, PN_JMESPATH_ERROR, c->code);

    label = g_strdup_printf ("%s  on %s: got %s, expected %s",
                             c->expression, c->input,
                             got != NULL ? got :
                             err != NULL ? err->message : "no error set",
                             c->expected != NULL ? c->expected : "an error");
    pn_test_check_ (ok, label, __FILE__, __LINE__);

    g_free (label);
    g_free (got);
    g_clear_error (&err);
    if (res != NULL)
        json_node_unref (res);
    json_node_unref (input);
}

#define TABLE_TEST(name)                                       \
    static void                                                \
    test_table_ ## name (void)                                 \
    {                                                          \
        guint i;                                               \
        for (i = 0; i < G_N_ELEMENTS (jmespath_ ## name ## _cases); i++) \
            check_case (&jmespath_ ## name ## _cases[i]);      \
    }

TABLE_TEST (function)
TABLE_TEST (slice)
TABLE_TEST (precedence)
TABLE_TEST (projection)
TABLE_TEST (parse_error)

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-jmespath");
    pn_test_add ("paths",            test_paths);
    pn_test_add ("projections",      test_projections);
    pn_test_add ("filter_compare",   test_filter_and_compare);
    pn_test_add ("functions",        test_functions);
    pn_test_add ("no_match_is_null", test_no_match_is_null);
    pn_test_add ("errors",           test_errors);
    pn_test_add ("error_non_ascii",  test_error_non_ascii);
    pn_test_add ("flatten_ends_projection", test_flatten_ends_projection);
    pn_test_add ("not_precedence",   test_not_precedence);
    pn_test_add ("to_string_numbers", test_to_string_numbers);
    pn_test_add ("function_call_errors", test_function_call_errors);
    pn_test_add ("slice_steps",      test_slice_steps);
    pn_test_add ("too_deep_or_long", test_too_deep_or_long);
    pn_test_add ("deep_and_long_work", test_deep_and_long_work);
    pn_test_add ("table_functions",    test_table_function);
    pn_test_add ("table_slices",       test_table_slice);
    pn_test_add ("table_precedence",   test_table_precedence);
    pn_test_add ("table_projections",  test_table_projection);
    pn_test_add ("table_parse_errors", test_table_parse_error);
    return pn_test_run ();
}
