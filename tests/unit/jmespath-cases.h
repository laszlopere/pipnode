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

/* JMESPath expressions with an input and the result expected, both as JSON
 * text.  Shared by the test of the engine, which evaluates each one, and by
 * the test of the JMESPath node, which sends each one through a message.
 *
 * The expected values follow the specification (https://jmespath.org) and
 * its reference implementation in Python.  An expression reference given to
 * type() or not_null() is the exception: a type error by the specification,
 * accepted by that implementation. */

#ifndef JMESPATH_CASES_H
#define JMESPATH_CASES_H

#include "pn-jmespath.h"

typedef struct
{
    const gchar *expression;
    const gchar *input;
    const gchar *expected;   /* NULL: the expression is an error */
    gint         code;       /* the PnJmespathError, if it is one */
} JmespathCase;

#define FAILS(code) NULL, PN_JMESPATH_ERROR_ ## code

/* ---- inputs used by several cases ---- */

#define DIGITS "[0,1,2,3,4,5,6,7,8,9]"

#define PEOPLE \
    "{\"p\":[{\"n\":\"Bo\",\"a\":30,\"t\":[\"x\",\"y\"]}," \
            "{\"n\":\"Al\",\"a\":20,\"t\":[]}," \
            "{\"n\":\"Cy\",\"a\":40}," \
            "{\"n\":\"Di\",\"a\":30,\"t\":[\"z\"]}]}"

#define TREE \
    "{\"r\":{\"u\":{\"v\":1,\"w\":[1,2]},\"x\":{\"v\":2},\"y\":3}}"

/* Every type of JSON value. */
#define TYPES \
    "{\"s\":\"text\",\"i\":5,\"d\":2.5,\"t\":true,\"f\":false," \
    "\"n\":null,\"l\":[1],\"o\":{\"k\":1},\"es\":\"\",\"el\":[]," \
    "\"eo\":{},\"z\":0}"

