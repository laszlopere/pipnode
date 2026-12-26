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

/* Unit tests for the PnMeshtastic *node object* -- its GObject contract,
 * as distinct from the protocol/transport layer pinned by the mesh-*
 * suite (test-pn-mesh-pb / -frame / -node / -discover / -inuse / -qr).
 * Those cover the shared codec, framing, serial open and the node's
 * outbound ToRadio byte builders; none of them instantiate the node, so
 * the node's own GObject behaviour was unpinned.  Here we cover, with no
 * serial/device/GUI/network I/O at all:
 *
 *   - property defaults + the source/sink port shape (input + output,
 *     class name, transient runtime props all start cleared);
 *   - device/channel property round-trips with the worker suppressed
 *     (node disabled), so set_property never spawns a thread or touches
 *     a /dev path;
 *   - the has-error visual gating: unconfigured -> error, a picked
 *     device -> ok, cleared device -> error again;
 *   - the receive() sink guard: when not connected it validates the
 *     `output` member and silently drops, never emitting downstream;
 *   - the FromRadio -> PnMessage bag construction in worker_on_frame:
 *     a TEXT_MESSAGE_APP packet surfaces with the full documented bag
 *     (output / from_node_id / from_long_name / channel_index /
 *     channel_name / packet_id / rx_time / hop_limit / hop_start /
 *     broadcast), sender + channel names resolve from the live session
 *     and fall back to the hex id / absent member when unknown, and a
 *     non-text packet is dropped;
 *   - the message of a connection failure: the reason in both `output`
 *     and `error`;
 *   - the threads: what the worker reports waits for the main thread
 *     while no main loop runs, and dispose leaves nothing queued;
 *   - malformed input: length prefixes that run past the frame, up to
 *     ones that would wrap the read position, end the parse of both the
 *     live and the handshake frame handler at every nesting level.
 *
 * worker_on_frame() emits through the default main context (the worker
 * normally runs off-thread), so each receive case drives a bounded
 * g_main_context iteration to deliver the queued emit -- no real radio,
 * no open port, no display.  The static helpers are reached by compiling
 * the node's translation unit straight into the test (the mesh-node and
 * shell-node tests do the same); its few exported symbols win at link
 * time over the libpipnode-core copies. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>
#include <unistd.h>    /* alarm */

#include "pntest.h"

/* The node's translation unit, static helpers and GObject type and all. */
#include "pn-meshtastic.c"

/* ------------------------------------------------------------------ */
/*  Emit capture                                                       */
/* ------------------------------------------------------------------ */

static PnMessage *g_captured;   /* last message seen on "message" (owned) */
static guint      g_emits;      /* count of "message" emissions           */

static void
on_message (PnNode *node, PnMessage *message, gpointer ud)
{
    (void) node;
    (void) ud;
    g_emits++;
    g_clear_object (&g_captured);
    g_captured = g_object_ref (message);
}

static void
reset_capture (void)
{
    g_clear_object (&g_captured);
    g_emits = 0;
}

/* Drain every ready source on the default main context (where
 * worker_on_frame's emit trampoline queues), bounded so a stray source
 * can never hang the test. */
static void
drain_main (void)
{
    for (int i = 0; i < 1000; i++)
        if (!g_main_context_iteration (NULL, FALSE))
            break;
}

/* Build a bare FromRadio payload (the bytes worker_on_frame receives
 * after the frame reader strips the 0x94 0xC3 envelope) carrying one
 * MeshPacket whose decoded Data is portnum @portnum with @text.  Reuses
 * the node's own protobuf encoders so the decoder under test is fed
 * exactly what the encoder produces. */
