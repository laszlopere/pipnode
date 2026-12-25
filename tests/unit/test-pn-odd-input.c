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

/* Odd input for every node that computes: NaN, infinity, huge numbers,
 * invalid UTF-8, null, containers in place of values, and empty or
 * malformed vectors, on every input and in every data member a node reads.
 * What a node makes of it is the business of its own test; here it must
 * survive, without a warning, and what it emits must still serialise.
 *
 * The nodes come from the factory, so a new one is tested without being
 * added here.  Nodes that reach outside the process are named in a list of
 * exceptions below, and this file has to be extended when a new node does.
 *
 * Every node runs in a child process of its own: a crash is then a failed
 * check that names the node and the message, not the end of the test. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-debug.h"
#include "pn-message.h"
#include "pn-node-factory.h"
#include "pn-vector.h"

#include <errno.h>
#include <float.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

/* A child that runs longer than this hangs, and one that takes more memory
 * believed a huge number to be a size. */
#define CHILD_SECONDS 60
#define CHILD_MEMORY  ((rlim_t) 2 * 1024 * 1024 * 1024)

/* AddressSanitizer reserves terabytes of address space, so a limit on that
 * would end every child at once.  It limits the size of a single allocation
 * itself instead. */
#ifdef __SANITIZE_ADDRESS__
const char *__asan_default_options (void);

const char *
__asan_default_options (void)
{
    return "max_allocation_size_mb=2048";
}
#endif

/* ------------------------------------------------------------------ */
/*  The nodes                                                          */
/* ------------------------------------------------------------------ */

/* Nodes with an input that use the network, a device, files, the sound
 * card or the desktop. */
static const gchar *const impure[] =
{
    "PnMeshtastic", "PnMqttSink", "PnBridgeConverter", "PnRate", "PnFiat",
    "PnLogger", "PnPipeWriter", "PnSound", "PnTts", "PnNotify",
};

/* Settings to test a node with, for those that do little or nothing with
 * the defaults.  A node with several entries is tested with each. */
static const struct
{
    const gchar *type;
    const gchar *property;
    const gchar *text;
} settings[] =
{
    { "PnQuery",       "expression", "data" },
    { "PnQuery",       "expression", "value" },
    { "PnQuery",       "expression", "[value, output, x][]" },
    { "PnQuery",       "expression", "sort_by([@, @], &to_string(value))" },
    { "PnQuery",       "expression",
      "{a: to_string(value), b: to_number(output), c: type(x), d: keys(@)}" },
    { "PnQuery",       "expression", "table.rows[?@ > `0`] | [::-1]" },
    { "PnExpression",  "expression", "value" },
    { "PnExpression",  "expression", "sqrt(value) + 1 / value" },
    { "PnExpression",  "expression", "value % 7 + value ^ 2" },
    { "PnExpression2", "expression", "value1 + value2" },
    { "PnExpression2", "expression", "value1 / value2 - value1 % value2" },
    { "PnFilter",      "rules",
      "[{\"path\":\"value\",\"op\":\">=\",\"literal\":0}]" },
    { "PnFilter",      "rules",
      "[{\"path\":\"output\",\"op\":\"==\",\"literal\":\"t*\"}]" },
    { "PnSet",         "props",
      "[{\"path\":\"value\",\"literal\":1.5},"
      " {\"path\":\"output/a\",\"literal\":\"hi\"}]" },
    { "PnFormat",      "success-text",
      "${data/value} ${data/output} ${data/x} ${data/table}" },
    { "PnText",        "text",
      "${data/value} ${data/output} ${data/x} ${data/table}" },
    { "PnTopicDemux",  "topics", "[\"tele/+/SENSOR\",\"#\"]" },
    { "PnValueRouter", "rules",
      "[{\"op\":\"==\",\"value\":2},"
      " {\"op\":\"range\",\"low\":10,\"high\":1e300},{\"op\":\"else\"}]" },
    { "PnClockDivider", "divisors", "[1,2,3]" },
    { "PnCounter",     "modulo", "0" },
    { "PnCounter",     "modulo", "16" },
    { "PnDelay",       "delay-ms", "0" },
    { "PnTappedDelay", "step-ms", "1" },
    { "PnStaircase",   "on-time-ms", "1" },
    { "PnGraph",       "save-data", "TRUE" },
    { "PnXYGraph",     "save-data", "TRUE" },
    { "PnTable",       "columns",
      "topic:topic,value:data/value,output:data/output,table:data/table" },
    { "PnFigure",      "program",
      "view 0, 0, 100, 100\ncircle value1, 50, value1\n"
      "text 50, 50, \"%.1f %d\", value1, value1\n"
      "field 0, 0, 100, 100, 10, 10, x * value1" },
};

