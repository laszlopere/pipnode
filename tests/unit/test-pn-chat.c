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

/* Unit tests for PnChat.  The bubble layout and on-canvas text entry
 * only matter on screen, so the headless tests cover the contract that
 * holds without a display: receiving a message resolves its text/sender
 * paths and buffers a bubble (capped at #limit), an empty text or a
 * self-loop message (source == this node) buffers nothing, receive()
 * never forwards downstream, and the focus flag round-trips.  The draft in
 * the entry strip is edited through the functions the key handler calls:
 * typing, erasing and moving go by whole characters, and submitting sends
 * the draft and empties it.  Bubble
 * accumulation is observed through pn_chat_get_bubble_count since the
 * bubble store is private.  These pin the logic half the headless/core
 * split (TODO #23) must keep loadable without GTK. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-chat.h"

/* Deliver a message carrying @text under the default text path, from an
 * arbitrary @source (NULL = "someone else"). */
static void
deliver (PnNode *node, PnNode *source, const gchar *text)
{
    PnMessage *msg = pn_message_new (source, NULL);
    if (text != NULL)
        pn_message_set_string (msg, "output", text);
    pn_node_receive_message (node, msg);
    g_object_unref (msg);
}

static void
test_receive_is_a_sink (void)
{
    guint    emits = 0;
    PnChat  *chat  = pn_chat_new ();
    PnNode  *node  = PN_NODE (chat);

    g_signal_connect (node, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);

    /* Receiving buffers a bubble but never forwards a message. */
    deliver (node, NULL, "hello");
    deliver (node, NULL, "world");

    PN_CHECK_CMPINT (emits, ==, 0);
    g_object_unref (node);
}

static void
test_path_defaults (void)
{
    PnChat *chat   = pn_chat_new ();
    gchar  *text   = NULL;
    gchar  *sender = NULL;

    g_object_get (chat, "text-path", &text, "sender-path", &sender, NULL);
    PN_CHECK_CMPSTR (text,   ==, "data/output");
    PN_CHECK_CMPSTR (sender, ==, "data/from_long_name");

    g_free (text);
    g_free (sender);
    g_object_unref (chat);
}

static void
test_receive_pushes_bubble (void)
{
    PnChat *chat = pn_chat_new ();
    PnNode *node = PN_NODE (chat);

    PN_CHECK_CMPINT (pn_chat_get_bubble_count (chat), ==, 0u);
    deliver (node, NULL, "hi there");
    PN_CHECK_CMPINT (pn_chat_get_bubble_count (chat), ==, 1u);

    g_object_unref (node);
}

static void
test_empty_text_buffers_nothing (void)
{
    PnChat *chat = pn_chat_new ();
    PnNode *node = PN_NODE (chat);

    /* No text payload at all, and an explicit empty string, both leave
     * the history untouched. */
    deliver (node, NULL, NULL);
    deliver (node, NULL, "");
    PN_CHECK_CMPINT (pn_chat_get_bubble_count (chat), ==, 0u);

    g_object_unref (node);
}

static void
test_self_loop_is_suppressed (void)
{
    PnChat *chat = pn_chat_new ();
    PnNode *node = PN_NODE (chat);

    /* A message whose source is this very node is the loop-back of its
     * own send; the send path already buffered the bubble locally, so
     * receive() must drop it rather than duplicate it. */
    deliver (node, node, "echo");
    PN_CHECK_CMPINT (pn_chat_get_bubble_count (chat), ==, 0u);

    g_object_unref (node);
}

static void
test_buffer_trims_to_limit (void)
{
    PnChat *chat = pn_chat_new ();
    PnNode *node = PN_NODE (chat);

    g_object_set (chat, "limit", 2u, NULL);
    deliver (node, NULL, "one");
    deliver (node, NULL, "two");
    deliver (node, NULL, "three");
    PN_CHECK_CMPINT (pn_chat_get_bubble_count (chat), ==, 2u);

    g_object_unref (node);
}

static void
test_focus_round_trips (void)
{
    PnChat *chat = pn_chat_new ();

    /* A fresh chat is not focused; the flag round-trips both ways. */
    PN_CHECK_FALSE (pn_chat_get_focused (chat));
    pn_chat_set_focused (chat, TRUE);
    PN_CHECK (pn_chat_get_focused (chat));
    pn_chat_set_focused (chat, FALSE);
    PN_CHECK_FALSE (pn_chat_get_focused (chat));

    g_object_unref (chat);
}

