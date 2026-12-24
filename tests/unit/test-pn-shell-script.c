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

/* Unit tests for PnShellScript, the multi-line sibling of PnShellCommand.
 * The node has no worker thread here; where a script has to run, it is a
 * short local one that touches nothing, run on the calling thread.  The
 * contract:
 *
 *   - the shell-script / host properties default correctly and
 *     round-trip, including a genuinely multi-line body kept verbatim;
 *   - the node carries has-error while unconfigured and clears it once a
 *     script is set (the "configuration required" gate);
 *   - the node is an output-only source;
 *   - pn_node_expand_vars() interpolates the ${nodeclass}/${hostname}
 *     built-ins the trigger applies to the script while leaving an
 *     unrelated ${HOME} verbatim for the login shell;
 *   - the declarative settings schema gives the body a full-width
 *     PN_EDITOR_CODE editor highlighted as `sh`;
 *   - with run-on "message" the node has an input and runs the script once
 *     for each message, which the script can read;
 *   - a script of a peth-nodes worksheet is loaded that way.
 *
 * No host is contacted. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-flow.h"
#include "pn-node.h"
#include "pn-node-factory.h"
#include "pn-node-store.h"
#include "pn-settings-schema.h"
#include "pn-shell-output.h"
#include "pn-shell-script.h"
#include "pn-wire-store.h"

#include <json-glib/json-glib.h>
#include <string.h>

/* ---- properties -------------------------------------------------- */

static void
test_host_default_round_trip (void)
{
    PnShellScript *s    = pn_shell_script_new ();
    gchar         *host = NULL;

    /* Default host is the empty string — "run on the local machine",
     * never coerced to "localhost". */
    g_object_get (s, "host", &host, NULL);
    PN_CHECK_CMPSTR (host, ==, "");
    g_free (host);

    g_object_set (s, "host", "user@box", NULL);
    g_object_get (s, "host", &host, NULL);
    PN_CHECK_CMPSTR (host, ==, "user@box");
    g_free (host);

    /* Clearing the field stays cleared (empty != localhost). */
    g_object_set (s, "host", "", NULL);
    g_object_get (s, "host", &host, NULL);
    PN_CHECK_CMPSTR (host, ==, "");
    g_free (host);

    g_object_unref (s);
}

static void
test_script_round_trip (void)
{
    PnShellScript *s      = pn_shell_script_new ();
    const gchar   *body   =
        "#!/bin/sh\n"
        "for f in *.log; do\n"
        "  echo \"$f\"\n"
        "done\n";
    gchar         *script = NULL;

    /* A fresh node has no script configured. */
    g_object_get (s, "shell-script", &script, NULL);
    PN_CHECK (script == NULL);
    g_free (script);

    /* A multi-line body round-trips byte-for-byte (newlines kept). */
    g_object_set (s, "shell-script", body, NULL);
    g_object_get (s, "shell-script", &script, NULL);
    PN_CHECK_CMPSTR (script, ==, body);
    g_free (script);

    g_object_unref (s);
}

static void
test_has_error_gate (void)
{
    PnShellScript *s = pn_shell_script_new ();

    /* Unconfigured (empty script) → the node flags itself for the
     * worksheet's central red/❗ overlay. */
    PN_CHECK (pn_node_get_has_error (PN_NODE (s)));

    g_object_set (s, "shell-script", "echo hi\n", NULL);
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (s)));

    /* Clearing it back to empty re-arms the error. */
    g_object_set (s, "shell-script", "", NULL);
    PN_CHECK (pn_node_get_has_error (PN_NODE (s)));

    g_object_unref (s);
}

static void
test_is_a_source (void)
{
    /* Contract metadata: an output-only source that takes no input. */
    PnShellScript *s = pn_shell_script_new ();

    PN_CHECK (pn_node_get_has_output (PN_NODE (s)));
    PN_CHECK_FALSE (pn_node_get_has_input (PN_NODE (s)));

    g_object_unref (s);
}

