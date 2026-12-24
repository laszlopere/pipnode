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

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pn-tmux-monitor.h"
#include "pn-message.h"
#include "pn-shell-host.h"
#include "pn-shell-run.h"
#include "pn-ssh-profile.h"
#include "pn-vault.h"

#include <string.h>

/* fa-television U+F26C — close enough to a terminal-y "session" glyph
 * within the FA-4 set the canvas font ships. */
#define PN_TMUX_MONITOR_NORMAL_ICON  "\xef\x89\xac"

#define PN_TMUX_MONITOR_DEFAULT_PERIOD     5u
#define PN_TMUX_MONITOR_DEFAULT_LINE_LIMIT 50u
#define PN_TMUX_MONITOR_LINE_LIMIT_MAX     100000u

struct _PnTmuxMonitor
{
    PnAutoTrigger parent_instance;

    /* All four scalar settings, the runtime state, and the cached
     * session list ride on @mutex.  The session-enumerator worker
     * and the periodic auto-trigger worker both touch this struct
     * from non-main threads while property setters can fire on the
     * main thread, so every read or write goes through it. */
    GMutex      mutex;
    gchar      *host;
    gchar      *tmux_session;
    guint       line_limit;

    /* Latest sessions list captured by the enumerator thread.  NULL
     * means "no enumeration has finished yet" (the dialog falls back
     * to showing only the currently-configured value); a non-NULL
     * empty strv (just a trailing NULL) means "the enumerator ran
     * but the host has no sessions" — distinct so the combobox can
     * surface the empty state without flicker. */
    gchar     **sessions_cache;

    /* Settings-dialog runtime state.  `busy` flips while an
     * enumerator thread is in flight (the host dialog watches
     * notify::busy and overlays its spinner accordingly).  `last_error`
     * is non-empty when the most recent enumeration failed and feeds
     * the red status row in the per-class tab. */
    gboolean    busy;
    gchar      *last_error;

    /* Detached one-shot enumerator generation counter.  Every
     * `host` change bumps it; the enumerator captures the value it
     * was started with and its idle callback drops its result on the
     * floor when a newer enumeration has already taken over.  Stays
     * outside the mutex so the idle callback can compare without
     * waiting on whichever critical section is in progress. */
    gint        enum_gen;

    /* Previous tick's capture-pane output, kept so each emitted
     * message carries only the *new* lines since the last tick (the
     * delta), rather than the full pane the tmux command keeps
     * re-handing us.  Touched from the auto-trigger worker thread
     * via @mutex; reset to NULL whenever the host or session is
     * changed so a switch doesn't diff the new target's content
     * against unrelated history. */
    gchar      *prev_output;

    /* Text of the last *failed* capture we emitted downstream.  Now
     * that the node retries forever, a persistent failure (no server,
     * dead session, ssh down) would otherwise re-send the same error
     * message every tick — so we latch it here and stay quiet until
     * the error text changes or a capture succeeds.  Worker-thread-
     * only via @mutex; reset alongside prev_output on a target change. */
    gchar      *last_failure;

    /* Optional SSH Login credential (item 47.4): @auth_profile is the
     * picked profile id (main thread only); @ssh_login is the value
     * snapshot both worker threads (enumerator + auto-trigger) read under
     * @mutex, refreshed on the main thread when the property or the vault
     * changes. */
    gchar      *auth_profile;
    PnSshLogin  ssh_login;

    /* Seconds a run may take; under @mutex. */
    gdouble     timeout_s;
};

G_DEFINE_TYPE (PnTmuxMonitor, pn_tmux_monitor, PN_TYPE_AUTO_TRIGGER)

enum {
    PROP_0,
    PROP_AUTH_PROFILE,
    PROP_HOST,
    PROP_TMUX_SESSION,
    PROP_LINE_LIMIT,
    PROP_BUSY,
    PROP_LAST_ERROR,
    PROP_SESSIONS,
    PROP_TIMEOUT_S,
    N_PROPS,
};

static GParamSpec *props[N_PROPS];

/* ------------------------------------------------------------------ */
/*  Visual state                                                       */
/* ------------------------------------------------------------------ */

static void
apply_visual_state (PnTmuxMonitor *self,
                    gboolean       configured)
{
    PnNode  *node = PN_NODE (self);
    PnColor  blue = { 0.42, 0.62, 0.86, 1.0 };

    /* Keep the healthy blue identity at all times; the red body + ❗
     * overlay for the unconfigured state is painted centrally by the
     * worksheet whenever has-error is set. */
    pn_node_set_color     (node, &blue);
    pn_node_set_icon      (node, PN_TMUX_MONITOR_NORMAL_ICON);
    pn_node_set_error     (node, configured ? NULL
                                             : "No tmux session is selected.");
}

/* Forward declaration — the delta-baseline reset is needed from the
 * host and session setters but is defined near the trigger that
 * actually uses it. */
static void tm_reset_prev_output (PnTmuxMonitor *self);

/* Forward declaration — the host setter clears the session selection
 * on a host change (the session belongs to the old host); the setter
 * itself is defined just below. */
static void tm_set_session (PnTmuxMonitor *self, const gchar *session);

/* ------------------------------------------------------------------ */
/*  Thread-safe accessors                                              */
/* ------------------------------------------------------------------ */

static gchar *
tm_dup_host_locked (PnTmuxMonitor *self)
{
    gchar *copy;
    g_mutex_lock (&self->mutex);
    copy = g_strdup (self->host);
    g_mutex_unlock (&self->mutex);
    return copy;
}