static GBytes *
make_fromradio_text (guint32      from,
                     guint32      to,
                     guint        channel,
                     guint        portnum,
                     const gchar *text,
                     guint32      packet_id,
                     guint32      rx_time,
                     guint        hop_limit,
                     guint        hop_start)
{
    GByteArray *data = g_byte_array_new ();
    pb_encode_varint_field (data, 1, portnum);
    pb_encode_len_field    (data, 2, (const guint8 *) text, strlen (text));

    GByteArray *pkt = g_byte_array_new ();
    pb_encode_fixed32_field (pkt, 1, from);
    pb_encode_fixed32_field (pkt, 2, to);
    pb_encode_varint_field  (pkt, 3, channel);
    pb_encode_len_field     (pkt, 4, data->data, data->len);
    pb_encode_fixed32_field (pkt, 6, packet_id);
    pb_encode_fixed32_field (pkt, 7, rx_time);
    pb_encode_varint_field  (pkt, 10, hop_limit);
    pb_encode_varint_field  (pkt, 13, hop_start);

    GByteArray *fr = g_byte_array_new ();
    pb_encode_len_field (fr, 2, pkt->data, pkt->len);

    g_byte_array_free (data, TRUE);
    g_byte_array_free (pkt, TRUE);
    return g_byte_array_free_to_bytes (fr);
}

/* Feed @fr to worker_on_frame against @session and pump the main loop so
 * any queued emit is delivered to on_message. */
static void
deliver_frame (PnMeshtastic *self, PnMeshSession *session, GBytes *fr)
{
    PnReadCtx     ctx  = { self, session };
    gsize         len;
    const guint8 *data = g_bytes_get_data (fr, &len);
    worker_on_frame (data, len, &ctx);
    drain_main ();
}

/* ------------------------------------------------------------------ */
/*  Property contract                                                  */
/* ------------------------------------------------------------------ */

/* A fresh node is an input+output "Meshtastic" node with empty,
 * cleared-runtime properties. */
static void
test_property_defaults (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    PnNode       *node = PN_NODE (self);

    gchar    *device = NULL, *channel = NULL, *busy_path = NULL, *err = NULL;
    gboolean  busy   = TRUE;
    guint     hw     = 99;

    g_object_get (self,
                  "device",         &device,
                  "channel",        &channel,
                  "busy",           &busy,
                  "hw-model",       &hw,
                  "last-busy-path", &busy_path,
                  "last-error",     &err,
                  NULL);

    PN_CHECK_CMPSTR (device,  ==, "");
    PN_CHECK_CMPSTR (channel, ==, "");
    PN_CHECK_FALSE  (busy);
    PN_CHECK_CMPINT (hw, ==, 0u);
    PN_CHECK (busy_path == NULL);     /* default NULL, runtime-only */
    PN_CHECK (err == NULL);

    /* Bidirectional bridge: both ports present. */
    PN_CHECK (pn_node_get_has_input  (node));
    PN_CHECK (pn_node_get_has_output (node));
    PN_CHECK_CMPSTR (pn_node_get_class_name (node), ==, "Meshtastic");

    g_free (device);
    g_free (channel);
    g_free (busy_path);
    g_free (err);
    g_object_unref (self);
}

/* device + channel round-trip through their properties.  The node is
 * disabled first so set_property's worker_restart never spawns a thread
 * or opens the path. */
static void
test_property_round_trip (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    gchar        *out  = NULL;

    pn_node_set_disabled (PN_NODE (self), TRUE);

    g_object_set (self, "device", "/dev/pn-mesh-test-xyz", NULL);
    g_object_get (self, "device", &out, NULL);
    PN_CHECK_CMPSTR (out, ==, "/dev/pn-mesh-test-xyz");
    g_clear_pointer (&out, g_free);

    g_object_set (self, "channel", "LongFast", NULL);
    g_object_get (self, "channel", &out, NULL);
    PN_CHECK_CMPSTR (out, ==, "LongFast");
    g_clear_pointer (&out, g_free);

    drain_main ();   /* flush queued clear-banner closures before unref */
    g_object_unref (self);
}

/* has-error tracks "configured": unconfigured (no device) is an error
 * state, a picked device clears it, clearing the device re-arms it.
 * Disabled throughout so no worker runs. */
