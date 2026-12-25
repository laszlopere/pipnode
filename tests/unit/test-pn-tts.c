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

/* Unit tests for PnTts.  The pure helpers first: the label and language of
 * a voice, the mapping of senders to voices, and the engine table.  Then
 * the node speaks, but to engines of our own: $PATH is a temporary
 * directory with small scripts in the place of the real programs, which
 * write down their arguments and the text.  So a real shell reads the
 * command line of the node, and nothing is heard. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-tts.h"

#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

static void
test_label_piper_full_path (void)
{
    /* Directory, ".onnx" suffix and the "<lang>_<COUNTRY>-" prefix all
     * get stripped down to "speaker-quality". */
    gchar *l = pn_tts_derive_voice_label (
        "piper", "/usr/share/piper/en_US-amy-low.onnx");
    PN_CHECK_CMPSTR (l, ==, "amy-low");
    g_free (l);

    l = pn_tts_derive_voice_label ("piper", "de_DE-thorsten-medium.onnx");
    PN_CHECK_CMPSTR (l, ==, "thorsten-medium");
    g_free (l);
}

static void
test_label_piper_no_lang_prefix (void)
{
    /* First dash-segment without an underscore is not a lang prefix, so
     * the basename is shown verbatim (minus the .onnx). */
    gchar *l = pn_tts_derive_voice_label ("piper", "voice-name.onnx");
    PN_CHECK_CMPSTR (l, ==, "voice-name");
    g_free (l);

    /* No dash at all: just the de-suffixed basename. */
    l = pn_tts_derive_voice_label ("piper", "simple.onnx");
    PN_CHECK_CMPSTR (l, ==, "simple");
    g_free (l);
}

static void
test_label_piper_prefix_without_suffix (void)
{
    /* The lang-prefix strip and the ".onnx" strip are independent: a
     * bare id with the "<lang>_<COUNTRY>-" prefix but no .onnx suffix
     * still collapses to "speaker-quality". */
    gchar *l = pn_tts_derive_voice_label ("piper", "en_US-amy-low");
    PN_CHECK_CMPSTR (l, ==, "amy-low");
    g_free (l);
}

static void
test_label_non_piper_verbatim (void)
{
    /* Other engines name voices directly, so the id passes through. */
    gchar *l = pn_tts_derive_voice_label ("espeak", "en+f3");
    PN_CHECK_CMPSTR (l, ==, "en+f3");
    g_free (l);

    l = pn_tts_derive_voice_label ("festival", "kal_diphone");
    PN_CHECK_CMPSTR (l, ==, "kal_diphone");
    g_free (l);
}

static void
test_language_piper (void)
{
    /* The locale grouping key is the "<lang>_<COUNTRY>" filename prefix,
     * returned verbatim — directory and the rest of the name dropped. */
    gchar *l = pn_tts_derive_voice_language (
        "piper", "/home/me/.local/share/piper/voices/en_US-amy-medium.onnx");
    PN_CHECK_CMPSTR (l, ==, "en_US");
    g_free (l);

    l = pn_tts_derive_voice_language ("piper", "hu_HU-imre-medium.onnx");
    PN_CHECK_CMPSTR (l, ==, "hu_HU");
    g_free (l);

    /* The prefix-strip and the .onnx-strip are independent, same as the
     * label deriver: a bare id with the prefix still yields its locale. */
    l = pn_tts_derive_voice_language ("piper", "de_DE-thorsten-low");
    PN_CHECK_CMPSTR (l, ==, "de_DE");
    g_free (l);
}

static void
test_language_no_locale (void)
{
    /* A piper id whose first dash-segment lacks an underscore is not a
     * locale, so there is no language to group by. */
    PN_CHECK (pn_tts_derive_voice_language ("piper", "voice-name.onnx") == NULL);
    PN_CHECK (pn_tts_derive_voice_language ("piper", "simple.onnx") == NULL);

    /* Other engines do not tag voices with a "<lang>_<COUNTRY>" locale,
     * so the language is always NULL regardless of the id shape. */
    PN_CHECK (pn_tts_derive_voice_language ("espeak", "en-us") == NULL);
    PN_CHECK (pn_tts_derive_voice_language ("festival", "kal_diphone") == NULL);
    PN_CHECK (pn_tts_derive_voice_language ("flite", "slt") == NULL);
}