static gchar *
tm_dup_session_locked (PnTmuxMonitor *self)
{
    gchar *copy;
    g_mutex_lock (&self->mutex);
    copy = g_strdup (self->tmux_session);
    g_mutex_unlock (&self->mutex);
    return copy;
}

static guint
tm_get_line_limit_locked (PnTmuxMonitor *self)
{
    guint n;
    g_mutex_lock (&self->mutex);
    n = self->line_limit;
    g_mutex_unlock (&self->mutex);
    return n;
}

/* ------------------------------------------------------------------ */
/*  Argv wrapper that survives the remote shell                        */
/*                                                                     */
/*  pn_shell_wrap_argv() drops the literal argv after `host` for ssh   */
/*  to forward, and ssh joins those tokens with single spaces before   */
/*  handing the result to the remote login shell.  That means any      */
/*  argv element containing a character the receiving shell treats as  */
/*  syntax — for tmux's format strings the killer is `#` (line         */
/*  comment) — is re-interpreted on the other side: e.g. our argv      */
/*  ["tmux","list-sessions","-F","#S"] turns into `tmux list-sessions  */
/*  -F #S`, the remote shell trims everything from the `#` onward,     */
/*  and tmux reports "command list-sessions: -F expects an argument".  */
/*                                                                     */
/*  Wrap each element with g_shell_quote() and concatenate into one    */
/*  string, then pass *that* as the single argv element to                */
/*  pn_shell_wrap_argv: the remote shell un-quotes it back into the    */
/*  argv we built locally.  The local branch stays on the literal      */
/*  argv since g_spawn_sync() does not go through any shell.           */
/* ------------------------------------------------------------------ */

static gchar **
tm_build_argv (const gchar      *host,
               const PnSshLogin *login,
               const gchar * const *base_argv)
{
    if (pn_shell_host_is_local (host))
        return pn_shell_wrap_argv (host, login, base_argv);

    {
        GString     *cmd = g_string_new (NULL);
        const gchar *wrap[2];
        gchar      **out;
        guint        i;

        for (i = 0; base_argv[i] != NULL; i++)
        {
            gchar *q = g_shell_quote (base_argv[i]);
            if (i > 0)
                g_string_append_c (cmd, ' ');
            g_string_append (cmd, q);
            g_free (q);
        }

        wrap[0] = cmd->str;
        wrap[1] = NULL;
        out = pn_shell_wrap_argv (host, login, wrap);
        g_string_free (cmd, TRUE);
        return out;
    }
}

/* ------------------------------------------------------------------ */
/*  Session enumerator                                                 */
/*                                                                     */
/*  One-shot worker started from the `host` setter (so editing a       */
/*  remote host re-fetches its session list, and so the combobox       */
/*  refresh that follows a worksheet load happens automatically the    */
/*  first time the deserialiser writes the property).  The worker      */
/*  runs `tmux list-sessions -F '#S'` either locally or via ssh,       */
/*  parses the output into a strv, and posts a result back to the      */
/*  main loop where the property notifies fire on the right thread.    */
/* ------------------------------------------------------------------ */

typedef struct
{
    PnTmuxMonitor  *self;       /* strong ref */
    gint            gen;
    gchar         **sessions;   /* NULL when the enumeration failed */
    gchar          *error;      /* NULL on success */
} PnTmuxEnumResult;

static void
enum_result_free (gpointer data)
{
    PnTmuxEnumResult *r = data;
    if (r == NULL)
        return;
    g_clear_pointer (&r->sessions, g_strfreev);
    g_clear_pointer (&r->error,    g_free);
    g_clear_object  (&r->self);
    g_free (r);
}

static gboolean
enum_result_deliver (gpointer data)
{
    PnTmuxEnumResult *r           = data;
    PnTmuxMonitor    *self        = r->self;
    gboolean          want_notify_error = FALSE;
    gboolean          want_notify_busy  = FALSE;
    /* The deliver always replaces (success) or clears (failure) the
     * cache, so the observable session list may have changed — the
     * settings dialog's session combo reads the GTK-free `sessions`
     * property and repopulates on notify::sessions (the companion GUI
     * module cannot reach the private cache across G_MODULE_BIND_LOCAL,
     * so the property is the read seam). */
    gboolean          want_notify_sessions = TRUE;

    /* A newer enumeration has already started — drop this stale
     * result rather than letting it overwrite the fresher one's
     * cache or status. */
    if (g_atomic_int_get (&self->enum_gen) != r->gen)
        return G_SOURCE_REMOVE;

    g_mutex_lock (&self->mutex);

    if (r->sessions != NULL)
    {
        g_clear_pointer (&self->sessions_cache, g_strfreev);
        self->sessions_cache = r->sessions;
        r->sessions = NULL;          /* ownership transferred */
    }
    else
    {
        /* Failure: forget any older cache so the combo doesn't show
         * sessions that may not exist on the new host. */
        g_clear_pointer (&self->sessions_cache, g_strfreev);
    }

    {
        const gchar *new_err = r->error != NULL ? r->error : "";
        const gchar *old_err = self->last_error != NULL
                               ? self->last_error : "";
        if (g_strcmp0 (new_err, old_err) != 0)
        {
            g_free (self->last_error);
            self->last_error = (r->error != NULL)
                               ? g_strdup (r->error) : NULL;
            want_notify_error = TRUE;
        }
    }

    if (self->busy)
    {
        self->busy = FALSE;
        want_notify_busy = TRUE;
    }

    g_mutex_unlock (&self->mutex);

    if (want_notify_error)
        g_object_notify_by_pspec (G_OBJECT (self), props[PROP_LAST_ERROR]);
    if (want_notify_busy)
        g_object_notify_by_pspec (G_OBJECT (self), props[PROP_BUSY]);
    if (want_notify_sessions)
        g_object_notify_by_pspec (G_OBJECT (self), props[PROP_SESSIONS]);

    return G_SOURCE_REMOVE;
}

