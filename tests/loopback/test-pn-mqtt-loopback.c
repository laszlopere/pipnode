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


/* The MQTT Source and Sink with a real broker on the loopback interface:
 * messages, a refused login, a refused subscription, a broker that comes late
 * or goes away and comes back, and removal of a node during the handshake.
 *
 * The broker is mosquitto, with a configuration of its own in a temporary
 * directory.  Its access control file does not refuse subscriptions, so the
 * dynamic security plugin does, which is a part of mosquitto too.  Without
 * the two the test is skipped. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <signal.h>
#include <string.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include <gio/gio.h>
#include <glib/gstdio.h>

#include "pnloopback.h"
#include "pntest.h"
#include "pn-mqtt.h"
#include "pn-mqtt-sink.h"
#include "pn-node.h"
#include "pn-profile-schema.h"

/* What automake takes for a skipped test. */
#define EXIT_SKIPPED 77

/* Subscriptions to allowed/# are granted, all others refused. */
static const gchar SECURITY[] =
    "{ \"defaultACLAccess\": { \"publishClientSend\": true,"
    "                          \"publishClientReceive\": true,"
    "                          \"subscribe\": false,"
    "                          \"unsubscribe\": true },"
    "  \"clients\": [],"
    "  \"groups\": [ { \"groupname\": \"everybody\","
    "                  \"roles\": [ { \"rolename\": \"reader\" } ] } ],"
    "  \"roles\": [ { \"rolename\": \"reader\","
    "                 \"acls\": [ { \"acltype\": \"subscribePattern\","
    "                               \"topic\": \"allowed/#\","
    "                               \"allow\": true } ] } ],"
    "  \"anonymousGroup\": \"everybody\" }";

/* ------------------------------------------------------------------ */
/*  The broker                                                         */
/* ------------------------------------------------------------------ */

static gchar   *mosquitto;       /* the program */
static gchar   *security_plugin;
static gchar   *dir;             /* its files */
static guint16  port;
static GPid     broker;          /* 0: not running */

/* Debian keeps the broker out of the PATH of normal users. */
static gchar *
find_mosquitto (void)
{
    static const gchar *const places[] = {
        "/usr/sbin/mosquitto", "/usr/local/sbin/mosquitto",
    };
    gchar *path = g_find_program_in_path ("mosquitto");
    guint  i;

    for (i = 0; path == NULL && i < G_N_ELEMENTS (places); i++)
        if (g_file_test (places[i], G_FILE_TEST_IS_EXECUTABLE))
            path = g_strdup (places[i]);
    return path;
}

/* In a library directory, or in one for the architecture below it. */
static gchar *
find_security_plugin (void)
{
    static const gchar *const places[] = {
        "/usr/lib", "/usr/lib64", "/usr/local/lib",
    };
    const gchar *file  = "mosquitto_dynamic_security.so";
    gchar       *found = NULL;
    guint        i;

    for (i = 0; found == NULL && i < G_N_ELEMENTS (places); i++)
    {
        GDir        *libs = g_dir_open (places[i], 0, NULL);
        const gchar *name = ".";

        while (libs != NULL && found == NULL && name != NULL)
        {
            gchar *path = g_build_filename (places[i], name, file, NULL);

            if (g_file_test (path, G_FILE_TEST_IS_REGULAR))
                found = g_steal_pointer (&path);
            g_free (path);
            name = g_dir_read_name (libs);
        }
        if (libs != NULL)
            g_dir_close (libs);
    }
    return found;
}

/* Runs in the child: the broker ends with the test, however that ends. */
static void
end_with_parent (gpointer user_data)
{
    (void) user_data;
#ifdef __linux__
    prctl (PR_SET_PDEATHSIG, SIGKILL);
#endif
}

static gboolean
is_listening (gpointer data)
{
    GSocketClient     *client = g_socket_client_new ();
    GSocketConnection *connection =
            g_socket_client_connect_to_host (client, "127.0.0.1", port,
                                             NULL, NULL);
    gboolean           ok = connection != NULL;

    (void) data;

    g_clear_object (&connection);
    g_object_unref (client);
    return ok;
}