static const JmespathCase jmespath_function_cases[] = {
    /* abs */
    { "abs(a)",                "{\"a\":-5}",            "5", 0 },
    { "abs(a)",                "{\"a\":5}",             "5", 0 },
    { "abs(a)",                "{\"a\":-2.5}",          "2.5", 0 },
    { "abs(s)",                TYPES,                   FAILS (TYPE) },
    { "abs(missing)",          TYPES,                   FAILS (TYPE) },
    { "abs(i, i)",             TYPES,                   FAILS (ARITY) },
    { "abs(&i)",               TYPES,                   FAILS (TYPE) },

    /* avg */
    { "avg(@)",                "[1,2,3]",               "2", 0 },
    { "avg(@)",                "[1,2]",                 "1.5", 0 },
    { "avg(@)",                "[]",                    "null", 0 },
    { "avg(@)",                "[1,\"2\"]",             FAILS (TYPE) },
    { "avg(i)",                TYPES,                   FAILS (TYPE) },
    { "avg()",                 "[1]",                   FAILS (ARITY) },

    /* ceil */
    { "ceil(a)",               "{\"a\":1.2}",           "2", 0 },
    { "ceil(a)",               "{\"a\":-1.8}",          "-1", 0 },
    { "ceil(a)",               "{\"a\":4}",             "4", 0 },
    { "ceil(s)",               TYPES,                   FAILS (TYPE) },
    { "ceil()",                TYPES,                   FAILS (ARITY) },

    /* contains */
    { "contains(s, 'ex')",     TYPES,                   "true", 0 },
    { "contains(s, 'xe')",     TYPES,                   "false", 0 },
    { "contains(@, `2`)",      "[1,2]",                 "true", 0 },
    { "contains(@, `3`)",      "[1,2]",                 "false", 0 },
    { "contains(@, '2')",      "[1,2]",                 "false", 0 },
    { "contains(@, `[2]`)",    "[1,[2]]",               "true", 0 },
    { "contains(@, `{\"a\":1}`)", "[{\"a\":1}]",        "true", 0 },
    { "contains(o, 'k')",      TYPES,                   FAILS (TYPE) },
    { "contains(i, `5`)",      TYPES,                   FAILS (TYPE) },
    { "contains(s)",           TYPES,                   FAILS (ARITY) },

    /* ends_with */
    { "ends_with(s, 'xt')",    TYPES,                   "true", 0 },
    { "ends_with(s, 'te')",    TYPES,                   "false", 0 },
    { "ends_with(s, '')",      TYPES,                   "true", 0 },
    { "ends_with(s, i)",       TYPES,                   FAILS (TYPE) },
    { "ends_with(l, 'x')",     TYPES,                   FAILS (TYPE) },
    { "ends_with(s)",          TYPES,                   FAILS (ARITY) },

    /* floor */
    { "floor(a)",              "{\"a\":1.8}",           "1", 0 },
    { "floor(a)",              "{\"a\":-1.2}",          "-2", 0 },
    { "floor(a)",              "{\"a\":4}",             "4", 0 },
    { "floor(s)",              TYPES,                   FAILS (TYPE) },
    { "floor(i, i)",           TYPES,                   FAILS (ARITY) },

    /* join */
    { "join(', ', @)",         "[\"a\",\"b\",\"c\"]",   "\"a, b, c\"", 0 },
    { "join('', @)",           "[\"a\",\"b\"]",         "\"ab\"", 0 },
    { "join('-', @)",          "[\"a\"]",               "\"a\"", 0 },
    { "join('-', @)",          "[]",                    "\"\"", 0 },
    { "join('-', @)",          "[\"a\",1]",             FAILS (TYPE) },
    { "join(`1`, @)",          "[\"a\"]",               FAILS (TYPE) },
    { "join('-', s)",          TYPES,                   FAILS (TYPE) },
    { "join(@)",               "[\"a\"]",               FAILS (ARITY) },

    /* keys */
    { "sort(keys(@))",         "{\"b\":1,\"a\":2}",     "[\"a\",\"b\"]", 0 },
    { "keys(eo)",              TYPES,                   "[]", 0 },
    { "keys(l)",               TYPES,                   FAILS (TYPE) },
    { "keys(n)",               TYPES,                   FAILS (TYPE) },
    { "keys()",                TYPES,                   FAILS (ARITY) },

    /* length: characters of a string, not bytes */
    { "length(s)",             TYPES,                   "4", 0 },
    { "length(@)",             "\"\303\241rv\303\255z\"", "5", 0 },
    { "length(@)",             "[1,null,3]",            "3", 0 },
    { "length(@)",             "{\"a\":1,\"b\":2}",     "2", 0 },
    { "length(el)",            TYPES,                   "0", 0 },
    { "length(es)",            TYPES,                   "0", 0 },
    { "length(i)",             TYPES,                   FAILS (TYPE) },
    { "length(t)",             TYPES,                   FAILS (TYPE) },
    { "length(l, l)",          TYPES,                   FAILS (ARITY) },

    /* map: keeps the nulls, unlike a projection */
    { "map(&a, @)",            "[{\"a\":1},{\"b\":2},{\"a\":3}]",
                                                        "[1,null,3]", 0 },
    { "map(&[], @)",           "[[1,[2]],[[3]]]",       "[[1,2],[3]]", 0 },
    { "map(&a, @)",            "[]",                    "[]", 0 },
    { "map(&a, @)",            "{\"a\":1}",             FAILS (TYPE) },
    { "map(@, @)",             "[1]",                   FAILS (TYPE) },
    { "map(&abs(@), @)",       "[1,\"x\"]",             FAILS (TYPE) },
    { "map(&a)",               "[1]",                   FAILS (ARITY) },

    /* max */
    { "max(@)",                "[3,-1,7.5,2]",          "7.5", 0 },
    { "max(@)",                "[-3,-1,-2]",            "-1", 0 },
    { "max(@)",                "[\"b\",\"c\",\"a\"]",   "\"c\"", 0 },
    { "max(@)",                "[]",                    "null", 0 },
    { "max(@)",                "[1,\"a\"]",             FAILS (TYPE) },
    { "max(@)",                "[\"a\",1]",             FAILS (TYPE) },
    { "max(i)",                TYPES,                   FAILS (TYPE) },
    { "max(l, l)",             TYPES,                   FAILS (ARITY) },

    /* max_by: the first one of equal keys */
    { "max_by(p, &a).n",       PEOPLE,                  "\"Cy\"", 0 },
    { "max_by(p, &n).n",       PEOPLE,                  "\"Di\"", 0 },
    { "max_by(@, &k).i",       "[{\"k\":1,\"i\":1},{\"k\":2,\"i\":2},"
                               "{\"k\":2,\"i\":3}]",    "2", 0 },
    { "max_by(@, &k)",         "[]",                    "null", 0 },
    { "max_by(p, &t)",         PEOPLE,                  FAILS (TYPE) },
    { "max_by(@, &k)",         "[{\"k\":1},{\"k\":\"a\"}]", FAILS (TYPE) },
    { "max_by(p, a)",          PEOPLE,                  FAILS (TYPE) },
    { "max_by(p)",             PEOPLE,                  FAILS (ARITY) },

    /* merge: the last one wins, and only at the top level */
    { "merge(a, b)",           "{\"a\":{\"x\":1,\"y\":2},"
                               "\"b\":{\"y\":3,\"z\":4}}",
                               "{\"x\":1,\"y\":3,\"z\":4}", 0 },
    { "merge(a, b, `{\"x\":9}`)", "{\"a\":{\"x\":1},\"b\":{\"x\":2}}",
                                                        "{\"x\":9}", 0 },
    { "merge(a, b)",           "{\"a\":{\"x\":{\"p\":1}},"
                               "\"b\":{\"x\":{\"q\":2}}}",
                                                    "{\"x\":{\"q\":2}}", 0 },
    { "merge(o)",              TYPES,                   "{\"k\":1}", 0 },
    { "merge(o, l)",           TYPES,                   FAILS (TYPE) },
    { "merge(o, n)",           TYPES,                   FAILS (TYPE) },
    { "merge()",               TYPES,                   FAILS (ARITY) },

    /* min */
    { "min(@)",                "[3,-1.5,7,2]",          "-1.5", 0 },
    { "min(@)",                "[\"b\",\"c\",\"a\"]",   "\"a\"", 0 },
    { "min(@)",                "[]",                    "null", 0 },
    { "min(@)",                "[1,\"a\"]",             FAILS (TYPE) },
    { "min(@)",                "[\"a\",1]",             FAILS (TYPE) },
    { "min(s)",                TYPES,                   FAILS (TYPE) },
    { "min()",                 TYPES,                   FAILS (ARITY) },

    /* min_by: the first one of equal keys */
    { "min_by(p, &a).n",       PEOPLE,                  "\"Al\"", 0 },
    { "min_by(p, &n).n",       PEOPLE,                  "\"Al\"", 0 },
    { "min_by(@, &k).i",       "[{\"k\":3,\"i\":1},{\"k\":2,\"i\":2},"
                               "{\"k\":2,\"i\":3}]",    "2", 0 },
    { "min_by(@, &k)",         "[]",                    "null", 0 },
    { "min_by(p, &t)",         PEOPLE,                  FAILS (TYPE) },
    { "min_by(p, a)",          PEOPLE,                  FAILS (TYPE) },
    { "min_by(p)",             PEOPLE,                  FAILS (ARITY) },

    /* not_null: false and empty values are not null */
    { "not_null(n, missing, i, s)", TYPES,              "5", 0 },
    { "not_null(n, f, i)",     TYPES,                   "false", 0 },
    { "not_null(es, i)",       TYPES,                   "\"\"", 0 },
    { "not_null(n, missing)",  TYPES,                   "null", 0 },
    { "not_null(n, &i)",       TYPES,                   FAILS (TYPE) },
    { "not_null()",            TYPES,                   FAILS (ARITY) },

    /* reverse: characters of a string, not bytes */
    { "reverse(@)",            "[1,\"a\",null]",        "[null,\"a\",1]", 0 },
    { "reverse(@)",            "[]",                    "[]", 0 },
    { "reverse(@)",            "\"ab\303\251\"",        "\"\303\251ba\"", 0 },
    { "reverse(es)",           TYPES,                   "\"\"", 0 },
    { "reverse(o)",            TYPES,                   FAILS (TYPE) },
    { "reverse(l, l)",         TYPES,                   FAILS (ARITY) },

    /* sort */
    { "sort(@)",               "[3,-1,10,2.5]",         "[-1,2.5,3,10]", 0 },
    { "sort(@)",               "[\"b\",\"B\",\"a\",\"10\",\"9\"]",
                               "[\"10\",\"9\",\"B\",\"a\",\"b\"]", 0 },
    { "sort(@)",               "[]",                    "[]", 0 },
    { "sort(s)",               TYPES,                   FAILS (TYPE) },
    { "sort(n)",               TYPES,                   FAILS (TYPE) },
    { "sort(l, l)",            TYPES,                   FAILS (ARITY) },
    { "sort(@)",               "[1,\"a\"]",             FAILS (TYPE) },
    { "sort(@)",               "[\"a\",1]",             FAILS (TYPE) },
    { "sort(@)",               "[1,null]",              FAILS (TYPE) },
    { "sort(@)",               "[true,false]",          FAILS (TYPE) },
    { "sort(@)",               "[[1]]",                 FAILS (TYPE) },

    /* sort_by: equal keys keep their order */
    { "sort_by(p, &a)[].n",    PEOPLE,
                               "[\"Al\",\"Bo\",\"Di\",\"Cy\"]", 0 },
    { "sort_by(p, &n)[].a",    PEOPLE,                  "[20,30,40,30]", 0 },
    { "sort_by(@, &k)",        "[]",                    "[]", 0 },
    { "sort_by(p, &t)",        PEOPLE,                  FAILS (TYPE) },
    { "sort_by(@, &k)",        "[{\"k\":1},{\"k\":\"a\"}]", FAILS (TYPE) },
    { "sort_by(@, &abs(k))",   "[{\"k\":\"b\"},{\"k\":\"a\"}]",
                                                        FAILS (TYPE) },
    { "sort_by(p, a)",         PEOPLE,                  FAILS (TYPE) },
    { "sort_by(o, &a)",        TYPES,                   FAILS (TYPE) },
    { "sort_by(p)",            PEOPLE,                  FAILS (ARITY) },

    /* starts_with */
    { "starts_with(s, 'te')",  TYPES,                   "true", 0 },
    { "starts_with(s, 'xt')",  TYPES,                   "false", 0 },
    { "starts_with(s, '')",    TYPES,                   "true", 0 },
    { "starts_with(s, i)",     TYPES,                   FAILS (TYPE) },
    { "starts_with(n, 'x')",   TYPES,                   FAILS (TYPE) },
    { "starts_with(s)",        TYPES,                   FAILS (ARITY) },

    /* sum */
    { "sum(@)",                "[1,2,3.5]",             "6.5", 0 },
    { "sum(@)",                "[1,-1]",                "0", 0 },
    { "sum(@)",                "[]",                    "0", 0 },
    { "sum(p[].a)",            PEOPLE,                  "120", 0 },
    { "sum(@)",                "[1,null]",              FAILS (TYPE) },
    { "sum(i)",                TYPES,                   FAILS (TYPE) },
    { "sum()",                 "[1]",                   FAILS (ARITY) },

    /* to_array */
    { "to_array(@)",           "[1,2]",                 "[1,2]", 0 },
    { "to_array(s)",           TYPES,                   "[\"text\"]", 0 },
    { "to_array(o)",           TYPES,                   "[{\"k\":1}]", 0 },
    { "to_array(z)",           TYPES,                   "[0]", 0 },
    { "to_array(f)",           TYPES,                   "[false]", 0 },
    { "to_array(n)",           TYPES,                   "[null]", 0 },
    { "to_array()",            TYPES,                   FAILS (ARITY) },

    /* to_number: null for what is not a number */
    { "to_number(@)",          "\"-12.5\"",             "-12.5", 0 },
    { "to_number(@)",          "\"1e3\"",               "1000", 0 },
    { "to_number(d)",          TYPES,                   "2.5", 0 },
    { "to_number(@)",          "\"12abc\"",             "null", 0 },
    { "to_number(es)",         TYPES,                   "null", 0 },
    { "to_number(t)",          TYPES,                   "null", 0 },
    { "to_number(n)",          TYPES,                   "null", 0 },
    { "to_number(l)",          TYPES,                   "null", 0 },
    { "to_number(o)",          TYPES,                   "null", 0 },
    { "to_number()",           TYPES,                   FAILS (ARITY) },

    /* to_string */
    { "to_string(s)",          TYPES,                   "\"text\"", 0 },
    { "to_string(i)",          TYPES,                   "\"5\"", 0 },
    { "to_string(d)",          TYPES,                   "\"2.5\"", 0 },
    { "to_string(t)",          TYPES,                   "\"true\"", 0 },
    { "to_string(n)",          TYPES,                   "\"null\"", 0 },
    { "to_string(@)",          "[1,\"a\",null]",
                               "\"[1,\\\"a\\\",null]\"", 0 },
    { "to_string(o)",          TYPES,                   "\"{\\\"k\\\":1}\"",
                                                        0 },
    { "to_string()",           TYPES,                   FAILS (ARITY) },

    /* type */
    { "[type(s), type(es)]",   TYPES,         "[\"string\",\"string\"]", 0 },
    { "[type(i), type(d)]",    TYPES,         "[\"number\",\"number\"]", 0 },
    { "[type(t), type(f)]",    TYPES,        "[\"boolean\",\"boolean\"]", 0 },
    { "[type(l), type(o)]",    TYPES,         "[\"array\",\"object\"]", 0 },
    { "[type(n), type(missing)]", TYPES,      "[\"null\",\"null\"]", 0 },
    { "type(&s)",              TYPES,                   FAILS (TYPE) },
    { "type()",                TYPES,                   FAILS (ARITY) },

    /* values */
    { "sort(values(@))",       "{\"b\":2,\"a\":1}",     "[1,2]", 0 },
    { "values(eo)",            TYPES,                   "[]", 0 },
    { "values(l)",             TYPES,                   FAILS (TYPE) },
    { "values(s)",             TYPES,                   FAILS (TYPE) },
    { "values(o, o)",          TYPES,                   FAILS (ARITY) },

    /* Functions within functions and paths. */
    { "p[?contains(not_null(t, `[]`), 'x')].n", PEOPLE, "[\"Bo\"]", 0 },
    { "p[*].length(n)",        PEOPLE,                  "[2,2,2,2]", 0 },
    { "join('', reverse(sort(p[].n)))", PEOPLE,         "\"DiCyBoAl\"", 0 },
    { "Length(@)",             "[1]",                   FAILS (UNKNOWN_FUNCTION) },
};