/* Nodes that emit on their own, not in answer to a message: Watchdog when
 * none comes, Chat when the user writes something. */
static const gchar *const unprompted[] = { "PnWatchdog", "PnChat" };

static gboolean
is_listed (const gchar *const *names, guint n, const gchar *type_name)
{
    guint i;

    for (i = 0; i < n; i++)
        if (g_str_equal (names[i], type_name))
            return TRUE;
    return FALSE;
}

/* ------------------------------------------------------------------ */
/*  The odd values                                                     */
/* ------------------------------------------------------------------ */

typedef enum { ODD_NUMBER, ODD_TEXT, ODD_JSON, ODD_VECTOR } OddClass;

typedef struct
{
    OddClass     class;
    const gchar *name;
    gdouble      number;     /* ODD_NUMBER */
    const gchar *text;       /* ODD_TEXT as it is, ODD_JSON to parse */
    gint         len;        /* ODD_VECTOR: elements, all @number */
} Odd;

static const Odd odds[] =
{
    { ODD_NUMBER, "NaN",             NAN,          NULL, 0 },
    { ODD_NUMBER, "infinity",        INFINITY,     NULL, 0 },
    { ODD_NUMBER, "-infinity",       -INFINITY,    NULL, 0 },
    { ODD_NUMBER, "DBL_MAX",         DBL_MAX,      NULL, 0 },
    { ODD_NUMBER, "-DBL_MAX",        -DBL_MAX,     NULL, 0 },
    { ODD_NUMBER, "1e19",            1e19,         NULL, 0 },
    { ODD_NUMBER, "-1e19",           -1e19,        NULL, 0 },
    { ODD_NUMBER, "3e9",             3e9,          NULL, 0 },
    { ODD_NUMBER, "smallest double", 4.9406564584124654e-324, NULL, 0 },
    { ODD_NUMBER, "-0.0",            -0.0,         NULL, 0 },

    { ODD_TEXT, "empty text",        0, "", 0 },
    { ODD_TEXT, "\"nan\"",           0, "nan", 0 },
    { ODD_TEXT, "\"-inf\"",          0, "-inf", 0 },
    { ODD_TEXT, "\"1e999\"",         0, "1e999", 0 },
    { ODD_TEXT, "huge hexadecimal",  0, "0xffffffffffffffffffffffff", 0 },
    { ODD_TEXT, "invalid UTF-8",     0, "\xff\xfe\x80", 0 },
    { ODD_TEXT, "cut UTF-8",         0, "12\xe2\x82", 0 },
    { ODD_TEXT, "overlong UTF-8",    0, "\xc0\xaf\nx\xf5", 0 },
    { ODD_TEXT, "format directives", 0, "%n%s%s${data/output}", 0 },

    { ODD_JSON, "null",              0, "null", 0 },
    { ODD_JSON, "true",              0, "true", 0 },
    { ODD_JSON, "largest integer",   0, "9223372036854775807", 0 },
    { ODD_JSON, "smallest integer",  0, "-9223372036854775808", 0 },
    { ODD_JSON, "empty array",       0, "[]", 0 },
    { ODD_JSON, "empty object",      0, "{}", 0 },
    { ODD_JSON, "array of oddities", 0, "[null,[],{},[null],\"\",1e300]", 0 },
    { ODD_JSON, "nulls in objects",  0,
      "{\"header\":null,\"rows\":null,\"cells\":null,\"current\":null}", 0 },
    { ODD_JSON, "odd table",         0,
      "{\"header\":[null,{\"text\":null}],"
      "\"rows\":[null,[],{},{\"cells\":null},{\"cells\":[null,[],{}]}]}", 0 },

    { ODD_VECTOR, "empty vector",    0,        NULL, 0 },
    { ODD_VECTOR, "vector of a NaN", NAN,      NULL, 1 },
    { ODD_VECTOR, "vector of NaN",   NAN,      NULL, 300 },
    { ODD_VECTOR, "vector of infinity", INFINITY, NULL, 300 },
    { ODD_VECTOR, "vector of DBL_MAX",  DBL_MAX,  NULL, 300 },
    { ODD_JSON, "vector that is missing", 0,
      "{\"$pnvector\":999,\"len\":5,\"dtype\":\"f64\"}", 0 },
    { ODD_JSON, "vector without a handle", 0,
      "{\"$pnvector\":null,\"len\":-1}", 0 },
};

