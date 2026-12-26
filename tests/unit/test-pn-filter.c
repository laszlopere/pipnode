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

/* Unit tests for PnFilter: forward a message only when every compiled
 * {path, op, literal} rule passes.  An empty rule set forwards
 * everything, rules that are not a JSON array or that hold an unusable
 * rule forward nothing and put the node in error; a string literal with a glob metacharacter switches the
 * equality operators to pattern matching. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-filter.h"

static PnNode *
make_node (const gchar *rules, guint *out_emits)
{
    PnNode *node = g_object_new (PN_TYPE_FILTER, NULL);

    if (rules != NULL)
        g_object_set (node, "rules", rules, NULL);

    *out_emits = 0;
    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), out_emits);
    return node;
}

static void
send_value (PnNode *node, gdouble value)
{
    PnMessage *msg = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", value);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

static void
send_name (PnNode *node, const gchar *name)
{
    PnMessage *msg = pn_message_new (NULL, NULL);

    pn_message_set_string (msg, "name", name);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

static void
test_empty_rules_passthrough (void)
{
    guint   emits;
    PnNode *node = make_node (NULL, &emits);       /* default "[]" */

    send_value (node, 1.0);
    send_value (node, 99.0);
    PN_CHECK_CMPINT (emits, ==, 2);

    g_object_unref (node);
}

static void
test_numeric_threshold (void)
{
    guint   emits;
    PnNode *node = make_node (
            "[{\"path\":\"value\",\"op\":\">=\",\"literal\":10}]", &emits);

    send_value (node, 5.0);          /* below threshold -> dropped */
    PN_CHECK_CMPINT (emits, ==, 0);

    send_value (node, 10.0);         /* on the boundary -> forward */
    PN_CHECK_CMPINT (emits, ==, 1);

    send_value (node, 15.0);         /* above           -> forward */
    PN_CHECK_CMPINT (emits, ==, 2);

    g_object_unref (node);
}

static void
test_string_glob_match (void)
{
    guint   emits;
    PnNode *node = make_node (
            "[{\"path\":\"name\",\"op\":\"==\",\"literal\":\"fo*\"}]", &emits);

    send_name (node, "foo");         /* matches fo*  -> forward */
    PN_CHECK_CMPINT (emits, ==, 1);

    send_name (node, "bar");         /* no match     -> dropped */
    PN_CHECK_CMPINT (emits, ==, 1);

    g_object_unref (node);
}

static void
test_rules_are_anded (void)
{
    guint   emits;
    PnNode *node = make_node (
            "[{\"path\":\"value\",\"op\":\">\",\"literal\":0},"
            " {\"path\":\"value\",\"op\":\"<\",\"literal\":100}]", &emits);

    send_value (node, 50.0);         /* in (0, 100)   -> forward */
    PN_CHECK_CMPINT (emits, ==, 1);

    send_value (node, 150.0);        /* fails the < rule -> dropped */
    PN_CHECK_CMPINT (emits, ==, 1);

    send_value (node, -1.0);         /* fails the > rule -> dropped */
    PN_CHECK_CMPINT (emits, ==, 1);

    g_object_unref (node);
}

static void
test_broken_rules_block (void)
{
    static const gchar * const broken[] = {
        "[{\"path\":\"value\",",      /* not JSON */
        "value > 10",
        "{\"path\":\"value\"}",       /* JSON, but not a list */
    };

    for (guint i = 0; i < G_N_ELEMENTS (broken); i++)
    {
        guint   emits;
        PnNode *node = make_node (broken[i], &emits);

        send_value (node, 50.0);
        PN_CHECK_CMPINT (emits, ==, 0);
        PN_CHECK (pn_node_get_has_error (node));

        g_object_unref (node);
    }
}

/* A rule that cannot be used is not skipped: alone, that would let every
 * message through, and next to a good rule more than the user wants. */
static void
test_unusable_rule_blocks (void)
{
#define GOOD "{\"path\":\"value\",\"op\":\">\",\"literal\":10}"
    static const struct
    {
        const gchar *rules;
        const gchar *error;
    } cases[] = {
        { "[{\"path\":\"value\",\"op\":\"=>\",\"literal\":10}]",
          "Filter rule 1 has an unknown operator: \"=>\"." },
        { "[" GOOD ",{\"path\":\"value\",\"op\":\"\",\"literal\":10}]",
          "Filter rule 2 has an unknown operator: \"\"." },
        { "[{\"path\":\"value\",\"op\":5,\"literal\":10}," GOOD "]",
          "Filter rule 1 has no operator." },
        { "[{\"path\":\"value\",\"op\":{},\"literal\":10}]",
          "Filter rule 1 has no operator." },
        { "[{\"path\":\"value\",\"literal\":10}]",
          "Filter rule 1 has no operator." },
        { "[{\"op\":\">\",\"literal\":10}]",
          "Filter rule 1 has no path." },
        { "[{\"path\":\"\",\"op\":\">\",\"literal\":10}]",
          "Filter rule 1 has no path." },
        { "[{\"path\":\"value\",\"op\":\">\"}]",
          "Filter rule 1 has no value to compare with." },
        { "[" GOOD "," GOOD ",7]",
          "Filter rule 3 is not a JSON object." },
    };

    for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        guint   emits;
        PnNode *node = make_node (cases[i].rules, &emits);

        send_value (node, 50.0);
        PN_CHECK_CMPINT (emits, ==, 0);
        PN_CHECK (pn_node_get_has_error (node));
        PN_CHECK_CMPSTR (pn_node_get_error (node), ==, cases[i].error);

        /* The corrected rule works and takes the error away. */
        g_object_set (node, "rules", "[" GOOD "]", NULL);
        PN_CHECK (!pn_node_get_has_error (node));
        send_value (node, 50.0);
        send_value (node, 5.0);
        PN_CHECK_CMPINT (emits, ==, 1);

        g_object_unref (node);
    }
