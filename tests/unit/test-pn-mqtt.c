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

/* Tests for PnMqtt.  First its GObject surface: the type's registration,
 * parent class, palette metadata, property defaults, and the mqtt-broker
 * profile-ref tag, the public contract a subclass or a saved workflow
 * depends on.  Then the libmosquitto callbacks, with a canned broker
 * (pncannedmosquitto.h): callbacks of a client that is already replaced, a
 * full message queue, and a node that is removed with messages pending.
 * No broker is contacted. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pncannedmosquitto.h"
#include "pn-mqtt.h"
#include "pn-node.h"

static PnMqtt *
make_mqtt (void)
{
    return PN_MQTT (g_object_new (PN_TYPE_MQTT, NULL));
}

static void
test_type_registered (void)
{
    GType t = PN_TYPE_MQTT;

    PN_CHECK (t != G_TYPE_INVALID);
    PN_CHECK_CMPSTR (g_type_name (t), ==, "PnMqtt");
    PN_CHECK (g_type_is_a (t, PN_TYPE_NODE));
}

static void
test_class_metadata (void)
{
    PnMqttClass *klass     = g_type_class_ref (PN_TYPE_MQTT);
    PnNodeClass *node_class = PN_NODE_CLASS (klass);

    PN_CHECK_CMPSTR (node_class->class_name, ==, "MQTT Source");
    PN_CHECK_CMPSTR (node_class->category,   ==, "Network");
    PN_CHECK (node_class->has_input  == FALSE);
    PN_CHECK (node_class->has_output == TRUE);

    /* Derivable-type vfuncs default to the exported "real" implementations
     * so a subclass can chain to them.  Pinning these here is what makes
     * the subclassing contract visible at test time. */
    PN_CHECK (klass->accept_topic    == pn_mqtt_real_accept_topic);
    PN_CHECK (klass->process_message == pn_mqtt_real_process_message);

    g_type_class_unref (klass);
}

static void
test_property_defaults (void)
{
    PnMqtt *self = make_mqtt ();
    gchar  *broker_profile = NULL;
    gchar  *url            = NULL;
    gchar  *topic          = NULL;
    gchar  *username       = NULL;
    gchar  *password       = NULL;
    gchar  *client_id      = NULL;
    guint   qos            = 99;

    g_object_get (self,
                  "broker-profile",  &broker_profile,
                  "url",             &url,
                  "subscribe-topic", &topic,
                  "username",        &username,
                  "password",        &password,
                  "client-id",       &client_id,
                  "qos",             &qos,
                  NULL);

    PN_CHECK_CMPSTR (broker_profile, ==, "");
    PN_CHECK_CMPSTR (url,            ==, "");
    PN_CHECK_CMPSTR (topic,          ==, "#");
    PN_CHECK (username  == NULL);
    PN_CHECK (password  == NULL);
    PN_CHECK (client_id == NULL);
    PN_CHECK_CMPINT (qos,            ==, 0u);

    g_free (broker_profile);
    g_free (url);
    g_free (topic);
    g_free (username);
    g_free (password);
    g_free (client_id);
    g_object_unref (self);
}

static void
test_property_roundtrip (void)
{
    PnMqtt *self = make_mqtt ();
    gchar  *url   = NULL;
    gchar  *topic = NULL;
    guint   qos   = 0;

    g_object_set (self,
                  "url",             "tcp://broker.example:1883",
                  "subscribe-topic", "zigbee2mqtt/#",
                  "qos",             1u,
                  NULL);

    g_object_get (self,
                  "url",             &url,
                  "subscribe-topic", &topic,
                  "qos",             &qos,
                  NULL);

    PN_CHECK_CMPSTR (url,   ==, "tcp://broker.example:1883");
    PN_CHECK_CMPSTR (topic, ==, "zigbee2mqtt/#");
    PN_CHECK_CMPINT (qos,   ==, 1u);

    g_free (url);
    g_free (topic);
    g_object_unref (self);
}

/* The node dialog lays one editor row out per editable property in
 * g_object_class_list_properties() order (see build_property_grid() in
 * pn-node-dialog.c), filtering exactly as below.  Pin that order so the
 * "Subscribe topic / Subscribe QoS sit last, after the broker/credential
 * fields" layout can't silently regress: the profile-ref inline fields
 * (url/username/password/client-id) stay grouped right after the picker,
 * then the non-profile subscribe settings come last and adjacent. */