static gchar *
classify_enum_failure (const gchar *host,
                       gboolean     spawned,
                       const gchar *spawn_err,
                       gboolean     succeeded,
                       const gchar *stdout_text,
                       const gchar *stderr_text)
{
    const gchar *where = (host != NULL && *host != '\0') ? host : "localhost";
    gchar       *trimmed_err = NULL;
    const gchar *reason;

    if (!spawned)
    {
        return g_strdup_printf ("Cannot run tmux on %s: %s",
                                where,
                                spawn_err != NULL ? spawn_err
                                                  : "spawn failed");
    }

    /* tmux list-sessions exits 1 when no server is running and prints
     * "no server running on /tmp/tmux-NNN/default" on stderr.  Surface
     * that verbatim — it is exactly what the user needs to see. */
    if (!succeeded)
    {
        if (stderr_text != NULL && *stderr_text != '\0')
        {
            trimmed_err = g_strdup (stderr_text);
            g_strstrip (trimmed_err);
            /* Take only the first line so a multi-line error doesn't
             * blow the status row up vertically. */
            {
                gchar *nl = strchr (trimmed_err, '\n');
                if (nl != NULL)
                    *nl = '\0';
            }
            reason = (*trimmed_err != '\0')
                     ? trimmed_err
                     : "tmux exited with non-zero status";
        }
        else
        {
            reason = "tmux exited with non-zero status";
        }

        {
            gchar *msg = g_strdup_printf ("%s: %s", where, reason);
            g_free (trimmed_err);
            return msg;
        }
    }

    /* Exit 0 with no output is the "tmux server is up but has no
     * sessions" case — surface it as a deliberate red message so the
     * combobox's emptiness is explained rather than mysterious. */
    if (stdout_text == NULL || *stdout_text == '\0')
        return g_strdup_printf ("No tmux sessions on %s.", where);

    return NULL;
}

static gpointer
enum_worker (gpointer data)
{
    PnTmuxEnumResult  *r           = data;
    PnTmuxMonitor     *self        = r->self;
    gchar             *host;
    PnShellResult      result;
    const gchar       *base_argv[] = {
        "tmux", "list-sessions", "-F", "#S", NULL
    };
    gchar            **argv;
    PnSshLogin         login       = { 0 };
    const gchar       *target;

    host = tm_dup_host_locked (self);
    pn_ssh_login_dup_locked (&self->mutex, &self->ssh_login, &login);
    target = pn_ssh_login_effective_host (&login, host);
    argv = tm_build_argv (target, &login, base_argv);

    pn_shell_run (argv, NULL, NULL, PN_SHELL_TIMEOUT_DEFAULT,
                  PN_SHELL_OUTPUT_MAX, NULL, &result);

    r->error = classify_enum_failure (target,
                                      result.end != PN_SHELL_RUN_NOT_STARTED,
                                      result.stderr_text,
                                      pn_shell_result_success (&result),
                                      result.stdout_text,
                                      result.stderr_text);

    if (r->error == NULL)
    {
        /* Split on '\n', drop empty entries, allocate a fresh strv. */
        GPtrArray *out = g_ptr_array_new ();
        gchar    **raw = g_strsplit (result.stdout_text, "\n", -1);
        guint      i;

        for (i = 0; raw[i] != NULL; i++)
        {
            gchar *t = g_strdup (raw[i]);
            g_strstrip (t);
            if (*t != '\0')
                g_ptr_array_add (out, t);
            else
                g_free (t);
        }
        g_ptr_array_add (out, NULL);
        g_strfreev (raw);
        r->sessions = (gchar **) g_ptr_array_free (out, FALSE);
    }

    pn_shell_result_clear (&result);
    g_strfreev (argv);
    g_free (host);
    pn_ssh_login_clear (&login);

    /* Hand the result back to the main thread.  The destroy notify
     * frees the closure (including the strong ref to @self) once the
     * idle runs — or, if the main loop is being torn down, once it
     * is dropped. */
    g_main_context_invoke_full (NULL,
                                G_PRIORITY_DEFAULT,
                                enum_result_deliver,
                                r,
                                enum_result_free);
    return NULL;
}

static void
tm_kick_enumerator (PnTmuxMonitor *self)
{
    PnTmuxEnumResult *r;
    GThread          *thread;
    gboolean          want_notify_busy = FALSE;

    g_mutex_lock (&self->mutex);
    if (!self->busy)
    {
        self->busy = TRUE;
        want_notify_busy = TRUE;
    }
    /* Clear any stale error eagerly so the red row vanishes the
     * moment a fresh attempt is in flight.  The deliver-idle re-
     * populates it if the new attempt also fails. */
    if (self->last_error != NULL)
    {
        g_free (self->last_error);
        self->last_error = NULL;
    }
    g_mutex_unlock (&self->mutex);

    if (want_notify_busy)
        g_object_notify_by_pspec (G_OBJECT (self), props[PROP_BUSY]);
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_LAST_ERROR]);

    r          = g_new0 (PnTmuxEnumResult, 1);
    r->self    = g_object_ref (self);
    r->gen     = g_atomic_int_add (&self->enum_gen, 1) + 1;

    /* Detached one-shot: g_thread_unref releases our reference to
     * the GThread struct, the thread keeps running and self-cleans
     * when its function returns.  No need for a list of in-flight
     * threads — the generation counter discards stale results. */
    thread = g_thread_new ("pn-tmux-enum", enum_worker, r);
    g_thread_unref (thread);
}