/* ------------------------------------------------------------------ */
/*  Editing the draft                                                  */
/* ------------------------------------------------------------------ */

static gsize
caret (PnChat *chat)
{
    PnChatPaintState ps;

    pn_chat_get_paint_state (chat, &ps);
    return ps.caret_byte;
}

/* The draft with a "|" where the caret is.  Free with g_free(). */
static gchar *
draft_with_caret (PnChat *chat)
{
    GString *s = g_string_new (pn_chat_peek_draft (chat));

    PN_CHECK (caret (chat) <= s->len);
    g_string_insert_c (s, (gssize) MIN (caret (chat), s->len), '|');
    return g_string_free (s, FALSE);
}

#define CHECK_DRAFT(chat, expected) G_STMT_START {    \
        gchar *draft_ = draft_with_caret (chat);      \
        PN_CHECK_CMPSTR (draft_, ==, expected);       \
        g_free (draft_);                              \
    } G_STMT_END

static void
test_draft_typing (void)
{
    PnChat *chat = pn_chat_new ();

    CHECK_DRAFT (chat, "|");
    pn_chat_draft_insert (chat, "a", 1);
    pn_chat_draft_insert (chat, "cd", -1);
    CHECK_DRAFT (chat, "acd|");

    /* In the middle, and only the @len bytes asked for. */
    pn_chat_caret_left (chat);
    pn_chat_caret_left (chat);
    pn_chat_draft_insert (chat, "bXYZ", 1);
    CHECK_DRAFT (chat, "ab|cd");

    pn_chat_draft_insert (chat, NULL, -1);
    pn_chat_draft_insert (chat, "", -1);
    pn_chat_draft_insert (chat, "x", 0);
    CHECK_DRAFT (chat, "ab|cd");

    g_object_unref (chat);
}

static void
test_draft_erasing (void)
{
    PnChat *chat = pn_chat_new ();

    /* Nothing to erase. */
    pn_chat_draft_backspace (chat);
    pn_chat_draft_delete (chat);
    CHECK_DRAFT (chat, "|");

    pn_chat_draft_insert (chat, "abcd", -1);
    pn_chat_draft_delete (chat);          /* nothing after the caret */
    CHECK_DRAFT (chat, "abcd|");
    pn_chat_draft_backspace (chat);
    CHECK_DRAFT (chat, "abc|");

    pn_chat_caret_home (chat);
    pn_chat_draft_backspace (chat);       /* nothing before the caret */
    CHECK_DRAFT (chat, "|abc");
    pn_chat_draft_delete (chat);
    CHECK_DRAFT (chat, "|bc");

    g_object_unref (chat);
}

static void
test_draft_moving (void)
{
    PnChat *chat = pn_chat_new ();

    pn_chat_caret_left (chat);
    pn_chat_caret_right (chat);
    pn_chat_caret_end (chat);
    CHECK_DRAFT (chat, "|");

    pn_chat_draft_insert (chat, "abc", -1);
    pn_chat_caret_right (chat);
    CHECK_DRAFT (chat, "abc|");
    pn_chat_caret_left (chat);
    CHECK_DRAFT (chat, "ab|c");
    pn_chat_caret_home (chat);
    pn_chat_caret_left (chat);
    CHECK_DRAFT (chat, "|abc");
    pn_chat_caret_right (chat);
    CHECK_DRAFT (chat, "a|bc");
    pn_chat_caret_end (chat);
    CHECK_DRAFT (chat, "abc|");

    g_object_unref (chat);
}

/* Characters of two, three and four bytes are never cut in half. */
static void
test_draft_multibyte (void)
{
    PnChat *chat = pn_chat_new ();

    pn_chat_draft_insert (chat, "é€😀", -1);
    pn_chat_caret_left (chat);
    CHECK_DRAFT (chat, "é€|😀");
    pn_chat_caret_left (chat);
    CHECK_DRAFT (chat, "é|€😀");
    pn_chat_caret_left (chat);
    CHECK_DRAFT (chat, "|é€😀");
    pn_chat_caret_right (chat);
    pn_chat_caret_right (chat);
    CHECK_DRAFT (chat, "é€|😀");

    pn_chat_draft_backspace (chat);
    CHECK_DRAFT (chat, "é|😀");
    pn_chat_draft_insert (chat, "ő", -1);
    CHECK_DRAFT (chat, "éő|😀");
    pn_chat_draft_delete (chat);
    CHECK_DRAFT (chat, "éő|");

    g_object_unref (chat);
}