static void
test_property_order (void)
{
    static const gchar *expected[] = {
        "broker-profile",
        "url",
        "username",
        "password",
        "client-id",
        "subscribe-topic",
        "qos",
    };
    GObjectClass *object_class = g_type_class_ref (PN_TYPE_MQTT);
    guint         n_props      = 0;
    GParamSpec  **pspecs       = g_object_class_list_properties (object_class,
                                                                &n_props);
    guint         row          = 0;
    guint         i;

    for (i = 0; i < n_props; i++)
    {
        GParamSpec *p = pspecs[i];

        /* Same filter the dialog applies: own properties only, writable,
         * not construct-only. */
        if (p->owner_type != PN_TYPE_MQTT)
            continue;
        if ((p->flags & G_PARAM_WRITABLE) == 0)
            continue;
        if ((p->flags & G_PARAM_CONSTRUCT_ONLY) != 0)
            continue;

        if (row < G_N_ELEMENTS (expected))
            PN_CHECK_CMPSTR (g_param_spec_get_name (p), ==, expected[row]);
        row++;
    }

    PN_CHECK_CMPINT (row, ==, G_N_ELEMENTS (expected));

    g_free (pspecs);
    g_type_class_unref (object_class);
}

static void
test_broker_profile_ref_tag (void)
{
    GObjectClass *object_class = g_type_class_ref (PN_TYPE_MQTT);
    GParamSpec   *pspec;
    const gchar  *ref;

    pspec = g_object_class_find_property (object_class, "broker-profile");
    PN_CHECK (pspec != NULL);

    ref = pn_param_spec_get_profile_ref (pspec);
    PN_CHECK_CMPSTR (ref, ==, "mqtt-broker");

    g_type_class_unref (object_class);
}

/* ------------------------------------------------------------------ */
/*  The callbacks, with a canned broker                                */
/* ------------------------------------------------------------------ */

/* The cap on the queue of received messages, PN_MQTT_PENDING_MAX in
 * pn-mqtt.c. */
#define QUEUE_CAP 10000

static guint    n_emitted;
static gboolean in_order;        /* each value is one more than the last */
static gdouble  first_value;
static gdouble  last_value;

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    gdouble value = pn_test_num (message, "value");

    (void) node;
    (void) user_data;

    if (n_emitted == 0)
        first_value = value;
    else if (value != last_value + 1.0)
        in_order = FALSE;
    last_value = value;
    n_emitted++;
}

static void
run_main_loop (void)
{
    while (g_main_context_iteration (NULL, FALSE))
        ;
}

/* A node with a client that waits for the broker's answer. */
static PnMqtt *
make_connecting (void)
{
    PnMqtt *self = make_mqtt ();

    pn_canned_broker_reset ();
    n_emitted = 0;
    in_order  = TRUE;
    g_object_set (self,
                  "broker-profile", PN_PROFILE_REF_CUSTOM,
                  "url",            "tcp://broker.invalid",
                  NULL);
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);
    run_main_loop ();
    return self;
}

static void
send_numbers (guint from, guint to)
{
    guint i;

    for (i = from; i <= to; i++)
    {
        gchar *payload = g_strdup_printf ("%u", i);

        pn_canned_incoming ("a/b", payload);
        g_free (payload);
    }
}

static void
subscription_granted (void)
{
    pn_canned_suback (0);
}

static void
connection_lost (void)
{
    pn_canned_disconnected (MOSQ_ERR_CONN_LOST);
}

/* Replace the client while @late_callback of the old one still runs: its
 * update reaches the main loop when the new client is already there. */
static void
restart_with_late (PnMqtt *self, void (*late_callback) (void))
{
    pn_canned_at_loop_stop (late_callback);
    g_object_set (self, "subscribe-topic", "other/#", NULL);
    run_main_loop ();
}