/* ------------------------------------------------------------------ */
/*  Property setters                                                   */
/* ------------------------------------------------------------------ */

static void
tm_set_host (PnTmuxMonitor *self, const gchar *host)
{
    gchar    *old;
    gchar    *replacement;
    gboolean  host_changed;

    /* Keep an empty entry empty — an empty host means "local machine"
     * (see pn_shell_host_is_local) and the entry shows the real local
     * name as a grey hint, so coercing "" to "localhost" here would
     * only fight the hint and discard the user's clear. */
    replacement = g_strdup ((host != NULL) ? host : PN_SHELL_HOST_DEFAULT);

    g_mutex_lock (&self->mutex);
    host_changed = (g_strcmp0 (self->host, replacement) != 0);
    old = self->host;
    self->host = replacement;
    /* Drop the previous host's session list under the same lock as
     * the host swap.  notify::host fires synchronously below; if the
     * cache still held the old host's sessions when the combobox
     * repopulate handler reached for it, the dropdown would briefly
     * show stale entries from the previous host (and on the load
     * order the user reported, the new enumeration's later
     * notify::busy didn't suffice to flush them visually).  Clearing
     * eagerly means the transient state between "host changed" and
     * "new sessions arrived" is the empty cache, not the previous
     * one. */
    if (host_changed)
        g_clear_pointer (&self->sessions_cache, g_strfreev);
    g_mutex_unlock (&self->mutex);

    g_free (old);

    /* The configured session belongs to the host it was discovered on;
     * a different host almost certainly does not have it, so drop the
     * selection on a host change rather than leaving a stale session
     * active in the combo.  Done before notify::host fires so the
     * combobox repopulate handler already sees the empty selection.
     * (On worksheet load `host` is deserialised before `tmux-session`,
     * so the saved session is restored by the following property
     * write; and tm_set_session is a no-op when the session is already
     * empty, so this is harmless on a brand-new node.) */
    if (host_changed)
        tm_set_session (self, "");

    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_HOST]);

    /* Skip the enumerator restart when the property write was a no-op
     * (the JSON deserialiser sometimes echoes the same value back, and
     * a synthetic dialog refresh would spawn a spurious thread). */
    if (host_changed)
    {
        /* Different host means the next capture's diff baseline must
         * be empty — we'd otherwise subtract the prior host's pane
         * from the new host's pane and emit gibberish for the first
         * tick on the new host. */
        tm_reset_prev_output (self);
        tm_kick_enumerator   (self);
    }
}

/* Resolve the credential again after the "auth-profile" property or the
 * vault changed.  When that makes the node reach another tmux server, what
 * is known of the old one is dropped and the sessions are listed anew.
 *
 * The selected session stays, unlike on a change of the host: a credential
 * edited in the vault must not alter the worksheet, and in a worksheet file
 * the credential may come after the session. */
static void
tm_refresh_login (PnTmuxMonitor *self)
{
    PnSshLogin old = { 0 };
    gboolean   changed;

    pn_ssh_login_dup_locked (&self->mutex, &self->ssh_login, &old);
    pn_ssh_login_refresh (PN_NODE (self), "auth-profile",
                          &self->mutex, &self->ssh_login);

    g_mutex_lock (&self->mutex);
    changed = g_strcmp0 (pn_ssh_login_effective_host (&old, self->host),
                         pn_ssh_login_effective_host (&self->ssh_login,
                                                      self->host)) != 0 ||
              g_strcmp0 (old.username, self->ssh_login.username) != 0 ||
              old.port != self->ssh_login.port;
    if (changed)
        g_clear_pointer (&self->sessions_cache, g_strfreev);
    g_mutex_unlock (&self->mutex);

    pn_ssh_login_clear (&old);

    if (changed)
    {
        g_object_notify_by_pspec (G_OBJECT (self), props[PROP_SESSIONS]);
        tm_reset_prev_output (self);
        tm_kick_enumerator   (self);
    }
}

static void
tm_set_session (PnTmuxMonitor *self, const gchar *session)
{
    gchar    *old;
    gchar    *replacement;
    gboolean  configured;
    gboolean  session_changed;

    replacement = g_strdup (session != NULL ? session : "");
    configured  = (session != NULL && *session != '\0');

    g_mutex_lock (&self->mutex);
    session_changed = (g_strcmp0 (self->tmux_session, replacement) != 0);
    old = self->tmux_session;
    self->tmux_session = replacement;
    g_mutex_unlock (&self->mutex);

    g_free (old);

    apply_visual_state (self, configured);
    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_TMUX_SESSION]);

    /* Same reasoning as the host setter: a session swap means the
     * delta baseline must start fresh, otherwise the first tick on
     * the new session emits "what the new session shows minus what
     * the old session showed", which is meaningless. */
    if (session_changed)
        tm_reset_prev_output (self);
}

static void
tm_set_line_limit (PnTmuxMonitor *self, guint n)
{
    guint clamped = n;

    if (clamped < 1)
        clamped = 1;
    if (clamped > PN_TMUX_MONITOR_LINE_LIMIT_MAX)
        clamped = PN_TMUX_MONITOR_LINE_LIMIT_MAX;

    g_mutex_lock (&self->mutex);
    self->line_limit = clamped;
    g_mutex_unlock (&self->mutex);

    g_object_notify_by_pspec (G_OBJECT (self), props[PROP_LINE_LIMIT]);
}