static void
write_file (const gchar *name, const gchar *text)
{
    gchar  *path  = g_build_filename (dir, name, NULL);
    GError *error = NULL;

    if (!g_file_set_contents (path, text, -1, &error))
        g_error ("%s", error->message);
    g_chmod (path, 0600);
    g_free (path);
}

/* Start the broker on @port.  Unless @open_to_all, it wants a login, and
 * there is none that it takes. */
static void
start_broker (gboolean open_to_all)
{
    gchar  *path   = g_build_filename (dir, "mosquitto.conf", NULL);
    gchar  *argv[] = { mosquitto, "-c", path, NULL };
    gchar  *conf;
    GError *error  = NULL;

    conf = g_strdup_printf ("listener %u 127.0.0.1\n"
                            "allow_anonymous %s\n"
                            "persistence false\n"
                            "log_dest none\n"
                            "plugin %s\n"
                            "plugin_opt_config_file %s/security.json\n",
                            port, open_to_all ? "true" : "false",
                            security_plugin, dir);
    write_file ("mosquitto.conf", conf);
    write_file ("security.json", SECURITY);

    if (!g_spawn_async (NULL, argv, NULL,
                        G_SPAWN_DO_NOT_REAP_CHILD |
                        G_SPAWN_STDOUT_TO_DEV_NULL |
                        G_SPAWN_STDERR_TO_DEV_NULL,
                        end_with_parent, NULL, &broker, &error))
        g_error ("mosquitto does not start: %s", error->message);
    if (!pn_loopback_wait (is_listening, NULL))
        g_error ("mosquitto does not listen on port %u", port);

    g_free (conf);
    g_free (path);
}

static void
on_broker_exit (GPid pid, gint status, gpointer user_data)
{
    (void) status;
    (void) user_data;
    g_spawn_close_pid (pid);
    broker = 0;
}

static gboolean
broker_ended (gpointer data)
{
    (void) data;
    return broker == 0;
}

/* Kill the broker, without a word to its clients. */
static void
stop_broker (void)
{
    if (broker == 0)
        return;
    g_child_watch_add (broker, on_broker_exit, NULL);
    kill (broker, SIGKILL);
    if (!pn_loopback_wait (broker_ended, NULL))
        g_error ("mosquitto does not end");
}

/* ------------------------------------------------------------------ */
/*  The nodes                                                          */
/* ------------------------------------------------------------------ */

static guint    n_messages;
static GString *messages;        /* "topic=value" of each, and a space */

static void
on_message (PnNode *node, PnMessage *message, gpointer user_data)
{
    (void) node;
    (void) user_data;

    g_string_append_printf (messages, "%s=%d ",
                            pn_message_get_topic (message),
                            (int) pn_test_num (message, "value"));
    n_messages++;
}

/* Connected, and the subscription granted. */
static gboolean
is_healthy (gpointer node)
{
    return !pn_node_get_has_error (node);
}

static gboolean
is_not_healthy (gpointer node)
{
    return pn_node_get_has_error (node);
}

static void
connect_to (gpointer node, guint16 to_port)
{
    gchar *url = g_strdup_printf ("tcp://127.0.0.1:%u", to_port);

    g_object_set (node,
                  "broker-profile", PN_PROFILE_REF_CUSTOM,
                  "url",            url,
                  NULL);
    g_free (url);

    /* A node connects on a later turn of the main loop, and until then it
     * has no error, as if it were connected. */
    PN_CHECK (pn_loopback_wait (is_not_healthy, node));
}

static PnMqtt *
make_source (guint16 to_port, const gchar *topic)
{
    PnMqtt *self = g_object_new (PN_TYPE_MQTT, "subscribe-topic", topic, NULL);

    n_messages = 0;
    g_string_truncate (messages, 0);
    g_signal_connect (self, "message", G_CALLBACK (on_message), NULL);
    connect_to (self, to_port);
    return self;
}

/* Its messages are retained, so that it does not matter whether they reach
 * the broker before the source has subscribed or after. */