static void
test_expand_vars (void)
{
    /* The trigger runs the script through pn_node_expand_vars before
     * spawning it: the ${nodeclass}/${hostname} built-ins resolve while
     * an unrelated ${HOME} is left for the login shell to expand. */
    PnShellScript *s = pn_shell_script_new ();
    gchar         *out;

    out = pn_node_expand_vars (PN_NODE (s), "echo ${nodeclass}");
    PN_CHECK_CMPSTR (out, ==, "echo Shell Script");
    g_free (out);

    out = pn_node_expand_vars (PN_NODE (s), "ls ${HOME}");
    PN_CHECK_CMPSTR (out, ==, "ls ${HOME}");
    g_free (out);

    out = pn_node_expand_vars (PN_NODE (s), "ping ${hostname}");
    {
        gchar *expect = g_strconcat ("ping ", g_get_host_name (), NULL);
        PN_CHECK_CMPSTR (out, ==, expect);
        g_free (expect);
    }
    g_free (out);

    g_object_unref (s);
}

static void
test_output_format_round_trip (void)
{
    PnShellScript      *s   = pn_shell_script_new ();
    PnShellOutputFormat fmt;

    /* Defaults to Text (the historical behaviour). */
    g_object_get (s, "output-format", &fmt, NULL);
    PN_CHECK_CMPINT (fmt, ==, PN_SHELL_OUTPUT_TEXT);

    g_object_set (s, "output-format", PN_SHELL_OUTPUT_JSON, NULL);
    g_object_get (s, "output-format", &fmt, NULL);
    PN_CHECK_CMPINT (fmt, ==, PN_SHELL_OUTPUT_JSON);

    g_object_unref (s);
}

/* ---- settings schema (GTK-free description) ---------------------- */

static void
test_schema_code_editor (void)
{
    /* The class declares two tabs: a "Settings" tab (SSH login +
     * host + output mode) first, then a "Script" tab whose sole row edits
     * the body as a full-width `sh`-highlighted code editor — its own
     * last page.  The schema is GTK-free data, so this needs no GUI. */
    PnShellScript    *s      = pn_shell_script_new ();
    PnNodeClass      *klass  = PN_NODE_GET_CLASS (s);
    PnSettingsSchema *schema = pn_node_class_get_settings_schema (klass);

    PN_CHECK (schema != NULL);
    PN_CHECK (pn_settings_schema_has_tabs (schema));
    PN_CHECK_CMPINT (pn_settings_schema_get_n_tabs (schema), ==, 2);

    /* Tab 0 — "Settings": where/how to connect, then output mode. */
    PN_CHECK_CMPSTR (pn_settings_schema_get_tab_title (schema, 0),
                     ==, "Settings");
    PN_CHECK_CMPSTR (pn_settings_schema_row_prop (schema, 0, 0),
                     ==, "run-on");
    PN_CHECK_CMPSTR (pn_settings_schema_row_prop (schema, 0, 1),
                     ==, "auth-profile");
    PN_CHECK_CMPSTR (pn_settings_schema_row_prop (schema, 0, 2),
                     ==, "host");
    PN_CHECK_CMPSTR (pn_settings_schema_row_prop (schema, 0, 3),
                     ==, "output-format");
    PN_CHECK_CMPSTR (pn_settings_schema_row_prop (schema, 0, 4),
                     ==, "timeout-s");

    /* Tab 1 — "Script": the code editor alone, full width, `sh`-lit. */
    PN_CHECK_CMPSTR (pn_settings_schema_get_tab_title (schema, 1),
                     ==, "Script");
    PN_CHECK_CMPSTR (pn_settings_schema_row_prop (schema, 1, 0),
                     ==, "shell-script");
    PN_CHECK_CMPINT (pn_settings_schema_row_kind (schema, 1, 0),
                     ==, PN_EDITOR_CODE);
    PN_CHECK_CMPSTR (pn_settings_schema_row_code_language (schema, 1, 0),
                     ==, "sh");
    PN_CHECK ((pn_settings_schema_row_get_flags (schema, 1, 0)
               & PN_ROW_FLAG_FULL_WIDTH) != 0);

    g_object_unref (s);
}

/* ---- one run per message ----------------------------------------- */

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    (void) node;
    g_ptr_array_add (user_data, g_object_ref (message));
}

/* A node without a worker thread that runs @script per message; what it
 * sends is added to @got. */