static void
test_has_error_gating (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    PnNode       *node = PN_NODE (self);

    /* Fresh node has no device -> warning state. */
    PN_CHECK (pn_node_get_has_error (node));

    pn_node_set_disabled (node, TRUE);

    g_object_set (self, "device", "/dev/pn-mesh-test-xyz", NULL);
    PN_CHECK_FALSE (pn_node_get_has_error (node));   /* configured -> ok */

    g_object_set (self, "device", "", NULL);
    PN_CHECK (pn_node_get_has_error (node));          /* cleared -> warning */

    drain_main ();
    g_object_unref (self);
}

/* ------------------------------------------------------------------ */
/*  receive() sink guard                                               */
/* ------------------------------------------------------------------ */

/* With no worker (never connected) receive() is a safe sink: it validates
 * the `output` member and drops everything, never emitting downstream. */
static void
test_receive_sink_not_connected (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    PnNode       *node = PN_NODE (self);
    PnMessage    *msg  = pn_message_new (NULL, NULL);

    reset_capture ();
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);

    /* A well-formed outbound text: dropped because not connected. */
    pn_message_set_string (msg, "output", "hi");
    pn_node_receive_message (node, msg);

    /* No `output` member at all: ignored. */
    g_object_unref (msg);
    msg = pn_message_new (NULL, NULL);
    pn_message_set_boolean (msg, "success", TRUE);
    pn_node_receive_message (node, msg);

    /* Empty `output`: ignored. */
    pn_message_set_string (msg, "output", "");
    pn_node_receive_message (node, msg);

    drain_main ();
    PN_CHECK_CMPINT (g_emits, ==, 0);
    PN_CHECK (g_captured == NULL);

    reset_capture ();
    g_object_unref (msg);
    g_object_unref (self);
}

/* ------------------------------------------------------------------ */
/*  FromRadio -> PnMessage bag (worker_on_frame)                       */
/* ------------------------------------------------------------------ */

/* A TEXT_MESSAGE_APP packet surfaces as one message carrying the full
 * documented bag, with sender + channel names resolved from the live
 * session. */
static void
test_rx_text_message_bag (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    PnMeshSession session;

    mesh_session_init (&session);
    /* Channel index 1 is named, and node 0x11223344 has a long name. */
    PnMeshChannel ch = { 1, g_strdup ("LongFast"), 1 };
    g_array_append_val (session.channels, ch);
    g_hash_table_insert (session.node_names,
                         GUINT_TO_POINTER (0x11223344u), g_strdup ("Alice"));

    reset_capture ();
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);

    GBytes *fr = make_fromradio_text (0x11223344u, PN_MESH_BROADCAST, 1,
                                      PN_MESH_PORT_TEXT, "hello",
                                      0xBEEFu, 0x1E240u, 3, 5);
    deliver_frame (self, &session, fr);
    g_bytes_unref (fr);

    PN_CHECK_CMPINT (g_emits, ==, 1);
    PN_CHECK (g_captured != NULL);
    if (g_captured != NULL)
    {
        PN_CHECK (pn_test_bool (g_captured, "success"));
        PN_CHECK_CMPSTR (pn_test_str (g_captured, "output"), ==, "hello");
        PN_CHECK_CMPSTR (pn_test_str (g_captured, "from_node_id"),
                         ==, "!11223344");
        PN_CHECK_CMPSTR (pn_test_str (g_captured, "from_long_name"),
                         ==, "Alice");
        PN_CHECK_CMPINT ((gint) pn_test_num (g_captured, "channel_index"),
                         ==, 1);
        PN_CHECK_CMPSTR (pn_test_str (g_captured, "channel_name"),
                         ==, "LongFast");
        PN_CHECK_CMPINT ((gint) pn_test_num (g_captured, "packet_id"),
                         ==, 0xBEEF);
        PN_CHECK_CMPINT ((gint) pn_test_num (g_captured, "rx_time"),
                         ==, 0x1E240);
        PN_CHECK_CMPINT ((gint) pn_test_num (g_captured, "hop_limit"),
                         ==, 3);
        PN_CHECK_CMPINT ((gint) pn_test_num (g_captured, "hop_start"),
                         ==, 5);
        PN_CHECK (pn_test_bool (g_captured, "broadcast"));   /* to == BCAST */
    }

    reset_capture ();
    mesh_session_clear (&session);
    g_object_unref (self);
}