/* ------------------------------------------------------------------ */
/*  Delta between successive captures                                  */
/*                                                                     */
/*  tmux capture-pane re-emits the whole visible pane (plus the        */
/*  scrollback window the -S flag asked for) every tick, so a naive    */
/*  emitter would hand the downstream chain the same lines over and    */
/*  over and pretend a static screen is fresh traffic.  Split both     */
/*  the previous tick's text and the new one into lines and find the   */
/*  largest k where the previous tick's last k lines exactly match     */
/*  the new tick's first k lines — that's the overlap the user has     */
/*  already seen.  Everything after that k is the genuinely-new tail   */
/*  and is what the message carries.  If there is no overlap (the      */
/*  pane was cleared, the session was switched in tmux, etc.) the      */
/*  whole new capture is emitted verbatim.                             */
/*                                                                     */
/*  Complexity is O(min(M,N)·L) where M,N are the line counts and L    */
/*  the average line length.  M,N are bounded by :line-limit (50 by    */
/*  default), so the worst case is well under a millisecond.           */
/* ------------------------------------------------------------------ */

static gchar *
tm_compute_delta (const gchar *prev, const gchar *curr)
{
    gchar    **prev_lines;
    gchar    **curr_lines;
    guint      m, n, kmax, k, best;
    GString   *out;

    if (curr == NULL || *curr == '\0')
        return g_strdup ("");

    if (prev == NULL || *prev == '\0')
        return g_strdup (curr);

    prev_lines = g_strsplit (prev, "\n", -1);
    curr_lines = g_strsplit (curr, "\n", -1);
    m = g_strv_length (prev_lines);
    n = g_strv_length (curr_lines);

    kmax = (m < n) ? m : n;
    best = 0;
    for (k = kmax; k > 0; k--)
    {
        gboolean match = TRUE;
        guint    i;
        for (i = 0; i < k; i++)
        {
            if (g_strcmp0 (prev_lines[m - k + i], curr_lines[i]) != 0)
            {
                match = FALSE;
                break;
            }
        }
        if (match)
        {
            best = k;
            break;
        }
    }

    out = g_string_new (NULL);
    for (k = best; k < n; k++)
    {
        if (k > best)
            g_string_append_c (out, '\n');
        g_string_append (out, curr_lines[k]);
    }

    g_strfreev (prev_lines);
    g_strfreev (curr_lines);
    return g_string_free (out, FALSE);
}

/* tmux capture-pane -T trims trailing blank *columns* within each line
 * but leaves the empty *rows* at the bottom of the pane, which arrive
 * as a run of trailing newlines (the lower part of the screen the user
 * has not filled).  No capture-pane option drops them — -E only takes a
 * line number, not "last non-empty line" — so trim them here: cut every
 * trailing whitespace character so the text ends at its last real
 * glyph.  An all-blank capture collapses to "".  Caller owns the
 * result. */
static gchar *
tm_rstrip_trailing_blank_lines (const gchar *s)
{
    gsize len;

    if (s == NULL)
        return g_strdup ("");

    len = strlen (s);
    while (len > 0 && g_ascii_isspace ((guchar) s[len - 1]))
        len--;

    return g_strndup (s, len);
}

/* Swap the worker-side previous-capture cache atomically, returning
 * the *old* value so the caller (on the worker thread) can diff
 * against it.  The setter takes ownership of @new_value. */
static gchar *
tm_swap_prev_output (PnTmuxMonitor *self, gchar *new_value)
{
    gchar *prev;
    g_mutex_lock (&self->mutex);
    prev = self->prev_output;
    self->prev_output = new_value;
    g_mutex_unlock (&self->mutex);
    return prev;
}

/* Latch the failure text we just emitted, returning the previous one
 * so the caller can tell whether this tick repeats it.  Takes ownership
 * of @new_value (pass NULL to clear the latch on a successful tick). */
static gchar *
tm_swap_last_failure (PnTmuxMonitor *self, gchar *new_value)
{
    gchar *prev;
    g_mutex_lock (&self->mutex);
    prev = self->last_failure;
    self->last_failure = new_value;
    g_mutex_unlock (&self->mutex);
    return prev;
}

static void
tm_reset_prev_output (PnTmuxMonitor *self)
{
    gchar *old_output;
    gchar *old_failure;
    g_mutex_lock (&self->mutex);
    old_output = self->prev_output;
    old_failure = self->last_failure;
    self->prev_output  = NULL;
    self->last_failure = NULL;
    g_mutex_unlock (&self->mutex);
    g_free (old_output);
    g_free (old_failure);
}

/* ------------------------------------------------------------------ */
/*  Trigger (periodic capture)                                         */
/* ------------------------------------------------------------------ */

/* Re-list sessions while none are known yet.  tm_kick_enumerator only
 * runs at construction and on a host change, so a session the user
 * starts *after* the node was created (typically while the config
 * dialog is open with an empty session combo) would never show up.
 * The periodic trigger calls tm_poll_sessions_if_empty below, which
 * schedules this on the main thread — tm_kick_enumerator emits
 * notify::busy and notify::last-error that drive the dialog's GTK
 * widgets, so it must not run on the auto-trigger worker thread.
 *
 * Ideally we'd only poll while the dialog is up, but the node has no
 * cheap way to know that, so for now it keeps re-listing whenever the
 * cache holds no sessions.  Re-checks busy + emptiness here on the
 * main thread, where they only ever change, so the decision is final. */
static gboolean
tm_refresh_sessions_idle (gpointer data)
{
    PnTmuxMonitor *self      = data;
    gboolean       want_kick = FALSE;

    g_mutex_lock (&self->mutex);
    if (!self->busy &&
        (self->sessions_cache == NULL || self->sessions_cache[0] == NULL))
        want_kick = TRUE;
    g_mutex_unlock (&self->mutex);

    if (want_kick)
        tm_kick_enumerator (self);

    return G_SOURCE_REMOVE;
}