static PnShellScript *
message_script (const gchar *script, GPtrArray *got)
{
    PnShellScript *s = g_object_new (PN_TYPE_SHELL_SCRIPT,
                                     "autostart", FALSE,
                                     "run-on", PN_SHELL_RUN_ON_MESSAGE,
                                     "shell-script", script, NULL);

    pn_node_set_name (PN_NODE (s), "Run");
    g_signal_connect (s, "message", G_CALLBACK (on_message), got);
    return s;
}

static void
send_number (PnShellScript *s, gdouble value)
{
    PnMessage *msg = pn_message_new (NULL, "/a/topic");

    pn_message_set_double  (msg, "value", value);
    pn_message_set_string  (msg, "output", "it's\n$HOME");
    pn_message_set_boolean (msg, "success", TRUE);
    pn_node_receive_message (PN_NODE (s), msg);
    g_object_unref (msg);
}

static const gchar *
got_output (GPtrArray *got, guint i)
{
    return i < got->len ? pn_test_str (got->pdata[i], "output") : NULL;
}

static void
test_run_on_input (void)
{
    PnShellScript *s = g_object_new (PN_TYPE_SHELL_SCRIPT,
                                     "autostart", FALSE, NULL);
    PnShellRunOn   run_on;

    g_object_get (s, "run-on", &run_on, NULL);
    PN_CHECK_CMPINT (run_on, ==, PN_SHELL_RUN_ON_PERIOD);
    PN_CHECK_CMPINT (pn_node_get_n_inputs (PN_NODE (s)), ==, 0);

    g_object_set (s, "run-on", PN_SHELL_RUN_ON_MESSAGE, NULL);
    PN_CHECK_CMPINT (pn_node_get_n_inputs (PN_NODE (s)), ==, 1);
    PN_CHECK (pn_node_get_has_input (PN_NODE (s)));

    g_object_set (s, "run-on", PN_SHELL_RUN_ON_PERIOD, NULL);
    PN_CHECK_CMPINT (pn_node_get_n_inputs (PN_NODE (s)), ==, 0);
    PN_CHECK_FALSE (pn_node_get_has_input (PN_NODE (s)));

    g_object_unref (s);
}

static void
test_message_to_script (void)
{
    GPtrArray     *got = g_ptr_array_new_with_free_func (g_object_unref);
    PnShellScript *s   = message_script (
            "echo \"$MESSAGE_TOPIC $MESSAGE_VALUE $MESSAGE_SUCCESS "
            "${nodename}\"; echo \"$MESSAGE_OUTPUT\"; echo =; cat", got);
    JsonParser    *parser = json_parser_new ();
    const gchar   *output;
    const gchar   *json;

    /* Without a message there is nothing to do. */
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (s));
    PN_CHECK_CMPINT (got->len, ==, 0);

    send_number (s, 21.5);
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (s));
    PN_CHECK_CMPINT (got->len, ==, 1);

    output = got_output (got, 0);
    PN_CHECK (output != NULL && g_str_has_prefix (
            output, "/a/topic 21.5 1 Run\nit's\n$HOME\n=\n"));
    json = output != NULL ? strstr (output, "=\n") : NULL;
    PN_CHECK (json != NULL &&
              json_parser_load_from_data (parser, json + 2, -1, NULL));
    if (json_parser_get_root (parser) != NULL)
    {
        JsonObject *root = json_node_get_object (
                json_parser_get_root (parser));
        JsonObject *data = json_object_get_object_member (root, "data");

        PN_CHECK_CMPSTR (json_object_get_string_member (root, "topic"),
                         ==, "/a/topic");
        PN_CHECK_NEAR (json_object_get_double_member (data, "value"),
                       21.5, 1e-9);
        PN_CHECK_CMPSTR (json_object_get_string_member (data, "output"),
                         ==, "it's\n$HOME");
    }

    g_object_unref (parser);
    g_object_unref (s);
    g_ptr_array_unref (got);
}