static void
test_language_label (void)
{
    /* Known locales map to a friendly name; unknown ones return NULL so
     * the caller can fall back to showing the raw key. */
    PN_CHECK_CMPSTR (pn_tts_language_label ("hu_HU"), ==, "Hungarian (Hungary)");
    PN_CHECK_CMPSTR (pn_tts_language_label ("en_US"),
                     ==, "English (United States)");
    PN_CHECK (pn_tts_language_label ("zz_ZZ") == NULL);
    PN_CHECK (pn_tts_language_label (NULL) == NULL);
}

static void
test_voice_index_deterministic (void)
{
    /* The same sender always lands on the same slot — that is the whole
     * point of the per-source voice feature. */
    PN_CHECK_CMPINT (pn_tts_voice_index_for ("alice", 5),
                     ==, pn_tts_voice_index_for ("alice", 5));
    PN_CHECK_CMPINT (pn_tts_voice_index_for ("bob", 5),
                     ==, pn_tts_voice_index_for ("bob", 5));
}

static void
test_voice_index_in_range (void)
{
    const gchar *who[] = { "alice", "bob", "carol", "node-7", "" };
    guint        i;

    for (i = 0; i < G_N_ELEMENTS (who); i++)
        PN_CHECK (pn_tts_voice_index_for (who[i], 3) < 3u);
}

static void
test_voice_index_edge_cases (void)
{
    /* No voices, or no sender, fall back to the first slot rather than
     * dividing by zero / dereferencing NULL. */
    PN_CHECK_CMPINT (pn_tts_voice_index_for ("alice", 0), ==, 0u);
    PN_CHECK_CMPINT (pn_tts_voice_index_for (NULL, 4),    ==, 0u);
}

static void
test_engine_table_seam (void)
{
    /* The read-only engine-table accessors are the GTK-free seam the
     * gui settings dialog builds its engine combo from (TODO #23).
     * Pin the table's identity: piper leads the list, ids and labels
     * pair up, and out-of-range / unknown lookups are NULL rather than
     * a crash. */
    PN_CHECK_CMPINT (pn_tts_n_engines (), ==, 5u);

    PN_CHECK_CMPSTR (pn_tts_engine_id    (0), ==, "piper");
    PN_CHECK_CMPSTR (pn_tts_engine_label (0), ==, "Piper");

    /* The index'd and the by-id label lookups agree for the same row. */
    PN_CHECK_CMPSTR (pn_tts_engine_label_for_id ("piper"), ==, "Piper");
    PN_CHECK_CMPSTR (pn_tts_engine_label_for_id ("espeak-ng"), ==, "eSpeak NG");

    /* Out-of-range index and unknown / NULL id all return NULL. */
    PN_CHECK (pn_tts_engine_id    (pn_tts_n_engines ()) == NULL);
    PN_CHECK (pn_tts_engine_label (pn_tts_n_engines ()) == NULL);
    PN_CHECK (pn_tts_engine_label_for_id ("nonesuch") == NULL);
    PN_CHECK (pn_tts_engine_label_for_id (NULL) == NULL);
}

/* ------------------------------------------------------------------ */
/*  Speaking to engines of our own                                     */
/* ------------------------------------------------------------------ */

static gchar *bin_dir;      /* the only directory in $PATH */

/* Adds a line to <name>.log for every run: the arguments, the sink from the
 * environment and the first line of the text, each in brackets.  Only what
 * the shell has built in, since $PATH has nothing else. */
#define ENGINE_SCRIPT                                              \
    "#!/bin/sh\n"                                                  \
    "IFS= read -r text\n"                                          \
    "{\n"                                                          \
    "  for arg; do printf '[%s]' \"$arg\"; done\n"                 \
    "  printf ' sink[%s] text[%s]\\n' \"$PULSE_SINK\" \"$text\"\n" \
    "} >>\"$0.log\"\n"

/* The player at the end of a pipe: there is no text, only sound. */
#define PLAYER_SCRIPT                                              \
    "#!/bin/sh\n"                                                  \
    "{\n"                                                          \
    "  for arg; do printf '[%s]' \"$arg\"; done\n"                 \
    "  printf '\\n'\n"                                             \
    "} >>\"$0.log\"\n"

