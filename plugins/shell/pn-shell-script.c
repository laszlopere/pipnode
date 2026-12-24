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

/* ------------------------------------------------------------------ */
/*  PnShellScript — the multi-line sibling of PnShellCommand.          */
/*                                                                     */
/*  Runtime behaviour is, unless the script is to run for each         */
/*  message, identical to PnShellCommand (periodically                 */
/*  spawn `/bin/sh -c <body>` on the worker thread, local or ssh,      */
/*  emit data.success + data.output); the only differences are         */
/*  cosmetic — its own palette name and icon — and that the body is    */
/*  edited as a whole multi-line SCRIPT in a full-width GtkSourceView   */
/*  code editor with `sh` highlighting.  That editor is declared        */
/*  purely through the GTK-free PnSettingsSchema (PN_EDITOR_CODE +      */
/*  the new code-language hint), so this node — like the Rewrite       */
/*  node it borrows the pattern from — needs no GUI companion and       */
/*  runs headless under pipnode-run.                                   */
/* ------------------------------------------------------------------ */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pn-shell-script.h"
#include "pn-message.h"
#include "pn-settings-schema.h"
#include "pn-shell-host.h"
#include "pn-shell-output.h"
#include "pn-shell-run.h"
#include "pn-ssh-profile.h"
#include "pn-vault.h"

#include <json-glib/json-glib.h>
#include <string.h>

/* fa-file-code-o (U+F120's script cousin) keeps the steel-blue shell
 * family look while reading as "a script file" rather than a prompt. */
#define PN_SHELL_SCRIPT_NORMAL_ICON  "\xef\x87\x89"   /* fa-file-code-o U+F1C9 */

#define PN_SHELL_SCRIPT_DEFAULT_PERIOD 5u

/* Messages waiting for their run; more than that are dropped. */
#define PN_SHELL_SCRIPT_WAITING_MAX 100u

/* Bytes of the message in one environment variable.  Linux starts no
 * program with one of 128 KiB or more. */
#define PN_SHELL_SCRIPT_VAR_MAX (64u * 1024u)

/* A message that the script is to be run for. */
typedef struct
{
    gchar  *json;   /* for its standard input */
    gchar **vars;   /* for its environment, as "NAME=value" */
} PnScriptInput;

struct _PnShellScript
{
    PnAutoTrigger parent_instance;

    /* The worker thread reads @shell_script and @host while the main
     * thread may overwrite either via a property setter, so accesses
     * are serialised through @mutex.  Both strings are owned by the
     * node and freed in finalize. */
    GMutex  mutex;
    gchar  *shell_script;
    gchar  *host;

    /* How the script's output becomes the message: Text (output+success)
     * or JSON (parse stdout into the data bag).  Read on the worker
     * thread under @mutex, written on the main thread. */
    PnShellOutputFormat output_format;

    /* The optional SSH Login credential (item 47.4).  @auth_profile is the
     * picked profile id and is touched only on the main thread; @ssh_login
     * is the value snapshot resolved from it, read by the worker under
     * @mutex and refreshed on the main thread when the property or the
     * vault changes. */
    gchar      *auth_profile;
    PnSshLogin  ssh_login;

    /* Seconds a run may take; under @mutex. */
    gdouble     timeout_s;

    /* What makes the script run, and the messages (#PnScriptInput) it has
     * yet to run for; both under @mutex. */
    PnShellRunOn run_on;
    GQueue       waiting;

    /* Messages are being dropped; main thread only. */
    gboolean     overflow;
};

G_DEFINE_TYPE (PnShellScript, pn_shell_script, PN_TYPE_AUTO_TRIGGER)

enum {
    PROP_0,
    PROP_SHELL_SCRIPT,
    PROP_AUTH_PROFILE,
    PROP_HOST,
    PROP_OUTPUT_FORMAT,
    PROP_TIMEOUT_S,
    PROP_RUN_ON,
    N_PROPS,
};

static GParamSpec *props[N_PROPS];