/* When the session knows neither the sender nor the channel, the bag
 * still emits: from_long_name falls back to the hex id and channel_name
 * is simply absent.  A non-broadcast `to` reports broadcast=FALSE. */
static void
test_rx_fallback_no_session (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    PnMeshSession session;

    mesh_session_init (&session);   /* empty: no channels, no node names */

    reset_capture ();
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);

    GBytes *fr = make_fromradio_text (0xABCDEF01u, 0x00000007u, 0,
                                      PN_MESH_PORT_TEXT, "yo",
                                      1, 2, 0, 0);
    deliver_frame (self, &session, fr);
    g_bytes_unref (fr);

    PN_CHECK_CMPINT (g_emits, ==, 1);
    if (g_captured != NULL)
    {
        PN_CHECK_CMPSTR (pn_test_str (g_captured, "from_node_id"),
                         ==, "!abcdef01");
        /* Unknown sender -> long name mirrors the hex id. */
        PN_CHECK_CMPSTR (pn_test_str (g_captured, "from_long_name"),
                         ==, "!abcdef01");
        /* Unknown channel -> no channel_name member at all. */
        PN_CHECK_FALSE (pn_test_has (g_captured, "channel_name"));
        PN_CHECK_FALSE (pn_test_bool (g_captured, "broadcast"));
    }

    reset_capture ();
    mesh_session_clear (&session);
    g_object_unref (self);
}

/* A non-text packet (portnum != TEXT_MESSAGE_APP) is decoded but never
 * surfaced -- the node only forwards text. */
static void
test_rx_non_text_dropped (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    PnMeshSession session;

    mesh_session_init (&session);

    reset_capture ();
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);

    /* portnum 3 (POSITION_APP) instead of TEXT. */
    GBytes *fr = make_fromradio_text (0x11223344u, PN_MESH_BROADCAST, 0,
                                      3, "ignored", 1, 1, 1, 1);
    deliver_frame (self, &session, fr);
    g_bytes_unref (fr);

    PN_CHECK_CMPINT (g_emits, ==, 0);
    PN_CHECK (g_captured == NULL);

    reset_capture ();
    mesh_session_clear (&session);
    g_object_unref (self);
}

/* ------------------------------------------------------------------ */
/*  Malformed length prefixes                                          */
/* ------------------------------------------------------------------ */

/* Append a length-delimited tag for @field announcing @claimed bytes,
 * with no payload behind it. */
static void
append_claimed_len (GByteArray *out, guint field, guint64 claimed)
{
    pb_encode_tag    (out, field, PN_MESH_PB_WIRE_LEN);
    pb_encode_varint (out, claimed);
}

/* Lengths that all run past the frame.  The ones near 2^64 wrap a
 * position + length sum: -11 takes an 11-byte frame's position back to
 * exactly 0. */
static const guint64 bad_lengths[] = {
    1,
    G_MAXUINT32,
    G_MAXINT64,
    G_MAXUINT64 - 10,       /* -11 */
    G_MAXUINT64 - 1,
    G_MAXUINT64,
};

/* Field paths from FromRadio down to a length-delimited field, 0-ended:
 * every field the node reads, and unknown ones it skips. */
static const guint bad_paths[][5] = {
    { 2 },                  /* packet                                  */
    { 2, 4 },               /* packet.decoded                          */
    { 2, 4, 2 },            /* packet.decoded.payload                  */
    { 2, 4, 15 },           /* packet.decoded, unknown field           */
    { 2, 14 },              /* packet, unknown field                   */
    { 3 },                  /* my_info                                 */
    { 3, 14 },              /* my_info, unknown field                  */
    { 4 },                  /* node_info                               */
    { 4, 2 },               /* node_info.user                          */
    { 4, 2, 2 },            /* node_info.user.long_name                */
    { 4, 2, 14 },           /* node_info.user, unknown field           */
    { 4, 14 },              /* node_info, unknown field                */
    { 10 },                 /* channel                                 */
    { 10, 2 },              /* channel.settings                        */
    { 10, 2, 3 },           /* channel.settings.name                   */
    { 10, 2, 14 },          /* channel.settings, unknown field         */
    { 10, 14 },             /* channel, unknown field                  */
    { 14 },                 /* FromRadio, unknown field                */
};