#undef GOOD
}

static void
test_corrected_rules_clear_error (void)
{
    guint   emits;
    PnNode *node = make_node ("[", &emits);

    PN_CHECK (pn_node_get_has_error (node));

    g_object_set (node, "rules",
                  "[{\"path\":\"value\",\"op\":\">\",\"literal\":10}]", NULL);
    PN_CHECK (!pn_node_get_has_error (node));
    send_value (node, 5.0);
    PN_CHECK_CMPINT (emits, ==, 0);
    send_value (node, 50.0);
    PN_CHECK_CMPINT (emits, ==, 1);

    /* Broken again, then emptied: an empty list passes everything. */
    g_object_set (node, "rules", "[", NULL);
    PN_CHECK (pn_node_get_has_error (node));
    g_object_set (node, "rules", "", NULL);
    PN_CHECK (!pn_node_get_has_error (node));
    send_value (node, 5.0);
    PN_CHECK_CMPINT (emits, ==, 2);

    g_object_unref (node);
}

/* Every operator with every type of literal, on both sides of the limit. */
static void
test_operators (void)
{
    static const struct
    {
        const gchar *path;
        const gchar *op;
        const gchar *literal;        /* JSON */
        const gchar *data;           /* JSON, the data of the message */
        gboolean     passes;
    } cases[] = {
        /* Numbers. */
        { "value", "<",  "10",   "{\"value\":9.99}",   TRUE  },
        { "value", "<",  "10",   "{\"value\":10}",     FALSE },
        { "value", "<",  "10",   "{\"value\":10.01}",  FALSE },
        { "value", "<=", "10",   "{\"value\":9.99}",   TRUE  },
        { "value", "<=", "10",   "{\"value\":10}",     TRUE  },
        { "value", "<=", "10",   "{\"value\":10.01}",  FALSE },
        { "value", "==", "10",   "{\"value\":9.99}",   FALSE },
        { "value", "==", "10",   "{\"value\":10}",     TRUE  },
        { "value", "==", "10",   "{\"value\":10.0}",   TRUE  },
        { "value", "==", "10",   "{\"value\":10.01}",  FALSE },
        { "value", "!=", "10",   "{\"value\":9.99}",   TRUE  },
        { "value", "!=", "10",   "{\"value\":10}",     FALSE },
        { "value", "!=", "10",   "{\"value\":10.01}",  TRUE  },
        { "value", ">=", "10",   "{\"value\":9.99}",   FALSE },
        { "value", ">=", "10",   "{\"value\":10}",     TRUE  },
        { "value", ">=", "10",   "{\"value\":10.01}",  TRUE  },
        { "value", ">",  "10",   "{\"value\":9.99}",   FALSE },
        { "value", ">",  "10",   "{\"value\":10}",     FALSE },
        { "value", ">",  "10",   "{\"value\":10.01}",  TRUE  },
        { "value", ">",  "-2.5", "{\"value\":-2}",     TRUE  },
        { "value", "<",  "-2.5", "{\"value\":-2}",     FALSE },
        { "value", "contains", "1", "{\"value\":10}",  FALSE },

        /* Booleans. */
        { "ok", "==", "true",  "{\"ok\":true}",   TRUE  },
        { "ok", "==", "true",  "{\"ok\":false}",  FALSE },
        { "ok", "==", "false", "{\"ok\":false}",  TRUE  },
        { "ok", "!=", "true",  "{\"ok\":true}",   FALSE },
        { "ok", "!=", "true",  "{\"ok\":false}",  TRUE  },
        { "ok", ">=", "true",  "{\"ok\":true}",   FALSE },
        { "ok", "contains", "true", "{\"ok\":true}", FALSE },

        /* Texts. */
        { "name", "==", "\"pump\"", "{\"name\":\"pump\"}",    TRUE  },
        { "name", "==", "\"pump\"", "{\"name\":\"pump 2\"}",  FALSE },
        { "name", "==", "\"pump\"", "{\"name\":\"Pump\"}",    FALSE },
        { "name", "!=", "\"pump\"", "{\"name\":\"pump\"}",    FALSE },
        { "name", "!=", "\"pump\"", "{\"name\":\"pump 2\"}",  TRUE  },
        { "name", "==", "\"\"",     "{\"name\":\"\"}",        TRUE  },
        { "name", "contains", "\"um\"", "{\"name\":\"pump\"}", TRUE  },
        { "name", "contains", "\"mu\"", "{\"name\":\"pump\"}", FALSE },
        { "name", "contains", "\"\"",   "{\"name\":\"pump\"}", TRUE  },
        { "name", "<",  "\"b\"",    "{\"name\":\"a\"}",       FALSE },
        { "name", ">=", "\"a\"",    "{\"name\":\"a\"}",       FALSE },

        /* Texts with * and ?, which "contains" takes as they are. */
        { "name", "==", "\"p*p\"",  "{\"name\":\"pump\"}",    TRUE  },
        { "name", "==", "\"p*p\"",  "{\"name\":\"pumps\"}",   FALSE },
        { "name", "!=", "\"p*p\"",  "{\"name\":\"pump\"}",    FALSE },
        { "name", "!=", "\"p*p\"",  "{\"name\":\"pumps\"}",   TRUE  },
        { "name", "==", "\"pum?\"", "{\"name\":\"pump\"}",    TRUE  },
        { "name", "==", "\"pum?\"", "{\"name\":\"pum\"}",     FALSE },
        { "name", "contains", "\"p*p\"", "{\"name\":\"pump\"}",  FALSE },
        { "name", "contains", "\"p*p\"", "{\"name\":\"ap*pb\"}", TRUE  },

        /* A value of another type, or none, fails, with != too. */
        { "value", "==", "10",     "{\"value\":\"10\"}",  FALSE },
        { "value", "!=", "10",     "{\"value\":\"11\"}",  FALSE },
        { "value", "==", "\"10\"", "{\"value\":10}",      FALSE },
        { "value", "!=", "\"10\"", "{\"value\":11}",      FALSE },
        { "value", "==", "true",   "{\"value\":1}",       FALSE },
        { "value", "==", "1",      "{\"value\":true}",    FALSE },
        { "value", "!=", "10",     "{\"value\":null}",    FALSE },
        { "value", "!=", "10",     "{\"value\":[11]}",    FALSE },
        { "value", "!=", "10",     "{\"other\":11}",      FALSE },
        { "value", "!=", "null",   "{\"value\":11}",      FALSE },

        /* A path into an object, and the topic of the message. */
        { "a.b", ">", "1",         "{\"a\":{\"b\":2}}",   TRUE  },
        { "a.b", ">", "1",         "{\"a\":{\"b\":1}}",   FALSE },
        { "a.b", ">", "1",         "{\"a\":2}",           FALSE },
        { "/topic", "==", "\"stat/plug/POWER\"", "{}",    TRUE  },
        { "/topic", "==", "\"stat/*\"",          "{}",    TRUE  },
        { "/topic", "!=", "\"stat/*\"",          "{}",    FALSE },
        { "/topic", "contains", "\"plug\"",      "{}",    TRUE  },
        { "/topic", "contains", "\"tele/\"",     "{}",    FALSE },
    };

    for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        guint      emits;
        gchar     *rules = g_strdup_printf (
                "[{\"path\":\"%s\",\"op\":\"%s\",\"literal\":%s}]",
                cases[i].path, cases[i].op, cases[i].literal);
        PnNode    *node = make_node (rules, &emits);
        JsonNode  *data = json_from_string (cases[i].data, NULL);
        PnMessage *msg  = pn_message_new (NULL, "stat/plug/POWER");
        JsonObjectIter iter;
        const gchar   *name;
        JsonNode      *member;

        json_object_iter_init (&iter, json_node_get_object (data));
        while (json_object_iter_next (&iter, &name, &member))
            json_object_set_member (pn_message_get_data (msg), name,
                                    json_node_copy (member));
        pn_node_receive_message (node, msg);

        PN_CHECK (!pn_node_get_has_error (node));
        if ((emits == 1) != cases[i].passes)
            g_printerr ("%s %s %s with %s\n", cases[i].path, cases[i].op,
                        cases[i].literal, cases[i].data);
        PN_CHECK_CMPINT (emits, ==, cases[i].passes ? 1 : 0);

        g_object_unref (msg);
        json_node_unref (data);
        g_object_unref (node);
        g_free (rules);
    }
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-filter");
    pn_test_add ("empty_passthrough",      test_empty_rules_passthrough);
    pn_test_add ("numeric_threshold",      test_numeric_threshold);
    pn_test_add ("string_glob_match",      test_string_glob_match);
    pn_test_add ("rules_anded",            test_rules_are_anded);
    pn_test_add ("broken_rules_block",     test_broken_rules_block);
    pn_test_add ("unusable_rule_blocks",   test_unusable_rule_blocks);
    pn_test_add ("corrected_rules",        test_corrected_rules_clear_error);
    pn_test_add ("operators",              test_operators);
    return pn_test_run ();
}