/* Worker-thread gate: only bounce to the main thread when the cache
 * actually shows no sessions, so a configured node that is happily
 * capturing doesn't spawn a list-sessions roundtrip every tick. */
static void
tm_poll_sessions_if_empty (PnTmuxMonitor *self)
{
    gboolean empty;

    g_mutex_lock (&self->mutex);
    empty = !self->busy &&
            (self->sessions_cache == NULL || self->sessions_cache[0] == NULL);
    g_mutex_unlock (&self->mutex);

    if (empty)
        g_main_context_invoke_full (NULL,
                                    G_PRIORITY_DEFAULT,
                                    tm_refresh_sessions_idle,
                                    g_object_ref (self),
                                    g_object_unref);
}

static void
pn_tmux_monitor_trigger (PnAutoTrigger *trigger)
{
    PnTmuxMonitor   *self        = PN_TMUX_MONITOR (trigger);
    PnNode          *node        = PN_NODE (self);
    gchar           *host        = tm_dup_host_locked (self);
    gchar           *session     = tm_dup_session_locked (self);
    guint            line_limit  = tm_get_line_limit_locked (self);
    PnShellResult    result;
    gdouble          timeout_s;
    gchar           *combined    = NULL;
    PnMessage       *msg;
    gboolean         success;
    gchar           *start_arg;
    const gchar     *base_argv[9];
    gchar          **argv;
    PnSshLogin       login       = { 0 };
    const gchar     *target;

    /* Keep hunting for sessions while the host has none yet, so one
     * the user starts after this node was created appears in the combo
     * without forcing a host edit. */
    tm_poll_sessions_if_empty (self);

    /* Without a session selected the trigger has nothing meaningful
     * to emit — the visual state already marks the node as needing
     * configuration. */
    if (session == NULL || *session == '\0')
    {
        g_free (host);
        g_free (session);
        return;
    }

    /* tmux capture-pane -p          → stdout instead of a buffer
     *                  -T           → drop trailing positions in each
     *                                 line that hold no character, so
     *                                 the capture isn't padded out to
     *                                 the pane width with blanks (which
     *                                 would otherwise defeat the delta
     *                                 diff and bloat every message)
     *                  -S -<N>      → start N lines back into history
     *                  -t <session> → target the session by name */
    start_arg = g_strdup_printf ("-%u", line_limit);

    base_argv[0] = "tmux";
    base_argv[1] = "capture-pane";
    base_argv[2] = "-p";
    base_argv[3] = "-T";
    base_argv[4] = "-S";
    base_argv[5] = start_arg;
    base_argv[6] = "-t";
    base_argv[7] = session;
    base_argv[8] = NULL;

    pn_ssh_login_dup_locked (&self->mutex, &self->ssh_login, &login);
    target = pn_ssh_login_effective_host (&login, host);
    argv = tm_build_argv (target, &login, base_argv);

    g_mutex_lock (&self->mutex);
    timeout_s = self->timeout_s;
    g_mutex_unlock (&self->mutex);

    /* All of it: what is new is at the end, and @line_limit bounds it. */
    pn_shell_run (argv, NULL, NULL, timeout_s, 0,
                  pn_auto_trigger_get_cancellable (trigger), &result);

    /* The node is going away: there is nobody left to tell. */
    if (result.end == PN_SHELL_RUN_CANCELLED)
        goto out;

    success  = pn_shell_result_success (&result);
    combined = pn_shell_result_dup_output (&result);

    /* Drop the empty rows at the bottom of the pane so the message
     * doesn't carry a tail of bare newlines (and so the delta against
     * the previous tick compares real content, not trailing blanks). */
    {
        gchar *trimmed = tm_rstrip_trailing_blank_lines (combined);
        g_free (combined);
        combined = trimmed;
    }

    /* Emit only the new tail since the previous tick.  On the
     * success path the previous capture becomes the new baseline;
     * on a failure (spawn refused, ssh down) leave the baseline
     * alone so the next successful capture diffs against the last
     * good one rather than against the error message we synthesised
     * into `combined`. */
    {
        gchar    *delta;
        gboolean  emit = TRUE;

        if (success)
        {
            gchar *prev = tm_swap_prev_output (self, g_strdup (combined));
            delta = tm_compute_delta (prev, combined);
            g_free (prev);

            /* Unchanged buffer → empty delta → nothing new to report.
             * Stay quiet rather than emitting an empty message on every
             * tick while the monitored screen sits idle. */
            if (delta == NULL || *delta == '\0')
                emit = FALSE;

            /* A good capture clears the failure latch so that, if the
             * session later breaks again, the first error of the new
             * outage is reported rather than swallowed. */
            g_free (tm_swap_last_failure (self, NULL));
        }
        else
        {
            /* The node retries forever, so a persistent failure repeats
             * the same text every tick.  Emit the first occurrence, then
             * latch it and stay silent until the error changes or a
             * capture succeeds. */
            gchar *prev_fail = tm_swap_last_failure (self,
                                                     g_strdup (combined));
            if (g_strcmp0 (prev_fail, combined) == 0)
                emit = FALSE;
            g_free (prev_fail);

            delta = g_strdup (combined);
        }

        if (emit)
        {
            /* An empty target means "local machine"; report its real name
             * in the message rather than an empty string, matching the
             * local monitoring nodes (PnCpu, PnMemory, …). */
            msg = pn_message_new (node, NULL);
            pn_message_set_boolean (msg, "success", success);
            pn_message_set_string  (msg, "output",  delta);
            pn_message_set_string  (msg, "host",
                                    pn_shell_host_is_local (target)
                                    ? g_get_host_name () : target);
            pn_message_set_string  (msg, "session", session);

            pn_auto_trigger_emit_on_main (trigger, msg);
        }

        g_free (delta);
    }

out:
    g_free (combined);
    pn_shell_result_clear (&result);
    g_free (start_arg);
    g_free (host);
    g_free (session);
    g_strfreev (argv);
    pn_ssh_login_clear (&login);
}