/* The data members the nodes read, and "topic", which is not in the data. */
static const gchar *const members[] =
{
    "value", "output", "success", "topic", "x", "text", "timezone", "key",
    "select", "write", "word", "table", "filename", "from_long_name",
    "sun_azimuth", "sun_altitude", "latitude", "longitude", "city",
    "weather_code", "raw",
};

static void
set_odd (PnMessage *message, const gchar *member, const Odd *odd)
{
    if (g_str_equal (member, "topic"))
    {
        if (odd->class == ODD_TEXT)
            pn_message_set_topic (message, odd->text);
        return;
    }

    switch (odd->class)
    {
    case ODD_NUMBER:
        pn_message_set_double (message, member, odd->number);
        break;
    case ODD_TEXT:
        pn_message_set_string (message, member, odd->text);
        break;
    case ODD_JSON:
        pn_message_set_member (message, member,
                               json_from_string (odd->text, NULL));
        break;
    case ODD_VECTOR:
    {
        gdouble  *data = g_new (gdouble, odd->len);
        PnVector *vec;
        gint      i;

        for (i = 0; i < odd->len; i++)
            data[i] = odd->number;
        vec = pn_vector_new_take (data, odd->len);
        pn_message_set_vector (message, member, vec);
        g_object_unref (vec);
        break;
    }
    }
}

/* A message with a sensible value in every member. */
static PnMessage *
new_message (gdouble value, gboolean success, gboolean write)
{
    PnMessage *m = pn_message_new (NULL, "tele/lamp/SENSOR");

    pn_message_set_double  (m, "value", value);
    pn_message_set_string  (m, "output", "text");
    pn_message_set_boolean (m, "success", success);
    pn_message_set_double  (m, "x", value);
    pn_message_set_string  (m, "text", "text");
    pn_message_set_string  (m, "timezone", "Europe/Budapest");
    pn_message_set_string  (m, "key", "5");
    pn_message_set_double  (m, "select", 0.0);
    pn_message_set_boolean (m, "write", write);
    pn_message_set_double  (m, "word", 7.0);
    pn_message_set_member  (m, "table", json_from_string (
            "{\"header\":[\"a\"],\"rows\":[{\"cells\":[\"b\"]}]}", NULL));
    pn_message_set_string  (m, "filename", "/a/b.png");
    pn_message_set_string  (m, "from_long_name", "Somebody");
    pn_message_set_double  (m, "sun_azimuth", 180.0);
    pn_message_set_double  (m, "sun_altitude", 30.0);
    pn_message_set_double  (m, "latitude", 47.0);
    pn_message_set_double  (m, "longitude", 19.0);
    pn_message_set_string  (m, "city", "Budapest");
    pn_message_set_double  (m, "weather_code", 3.0);
    pn_message_set_member  (m, "raw", json_from_string (
            "{\"current\":{\"is_day\":1}}", NULL));
    return m;
}

/* ------------------------------------------------------------------ */
/*  In the child                                                       */
/* ------------------------------------------------------------------ */