static void
add_script (const gchar *name, const gchar *script)
{
    gchar *path = g_build_filename (bin_dir, name, NULL);

    g_assert_true (g_file_set_contents (path, script, -1, NULL));
    g_assert_cmpint (g_chmod (path, 0700), ==, 0);
    g_free (path);
}

/* Makes the shell available to the node, or takes it away: without it the
 * pipeline cannot start. */
static void
set_shell_available (gboolean available)
{
    gchar *path = g_build_filename (bin_dir, "sh", NULL);

    g_unlink (path);
    if (available)
        g_assert_cmpint (symlink ("/bin/sh", path), ==, 0);
    g_free (path);
}

static void
engines_setup (void)
{
    gchar *head = g_find_program_in_path ("head");
    gchar *path;

    bin_dir = g_dir_make_tmp ("pn-tts-XXXXXX", NULL);
    g_assert_nonnull (bin_dir);
    g_assert_nonnull (head);

    path = g_build_filename (bin_dir, "head", NULL);
    g_assert_cmpint (symlink (head, path), ==, 0);
    g_free (path);
    g_free (head);

    add_script ("espeak-ng", ENGINE_SCRIPT);
    add_script ("flite",     ENGINE_SCRIPT);
    add_script ("piper",     ENGINE_SCRIPT);
    add_script ("paplay",    PLAYER_SCRIPT);
    set_shell_available (TRUE);

    g_setenv ("PATH", bin_dir, TRUE);
    g_unsetenv ("PULSE_SINK");
}

/* What the runs of @name have written down since the last call.  Free with
 * g_free(). */
static gchar *
take_log (const gchar *name)
{
    gchar *file = g_strconcat (name, ".log", NULL);
    gchar *path = g_build_filename (bin_dir, file, NULL);
    gchar *text = NULL;

    if (!g_file_get_contents (path, &text, NULL, NULL))
        text = g_strdup ("");
    g_unlink (path);
    g_free (path);
    g_free (file);
    return text;
}

#define CHECK_LOG(name, expected) G_STMT_START {   \
        gchar *log_ = take_log (name);             \
        PN_CHECK_CMPSTR (log_, ==, expected);      \
        g_free (log_);                             \
    } G_STMT_END

static PnNode *
new_speaker (const gchar *engine)
{
    PnNode *node = PN_NODE (pn_tts_new ());

    g_object_set (node, "engine", engine, "model", "", "sink", "",
                  "speed", 1.0, "per-source-voice", FALSE, NULL);
    return node;
}

/* A message for @node.  What it starts stays "running" until the main loop
 * runs, in wait_until_silent(), however fast the engine is. */