static const JmespathCase jmespath_slice_cases[] = {
    { "[2:5]",                 DIGITS,                  "[2,3,4]", 0 },
    { "[:3]",                  DIGITS,                  "[0,1,2]", 0 },
    { "[7:]",                  DIGITS,                  "[7,8,9]", 0 },
    { "[:]",                   DIGITS,                  DIGITS, 0 },
    { "[::]",                  DIGITS,                  DIGITS, 0 },
    { "[1:8:3]",               DIGITS,                  "[1,4,7]", 0 },
    { "[-3:]",                 DIGITS,                  "[7,8,9]", 0 },
    { "[:-7]",                 DIGITS,                  "[0,1,2]", 0 },
    { "[-4:-2]",               DIGITS,                  "[6,7]", 0 },
    { "[5:2]",                 DIGITS,                  "[]", 0 },
    { "[3:3]",                 DIGITS,                  "[]", 0 },
    { "[8:100]",               DIGITS,                  "[8,9]", 0 },
    { "[-100:2]",              DIGITS,                  "[0,1]", 0 },
    { "[10:]",                 DIGITS,                  "[]", 0 },
    { "[::-1]",                "[1,2,3]",               "[3,2,1]", 0 },
    { "[5:2:-1]",              DIGITS,                  "[5,4,3]", 0 },
    { "[2::-1]",               DIGITS,                  "[2,1,0]", 0 },
    { "[:7:-1]",               DIGITS,                  "[9,8]", 0 },
    { "[-2:-5:-2]",            DIGITS,                  "[8,6]", 0 },
    { "[100:7:-1]",            DIGITS,                  "[9,8]", 0 },
    { "[2:5:-1]",              DIGITS,                  "[]", 0 },
    { "[-100::-1]",            DIGITS,                  "[]", 0 },
    { "[1:-100:-1]",           DIGITS,                  "[1,0]", 0 },
    { "[::2]",                 "[]",                    "[]", 0 },
    { "[::-1]",                "[]",                    "[]", 0 },
    /* A slice of what is not an array is null, a string included. */
    { "s[0:2]",                TYPES,                   "null", 0 },
    { "o[0:2]",                TYPES,                   "null", 0 },
    { "missing[0:2]",          TYPES,                   "null", 0 },
    /* A slice is a projection. */
    { "p[1:3].n",              PEOPLE,                  "[\"Al\",\"Cy\"]", 0 },
    { "p[:].t[0]",             PEOPLE,                  "[\"x\",\"z\"]", 0 },
    { "p[:2] | [1].n",         PEOPLE,                  "\"Al\"", 0 },
    { "[*][1:]",               "[[1,2,3],[4,5]]",       "[[2,3],[5]]", 0 },
    { "[::0]",                 DIGITS,                  FAILS (VALUE) },
    { "[1:2:3:4]",             DIGITS,                  FAILS (PARSE) },
    { "[1:a]",                 DIGITS,                  FAILS (PARSE) },
    { "[1:2",                  DIGITS,                  FAILS (PARSE) },
};