/* Shared with the parent, which reads it after the child has ended. */
typedef struct
{
    gchar step[256];         /* what the node is being fed */
    gchar problem[256];      /* the first thing found wrong, or "" */
    guint emits;
} Report;

static Report *report;       /* the one of this child */

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    /* Without the elements of a long vector, which Ramp makes of a huge N:
     * encoding a million of them each time would take most of the test. */
    PnVector *vec  = pn_message_resolve_vector (
            message, pn_message_get_member (message, "value"));
    gchar    *json = pn_message_serialize (
            message, vec == NULL || pn_vector_get_len (vec) <= 1000);

    (void) node;
    (void) user_data;
    report->emits++;
    if (json == NULL && report->problem[0] == '\0')
        g_snprintf (report->problem, sizeof report->problem,
                    "%s: the emitted message does not serialise",
                    report->step);
    g_free (json);
}

static void
feed (PnNode *node, gint input, gint round,
      const gchar *member, const Odd *odd)
{
    /* The rounds differ in what the gates and the RAM look at. */
    PnMessage *m = new_message (round == 1 ? 0.0 : input + 2.0,
                                round != 1, round == 1);

    if (odd != NULL)
        set_odd (m, member, odd);
    pn_node_receive_message_on_input (node, m, input);
    g_object_unref (m);
}

static void
set_property (PnNode *node, const gchar *name, const gchar *text)
{
    GParamSpec *pspec = g_object_class_find_property (
            G_OBJECT_GET_CLASS (node), name);
    GValue      value = G_VALUE_INIT;
    gdouble     number = g_ascii_strtod (text, NULL);

    g_assert (pspec != NULL);
    g_value_init (&value, pspec->value_type);
    switch (G_TYPE_FUNDAMENTAL (pspec->value_type))
    {
    case G_TYPE_STRING:  g_value_set_string  (&value, text);           break;
    case G_TYPE_DOUBLE:  g_value_set_double  (&value, number);         break;
    case G_TYPE_INT:     g_value_set_int     (&value, (gint) number);  break;
    case G_TYPE_UINT:    g_value_set_uint    (&value, (guint) number); break;
    case G_TYPE_BOOLEAN:
        g_value_set_boolean (&value, g_str_equal (text, "TRUE"));
        break;
    default:             g_assert_not_reached ();
    }
    g_object_set_property (G_OBJECT (node), name, &value);
    g_value_unset (&value);
}

/* Reads every property, as saving the document does: some nodes work out
 * the value of one from what they have received. */
static void
read_properties (PnNode *node)
{
    guint        n;
    guint        i;
    GParamSpec **pspecs = g_object_class_list_properties (
            G_OBJECT_GET_CLASS (node), &n);

    for (i = 0; i < n; i++)
    {
        GValue value = G_VALUE_INIT;

        if (!(pspecs[i]->flags & G_PARAM_READABLE))
            continue;
        g_value_init (&value, pspecs[i]->value_type);
        g_object_get_property (G_OBJECT (node), pspecs[i]->name, &value);
        g_value_unset (&value);
    }
    g_free (pspecs);
}

/* Feeds a fresh node @odd in @member on @input: as the very first message,
 * and again after sensible ones on all the inputs, which come after it too. */
static void
run_one (GType type, gint setting, GParamSpec *choice, gint choice_value,
         const gchar *member, const Odd *odd, gint input)
{
    PnNode *node = pn_node_factory_create_for_type (
            pn_node_factory_get_default (), type);
    gint    n;
    gint    i;
    gint    round;

    if (PN_IS_DEBUG (node))
        g_object_set (node, "target", PN_DEBUG_TARGET_DEBUG_VIEW, NULL);
    if (setting >= 0)
        set_property (node, settings[setting].property,
                      settings[setting].text);
    if (choice != NULL)
        g_object_set (node, choice->name, choice_value, NULL);

    g_signal_connect (node, "message", G_CALLBACK (on_message), NULL);

    n = pn_node_get_n_inputs (node);
    for (round = 0; round < 2; round++)
    {
        feed (node, input, round, member, odd);
        for (i = 0; i < n; i++)
            feed (node, i, round, NULL, NULL);
    }
    /* The last: the odd value is what the node is left with. */
    for (i = 0; i < n; i++)
        feed (node, i, round, member, odd);

    read_properties (node);

    /* Delays of a few milliseconds are waited for, longer ones are not. */
    if (setting >= 0 && g_str_equal (member, "value") &&
        g_str_has_suffix (settings[setting].property, "-ms"))
        g_usleep (6000);
    while (g_main_context_iteration (NULL, FALSE))
        ;
    g_object_unref (node);
}