static void
say (PnNode *node, const gchar *text)
{
    PnMessage *msg = pn_message_new (NULL, NULL);

    pn_message_set_string (msg, "output", text);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

static gboolean
on_too_long (gpointer flag)
{
    *(gboolean *) flag = TRUE;
    return G_SOURCE_CONTINUE;
}

static void
wait_until_silent (PnNode *node)
{
    gboolean too_long = FALSE;
    guint    timer    = g_timeout_add_seconds (20, on_too_long, &too_long);

    while (pn_node_is_processing (node) && !too_long)
        g_main_context_iteration (NULL, TRUE);
    g_source_remove (timer);
    PN_CHECK_FALSE (too_long);
}

/* The number of lines in the log of @node that have @part in them. */
static guint
logged (PnNode *node, const gchar *part)
{
    GPtrArray *log = pn_node_get_log (node);
    guint      n   = 0;

    for (guint i = 0; log != NULL && i < log->len; i++)
    {
        const gchar *text =
            pn_log_entry_get_message (g_ptr_array_index (log, i));

        if (strstr (text, part) != NULL)
            n++;
    }
    return n;
}

/* Would leave a file behind if a shell ever ran it. */
#define NASTY "it's \"a\" $(echo x >\"$0.ran\") `echo x` ; b & $HOME \\ *"

static void
test_quoting_voice (void)
{
    PnNode *node = new_speaker ("espeak-ng");

    g_object_set (node, "model", NASTY, NULL);
    say (node, "hello");
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", "[-v][" NASTY "] sink[] text[hello]\n");

    /* No voice, no argument for one. */
    g_object_set (node, "model", "", NULL);
    say (node, "hello");
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", " sink[] text[hello]\n");

    g_object_unref (node);
}

static void
test_quoting_sink (void)
{
    PnNode *node = new_speaker ("espeak-ng");

    /* This one gets the sink from the environment. */
    g_object_set (node, "model", "en", "sink", NASTY, NULL);
    say (node, "hello");
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", "[-v][en] sink[" NASTY "] text[hello]\n");

    g_object_unref (node);
}

/* Piper's voice is a file, and its sink an argument of the player. */
static void
test_quoting_piper (void)
{
    PnNode *node = new_speaker ("piper");

    g_object_set (node, "model", "/no/" NASTY ".onnx", "sink", NASTY, NULL);
    say (node, "hello");
    wait_until_silent (node);
    CHECK_LOG ("piper", "[-m][/no/" NASTY ".onnx][-q][--output_raw]"
                        " sink[] text[hello]\n");
    CHECK_LOG ("paplay", "[--raw][--format=s16le][--rate=22050]"
                         "[--channels=1][-d][" NASTY "]\n");

    g_object_set (node, "sink", "", NULL);
    say (node, "hello");
    wait_until_silent (node);
    CHECK_LOG ("paplay", "[--raw][--format=s16le][--rate=22050]"
                         "[--channels=1]\n");
    g_free (take_log ("piper"));

    g_object_unref (node);
}

/* The text goes to the engine as one line, and never near the shell. */
static void
test_text_is_one_line (void)
{
    PnNode *node = new_speaker ("espeak-ng");

    say (node, "1. " NASTY "\n2.\tszép\r\nnap");
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", " sink[] text[1. " NASTY " 2. szép  nap]\n");

    g_object_unref (node);
}

/* The speed has a decimal point in every locale. */
static void
test_speed_argument (void)
{
    PnNode *node = new_speaker ("espeak-ng");

    g_object_set (node, "speed", 2.0, NULL);
    say (node, "a");
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", "[-s][350] sink[] text[a]\n");

    g_object_set (node, "engine", "flite", NULL);
    say (node, "a");
    wait_until_silent (node);
    CHECK_LOG ("flite", "[--setf][duration_stretch=0.500][-f][-]"
                        " sink[] text[a]\n");

    g_object_set (node, "engine", "piper", "model", "v.onnx", NULL);
    say (node, "a");
    wait_until_silent (node);
    CHECK_LOG ("piper", "[--length-scale][0.500][-m][v.onnx][-q]"
                        "[--output_raw] sink[] text[a]\n");
    g_free (take_log ("paplay"));

    g_object_unref (node);
}

static void
test_queue_limit (void)
{
    PnNode *node = new_speaker ("espeak-ng");

    /* One is spoken, two wait, the rest is dropped with a warning. */
    g_object_set (node, "max-queue", 2, NULL);
    say (node, "1");
    say (node, "2");
    say (node, "3");
    PN_CHECK_CMPINT (logged (node, "Queue full"), ==, 0u);
    say (node, "4");
    say (node, "5");
    PN_CHECK_CMPINT (logged (node, "Queue full"), ==, 2u);

    /* In order, one after the other. */
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", " sink[] text[1]\n sink[] text[2]\n"
                            " sink[] text[3]\n");

    /* There is room again. */
    say (node, "6");
    say (node, "7");
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", " sink[] text[6]\n sink[] text[7]\n");
    PN_CHECK_CMPINT (logged (node, "Queue full"), ==, 2u);

    g_object_unref (node);
}

static void
test_queue_none_or_endless (void)
{
    PnNode  *node     = new_speaker ("espeak-ng");
    GString *expected = g_string_new (NULL);

    /* 0: what comes while it speaks is dropped. */
    g_object_set (node, "max-queue", 0, NULL);
    say (node, "1");
    say (node, "2");
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", " sink[] text[1]\n");
    PN_CHECK_CMPINT (logged (node, "Queue full"), ==, 1u);

    /* -1: nothing is dropped, however many (the default is 16). */
    pn_node_clear_log (node);
    g_object_set (node, "max-queue", -1, NULL);
    for (guint i = 0; i < 20; i++)
    {
        gchar *text = g_strdup_printf ("%u", i);

        say (node, text);
        g_string_append_printf (expected, " sink[] text[%u]\n", i);
        g_free (text);
    }
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", expected->str);
    PN_CHECK_CMPINT (logged (node, "Queue full"), ==, 0u);

    g_string_free (expected, TRUE);
    g_object_unref (node);
}