static PnMqttSink *
make_sink (guint16 to_port)
{
    PnMqttSink *self = g_object_new (PN_TYPE_MQTT_SINK,
                                     "payload", "${data/value}",
                                     "retain",  TRUE,
                                     NULL);

    connect_to (self, to_port);
    return self;
}

static void
publish (PnMqttSink *self, const gchar *topic, gint value)
{
    PnMessage *message = pn_message_new (NULL, topic);

    pn_message_set_double (message, "value", value);
    PN_NODE_GET_CLASS (self)->receive (PN_NODE (self), message);
    g_object_unref (message);
}

typedef struct
{
    PnNode      *node;
    const gchar *text;
} Expected;

static gboolean
has_error_text (gpointer data)
{
    const Expected *e     = data;
    const gchar    *error = pn_node_get_error (e->node);

    return error != NULL && strstr (error, e->text) != NULL;
}

static gboolean
wait_for_error (gpointer node, const gchar *text)
{
    Expected e = { node, text };

    return pn_loopback_wait (has_error_text, &e);
}

static gboolean
is_gone (gpointer data)
{
    return *(gpointer *) data == NULL;
}

/* Drop the last reference, and check that the node really goes. */
static void
remove_node (gpointer node)
{
    gpointer weak = node;

    g_object_add_weak_pointer (node, &weak);
    g_object_unref (node);
    PN_CHECK (pn_loopback_wait (is_gone, &weak));
    if (weak != NULL)
        g_object_remove_weak_pointer (weak, &weak);
}

/* ------------------------------------------------------------------ */
/*  Tests                                                              */
/* ------------------------------------------------------------------ */

static void
test_messages (void)
{
    PnMqtt     *source;
    PnMqttSink *sink;

    start_broker (TRUE);
    source = make_source (port, "allowed/#");
    sink   = make_sink (port);
    PN_CHECK (pn_loopback_wait (is_healthy, source));
    PN_CHECK (pn_loopback_wait (is_healthy, sink));
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (source)));
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (sink)));

    publish (sink, "allowed/a", 1);
    publish (sink, "other/b",   2);
    publish (sink, "allowed/c", 3);
    PN_CHECK (pn_loopback_wait_for (&n_messages, 2));
    PN_CHECK_CMPSTR (messages->str, ==, "allowed/a=1 allowed/c=3 ");

    remove_node (source);
    remove_node (sink);
    stop_broker ();
}

static void
test_refused_login (void)
{
    PnMqtt     *source;
    PnMqttSink *sink;

    start_broker (FALSE);
    source = make_source (port, "allowed/#");
    sink   = make_sink (port);
    PN_CHECK (wait_for_error (source, "connect refused: "));
    PN_CHECK (wait_for_error (sink,   "connect refused: "));
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (source)));
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (sink)));

    remove_node (source);
    remove_node (sink);
    stop_broker ();
}

/* The connection stands, but nothing would ever arrive on it. */
static void
test_refused_subscription (void)
{
    PnMqtt *source;

    start_broker (TRUE);
    source = make_source (port, "secret/#");
    PN_CHECK (wait_for_error (source, "refused the subscription to 'secret/#'"));
    PN_CHECK_FALSE (pn_node_is_processing (PN_NODE (source)));

    /* It stays so, until there is a topic that the broker grants. */
    pn_loopback_run (300);
    PN_CHECK (pn_node_get_has_error (PN_NODE (source)));
    g_object_set (source, "subscribe-topic", "allowed/#", NULL);
    PN_CHECK (pn_loopback_wait (is_healthy, source));

    remove_node (source);
    stop_broker ();
}

/* The broker is not there yet when the nodes start. */
static void
test_late_broker (void)
{
    PnMqtt     *source = make_source (port, "allowed/#");
    PnMqttSink *sink   = make_sink (port);

    publish (sink, "allowed/a", 1);
    PN_CHECK (wait_for_error (source, "connect to 127.0.0.1:"));
    PN_CHECK (wait_for_error (sink,   "connect to 127.0.0.1:"));

    /* Long enough for another attempt that fails. */
    pn_loopback_run (1500);
    PN_CHECK (wait_for_error (source, "connect to 127.0.0.1:"));
    PN_CHECK (wait_for_error (sink,   "connect to 127.0.0.1:"));

    start_broker (TRUE);
    PN_CHECK (pn_loopback_wait (is_healthy, source));
    PN_CHECK (pn_loopback_wait_for (&n_messages, 1));
    PN_CHECK_CMPSTR (messages->str, ==, "allowed/a=1 ");

    remove_node (source);
    remove_node (sink);
    stop_broker ();
}