/* Every odd value of @class for one way to set the node up. */
static void
run_setup (GType type, OddClass class, gint setting,
           GParamSpec *choice, gint choice_value)
{
    PnNode *node = pn_node_factory_create_for_type (
            pn_node_factory_get_default (), type);
    gint    n    = pn_node_get_n_inputs (node);
    guint   o;
    guint   m;
    gint    input;

    g_object_unref (node);

    for (o = 0; o < G_N_ELEMENTS (odds); o++)
    {
        if (odds[o].class != class)
            continue;
        for (m = 0; m < G_N_ELEMENTS (members); m++)
            for (input = 0; input < n; input++)
            {
                g_snprintf (report->step, sizeof report->step,
                            "%s in \"%s\" on input %d, with %s = %.60s",
                            odds[o].name, members[m], input,
                            setting >= 0 ? settings[setting].property :
                            choice != NULL ? choice->name : "settings",
                            setting >= 0 ? settings[setting].text :
                            choice != NULL ? g_enum_get_value (
                                    G_PARAM_SPEC_ENUM (choice)->enum_class,
                                    choice_value)->value_nick : "default");
                run_one (type, setting, choice, choice_value,
                         members[m], &odds[o], input);
            }
    }
}

/* The node as it comes, with each entry of the settings table, and with
 * each value of its enumerated properties: modes, formats, styles. */
static void
run_node (GType type, OddClass class)
{
    GObjectClass *klass = g_type_class_ref (type);
    GParamSpec  **pspecs;
    guint         n;
    guint         i;
    guint         v;

    run_setup (type, class, -1, NULL, 0);

    for (i = 0; i < G_N_ELEMENTS (settings); i++)
        if (g_str_equal (settings[i].type, g_type_name (type)))
            run_setup (type, class, (gint) i, NULL, 0);

    pspecs = g_object_class_list_properties (klass, &n);
    for (i = 0; i < n; i++)
    {
        /* The target of Debug is where the text goes, not what it is. */
        if (!G_IS_PARAM_SPEC_ENUM (pspecs[i]) ||
            !(pspecs[i]->flags & G_PARAM_WRITABLE) ||
            pspecs[i]->owner_type != type ||
            g_str_equal (pspecs[i]->name, "target"))
            continue;
        for (v = 0; v < G_PARAM_SPEC_ENUM (pspecs[i])->enum_class->n_values;
             v++)
            run_setup (type, class, -1, pspecs[i],
                       G_PARAM_SPEC_ENUM (pspecs[i])
                               ->enum_class->values[v].value);
    }
    g_free (pspecs);
    g_type_class_unref (klass);
}

/* ------------------------------------------------------------------ */
/*  In the parent                                                      */
/* ------------------------------------------------------------------ */

/* Starts the child that runs one node, and returns without waiting. */
static pid_t
start_node (GType type, OddClass class)
{
#ifndef __SANITIZE_ADDRESS__
    const struct rlimit memory  = { CHILD_MEMORY, CHILD_MEMORY };
#endif
    const struct rlimit no_core = { 0, 0 };
    pid_t               pid;

    memset (report, 0, sizeof *report);
    fflush (NULL);
    pid = fork ();
    g_assert (pid >= 0);
    if (pid > 0)
        return pid;

#ifndef __SANITIZE_ADDRESS__
    setrlimit (RLIMIT_AS, &memory);
#endif
    setrlimit (RLIMIT_CORE, &no_core);
    alarm (CHILD_SECONDS);
    g_log_set_always_fatal (g_log_set_always_fatal (G_LOG_FATAL_MASK) |
                            G_LOG_LEVEL_WARNING);
    run_node (type, class);
    _exit (0);
}