/* ------------------------------------------------------------------ */
/*  Settings dialog                                                    */
/* ------------------------------------------------------------------ */

static gchar **
tm_dup_sessions_cache (PnTmuxMonitor *self)
{
    gchar **copy;
    g_mutex_lock (&self->mutex);
    copy = (self->sessions_cache != NULL)
           ? g_strdupv (self->sessions_cache)
           : NULL;
    g_mutex_unlock (&self->mutex);
    return copy;
}

/* ------------------------------------------------------------------ */
/*  Property plumbing                                                  */
/* ------------------------------------------------------------------ */

static void
pn_tmux_monitor_get_property (
        GObject    *object,
        guint       prop_id,
        GValue     *value,
        GParamSpec *pspec)
{
    PnTmuxMonitor *self = PN_TMUX_MONITOR (object);

    switch (prop_id)
    {
    case PROP_HOST:
        g_value_take_string (value, tm_dup_host_locked (self));
        break;
    case PROP_TMUX_SESSION:
        g_value_take_string (value, tm_dup_session_locked (self));
        break;
    case PROP_LINE_LIMIT:
        g_value_set_uint (value, tm_get_line_limit_locked (self));
        break;
    case PROP_BUSY:
        {
            gboolean b;
            g_mutex_lock (&self->mutex);
            b = self->busy;
            g_mutex_unlock (&self->mutex);
            g_value_set_boolean (value, b);
            break;
        }
    case PROP_LAST_ERROR:
        {
            gchar *copy;
            g_mutex_lock (&self->mutex);
            copy = g_strdup (self->last_error);
            g_mutex_unlock (&self->mutex);
            g_value_take_string (value, copy);
            break;
        }
    case PROP_SESSIONS:
        /* Read seam for the companion GUI module's session combo: a
         * GTK-free copy of the latest enumerated session list (NULL
         * until the first enumeration finishes).  Exposed as a property
         * rather than a C accessor so it survives the BIND_LOCAL barrier
         * between the logic .so and the separately-dlopened companion. */
        g_value_take_boxed (value, tm_dup_sessions_cache (self));
        break;
    case PROP_AUTH_PROFILE:
        g_value_set_string (value, self->auth_profile);
        break;
    case PROP_TIMEOUT_S:
        g_mutex_lock (&self->mutex);
        g_value_set_double (value, self->timeout_s);
        g_mutex_unlock (&self->mutex);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

static void
pn_tmux_monitor_set_property (
        GObject      *object,
        guint         prop_id,
        const GValue *value,
        GParamSpec   *pspec)
{
    PnTmuxMonitor *self = PN_TMUX_MONITOR (object);

    switch (prop_id)
    {
    case PROP_HOST:
        tm_set_host (self, g_value_get_string (value));
        break;
    case PROP_TMUX_SESSION:
        tm_set_session (self, g_value_get_string (value));
        break;
    case PROP_LINE_LIMIT:
        tm_set_line_limit (self, g_value_get_uint (value));
        break;
    case PROP_AUTH_PROFILE:
        g_free (self->auth_profile);
        self->auth_profile = g_value_dup_string (value);
        tm_refresh_login (self);
        break;
    case PROP_TIMEOUT_S:
        g_mutex_lock (&self->mutex);
        self->timeout_s = g_value_get_double (value);
        g_mutex_unlock (&self->mutex);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
    }
}

/* ------------------------------------------------------------------ */
/*  GObject lifecycle                                                  */
/* ------------------------------------------------------------------ */

/* A profile changed in the vault: re-resolve our login snapshot. */
static void
on_vault_changed (PnTmuxMonitor *self)
{
    tm_refresh_login (self);
}

static void
pn_tmux_monitor_finalize (GObject *object)
{
    PnTmuxMonitor *self = PN_TMUX_MONITOR (object);

    /* Detached enumerator threads still in flight hold a ref on us
     * (taken in tm_kick_enumerator) so finalize cannot run while one
     * is alive — by the time we reach this point the only owner is
     * gone, which means every previously-spawned enumerator has
     * already dropped its ref via enum_result_free. */

    g_clear_pointer (&self->host,           g_free);
    g_clear_pointer (&self->tmux_session,   g_free);
    g_clear_pointer (&self->last_error,     g_free);
    g_clear_pointer (&self->sessions_cache, g_strfreev);
    g_clear_pointer (&self->prev_output,    g_free);
    g_clear_pointer (&self->last_failure,   g_free);
    g_clear_pointer (&self->auth_profile,   g_free);
    pn_ssh_login_clear (&self->ssh_login);
    g_mutex_clear   (&self->mutex);

    G_OBJECT_CLASS (pn_tmux_monitor_parent_class)->finalize (object);
}

static void
pn_tmux_monitor_class_init (PnTmuxMonitorClass *klass)
{
    GObjectClass       *object_class  = G_OBJECT_CLASS (klass);
    PnNodeClass        *node_class    = PN_NODE_CLASS (klass);
    PnAutoTriggerClass *trigger_class = PN_AUTO_TRIGGER_CLASS (klass);

    object_class->get_property = pn_tmux_monitor_get_property;
    object_class->set_property = pn_tmux_monitor_set_property;
    object_class->finalize     = pn_tmux_monitor_finalize;
    trigger_class->trigger     = pn_tmux_monitor_trigger;

    /* The settings-dialog vfunc slots (build_property_editor +
     * build_class_tab) are installed by the companion GUI module
     * pipnode_shell-gui.so via pn_plugin_gui_init() at editor startup
     * (TODO #23, Phase 8) — this logic half stays GTK-free so it loads
     * under pipnode-run on a server with no GTK. */

    node_class->palette_icon   = PN_TMUX_MONITOR_NORMAL_ICON;
    node_class->class_name     = "Tmux Monitor";
    node_class->icon           = PN_TMUX_MONITOR_NORMAL_ICON;
    node_class->color          = (PnColor){ 0.42, 0.62, 0.86, 1.0 };
    node_class->category       = "Shell";
    node_class->has_input      = FALSE;
    node_class->has_output     = TRUE;

    props[PROP_HOST] = g_param_spec_string (
            "host", "Host",
            "Hostname (or user@host) the tmux server runs on.  An empty "
            "string (the default) or \"localhost\" runs locally; any "
            "other value routes the tmux invocation through passwordless "
            "ssh (BatchMode=yes — a pre-installed key is required).",
            PN_SHELL_HOST_DEFAULT,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_TMUX_SESSION] = g_param_spec_string (
            "tmux-session", "Session",
            "Name of the tmux session to capture from.  The settings "
            "dialog populates a combobox from the live "
            "`tmux list-sessions` result on the configured host.",
            "",
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    props[PROP_LINE_LIMIT] = g_param_spec_uint (
            "line-limit", "Line Limit",
            "Maximum number of trailing lines to capture from the "
            "session's scrollback per tick (tmux capture-pane -S "
            "-<N>).",
            1, PN_TMUX_MONITOR_LINE_LIMIT_MAX,
            PN_TMUX_MONITOR_DEFAULT_LINE_LIMIT,
            G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

    /* Read-only — transient runtime state, not part of the saved
     * worksheet (pn-flow's introspection-driven serialiser skips
     * non-writable properties).  The host dialog reacts to
     * notify::busy by overlaying its spinner — see
     * lib/pn-node-dialog.c::maybe_install_busy_watcher. */
    props[PROP_BUSY] = g_param_spec_boolean (
            "busy", "Busy",
            "TRUE while the session enumerator thread is in flight",
            FALSE,
            G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

    /* Read-only for the same reason as PROP_BUSY.  The per-class
     * status row in the settings dialog renders this in red when
     * non-empty. */
    props[PROP_LAST_ERROR] = g_param_spec_string (
            "last-error", "Last Error",
            "Failure reason from the most recent session enumeration, "
            "or empty when the last enumeration succeeded",
            NULL,
            G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

    /* Read-only, not serialised (non-writable).  GTK-free read seam for
     * the companion GUI module's session combo: the latest enumerated
     * `tmux list-sessions` result as a string array (NULL until the
     * first enumeration finishes).  The combo repopulates on
     * notify::sessions; exposing the list as a property (rather than a
     * C accessor) is what lets the separately-dlopened companion read it
     * across the G_MODULE_BIND_LOCAL barrier. */
    props[PROP_SESSIONS] = g_param_spec_boxed (
            "sessions", "Sessions",
            "Latest enumerated tmux session names on the configured host",
            G_TYPE_STRV,
            G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

    /* Optional SSH Login credential picker (item 47.4); applies to both the
     * periodic capture and the session enumerator. */
    props[PROP_AUTH_PROFILE] = pn_ssh_auth_profile_param_spec ();

    props[PROP_TIMEOUT_S] = pn_shell_timeout_param_spec ();

    g_object_class_install_properties (object_class, N_PROPS, props);
}

static void
pn_tmux_monitor_init (PnTmuxMonitor *self)
{
    PnNode *node = PN_NODE (self);

    g_mutex_init (&self->mutex);
    self->host           = g_strdup (PN_SHELL_HOST_DEFAULT);
    self->tmux_session   = g_strdup ("");
    self->line_limit     = PN_TMUX_MONITOR_DEFAULT_LINE_LIMIT;
    self->sessions_cache = NULL;
    self->busy           = FALSE;
    self->last_error     = NULL;
    self->enum_gen       = 0;
    self->prev_output    = NULL;
    self->auth_profile   = g_strdup ("");
    self->ssh_login      = (PnSshLogin){ 0 };
    self->timeout_s      = PN_SHELL_TIMEOUT_DEFAULT;

    /* Seed the login snapshot and track vault edits before the construct-
     * time enumerator kick below, which reads ssh_login on its worker. */
    g_signal_connect_object (pn_vault_get_default (), "changed",
                             G_CALLBACK (on_vault_changed), self,
                             G_CONNECT_SWAPPED);
    pn_ssh_login_refresh (node, "auth-profile", &self->mutex, &self->ssh_login);

    pn_node_set_class_name (node, "Tmux Monitor");
    pn_node_set_has_input  (node, FALSE);
    pn_node_set_has_output (node, TRUE);

    pn_auto_trigger_set_period (PN_AUTO_TRIGGER (self),
                                PN_TMUX_MONITOR_DEFAULT_PERIOD);

    apply_visual_state (self, FALSE);

    /* Kick the enumerator once at construct time so the dialog opens
     * with a populated combo for the default (localhost) host without
     * the user having to nudge the property first. */
    tm_kick_enumerator (self);
}

/* ------------------------------------------------------------------ */
/*  Public API                                                         */
/* ------------------------------------------------------------------ */

PnTmuxMonitor *
pn_tmux_monitor_new (void)
{
    return g_object_new (PN_TYPE_TMUX_MONITOR, NULL);
}