/* The new broker knows nothing of the old one's clients: the source has to
 * subscribe again.  The sink keeps what it is given in the meantime. */
static void
test_reconnect (void)
{
    PnMqtt     *source;
    PnMqttSink *sink;

    start_broker (TRUE);
    source = make_source (port, "allowed/#");
    sink   = make_sink (port);
    PN_CHECK (pn_loopback_wait (is_healthy, source));
    PN_CHECK (pn_loopback_wait (is_healthy, sink));

    stop_broker ();
    PN_CHECK (wait_for_error (source, "reconnecting"));
    PN_CHECK (wait_for_error (sink,   "reconnecting"));
    publish (sink, "allowed/a", 1);
    publish (sink, "allowed/b", 2);

    /* Long enough for an attempt that fails. */
    pn_loopback_run (1500);
    PN_CHECK_CMPINT (n_messages, ==, 0u);

    start_broker (TRUE);
    PN_CHECK (pn_loopback_wait (is_healthy, source));
    PN_CHECK (pn_loopback_wait (is_healthy, sink));
    PN_CHECK (pn_loopback_wait_for (&n_messages, 2));
    PN_CHECK (strstr (messages->str, "allowed/a=1 ") != NULL);
    PN_CHECK (strstr (messages->str, "allowed/b=2 ") != NULL);

    remove_node (source);
    remove_node (sink);
    stop_broker ();
}

/* The server takes the CONNECT and never answers.  Removing the node waits
 * for the network thread, on the main thread: that must be short. */
static void
test_dispose_in_handshake (void)
{
    PnSilentServer *silent = pn_silent_server_new ();
    PnMqtt         *source = make_source (pn_silent_server_port (silent), "#");
    PnMqttSink     *sink   = make_sink (pn_silent_server_port (silent));
    gint64          start;

    PN_CHECK (pn_loopback_wait_for (pn_silent_server_begun (silent), 2));
    PN_CHECK (pn_node_is_processing (PN_NODE (source)));
    PN_CHECK (pn_node_is_processing (PN_NODE (sink)));

    start = g_get_monotonic_time ();
    remove_node (source);
    remove_node (sink);
    PN_CHECK (g_get_monotonic_time () - start < 3 * G_USEC_PER_SEC);
    PN_CHECK (pn_loopback_wait_for (pn_silent_server_closed (silent), 2));

    pn_silent_server_free (silent);
}

int
main (int argc, char **argv)
{
    int rc;

    pn_test_init (&argc, &argv, "pn-mqtt-loopback");

    mosquitto       = find_mosquitto ();
    security_plugin = find_security_plugin ();
    if (mosquitto == NULL || security_plugin == NULL)
    {
        g_print ("pn-mqtt-loopback\n  skipped: %s is not installed\n",
                 mosquitto == NULL ? "mosquitto"
                                   : "mosquitto_dynamic_security.so");
        g_free (mosquitto);
        g_free (security_plugin);
        return EXIT_SKIPPED;
    }
    dir      = g_dir_make_tmp ("pn-mqtt-loopback-XXXXXX", NULL);
    port     = pn_loopback_free_port ();
    messages = g_string_new (NULL);

    pn_test_add ("messages",             test_messages);
    pn_test_add ("refused_login",        test_refused_login);
    pn_test_add ("refused_subscription", test_refused_subscription);
    pn_test_add ("late_broker",          test_late_broker);
    pn_test_add ("reconnect",            test_reconnect);
    pn_test_add ("dispose_in_handshake", test_dispose_in_handshake);

    rc = pn_test_run ();

    pn_test_remove_dir (dir);
    g_string_free (messages, TRUE);
    g_free (dir);
    g_free (security_plugin);
    g_free (mosquitto);
    return rc;
}