/* The checks of a node whose child has ended with @status. */
static void
check_node (GType type, const Report *result, int status)
{
    const gchar *name = g_type_name (type);

    if (WIFSIGNALED (status))
        g_printerr ("%s: %s by %s\n", name,
                    WTERMSIG (status) == SIGALRM ? "still running, stopped"
                                                 : "ended",
                    g_strsignal (WTERMSIG (status)));
    if (status != 0)
        g_printerr ("%s: %s\n", name, result->step);
    if (result->problem[0] != '\0')
        g_printerr ("%s: %s\n", name, result->problem);
    PN_CHECK (status == 0 && result->problem[0] == '\0');

    /* A node that never emits is hardly tested: it needs an entry in the
     * settings table. */
    if (!pn_node_factory_get_has_output (pn_node_factory_get_default (),
                                         type) ||
        is_listed (unprompted, G_N_ELEMENTS (unprompted), name))
        return;
    if (result->emits == 0)
        g_printerr ("%s: emitted nothing\n", name);
    PN_CHECK_CMPINT (result->emits, >, 0);
}

/* Runs every node, as many side by side as there are processors. */
static void
test_class (OddClass class)
{
    PnNodeFactory *factory = pn_node_factory_get_default ();
    const guint    n       = pn_node_factory_get_n_types (factory);
    const gsize    size    = n * sizeof (Report);
    pid_t         *pids    = g_new0 (pid_t, n);
    guint          running = 0;
    guint          next    = 0;
    guint          i;
    Report        *reports;

    reports = mmap (NULL, size, PROT_READ | PROT_WRITE,
                    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    g_assert (reports != MAP_FAILED);

    while (next < n || running > 0)
    {
        if (next < n && running < g_get_num_processors ())
        {
            GType type = pn_node_factory_get_type_at (factory, next);

            if (pn_node_factory_get_has_input (factory, type) &&
                !is_listed (impure, G_N_ELEMENTS (impure),
                            g_type_name (type)))
            {
                report     = &reports[next];
                pids[next] = start_node (type, class);
                running++;
            }
            next++;
        }
        else
        {
            int   status = 0;
            pid_t pid    = waitpid (-1, &status, 0);

            g_assert (pid > 0 || errno == EINTR);
            for (i = 0; pid > 0 && i < next; i++)
                if (pids[i] == pid)
                {
                    check_node (pn_node_factory_get_type_at (factory, i),
                                &reports[i], status);
                    pids[i] = 0;        /* may be given out again */
                    running--;
                    break;
                }
        }
    }

    munmap (reports, size);
    g_free (pids);
}

static void test_numbers (void) { test_class (ODD_NUMBER); }
static void test_texts   (void) { test_class (ODD_TEXT);   }
static void test_json    (void) { test_class (ODD_JSON);   }
static void test_vectors (void) { test_class (ODD_VECTOR); }

/* The names in the tables above are those of nodes that exist. */
static void
test_tables (void)
{
    PnNodeFactory *factory = pn_node_factory_get_default ();
    guint          i;

    for (i = 0; i < G_N_ELEMENTS (impure); i++)
        PN_CHECK (pn_node_factory_lookup (factory, impure[i])
                  != G_TYPE_INVALID);
    for (i = 0; i < G_N_ELEMENTS (unprompted); i++)
        PN_CHECK (pn_node_factory_lookup (factory, unprompted[i])
                  != G_TYPE_INVALID);
    for (i = 0; i < G_N_ELEMENTS (settings); i++)
        PN_CHECK (pn_node_factory_lookup (factory, settings[i].type)
                  != G_TYPE_INVALID);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-odd-input");

    pn_test_add ("tables",  test_tables);
    pn_test_add ("numbers", test_numbers);
    pn_test_add ("texts",   test_texts);
    pn_test_add ("json",    test_json);
    pn_test_add ("vectors", test_vectors);

    return pn_test_run ();
}