static const JmespathCase jmespath_precedence_cases[] = {
    /* && binds tighter than ||, and both give one of their operands. */
    { "`1` || `2` && `3`",     "{}",                    "1", 0 },
    { "(`1` || `2`) && `3`",   "{}",                    "3", 0 },
    { "f && i || s",           TYPES,                   "\"text\"", 0 },
    { "f && (i || s)",         TYPES,                   "false", 0 },
    { "s || f && f",           TYPES,                   "\"text\"", 0 },
    /* What counts as false: false, null and empty; the number 0 does not. */
    { "es || i",               TYPES,                   "5", 0 },
    { "el || i",               TYPES,                   "5", 0 },
    { "eo || i",               TYPES,                   "5", 0 },
    { "n || i",                TYPES,                   "5", 0 },
    { "f || i",                TYPES,                   "5", 0 },
    { "missing || i",          TYPES,                   "5", 0 },
    { "z || i",                TYPES,                   "0", 0 },
    { "n || f",                TYPES,                   "false", 0 },
    { "es && i",               TYPES,                   "\"\"", 0 },
    { "[!z, !es, !el, !eo, !n]", TYPES,  "[false,true,true,true,true]", 0 },
    /* The second operand is not evaluated if the first one decides. */
    { "i || abs(s)",           TYPES,                   "5", 0 },
    { "f && abs(s)",           TYPES,                   "false", 0 },
    { "f || abs(s)",           TYPES,                   FAILS (TYPE) },
    /* A comparison binds tighter than && and ||. */
    { "i == `5` && d == `2.5`", TYPES,                  "true", 0 },
    { "i == `1` || d > `2`",   TYPES,                   "true", 0 },
    { "i > `1` && s",          TYPES,                   "\"text\"", 0 },
    { "!f && i == `5`",        TYPES,                   "true", 0 },
    { "!(f || i)",             TYPES,                   "false", 0 },
    { "!f || i",               TYPES,                   "true", 0 },
    /* The pipe binds loosest. */
    { "missing || o | k",      TYPES,                   "1", 0 },
    { "missing || (o | k)",    TYPES,                   "1", 0 },
    { "o || l | [0]",          TYPES,                   "null", 0 },
    { "o || (l | [0])",        TYPES,                   "{\"k\":1}", 0 },
    { "i == `5` | !@",         TYPES,                   "false", 0 },
    { "o | k | to_string(@)",  TYPES,                   "\"1\"", 0 },
    /* Within a list and an object each part is a whole expression. */
    { "[i || s, f && i]",      TYPES,                   "[5,false]", 0 },
    { "{a: n || i, b: o | k}", TYPES,                "{\"a\":5,\"b\":1}", 0 },
    /* Comparisons. */
    { "[i < `6`, i <= `5`, i > `5`, i >= `5`]", TYPES,
                               "[true,true,false,true]", 0 },
    { "`1` == `1.0`",          "{}",                    "true", 0 },
    { "'1' == `1`",            "{}",                    "false", 0 },
    { "`[1,{\"a\":2}]` == `[1,{\"a\":2}]`", "{}",       "true", 0 },
    { "`[1,2]` == `[2,1]`",    "{}",                    "false", 0 },
    { "`{\"a\":1,\"b\":2}` == `{\"b\":2,\"a\":1}`", "{}", "true", 0 },
    { "missing == n",          TYPES,                   "true", 0 },
    { "f == n",                TYPES,                   "false", 0 },
    { "s != 'text'",           TYPES,                   "false", 0 },
    /* An order is defined for numbers only. */
    { "[s < 'z', s <= s, s > 'a', s >= s]", TYPES,
                               "[null,null,null,null]", 0 },
    { "[i < s, s < i, i > n, t > f, l < l, o < o, i > missing]", TYPES,
                               "[null,null,null,null,null,null,null]", 0 },
    { "s < 'z' || i",          TYPES,                   "5", 0 },
    { "!(s < 'z')",            TYPES,                   "true", 0 },
};