GType
pn_shell_run_on_get_type (void)
{
    static gsize id = 0;

    if (g_once_init_enter (&id))
    {
        static const GEnumValue values[] = {
            { PN_SHELL_RUN_ON_PERIOD,  "PN_SHELL_RUN_ON_PERIOD",  "period" },
            { PN_SHELL_RUN_ON_MESSAGE, "PN_SHELL_RUN_ON_MESSAGE", "message" },
            { 0, NULL, NULL }
        };

        g_once_init_leave (&id, g_enum_register_static ("PnShellRunOn",
                                                        values));
    }

    return id;
}

/* ------------------------------------------------------------------ */
/*  Visual state                                                       */
/* ------------------------------------------------------------------ */

static void
apply_visual_state (
        PnShellScript *self,
        gboolean       configured)
{
    PnNode  *node = PN_NODE (self);
    PnColor  blue = { 0.42, 0.62, 0.86, 1.0 };

    /* Keep the healthy blue identity at all times; the red body + ❗
     * overlay for the unconfigured state is painted centrally by the
     * worksheet whenever has-error is set. */
    pn_node_set_color     (node, &blue);
    pn_node_set_icon      (node, PN_SHELL_SCRIPT_NORMAL_ICON);
    pn_node_set_error     (node, configured ? NULL
                                             : "No script is set.");
}

/* ------------------------------------------------------------------ */
/*  Script accessor (thread-safe)                                      */
/* ------------------------------------------------------------------ */

static gchar *
shell_dup_script_locked (PnShellScript *self)
{
    gchar *copy;

    g_mutex_lock (&self->mutex);
    copy = g_strdup (self->shell_script);
    g_mutex_unlock (&self->mutex);

    return copy;
}

static void
shell_set_script (
        PnShellScript *self,
        const gchar   *script)
{
    gchar    *old;
    gchar    *replacement;
    gboolean  configured;

    replacement = (script != NULL) ? g_strdup (script) : NULL;
    configured  = (script != NULL && *script != '\0');

    g_mutex_lock (&self->mutex);
    old = self->shell_script;
    self->shell_script = replacement;
    g_mutex_unlock (&self->mutex);

    g_free (old);

    apply_visual_state (self, configured);
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_SHELL_SCRIPT]);
}

static gchar *
shell_dup_host_locked (PnShellScript *self)
{
    gchar *copy;

    g_mutex_lock (&self->mutex);
    copy = g_strdup (self->host);
    g_mutex_unlock (&self->mutex);

    return copy;
}

static void
shell_set_host (
        PnShellScript *self,
        const gchar   *host)
{
    gchar *old;
    gchar *replacement;

    /* Keep an empty entry empty — an empty host means "local machine"
     * (see pn_shell_host_is_local) and the settings dialog shows the
     * real local name as a grey hint, so coercing "" to "localhost"
     * here would only fight the hint and discard the user's clear. */
    replacement = g_strdup ((host != NULL) ? host : PN_SHELL_HOST_DEFAULT);

    g_mutex_lock (&self->mutex);
    old = self->host;
    self->host = replacement;
    g_mutex_unlock (&self->mutex);

    g_free (old);
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_HOST]);
}

static PnShellOutputFormat
shell_get_output_format_locked (PnShellScript *self)
{
    PnShellOutputFormat fmt;

    g_mutex_lock (&self->mutex);
    fmt = self->output_format;
    g_mutex_unlock (&self->mutex);

    return fmt;
}

/* ------------------------------------------------------------------ */
/*  Messages to run the script for                                     */
/* ------------------------------------------------------------------ */

static void
script_input_free (gpointer data)
{
    PnScriptInput *input = data;

    g_free (input->json);
    g_strfreev (input->vars);
    g_free (input);
}

/* A number as a person would write it: 21.5, not 21.500000000000001. */
static gchar *
number_text (gdouble number)
{
    gchar text[G_ASCII_DTOSTR_BUF_SIZE];

    g_ascii_formatd (text, sizeof text, "%.15g", number);
    if (g_ascii_strtod (text, NULL) != number)
        g_ascii_dtostr (text, sizeof text, number);
    return g_strdup (text);
}