static void
test_message_values (void)
{
    GPtrArray     *got = g_ptr_array_new_with_free_func (g_object_unref);
    PnShellScript *s   = message_script (
            "printf %s \"$MESSAGE_VALUE,$MESSAGE_SUCCESS,"
            "${#MESSAGE_OUTPUT}\"", got);
    PnMessage     *msg;
    gchar         *big = g_strnfill (300 * 1000, 'x');

    send_number (s, 3.0);

    msg = pn_message_new (NULL, NULL);          /* nothing in it */
    pn_node_receive_message (PN_NODE (s), msg);
    g_object_unref (msg);

    msg = pn_message_new (NULL, NULL);
    pn_message_set_boolean (msg, "value", TRUE);
    pn_message_set_string  (msg, "output", big);    /* more than fits */
    pn_node_receive_message (PN_NODE (s), msg);
    g_object_unref (msg);

    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (s));
    PN_CHECK_CMPSTR (got_output (got, 0), ==, "3,1,10");
    PN_CHECK_CMPSTR (got_output (got, 1), ==, "0,0,0");
    PN_CHECK_CMPSTR (got_output (got, 2), ==, "1,0,65536");

    g_free (big);
    g_object_unref (s);
    g_ptr_array_unref (got);
}

/* A run that was killed is reported as text, whatever the format. */
static void
test_status_in_value (void)
{
    GPtrArray     *got = g_ptr_array_new_with_free_func (g_object_unref);
    PnShellScript *s   = message_script ("echo no; exit 3", got);

    send_number (s, 1);
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (s));

    g_object_set (s, "shell-script", "echo 7; exec sleep 30",
                  "output-format", PN_SHELL_OUTPUT_JSON,
                  "timeout-s", 1.0, NULL);
    send_number (s, 1);
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (s));

    PN_CHECK_CMPINT (got->len, ==, 2);
    if (got->len == 2)
    {
        PN_CHECK_NEAR (pn_test_num (got->pdata[0], "value"), 3.0, 1e-9);
        PN_CHECK_FALSE (pn_test_bool (got->pdata[0], "success"));
        PN_CHECK_CMPSTR (got_output (got, 0), ==, "no\n");
        PN_CHECK_NEAR (pn_test_num (got->pdata[1], "value"), -9.0, 1e-9);
        PN_CHECK_FALSE (pn_test_bool (got->pdata[1], "success"));
        PN_CHECK_CMPSTR (got_output (got, 1), ==,
                         "7\n(killed: still running after 1 s)\n");
    }

    g_object_unref (s);
    g_ptr_array_unref (got);
}

/* With the worker thread: one after the other, in the order they came. */
static void
test_messages_in_order (void)
{
    GPtrArray     *got = g_ptr_array_new_with_free_func (g_object_unref);
    PnShellScript *s   = g_object_new (
            PN_TYPE_SHELL_SCRIPT, "run-on", PN_SHELL_RUN_ON_MESSAGE,
            "shell-script", "sleep 0.$((3 - MESSAGE_VALUE)); "
                            "printf %s \"$MESSAGE_VALUE\"", NULL);
    guint          i;

    g_signal_connect (s, "message", G_CALLBACK (on_message), got);
    for (i = 1; i <= 3; i++)
        send_number (s, i);
    for (i = 0; i < 1000 && got->len < 3; i++)
    {
        while (g_main_context_iteration (NULL, FALSE))
            ;
        g_usleep (10 * 1000);
    }

    PN_CHECK_CMPINT (got->len, ==, 3);
    PN_CHECK_CMPSTR (got_output (got, 0), ==, "1");
    PN_CHECK_CMPSTR (got_output (got, 1), ==, "2");
    PN_CHECK_CMPSTR (got_output (got, 2), ==, "3");

    g_object_unref (s);
    g_ptr_array_unref (got);
}

static void
test_too_many_waiting (void)
{
    GPtrArray     *got = g_ptr_array_new_with_free_func (g_object_unref);
    PnShellScript *s   = message_script (":", got);
    guint          i;

    for (i = 0; i < 100; i++)
        send_number (s, i);
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (s)));

    send_number (s, 100);
    send_number (s, 101);
    PN_CHECK (pn_node_get_has_error (PN_NODE (s)));
    PN_CHECK_CMPINT (pn_node_get_log (PN_NODE (s))->len, ==, 1);

    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (s));
    PN_CHECK_CMPINT (got->len, ==, 100);

    /* There is room again. */
    send_number (s, 102);
    PN_CHECK_FALSE (pn_node_get_has_error (PN_NODE (s)));

    /* What waits is not for the clock. */
    g_object_set (s, "run-on", PN_SHELL_RUN_ON_PERIOD, NULL);
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (s));
    PN_CHECK_CMPINT (got->len, ==, 101);

    g_object_unref (s);
    g_ptr_array_unref (got);
}