static void
test_stale_connection (void)
{
    PnMqtt *self = make_connecting ();
    PnNode *node = PN_NODE (self);

    PN_CHECK_CMPINT (pn_canned_clients (), ==, 1u);
    PN_CHECK (pn_node_is_processing (node));

    /* "Subscribed" from the old client says nothing about the new one. */
    restart_with_late (self, subscription_granted);
    PN_CHECK_CMPINT (pn_canned_clients (), ==, 2u);
    PN_CHECK (pn_node_get_has_error (node));
    PN_CHECK (pn_node_is_processing (node));

    /* Neither does "disconnected". */
    restart_with_late (self, connection_lost);
    PN_CHECK_CMPINT (pn_canned_clients (), ==, 3u);
    PN_CHECK_CMPSTR (pn_node_get_error (node), ==,
                     "Not connected to the MQTT broker.");
    PN_CHECK (pn_node_is_processing (node));

    /* The new client's own answers count. */
    pn_canned_connack (0);
    pn_canned_suback (0);
    run_main_loop ();
    PN_CHECK_FALSE (pn_node_get_has_error (node));
    PN_CHECK_FALSE (pn_node_is_processing (node));

    g_object_unref (self);
    PN_CHECK_FALSE (pn_canned_has_client ());
}

/* Messages that arrive faster than the main loop takes them: the oldest
 * ones are dropped, the rest keep their order. */
static void
test_full_queue (void)
{
    PnMqtt *self = make_connecting ();

    send_numbers (1, QUEUE_CAP + 3);
    PN_CHECK_CMPINT (n_emitted, ==, 0u);
    run_main_loop ();
    PN_CHECK_CMPINT (n_emitted, ==, (guint) QUEUE_CAP);
    PN_CHECK (first_value == 4.0);
    PN_CHECK (last_value == QUEUE_CAP + 3.0);
    PN_CHECK (in_order);

    /* The queue works on after that. */
    send_numbers (QUEUE_CAP + 4, QUEUE_CAP + 5);
    run_main_loop ();
    PN_CHECK_CMPINT (n_emitted, ==, (guint) QUEUE_CAP + 2);
    PN_CHECK (in_order);

    g_object_unref (self);
}

/* Each message in the queue holds its source, so a node that is removed with
 * messages pending is disposed only once the main loop has taken them. */
static void
test_dispose_pending (void)
{
    PnMqtt *self = make_connecting ();

    g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &self);
    send_numbers (1, 2);
    g_object_unref (self);
    PN_CHECK (self != NULL);

    run_main_loop ();
    PN_CHECK_CMPINT (n_emitted, ==, 2u);
    PN_CHECK (self == NULL);
    PN_CHECK_FALSE (pn_canned_has_client ());
}

static void
late_messages (void)
{
    send_numbers (1, 2);
}

/* Messages that arrive while the dispose waits for the network thread are
 * dropped with the node, and leave nothing behind in the main loop. */
static void
test_dispose_late_messages (void)
{
    PnMqtt *self = make_connecting ();

    g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &self);
    pn_canned_at_loop_stop (late_messages);
    g_object_unref (self);

    PN_CHECK (self == NULL);
    PN_CHECK_FALSE (pn_canned_has_client ());
    PN_CHECK_FALSE (g_main_context_pending (NULL));
    run_main_loop ();
    PN_CHECK_CMPINT (n_emitted, ==, 0u);
}

/* An update of the connection state that waits for the main loop keeps the
 * node alive until then, and no longer. */
static void
test_dispose_pending_state (void)
{
    PnMqtt *self = make_connecting ();

    g_object_add_weak_pointer (G_OBJECT (self), (gpointer *) &self);
    pn_canned_suback (0);
    g_object_unref (self);
    PN_CHECK (self != NULL);

    run_main_loop ();
    PN_CHECK (self == NULL);
    PN_CHECK_FALSE (pn_canned_has_client ());
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-mqtt");
    pn_test_add ("type_registered",       test_type_registered);
    pn_test_add ("class_metadata",        test_class_metadata);
    pn_test_add ("property_defaults",     test_property_defaults);
    pn_test_add ("property_roundtrip",    test_property_roundtrip);
    pn_test_add ("property_order",        test_property_order);
    pn_test_add ("broker_profile_ref",    test_broker_profile_ref_tag);
    pn_test_add ("stale_connection",      test_stale_connection);
    pn_test_add ("full_queue",            test_full_queue);
    pn_test_add ("dispose_pending",       test_dispose_pending);
    pn_test_add ("dispose_late_messages", test_dispose_late_messages);
    pn_test_add ("dispose_pending_state", test_dispose_pending_state);
    return pn_test_run ();
}