/* A frame whose innermost field on @path claims @claimed bytes; the
 * messages around it carry their true length. */
static GBytes *
make_bad_length_frame (const guint *path, guint64 claimed)
{
    GByteArray *msg   = g_byte_array_new ();
    guint       depth = 0;

    while (path[depth] != 0)
        depth++;

    append_claimed_len (msg, path[--depth], claimed);
    while (depth > 0)
    {
        GByteArray *outer = g_byte_array_new ();
        pb_encode_len_field (outer, path[--depth], msg->data, msg->len);
        g_byte_array_free (msg, TRUE);
        msg = outer;
    }
    return g_byte_array_free_to_bytes (msg);
}

/* No oversized length, at any level, may hang, crash or surface
 * anything -- neither while connected nor during the handshake. */
static void
test_rx_bad_lengths (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    PnMeshSession session;

    mesh_session_init (&session);
    reset_capture ();
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);

    /* A parser that loops forever must fail the test, not hang it. */
    alarm (30);

    for (gsize i = 0; i < G_N_ELEMENTS (bad_paths); i++)
        for (gsize j = 0; j < G_N_ELEMENTS (bad_lengths); j++)
        {
            GBytes        *fr  = make_bad_length_frame (bad_paths[i],
                                                        bad_lengths[j]);
            PnHandshakeCtx hs  = { &session };
            gsize          len;
            const guint8  *data = g_bytes_get_data (fr, &len);

            deliver_frame (self, &session, fr);
            handshake_on_frame (data, len, &hs);
            g_bytes_unref (fr);
        }

    alarm (0);

    PN_CHECK_CMPINT (g_emits, ==, 0);
    PN_CHECK_CMPINT (g_hash_table_size (session.node_names), ==, 0);
    PN_CHECK_CMPINT (session.channels->len, ==, 0);
    PN_CHECK_FALSE  (session.config_complete);

    reset_capture ();
    mesh_session_clear (&session);
    g_object_unref (self);
}

/* The handshake handler collects the node number, hardware model, node
 * name and channel from well-formed frames. */
static void
test_handshake_collects (void)
{
    static const guint8 frame[] = {
        0x1A, 0x02, 0x08, 0x07,             /* my_info { num = 7 }      */
        0x22, 0x0B,                         /* node_info                */
            0x08, 0x07,                     /*   num = 7                */
            0x12, 0x07,                     /*   user                   */
                0x12, 0x03, 'B', 'o', 'b',  /*     long_name            */
                0x28, 0x2B,                 /*     hw_model = 43        */
        0x52, 0x0A,                         /* channel                  */
            0x08, 0x01,                     /*   index = 1              */
            0x12, 0x04,                     /*   settings               */
                0x1A, 0x02, 'L', 'F',       /*     name                 */
            0x18, 0x02,                     /*   role = 2               */
        0x38, 0x01,                         /* config_complete_id = 1   */
    };
    PnMeshSession  session;
    PnHandshakeCtx hs = { &session };

    mesh_session_init (&session);
    handshake_on_frame (frame, sizeof frame, &hs);

    PN_CHECK_CMPINT (session.my_node_num, ==, 7);
    PN_CHECK_CMPINT (session.my_hw_model, ==, 43);
    PN_CHECK_CMPSTR (g_hash_table_lookup (session.node_names,
                                          GUINT_TO_POINTER (7)), ==, "Bob");
    PN_CHECK_CMPINT (session.channels->len, ==, 1);
    if (session.channels->len == 1)
    {
        PnMeshChannel *ch = &g_array_index (session.channels,
                                            PnMeshChannel, 0);
        PN_CHECK_CMPINT (ch->index, ==, 1);
        PN_CHECK_CMPSTR (ch->name,  ==, "LF");
        PN_CHECK_CMPINT (ch->role,  ==, 2);
    }
    PN_CHECK (session.config_complete);

    mesh_session_clear (&session);
}