static const JmespathCase jmespath_projection_cases[] = {
    /* Paths and literals. */
    { "@",                     "{\"a\":1}",             "{\"a\":1}", 0 },
    { "o.k",                   TYPES,                   "1", 0 },
    { "s.k",                   TYPES,                   "null", 0 },
    { "\"a b\".\"c.d\"",       "{\"a b\":{\"c.d\":1}}", "1", 0 },
    { "\"q\\\"\"",             "{\"q\\\"\":1}",         "1", 0 },
    /* A quoted name is a JSON string. */
    { "\"\\\\ \\/ \\b\\f\\n\\r\\t\"",
                "{\"\\\\ / \\b\\f\\n\\r\\t\":1}",    "1", 0 },
    { "\"caf\\u00e9\"",        "{\"caf\xc3\xa9\":1}",   "1", 0 },
    { "\"\\u20AC\".a",         "{\"\xe2\x82\xac\":{\"a\":1}}", "1", 0 },
    { "\"\\ud83d\\uDE00!\"",   "{\"\xf0\x9f\x98\x80!\":1}", "1", 0 },
    { "{\"\\u0061\": `1`}",    "{}",                    "{\"a\":1}", 0 },
    { "[-2]",                  "[1,2,3]",               "2", 0 },
    { "[3]",                   "[1,2,3]",               "null", 0 },
    { "[-4]",                  "[1,2,3]",               "null", 0 },
    { "o[0]",                  TYPES,                   "null", 0 },
    { "'it\\'s'",              "{}",                    "\"it's\"", 0 },
    /* In a raw string only the quote is escaped. */
    { "'\\\\'",                "{}",                    "\"\\\\\\\\\"", 0 },
    { "'\\\\\\''",             "{}",                    "\"\\\\\\\\'\"", 0 },
    { "'a\\nb'",               "{}",                    "\"a\\\\nb\"", 0 },
    { "length('\\\\')",        "{}",                    "2", 0 },
    { "`\"a\\`b\"`",           "{}",                    "\"a`b\"", 0 },
    { "`{\"a\":[1,null]}`",    "{}",                    "{\"a\":[1,null]}", 0 },

    /* A list wildcard drops what gives null. */
    { "p[*].n",                PEOPLE,
                               "[\"Bo\",\"Al\",\"Cy\",\"Di\"]", 0 },
    { "p[*].t",                PEOPLE,       "[[\"x\",\"y\"],[],[\"z\"]]", 0 },
    { "[*]",                   "[1,null,2]",            "[1,2]", 0 },
    { "[*].a.b",               "[{\"a\":{\"b\":1}},{\"a\":2}]", "[1]", 0 },
    { "[*].missing",           "[{\"a\":1}]",           "[]", 0 },
    { "[*].[a, b]",            "[{\"a\":1}]",           "[[1,null]]", 0 },
    { "[*].{x: a}",            "[{\"a\":1},{}]",
                               "[{\"x\":1},{\"x\":null}]", 0 },
    { "o[*]",                  TYPES,                   "null", 0 },
    { "missing[*].a",          TYPES,                   "null", 0 },

    /* An object wildcard. */
    { "r.*.v",                 TREE,                    "[1,2]", 0 },
    { "*.y",                   TREE,                    "[3]", 0 },
    { "r.*.w[0]",              TREE,                    "[1]", 0 },
    { "r.*.w[]",               TREE,                    "[1,2]", 0 },
    { "*.*.v",                 TREE,                    "[[1,2]]", 0 },
    { "l.*",                   TYPES,                   "null", 0 },

    /* A pipe and parentheses end a projection. */
    { "p[*].n | [0]",          PEOPLE,                  "\"Bo\"", 0 },
    { "p[*].n[0]",             PEOPLE,                  "[]", 0 },
    { "(p[*].n)[0]",           PEOPLE,                  "\"Bo\"", 0 },
    { "p[*].t | length(@)",    PEOPLE,                  "3", 0 },

    /* A filter. */
    { "p[?a == `30`].n",       PEOPLE,                  "[\"Bo\",\"Di\"]", 0 },
    { "p[?a > `20` && t].n",   PEOPLE,                  "[\"Bo\",\"Di\"]", 0 },
    { "p[?a < `30` || a > `30`].n", PEOPLE,             "[\"Al\",\"Cy\"]", 0 },
    { "p[?!t].n",              PEOPLE,                  "[\"Al\",\"Cy\"]", 0 },
    { "p[?t[?@ == 'z']].n",    PEOPLE,                  "[\"Di\"]", 0 },
    { "p[?a > `99`]",          PEOPLE,                  "[]", 0 },
    { "p[?a == `30`] | [1].n", PEOPLE,                  "\"Di\"", 0 },
    { "[?@ > `1`]",            "[1,2,3]",               "[2,3]", 0 },
    { "o[?k]",                 TYPES,                   "null", 0 },
    { "p[?abs(n)]",            PEOPLE,                  FAILS (TYPE) },

    /* A flatten: one level, and what is not a list stays. */
    { "[]",                    "[1,[2,[3]],[],4]",      "[1,2,[3],4]", 0 },
    { "[][]",                  "[1,[2,[3]],[],4]",      "[1,2,3,4]", 0 },
    { "p[].t[]",               PEOPLE,           "[\"x\",\"y\",\"z\"]", 0 },
    { "o[]",                   TYPES,                   "null", 0 },

    /* A list and an object of expressions. */
    { "[i, missing, o.k]",     TYPES,                   "[5,null,1]", 0 },
    { "{a: i, \"b c\": s}",    TYPES,
                               "{\"a\":5,\"b c\":\"text\"}", 0 },
    { "missing.[a, b]",        TYPES,                   "null", 0 },
    { "missing.{a: b}",        TYPES,                   "null", 0 },
    { "o.[k, k]",              TYPES,                   "[1,1]", 0 },

    /* An error in one element is an error of the whole. */
    { "p[*].abs(n)",           PEOPLE,                  FAILS (TYPE) },
    { "r.*.abs(@)",            TREE,                    FAILS (TYPE) },
    { "p[].abs(n)",            PEOPLE,                  FAILS (TYPE) },
    { "p[:].abs(n)",           PEOPLE,                  FAILS (TYPE) },
    { "[i, abs(s)]",           TYPES,                   FAILS (TYPE) },
    { "{a: i, b: abs(s)}",     TYPES,                   FAILS (TYPE) },
};