/* ---- worksheet files --------------------------------------------- */

#define UUID_A "00000000-0000-4000-8000-00000000000a"
#define UUID_B "00000000-0000-4000-8000-00000000000b"

/* Loads a script node with these properties, wired to an Inject. */
static PnFlow *
load_script (const gchar *properties)
{
    PnFlow *flow = pn_flow_new ();
    gchar  *json = g_strdup_printf (
            "{\"format\": \"pipnode\", \"version\": 1, \"nodes\": ["
            "  {\"type\": \"PnInject\", \"uuid\": \"" UUID_A "\"},"
            "  {\"type\": \"PnShellScript\", \"uuid\": \"" UUID_B "\","
            "   \"properties\": {%s}}],"
            " \"connections\": [{\"source_id\": \"" UUID_A "\","
            "                    \"target_id\": \"" UUID_B "\"}]}",
            properties);

    PN_CHECK (pn_flow_load_from_data (flow, json, NULL));
    g_free (json);
    return flow;
}

static PnShellRunOn
loaded_run_on (PnFlow *flow)
{
    PnShellRunOn run_on;

    g_object_get (pn_node_store_get_node (pn_flow_get_nodes (flow), 1),
                  "run-on", &run_on, NULL);
    return run_on;
}

static void
test_load_peth_script (void)
{
    PnFlow *flow = load_script ("\"output-format\": \"text\","
                                "\"timeout-s\": 5");
    PnFlow *again;
    gchar  *saved;
    gdouble timeout;

    /* No period: from peth-nodes, where a script runs per message. */
    PN_CHECK_CMPINT (loaded_run_on (flow), ==, PN_SHELL_RUN_ON_MESSAGE);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 1);
    g_object_get (pn_node_store_get_node (pn_flow_get_nodes (flow), 1),
                  "timeout-s", &timeout, NULL);
    PN_CHECK_NEAR (timeout, 5.0, 1e-9);

    /* It stays so when we save it, now with a period. */
    saved = pn_flow_to_string (flow);
    PN_CHECK (strstr (saved, "\"period\"") != NULL);
    again = pn_flow_new ();
    PN_CHECK (pn_flow_load_from_data (again, saved, NULL));
    PN_CHECK_CMPINT (loaded_run_on (again), ==, PN_SHELL_RUN_ON_MESSAGE);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (again)),
                     ==, 1);

    g_free (saved);
    g_object_unref (again);
    g_object_unref (flow);
}

static void
test_load_own_script (void)
{
    PnFlow *flow = load_script ("\"period\": 7");

    PN_CHECK_CMPINT (loaded_run_on (flow), ==, PN_SHELL_RUN_ON_PERIOD);
    PN_CHECK_CMPINT (pn_wire_store_get_length (pn_flow_get_wires (flow)),
                     ==, 0);
    g_object_unref (flow);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-shell-script");
    pn_test_add ("host_round_trip",   test_host_default_round_trip);
    pn_test_add ("script_round_trip", test_script_round_trip);
    pn_test_add ("has_error_gate",    test_has_error_gate);
    pn_test_add ("is_a_source",       test_is_a_source);
    pn_test_add ("expand_vars",       test_expand_vars);
    pn_test_add ("output_format_round_trip", test_output_format_round_trip);
    pn_test_add ("schema_code_editor", test_schema_code_editor);
    pn_test_add ("run_on_input",      test_run_on_input);
    pn_test_add ("message_to_script", test_message_to_script);
    pn_test_add ("message_values",    test_message_values);
    pn_test_add ("status_in_value",   test_status_in_value);
    pn_test_add ("messages_in_order", test_messages_in_order);
    pn_test_add ("too_many_waiting",  test_too_many_waiting);
    pn_test_add ("load_peth_script",  test_load_peth_script);
    pn_test_add ("load_own_script",   test_load_own_script);

    pn_node_factory_register (pn_node_factory_get_default (),
                              PN_TYPE_SHELL_SCRIPT);
    return pn_test_run ();
}