/* A connection failure is reported downstream with a readable `output`,
 * like that of any other node, besides `error`. */
static void
test_failure_message_bag (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    JsonObject   *data;

    /* Not disabled, for a disabled node emits nothing; without a device
     * no worker starts either. */
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);
    reset_capture ();

    emit_error_message (self, "serial port hung up");
    drain_main ();

    PN_CHECK_CMPINT (g_emits, ==, 1u);
    PN_CHECK (g_captured != NULL);
    if (g_captured != NULL)
    {
        data = pn_message_get_data (g_captured);
        PN_CHECK_FALSE (json_object_get_boolean_member (data, "success"));
        PN_CHECK_CMPSTR (json_object_get_string_member (data, "output"), ==,
                         "serial port hung up");
        PN_CHECK_CMPSTR (json_object_get_string_member (data, "error"), ==,
                         "serial port hung up");
    }

    reset_capture ();
    g_object_unref (self);
}

/* ------------------------------------------------------------------ */
/*  Worker thread -> main thread                                       */
/* ------------------------------------------------------------------ */

/* Where the reports of the worker arrived. */
typedef struct
{
    guint    here;         /* on the thread of the test, the main one */
    guint    elsewhere;
    GThread *main_thread;
} Deliveries;

static void
note_delivery (Deliveries *d)
{
    if (g_thread_self () == d->main_thread)
        d->here++;
    else
        d->elsewhere++;
}

static void
on_message_note_thread (PnNode *node, PnMessage *message, gpointer ud)
{
    (void) node;
    (void) message;
    note_delivery (ud);
}

static void
on_notify_note_thread (GObject *object, GParamSpec *pspec, gpointer ud)
{
    (void) object;
    (void) pspec;
    note_delivery (ud);
}

/* Calls every function the worker reports through, each with a change. */
static gpointer
report_everything (gpointer data)
{
    PnMeshtastic *self = data;

    emit_message_on_main       (self, pn_message_new (PN_NODE (self), NULL));
    set_busy_on_main           (self, TRUE);
    set_hw_model_on_main       (self, 43);
    set_last_busy_path_on_main (self, "/dev/pn-mesh-test-xyz");
    set_last_error_on_main     (self, "broken");
    clear_device_on_main       (self);
    return NULL;
}

/* While no main loop runs (a worksheet still loading, or closing) another
 * thread must leave each of the six kinds of report to the main thread. */
static void
test_reports_wait_for_main (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    Deliveries    d    = { 0, 0, g_thread_self () };

    /* Set directly, for the property would start a worker. */
    g_free (self->device);
    self->device = g_strdup ("/dev/pn-mesh-test-xyz");

    g_signal_connect (self, "message",
                      G_CALLBACK (on_message_note_thread), &d);
    g_signal_connect (self, "notify::busy",
                      G_CALLBACK (on_notify_note_thread), &d);
    g_signal_connect (self, "notify::hw-model",
                      G_CALLBACK (on_notify_note_thread), &d);
    g_signal_connect (self, "notify::last-busy-path",
                      G_CALLBACK (on_notify_note_thread), &d);
    g_signal_connect (self, "notify::last-error",
                      G_CALLBACK (on_notify_note_thread), &d);
    g_signal_connect (self, "notify::device",
                      G_CALLBACK (on_notify_note_thread), &d);

    g_thread_join (g_thread_new ("reporter", report_everything, self));

    PN_CHECK_CMPINT (d.here, ==, 0);
    PN_CHECK_CMPINT (d.elsewhere, ==, 0);
    PN_CHECK_FALSE  (self->busy);
    PN_CHECK_CMPINT (self->hw_model, ==, 0);
    PN_CHECK        (self->last_busy_path == NULL);
    PN_CHECK        (self->last_error == NULL);
    PN_CHECK_CMPSTR (self->device, ==, "/dev/pn-mesh-test-xyz");

    drain_main ();

    PN_CHECK_CMPINT (d.here, ==, 6);
    PN_CHECK_CMPINT (d.elsewhere, ==, 0);
    PN_CHECK        (self->busy);
    PN_CHECK_CMPINT (self->hw_model, ==, 43);
    PN_CHECK_CMPSTR (self->last_busy_path, ==, "/dev/pn-mesh-test-xyz");
    PN_CHECK_CMPSTR (self->last_error, ==, "broken");
    PN_CHECK_CMPSTR (self->device, ==, "");

    g_object_unref (self);
}