/* Leaving the entry strip keeps the unfinished text. */
static void
test_draft_survives_defocus (void)
{
    PnChat *chat = pn_chat_new ();

    pn_chat_set_focused (chat, TRUE);
    pn_chat_draft_insert (chat, "later", -1);
    pn_chat_caret_left (chat);
    pn_chat_set_focused (chat, FALSE);
    pn_chat_set_focused (chat, TRUE);
    CHECK_DRAFT (chat, "late|r");
    pn_chat_set_focused (chat, FALSE);

    g_object_unref (chat);
}

static void
keep_message (PnNode *node, PnMessage *message, gpointer slot)
{
    (void) node;
    g_set_object ((PnMessage **) slot, message);
}

static void
test_submit_sends_draft (void)
{
    PnChat       *chat = pn_chat_new ();
    PnMessage    *sent = NULL;
    PnChatBubble *b;

    g_object_set (chat, "me-name", "Alice", NULL);
    g_signal_connect (chat, "message", G_CALLBACK (keep_message), &sent);

    pn_chat_draft_insert (chat, "  szép napot  ", -1);
    pn_chat_submit (chat);

    /* Without the blanks at its ends, under the name of the user. */
    PN_CHECK_CMPSTR (pn_test_str  (sent, "output"),         ==, "szép napot");
    PN_CHECK_CMPSTR (pn_test_str  (sent, "from_long_name"), ==, "Alice");
    PN_CHECK        (pn_test_bool (sent, "success"));

    PN_CHECK_CMPINT (pn_chat_get_bubble_count (chat), ==, 1u);
    b = g_queue_peek_tail (pn_chat_peek_bubbles (chat));
    PN_CHECK (b != NULL && b->mine);
    PN_CHECK_CMPSTR (b != NULL ? b->text   : NULL, ==, "szép napot");
    PN_CHECK_CMPSTR (b != NULL ? b->sender : NULL, ==, "Alice");

    /* The next one starts from nothing. */
    CHECK_DRAFT (chat, "|");
    pn_chat_draft_insert (chat, "x", -1);
    CHECK_DRAFT (chat, "x|");

    g_clear_object (&sent);
    g_object_unref (chat);
}

static void
test_submit_blank_sends_nothing (void)
{
    PnChat *chat  = pn_chat_new ();
    guint   emits = 0;

    g_signal_connect (chat, "message",
                      G_CALLBACK (pn_test_count_emits), &emits);

    pn_chat_submit (chat);
    pn_chat_draft_insert (chat, "   ", -1);
    pn_chat_submit (chat);

    PN_CHECK_CMPINT (emits, ==, 0u);
    PN_CHECK_CMPINT (pn_chat_get_bubble_count (chat), ==, 0u);
    CHECK_DRAFT (chat, "|");

    g_object_unref (chat);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-chat");
    pn_test_add ("receive_is_a_sink",        test_receive_is_a_sink);
    pn_test_add ("path_defaults",            test_path_defaults);
    pn_test_add ("receive_pushes_bubble",    test_receive_pushes_bubble);
    pn_test_add ("empty_text_buffers_nothing", test_empty_text_buffers_nothing);
    pn_test_add ("self_loop_is_suppressed",  test_self_loop_is_suppressed);
    pn_test_add ("buffer_trims_to_limit",    test_buffer_trims_to_limit);
    pn_test_add ("focus_round_trips",        test_focus_round_trips);
    pn_test_add ("draft_typing",             test_draft_typing);
    pn_test_add ("draft_erasing",            test_draft_erasing);
    pn_test_add ("draft_moving",             test_draft_moving);
    pn_test_add ("draft_multibyte",          test_draft_multibyte);
    pn_test_add ("draft_survives_defocus",   test_draft_survives_defocus);
    pn_test_add ("submit_sends_draft",       test_submit_sends_draft);
    pn_test_add ("submit_blank",             test_submit_blank_sends_nothing);
    return pn_test_run ();
}