/* The member @name of the message's data as text, @fallback without it. */
static gchar *
member_text (PnMessage *message, const gchar *name, const gchar *fallback)
{
    JsonNode *member = pn_message_get_member (message, name);

    if (member == NULL || JSON_NODE_HOLDS_NULL (member))
        return g_strdup (fallback);

    if (JSON_NODE_HOLDS_VALUE (member))
        switch (json_node_get_value_type (member))
        {
        case G_TYPE_STRING:
            return g_strdup (json_node_get_string (member));
        case G_TYPE_BOOLEAN:
            return g_strdup (json_node_get_boolean (member) ? "1" : "0");
        case G_TYPE_INT64:
            return g_strdup_printf ("%" G_GINT64_FORMAT,
                                    json_node_get_int (member));
        case G_TYPE_DOUBLE:
            return number_text (json_node_get_double (member));
        default:
            break;
        }

    return json_to_string (member, FALSE);
}

/* "@name=@value", cut to what an environment variable may hold.  Takes
 * @value. */
static gchar *
make_var (const gchar *name, gchar *value)
{
    gchar *var;

    value[pn_shell_text_cut (value, strlen (value),
                             PN_SHELL_SCRIPT_VAR_MAX)] = '\0';
    var = g_strconcat (name, "=", value, NULL);
    g_free (value);
    return var;
}

static PnScriptInput *
script_input_new (PnMessage *message)
{
    PnScriptInput *input   = g_new0 (PnScriptInput, 1);
    JsonNode      *success = pn_message_get_member (message, "success");
    const gchar   *topic   = pn_message_get_topic (message);

    input->json    = pn_message_serialize (message, FALSE);
    input->vars    = g_new0 (gchar *, 5);
    input->vars[0] = make_var ("MESSAGE_TOPIC",
                               g_strdup (topic != NULL ? topic : ""));
    input->vars[1] = make_var ("MESSAGE_VALUE",
                               member_text (message, "value", "0"));
    input->vars[2] = make_var ("MESSAGE_OUTPUT",
                               member_text (message, "output", ""));
    input->vars[3] = g_strdup_printf (
            "MESSAGE_SUCCESS=%d",
            success != NULL && JSON_NODE_HOLDS_VALUE (success) &&
            json_node_get_value_type (success) == G_TYPE_BOOLEAN &&
            json_node_get_boolean (success));
    return input;
}

/* Main thread: line the message up for the worker. */
static void
pn_shell_script_receive (PnNode *node, PnMessage *message)
{
    PnShellScript *self = PN_SHELL_SCRIPT (node);
    PnScriptInput *input;
    gboolean       wanted;
    gboolean       full;

    g_mutex_lock (&self->mutex);
    wanted = self->run_on == PN_SHELL_RUN_ON_MESSAGE &&
             self->shell_script != NULL && *self->shell_script != '\0';
    full   = self->waiting.length >= PN_SHELL_SCRIPT_WAITING_MAX;
    g_mutex_unlock (&self->mutex);

    if (!wanted)
        return;

    if (full)
    {
        if (!self->overflow)
            pn_node_log_warning (node, "more than %u messages waiting for "
                                 "the script: dropping new ones",
                                 PN_SHELL_SCRIPT_WAITING_MAX);
        self->overflow = TRUE;
        pn_node_set_error (node, "The script does not keep up: messages are "
                                 "dropped.");
        return;
    }

    if (self->overflow)
    {
        self->overflow = FALSE;
        pn_node_set_error (node, NULL);
    }

    input = script_input_new (message);
    g_mutex_lock (&self->mutex);
    g_queue_push_tail (&self->waiting, input);
    g_mutex_unlock (&self->mutex);

    pn_auto_trigger_kick (PN_AUTO_TRIGGER (self));
}

static void
shell_drop_waiting (PnShellScript *self)
{
    g_mutex_lock (&self->mutex);
    g_queue_clear_full (&self->waiting, script_input_free);
    g_mutex_unlock (&self->mutex);
}