/* A pipeline that cannot start is an error in the log, and the node is
 * ready for the next message. */
static void
test_failed_start (void)
{
    PnNode *node = new_speaker ("espeak-ng");

    set_shell_available (FALSE);
    say (node, "1");
    PN_CHECK_FALSE (pn_node_is_processing (node));
    PN_CHECK_CMPINT (logged (node, "Could not start"), ==, 1u);
    set_shell_available (TRUE);

    say (node, "2");
    PN_CHECK (pn_node_is_processing (node));
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", " sink[] text[2]\n");

    g_object_unref (node);
}

/* The same with messages waiting: each is tried, and none stays behind to
 * be spoken after a later one. */
static void
test_failed_start_of_queue (void)
{
    PnNode *node = new_speaker ("espeak-ng");

    say (node, "1");
    say (node, "2");
    say (node, "3");
    set_shell_available (FALSE);
    wait_until_silent (node);
    PN_CHECK_CMPINT (logged (node, "Could not start"), ==, 2u);
    set_shell_available (TRUE);

    say (node, "4");
    wait_until_silent (node);
    CHECK_LOG ("espeak-ng", " sink[] text[1]\n sink[] text[4]\n");

    g_object_unref (node);
}

/* What is wrong before anything starts: an engine that is not there, or
 * does not exist, and Piper without a voice. */
static void
test_refused_start (void)
{
    PnNode *node  = new_speaker ("festival");
    gchar  *error = NULL;

    g_object_get (node, "last-error", &error, NULL);
    PN_CHECK (error != NULL && strstr (error, "not installed") != NULL);
    g_free (error);
    say (node, "a");
    PN_CHECK_CMPINT (logged (node, "is not installed"), ==, 1u);

    g_object_set (node, "engine", "nonesuch", NULL);
    say (node, "a");
    PN_CHECK_CMPINT (logged (node, "No speech engine"), ==, 1u);

    g_object_set (node, "engine", "piper", NULL);
    say (node, "a");
    PN_CHECK_CMPINT (logged (node, "requires a voice"), ==, 1u);
    PN_CHECK_FALSE (pn_node_is_processing (node));
    CHECK_LOG ("piper", "");

    g_object_unref (node);
}

int
main (int argc, char **argv)
{
    int status;

    pn_test_init (&argc, &argv, "pn-tts");
    engines_setup ();
    pn_test_add ("label_piper_full_path",     test_label_piper_full_path);
    pn_test_add ("label_piper_no_lang_prefix", test_label_piper_no_lang_prefix);
    pn_test_add ("label_piper_prefix_no_suffix", test_label_piper_prefix_without_suffix);
    pn_test_add ("label_non_piper_verbatim",  test_label_non_piper_verbatim);
    pn_test_add ("language_piper",            test_language_piper);
    pn_test_add ("language_no_locale",        test_language_no_locale);
    pn_test_add ("language_label",            test_language_label);
    pn_test_add ("voice_index_deterministic", test_voice_index_deterministic);
    pn_test_add ("voice_index_in_range",      test_voice_index_in_range);
    pn_test_add ("voice_index_edge_cases",    test_voice_index_edge_cases);
    pn_test_add ("engine_table_seam",         test_engine_table_seam);
    pn_test_add ("quoting_voice",             test_quoting_voice);
    pn_test_add ("quoting_sink",              test_quoting_sink);
    pn_test_add ("quoting_piper",             test_quoting_piper);
    pn_test_add ("text_is_one_line",          test_text_is_one_line);
    pn_test_add ("speed_argument",            test_speed_argument);
    pn_test_add ("queue_limit",               test_queue_limit);
    pn_test_add ("queue_none_or_endless",     test_queue_none_or_endless);
    pn_test_add ("failed_start",              test_failed_start);
    pn_test_add ("failed_start_of_queue",     test_failed_start_of_queue);
    pn_test_add ("refused_start",             test_refused_start);
    status = pn_test_run ();

    pn_test_remove_dir (bin_dir);
    g_free (bin_dir);
    return status;
}