static const JmespathCase jmespath_parse_error_cases[] = {
    { "a.",                    "{}",                    FAILS (PARSE) },
    { ".a",                    "{}",                    FAILS (PARSE) },
    { "a..b",                  "{}",                    FAILS (PARSE) },
    { "a.1",                   "{}",                    FAILS (PARSE) },
    { "a b",                   "{}",                    FAILS (PARSE) },
    { "a[",                    "{}",                    FAILS (PARSE) },
    { "a[0",                   "{}",                    FAILS (PARSE) },
    { "a]",                    "{}",                    FAILS (PARSE) },
    { "a[b]",                  "{}",                    FAILS (PARSE) },
    { "a[*",                   "{}",                    FAILS (PARSE) },
    { "a[?b",                  "{}",                    FAILS (PARSE) },
    { "a[?]",                  "{}",                    FAILS (PARSE) },
    { "[a,",                   "{}",                    FAILS (PARSE) },
    { "[a,]",                  "{}",                    FAILS (PARSE) },
    { "[a b]",                 "{}",                    FAILS (PARSE) },
    { "{a}",                   "{}",                    FAILS (PARSE) },
    { "{a: }",                 "{}",                    FAILS (PARSE) },
    { "{a: b",                 "{}",                    FAILS (PARSE) },
    { "{a: b,}",               "{}",                    FAILS (PARSE) },
    { "{1: b}",                "{}",                    FAILS (PARSE) },
    { "(a",                    "{}",                    FAILS (PARSE) },
    { "a)",                    "{}",                    FAILS (PARSE) },
    { "()",                    "{}",                    FAILS (PARSE) },
    { "a |",                   "{}",                    FAILS (PARSE) },
    { "| a",                   "{}",                    FAILS (PARSE) },
    { "a ||",                  "{}",                    FAILS (PARSE) },
    { "&& a",                  "{}",                    FAILS (PARSE) },
    { "a ==",                  "{}",                    FAILS (PARSE) },
    { "== a",                  "{}",                    FAILS (PARSE) },
    { "a = b",                 "{}",                    FAILS (PARSE) },
    { "!",                     "{}",                    FAILS (PARSE) },
    { "&",                     "{}",                    FAILS (PARSE) },
    { "abs(a",                 "{}",                    FAILS (PARSE) },
    { "abs(a,)",               "{}",                    FAILS (PARSE) },
    { "abs(,a)",               "{}",                    FAILS (PARSE) },
    { "a # b",                 "{}",                    FAILS (PARSE) },
    { "a - b",                 "{}",                    FAILS (PARSE) },
    { "\"a",                   "{}",                    FAILS (PARSE) },
    { "'a",                    "{}",                    FAILS (PARSE) },
    { "`1",                    "{}",                    FAILS (PARSE) },
    { " ",                     "{}",                    FAILS (PARSE) },
    /* A list and an object have at least one element. */
    { "{}",                    "{}",                    FAILS (PARSE) },
    { "a.{}",                  "{}",                    FAILS (PARSE) },
    { "[ ]",                   "{}",                    FAILS (PARSE) },
    { "a.[]",                  "{}",                    FAILS (PARSE) },
    { "a.[ ]",                 "{}",                    FAILS (PARSE) },
    /* A number in brackets is an index, which does not follow a dot. */
    { "a.[0]",                 "{}",                    FAILS (PARSE) },
    { "*.[0]",                 "{}",                    FAILS (PARSE) },
    { "a.[0, 1]",              "{}",                    FAILS (PARSE) },
    { "a.[b, 1]",              "{}",                    FAILS (PARSE) },
    { "[b, 1]",                "{}",                    FAILS (PARSE) },
    /* The name of a function is not quoted. */
    { "\"to_string\"(@)",      "{}",                    FAILS (PARSE) },
    { "a.\"abs\"(@)",          "{}",                    FAILS (PARSE) },
    { "\"foo\"(bar)",          "{}",                    FAILS (PARSE) },
    /* Escapes that JSON does not have, or that give no character. */
    { "\"\\x\"",               "{}",                    FAILS (PARSE) },
    { "\"\\'\"",               "{}",                    FAILS (PARSE) },
    { "\"\\u\"",               "{}",                    FAILS (PARSE) },
    { "\"\\u00e\"",            "{}",                    FAILS (PARSE) },
    { "\"\\u00eg\"",           "{}",                    FAILS (PARSE) },
    { "\"\\u0000\"",           "{}",                    FAILS (PARSE) },
    { "\"\\ud83d\"",           "{}",                    FAILS (PARSE) },
    { "\"\\ud83d\\u0041\"",    "{}",                    FAILS (PARSE) },
    { "\"\\ude00\"",           "{}",                    FAILS (PARSE) },
    { "\"a\\",                 "{}",                    FAILS (PARSE) },
};

/* All the tables, for a test that treats every case alike. */
static const struct
{
    const JmespathCase *cases;
    guint               n_cases;
} jmespath_case_groups[] = {
    { jmespath_function_cases,    G_N_ELEMENTS (jmespath_function_cases) },
    { jmespath_slice_cases,       G_N_ELEMENTS (jmespath_slice_cases) },
    { jmespath_precedence_cases,  G_N_ELEMENTS (jmespath_precedence_cases) },
    { jmespath_projection_cases,  G_N_ELEMENTS (jmespath_projection_cases) },
    { jmespath_parse_error_cases, G_N_ELEMENTS (jmespath_parse_error_cases) },
};

#endif /* JMESPATH_CASES_H */