static void
shell_set_run_on (PnShellScript *self, PnShellRunOn run_on)
{
    PnNode   *node = PN_NODE (self);
    gboolean  configured;

    if (self->run_on == run_on)
        return;

    g_mutex_lock (&self->mutex);
    self->run_on = run_on;
    configured   = self->shell_script != NULL && *self->shell_script != '\0';
    g_mutex_unlock (&self->mutex);

    shell_drop_waiting (self);
    self->overflow = FALSE;
    apply_visual_state (self, configured);

    pn_auto_trigger_set_periodic (PN_AUTO_TRIGGER (self),
                                  run_on == PN_SHELL_RUN_ON_PERIOD);
    pn_node_set_n_inputs (node, run_on == PN_SHELL_RUN_ON_MESSAGE ? 1 : 0);
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_RUN_ON]);
}

/* ------------------------------------------------------------------ */
/*  Running the script (worker thread)                                 */
/*                                                                     */
/*  Spawn /bin/sh -c <script> so the user's whole multi-line script    */
/*  can use functions, loops, pipes, redirections and variable         */
/*  expansion without us having to tokenise it ourselves.              */
/* ------------------------------------------------------------------ */

/* ssh does not take our environment along, so set the message's variables
 * on the remote side, by a command that any login shell understands. */
static gchar *
remote_command (const gchar *script, gchar **vars)
{
    GString *command = g_string_new ("env");
    gchar   *quoted;

    for (; *vars != NULL; vars++)
    {
        quoted = g_shell_quote (*vars);
        g_string_append_printf (command, " %s", quoted);
        g_free (quoted);
    }

    quoted = g_shell_quote (script);
    g_string_append_printf (command, " /bin/sh -c %s", quoted);
    g_free (quoted);

    return g_string_free (command, FALSE);
}

/* Our environment with the message's variables. */
static gchar **
message_environ (gchar **vars)
{
    gchar **envp = g_get_environ ();

    for (; *vars != NULL; vars++)
    {
        const gchar *equals = strchr (*vars, '=');
        gchar       *name   = g_strndup (*vars, equals - *vars);

        envp = g_environ_setenv (envp, name, equals + 1, TRUE);
        g_free (name);
    }

    return envp;
}

/* Run the script once, for the message @input unless that is NULL, and
 * send on what comes of it. */
static void
shell_run_script (PnShellScript *self, PnScriptInput *input)
{
    PnAutoTrigger      *trigger     = PN_AUTO_TRIGGER (self);
    PnNode             *node        = PN_NODE (self);
    gchar              *script_raw  = shell_dup_script_locked (self);
    gchar              *script;
    gchar              *host        = shell_dup_host_locked (self);
    PnShellOutputFormat fmt         = shell_get_output_format_locked (self);
    PnShellResult       result;
    gdouble             timeout_s;
    PnMessage          *msg;
    const gchar        *base_argv[4];
    gchar             **argv;
    gchar             **envp        = NULL;
    PnSshLogin          login       = { 0 };
    const gchar        *target;

    /* Skip work entirely while the node is in its "configuration
     * required" state.  The visual marker on the canvas already tells
     * the user; emitting nothing keeps downstream nodes idle. */
    if (script_raw == NULL || *script_raw == '\0')
    {
        g_free (script_raw);
        g_free (host);
        return;
    }

    /* Interpolate ${nodeclass} / ${nodename} / ${hostname}; any other
     * ${...} is left for the login shell to expand (e.g. ${HOME}). */
    script = pn_node_expand_vars (node, script_raw);
    g_free (script_raw);

    /* Lift the resolved login snapshot for the worker.  A credential that
     * names a host decides where the script runs, whatever the node's own
     * host says. */
    pn_ssh_login_dup_locked (&self->mutex, &self->ssh_login, &login);
    target = pn_ssh_login_effective_host (&login, host);

    /* Local: spawn /bin/sh -c <script> directly so the whole script —
     * pipes, redirections, loops, here-docs and variable expansion —
     * runs as one shell program without us tokenising it.  Remote: hand
     * the script string to ssh as a single argv element so the remote
     * login shell (not us) interprets it, and so embedded spaces and
     * newlines survive sshd's argv-join-with-spaces behaviour intact. */
    if (pn_shell_host_is_local (target))
    {
        base_argv[0] = "/bin/sh";
        base_argv[1] = "-c";
        base_argv[2] = script;
        base_argv[3] = NULL;
        if (input != NULL)
            envp = message_environ (input->vars);
    }
    else
    {
        if (input != NULL)
        {
            gchar *command = remote_command (script, input->vars);

            g_free (script);
            script = command;
        }
        base_argv[0] = script;
        base_argv[1] = NULL;
    }

    argv = pn_shell_wrap_argv (target, &login, base_argv);

    g_mutex_lock (&self->mutex);
    timeout_s = self->timeout_s;
    g_mutex_unlock (&self->mutex);

    pn_shell_run (argv, envp, input != NULL ? input->json : NULL, timeout_s,
                  PN_SHELL_OUTPUT_MAX,
                  pn_auto_trigger_get_cancellable (trigger), &result);

    /* The node is going away: there is nobody left to tell. */
    if (result.end == PN_SHELL_RUN_CANCELLED)
        goto out;

    /* What is there to parse is not the whole output unless the program
     * ended by itself; report the failure as text then. */
    msg = pn_message_new (node, NULL);
    pn_shell_output_apply (msg,
                           result.end == PN_SHELL_RUN_EXITED
                           ? fmt : PN_SHELL_OUTPUT_TEXT,
                           pn_shell_result_success (&result),
                           result.status,
                           result.stdout_text,
                           result.stderr_text);

    pn_auto_trigger_emit_on_main (trigger, msg);

out:
    pn_shell_result_clear (&result);
    g_free (script);
    g_free (host);
    g_strfreev (argv);
    g_strfreev (envp);
    pn_ssh_login_clear (&login);
}