/* The real worker, on a device that is not there, while the last other
 * reference to the node goes away: what it reported keeps the node, and the
 * main thread, not the worker, lets it go. */
static void
test_worker_leaves_node_to_main (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();
    gpointer      weak = self;
    Deliveries    d    = { 0, 0, g_thread_self () };

    g_object_add_weak_pointer (G_OBJECT (self), &weak);
    g_signal_connect (self, "message",
                      G_CALLBACK (on_message_note_thread), &d);
    g_signal_connect (self, "notify::last-error",
                      G_CALLBACK (on_notify_note_thread), &d);

    g_free (self->device);
    self->device = g_strdup ("/nonexistent/pn-mesh-test-xyz");
    /* Joined here, so that all its reports are out before the checks. */
    g_thread_join (g_thread_new ("pn-meshtastic", worker_main, self));

    PN_CHECK_CMPINT (d.here, ==, 0);
    PN_CHECK_CMPINT (d.elsewhere, ==, 0);

    g_object_unref (self);
    PN_CHECK (weak != NULL);

    /* The processing glow may hold the node a little longer. */
    for (int i = 0; i < 3000 && weak != NULL; i++)
    {
        drain_main ();
        g_usleep (1000);
    }
    PN_CHECK (weak == NULL);
    PN_CHECK_CMPINT (d.here, ==, 2);
    PN_CHECK_CMPINT (d.elsewhere, ==, 0);
}

static gpointer
return_at_once (gpointer data)
{
    return data;
}

/* Disposing a node that has a worker queues nothing: that would take a new
 * reference to the node, and keep it until a main loop runs again. */
static void
test_dispose_queues_nothing (void)
{
    PnMeshtastic *self = pn_meshtastic_new ();

    drain_main ();
    self->busy     = TRUE;
    self->hw_model = 43;
    self->worker   = g_thread_new ("pn-meshtastic", return_at_once, NULL);

    g_object_unref (self);
    PN_CHECK_FALSE (g_main_context_pending (NULL));
    drain_main ();
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-meshtastic");

    /* Property contract */
    pn_test_add ("property_defaults",      test_property_defaults);
    pn_test_add ("property_round_trip",    test_property_round_trip);
    pn_test_add ("has_error_gating",       test_has_error_gating);

    /* receive() sink guard */
    pn_test_add ("receive_sink_not_conn",  test_receive_sink_not_connected);

    /* FromRadio -> PnMessage bag */
    pn_test_add ("rx_text_message_bag",    test_rx_text_message_bag);
    pn_test_add ("rx_fallback_no_session", test_rx_fallback_no_session);
    pn_test_add ("rx_non_text_dropped",    test_rx_non_text_dropped);

    /* Connection failure -> PnMessage bag */
    pn_test_add ("failure_message_bag",    test_failure_message_bag);

    /* Worker thread -> main thread */
    pn_test_add ("reports_wait_for_main",  test_reports_wait_for_main);
    pn_test_add ("worker_leaves_node_to_main",
                 test_worker_leaves_node_to_main);
    pn_test_add ("dispose_queues_nothing", test_dispose_queues_nothing);

    /* Handshake frames + malformed length prefixes */
    pn_test_add ("handshake_collects",     test_handshake_collects);
    pn_test_add ("rx_bad_lengths",         test_rx_bad_lengths);

    return pn_test_run ();
}