static void
pn_shell_script_trigger (PnAutoTrigger *trigger)
{
    PnShellScript *self        = PN_SHELL_SCRIPT (trigger);
    GCancellable  *cancellable = pn_auto_trigger_get_cancellable (trigger);
    PnShellRunOn   run_on;

    g_mutex_lock (&self->mutex);
    run_on = self->run_on;
    g_mutex_unlock (&self->mutex);

    if (run_on == PN_SHELL_RUN_ON_PERIOD)
    {
        shell_run_script (self, NULL);
        return;
    }

    /* One kick may stand for several messages. */
    while (!g_cancellable_is_cancelled (cancellable))
    {
        PnScriptInput *input;

        /* Disabled while messages were waiting: they are not for later. */
        if (pn_node_get_disabled (PN_NODE (self)))
        {
            shell_drop_waiting (self);
            break;
        }

        g_mutex_lock (&self->mutex);
        input = g_queue_pop_head (&self->waiting);
        g_mutex_unlock (&self->mutex);
        if (input == NULL)
            break;

        shell_run_script (self, input);
        script_input_free (input);
    }
}

/* ------------------------------------------------------------------ */
/*  Property plumbing                                                  */
/* ------------------------------------------------------------------ */

static void
pn_shell_script_get_property (
        GObject    *object,
        guint       prop_id,
        GValue     *value,
        GParamSpec *pspec)
{
    PnShellScript *self = PN_SHELL_SCRIPT (object);

    switch (prop_id)
    {
    case PROP_SHELL_SCRIPT:
        g_value_take_string (value, shell_dup_script_locked (self));
        break;
    case PROP_HOST:
        g_value_take_string (value, shell_dup_host_locked (self));
        break;
    case PROP_AUTH_PROFILE:
        g_value_set_string (value, self->auth_profile);
        break;
    case PROP_TIMEOUT_S:
        g_mutex_lock (&self->mutex);
        g_value_set_double (value, self->timeout_s);
        g_mutex_unlock (&self->mutex);
        break;
    case PROP_RUN_ON:
        g_value_set_enum (value, self->run_on);
        break;
    case PROP_OUTPUT_FORMAT:
        g_value_set_enum (value, shell_get_output_format_locked (self));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
pn_shell_script_set_property (
        GObject      *object,
        guint         prop_id,
        const GValue *value,
        GParamSpec   *pspec)
{
    PnShellScript *self = PN_SHELL_SCRIPT (object);

    switch (prop_id)
    {
    case PROP_SHELL_SCRIPT:
        shell_set_script (self, g_value_get_string (value));
        break;
    case PROP_HOST:
        shell_set_host (self, g_value_get_string (value));
        break;
    case PROP_AUTH_PROFILE:
        g_free (self->auth_profile);
        self->auth_profile = g_value_dup_string (value);
        pn_ssh_login_refresh (PN_NODE (self), "auth-profile",
                              &self->mutex, &self->ssh_login);
        break;
    case PROP_TIMEOUT_S:
        g_mutex_lock (&self->mutex);
        self->timeout_s = g_value_get_double (value);
        g_mutex_unlock (&self->mutex);
        break;
    case PROP_RUN_ON:
        shell_set_run_on (self, g_value_get_enum (value));
        break;
    case PROP_OUTPUT_FORMAT:
        g_mutex_lock (&self->mutex);
        self->output_format = g_value_get_enum (value);
        g_mutex_unlock (&self->mutex);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

/* ------------------------------------------------------------------ */
/*  GObject lifecycle                                                  */
/* ------------------------------------------------------------------ */

/* A profile was added / edited / removed in the vault: re-resolve our
 * login snapshot so the next sample uses the current credentials. */
static void
on_vault_changed (PnShellScript *self)
{
    pn_ssh_login_refresh (PN_NODE (self), "auth-profile",
                          &self->mutex, &self->ssh_login);
}

static void
pn_shell_script_finalize (GObject *object)
{
    PnShellScript *self = PN_SHELL_SCRIPT (object);

    g_clear_pointer (&self->shell_script, g_free);
    g_clear_pointer (&self->host,         g_free);
    g_clear_pointer (&self->auth_profile, g_free);
    pn_ssh_login_clear (&self->ssh_login);
    g_queue_clear_full (&self->waiting, script_input_free);
    g_mutex_clear (&self->mutex);

    G_OBJECT_CLASS (pn_shell_script_parent_class)->finalize (object);
}

static void
pn_shell_script_class_init (PnShellScriptClass *klass)
{
    GObjectClass       *object_class  = G_OBJECT_CLASS (klass);
    PnNodeClass        *node_class    = PN_NODE_CLASS (klass);
    PnAutoTriggerClass *trigger_class = PN_AUTO_TRIGGER_CLASS (klass);

    object_class->get_property = pn_shell_script_get_property;
    object_class->set_property = pn_shell_script_set_property;
    object_class->finalize     = pn_shell_script_finalize;
    node_class->receive        = pn_shell_script_receive;
    trigger_class->trigger     = pn_shell_script_trigger;

    node_class->palette_icon   = PN_SHELL_SCRIPT_NORMAL_ICON;
    node_class->class_name     = "Shell Script";
    node_class->icon           = PN_SHELL_SCRIPT_NORMAL_ICON;
    node_class->color          = (PnColor){ 0.42, 0.62, 0.86, 1.0 };
    node_class->category       = "Shell";
    node_class->has_input      = FALSE;
    node_class->has_output     = TRUE;

    props[PROP_SHELL_SCRIPT] = g_param_spec_string (
            "shell-script", "Shell Script",
            "Multi-line shell script to execute periodically via "
            "/bin/sh -c; while empty the node is marked as needing "
            "configuration and emits nothing",
            NULL,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_HOST] = g_param_spec_string (
            "host", "Host",
            "Hostname (or user@host) to run the script on.  An empty "
            "string (the default) or \"localhost\" runs locally; any "
            "other value routes the script through passwordless ssh "
            "(BatchMode=yes — a pre-installed key is required).",
            PN_SHELL_HOST_DEFAULT,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
    /* Show the local machine's name as a grey hint while the field is
     * blank, so the user sees where an empty host actually runs. */
    pn_param_spec_set_hostname_hint (props[PROP_HOST]);

    /* Optional SSH Login credential picker (item 47.4); sits next to the
     * host field, and wins over it when it names a host itself. */
    props[PROP_AUTH_PROFILE] = pn_ssh_auth_profile_param_spec ();

    props[PROP_OUTPUT_FORMAT] = g_param_spec_enum (
            "output-format", "Output Format",
            "How the script's output becomes the message.  Text: the "
            "combined stdout+stderr lands in data.output, the exit status "
            "in data.value.  JSON: stdout is parsed — a JSON object merges "
            "into the data bag (the script defines the payload), a bare "
            "number/value lands in data.value.",
            PN_TYPE_SHELL_OUTPUT_FORMAT, PN_SHELL_OUTPUT_TEXT,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_TIMEOUT_S] = pn_shell_timeout_param_spec ();

    props[PROP_RUN_ON] = g_param_spec_enum (
            "run-on", "Run On",
            "What makes the script run.  Period: the clock, every period "
            "seconds.  Message: each message on the input, one after the "
            "other; the script finds it as JSON on its standard input and "
            "in MESSAGE_TOPIC, MESSAGE_VALUE, MESSAGE_OUTPUT and "
            "MESSAGE_SUCCESS (1 or 0).",
            PN_TYPE_SHELL_RUN_ON, PN_SHELL_RUN_ON_PERIOD,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    g_object_class_install_properties (object_class, N_PROPS, props);

    /* Declarative settings schema, split across two tabs: a "Settings"
     * tab with when to run, the where/how-to-connect fields, the output
     * mode and the timeout, then a "Script" tab that is the
     * script body alone in a full-width GtkSourceView code editor with
     * `sh` syntax highlighting.  The editor gets its own last tab so it
     * can use the whole page; the tabs render in declaration order,
     * after PnAutoTrigger's own `period` tab, so "Script" is the
     * rightmost.
     *
     * Declaring named tabs makes the renderer own this class's settings
     * pages (the auto tab is skipped), so the non-script properties are
     * listed explicitly here.  The editor lives entirely in the GUI
     * tier's renderer, so this GTK-free description keeps the node
     * headless — no companion. */
    {
        PnSettingsSchema *schema = pn_settings_schema_new ();

        pn_settings_schema_tab (schema, "Settings");
        pn_settings_schema_row (schema, "run-on",        PN_EDITOR_AUTO);
        pn_settings_schema_row (schema, "auth-profile",  PN_EDITOR_AUTO);
        pn_settings_schema_row (schema, "host",          PN_EDITOR_AUTO);
        pn_settings_schema_row (schema, "output-format", PN_EDITOR_AUTO);
        pn_settings_schema_row (schema, "timeout-s",     PN_EDITOR_AUTO);

        pn_settings_schema_tab (schema, "Script");
        pn_settings_schema_row (schema, "shell-script", PN_EDITOR_CODE);
        pn_settings_schema_code_language (schema, "shell-script", "sh");
        pn_settings_schema_row_flags (schema, "shell-script",
                                      PN_ROW_FLAG_FULL_WIDTH);

        pn_node_class_set_settings_schema (PN_NODE_CLASS (klass), schema);
    }
}

static void
pn_shell_script_init (PnShellScript *self)
{
    PnNode *node = PN_NODE (self);

    g_mutex_init (&self->mutex);
    self->shell_script  = NULL;
    self->host          = g_strdup (PN_SHELL_HOST_DEFAULT);
    self->auth_profile  = g_strdup ("");
    self->ssh_login     = (PnSshLogin){ 0 };
    self->timeout_s     = PN_SHELL_TIMEOUT_DEFAULT;
    self->output_format = PN_SHELL_OUTPUT_TEXT;
    self->run_on        = PN_SHELL_RUN_ON_PERIOD;
    g_queue_init (&self->waiting);

    /* Keep the login snapshot current as the user edits credentials, and
     * seed it now (default ref "" -> primary SSH Login profile, or ambient
     * when none is configured). */
    g_signal_connect_object (pn_vault_get_default (), "changed",
                             G_CALLBACK (on_vault_changed), self,
                             G_CONNECT_SWAPPED);
    pn_ssh_login_refresh (node, "auth-profile", &self->mutex, &self->ssh_login);

    pn_node_set_class_name (node, "Shell Script");
    pn_node_set_has_input  (node, FALSE);
    pn_node_set_has_output (node, TRUE);

    pn_auto_trigger_set_period (PN_AUTO_TRIGGER (self),
                                PN_SHELL_SCRIPT_DEFAULT_PERIOD);

    apply_visual_state (self, FALSE);
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

PnShellScript *
pn_shell_script_new (void)
{
    return g_object_new (PN_TYPE_SHELL_SCRIPT, NULL);
}
