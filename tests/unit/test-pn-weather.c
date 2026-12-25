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

/* Unit tests for PnWeather's pure parse seam.  The node fetches the
 * Open-Meteo API over the network, which is not reproducible headless,
 * so the testable contract is pn_weather_parse_current() — extracting
 * the current temperature/humidity/wind/code (and any provider error
 * "reason") from an already-parsed response object — plus the WMO code
 * label map.  Canned JSON bodies stand in for the fetch.  Whole ticks run
 * too, geocoder and all, on canned HTTP replies (pncannedsoup.h): what the
 * node says when the provider refuses, fails or talks nonsense.  These pin the
 * logic half the headless/core split (TODO #23) keeps loadable without
 * GTK. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pncannedsoup.h"
#include "pntest.h"
#include "pn-weather.h"

#include <json-glib/json-glib.h>
#include <string.h>

/* Parse @text and return its root object, keeping the owning parser in
 * *@keep (the caller unrefs it once done reading the object). */
static JsonObject *
root_object (const gchar *text, JsonParser **keep)
{
    JsonParser *parser = json_parser_new ();
    JsonNode   *root;

    g_assert (json_parser_load_from_data (parser, text, -1, NULL));
    root  = json_parser_get_root (parser);
    *keep = parser;
    return (root != NULL && JSON_NODE_HOLDS_OBJECT (root))
           ? json_node_get_object (root) : NULL;
}

static void
test_parse_full_reading (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object (
        "{\"current\":{"
        "\"temperature_2m\":21.5,"
        "\"relative_humidity_2m\":63,"
        "\"wind_speed_10m\":12.4,"
        "\"weather_code\":3}}", &keep);

    PN_CHECK (pn_weather_parse_current (o, &c));
    PN_CHECK_NEAR  (c.temperature, 21.5, 1e-9);
    PN_CHECK (c.has_humidity);
    PN_CHECK_NEAR  (c.humidity, 63.0, 1e-9);
    PN_CHECK (c.has_wind);
    PN_CHECK_NEAR  (c.wind_speed, 12.4, 1e-9);
    PN_CHECK (c.has_code);
    PN_CHECK_CMPINT (c.weather_code, ==, 3);
    PN_CHECK (c.reason == NULL);

    g_free (c.reason);
    g_object_unref (keep);
}

static void
test_parse_temperature_only (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object (
        "{\"current\":{\"temperature_2m\":-4}}", &keep);

    /* Temperature alone is a usable reading; the optional fields stay
     * un-flagged so the caller omits them. */
    PN_CHECK (pn_weather_parse_current (o, &c));
    PN_CHECK_NEAR (c.temperature, -4.0, 1e-9);
    PN_CHECK_FALSE (c.has_humidity);
    PN_CHECK_FALSE (c.has_wind);
    PN_CHECK_FALSE (c.has_code);

    g_free (c.reason);
    g_object_unref (keep);
}

static void
test_parse_error_reason (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object (
        "{\"error\":true,\"reason\":\"No matching location found\"}", &keep);

    /* An error body yields no reading but surfaces the provider reason. */
    PN_CHECK_FALSE (pn_weather_parse_current (o, &c));
    PN_CHECK_FALSE (c.ok);
    PN_CHECK_CMPSTR (c.reason, ==, "No matching location found");

    g_free (c.reason);
    g_object_unref (keep);
}

static void
test_parse_current_without_temperature (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object (
        "{\"current\":{\"relative_humidity_2m\":50}}", &keep);

    /* No temperature -> not a usable reading, nothing flagged. */
    PN_CHECK_FALSE (pn_weather_parse_current (o, &c));
    PN_CHECK_FALSE (c.has_humidity);

    g_free (c.reason);
    g_object_unref (keep);
}

static void
test_parse_no_current_and_null (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object ("{\"latitude\":51.5}", &keep);

    PN_CHECK_FALSE (pn_weather_parse_current (o, &c));
    PN_CHECK (c.reason == NULL);
    g_object_unref (keep);

    /* A NULL root (un-parseable body) is a safe no-op. */
    PN_CHECK_FALSE (pn_weather_parse_current (NULL, &c));

    g_free (c.reason);
}

static void
test_code_description (void)
{
    PN_CHECK_CMPSTR (pn_weather_code_description (0),  ==, "Clear sky");
    PN_CHECK_CMPSTR (pn_weather_code_description (3),  ==, "Overcast");
    PN_CHECK_CMPSTR (pn_weather_code_description (95), ==, "Thunderstorm");
    /* Codes Open-Meteo never emits fall through to the generic label. */
    PN_CHECK_CMPSTR (pn_weather_code_description (9999), ==, "Unknown conditions");
}

/* ---- Bright Sky parse seam ------------------------------------------ */

static void
test_bright_sky_full_reading (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object (
        "{\"weather\":{"
        "\"temperature\":21.9,"
        "\"relative_humidity\":46,"
        "\"wind_speed_10\":21.6,"
        "\"condition\":\"dry\","
        "\"icon\":\"partly-cloudy-day\"}}", &keep);

    PN_CHECK (pn_weather_parse_bright_sky_current (o, &c));
    PN_CHECK_NEAR  (c.temperature, 21.9, 1e-9);
    PN_CHECK (c.has_humidity);
    PN_CHECK_NEAR  (c.humidity, 46.0, 1e-9);
    PN_CHECK (c.has_wind);
    PN_CHECK_NEAR  (c.wind_speed, 21.6, 1e-9);
    /* Bright Sky carries no WMO code; the label rides on description. */
    PN_CHECK_FALSE (c.has_code);
    PN_CHECK_CMPSTR (c.description, ==, "Partly cloudy");
    PN_CHECK (c.reason == NULL);

    g_free (c.reason);
    g_free (c.description);
    g_object_unref (keep);
}

static void
test_bright_sky_temperature_only (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object (
        "{\"weather\":{\"temperature\":-4,\"icon\":null,"
        "\"condition\":null}}", &keep);

    /* Temperature alone is usable; null icon/condition fall through to
     * the generic label and the optional fields stay un-flagged. */
    PN_CHECK (pn_weather_parse_bright_sky_current (o, &c));
    PN_CHECK_NEAR (c.temperature, -4.0, 1e-9);
    PN_CHECK_FALSE (c.has_humidity);
    PN_CHECK_FALSE (c.has_wind);
    PN_CHECK_CMPSTR (c.description, ==, "Unknown conditions");

    g_free (c.reason);
    g_free (c.description);
    g_object_unref (keep);
}

static void
test_bright_sky_detail_error (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object (
        "{\"detail\":\"No sources match your criteria\"}", &keep);

    /* Out-of-coverage answer: no reading, but the "detail" string is
     * surfaced as the reason (mirrors Open-Meteo's "reason"). */
    PN_CHECK_FALSE (pn_weather_parse_bright_sky_current (o, &c));
    PN_CHECK_FALSE (c.ok);
    PN_CHECK_CMPSTR (c.reason, ==, "No sources match your criteria");
    PN_CHECK (c.description == NULL);

    g_free (c.reason);
    g_free (c.description);
    g_object_unref (keep);
}

static void
test_bright_sky_no_weather_and_null (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object ("{\"sources\":[]}", &keep);

    PN_CHECK_FALSE (pn_weather_parse_bright_sky_current (o, &c));
    PN_CHECK (c.reason == NULL);
    g_object_unref (keep);

    /* A NULL root (un-parseable body) is a safe no-op. */
    PN_CHECK_FALSE (pn_weather_parse_bright_sky_current (NULL, &c));

    g_free (c.reason);
    g_free (c.description);
}

static void
test_bright_sky_description (void)
{
    /* Icon wins when present. */
    PN_CHECK_CMPSTR (pn_weather_bright_sky_description ("clear-night", "dry"),
                     ==, "Clear sky");
    PN_CHECK_CMPSTR (pn_weather_bright_sky_description ("thunderstorm", NULL),
                     ==, "Thunderstorm");
    /* Falls back to condition when icon is absent. */
    PN_CHECK_CMPSTR (pn_weather_bright_sky_description (NULL, "rain"),
                     ==, "Rain");
    /* Both absent / unknown -> generic label. */
    PN_CHECK_CMPSTR (pn_weather_bright_sky_description (NULL, NULL),
                     ==, "Unknown conditions");
    PN_CHECK_CMPSTR (pn_weather_bright_sky_description ("moonbeam", NULL),
                     ==, "Unknown conditions");
}

/* ---- MET Norway parse seam ------------------------------------------ */

static void
test_met_no_full_reading (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    /* The /compact body nests the reading under
     * properties.timeseries[0].data; the conditions symbol rides on the
     * next_1_hours summary.  met.no reports wind in m/s. */
    JsonObject       *o = root_object (
        "{\"properties\":{\"timeseries\":[{"
        "\"time\":\"2026-06-05T12:00:00Z\","
        "\"data\":{"
        "\"instant\":{\"details\":{"
        "\"air_temperature\":18.4,"
        "\"relative_humidity\":71.2,"
        "\"wind_speed\":3.0,"
        "\"air_pressure_at_sea_level\":1012.3}},"
        "\"next_1_hours\":{\"summary\":{\"symbol_code\":\"partlycloudy_day\"}}"
        "}}]}}", &keep);

    PN_CHECK (pn_weather_parse_met_no_current (o, &c));
    PN_CHECK_NEAR  (c.temperature, 18.4, 1e-9);
    PN_CHECK (c.has_humidity);
    PN_CHECK_NEAR  (c.humidity, 71.2, 1e-9);
    /* 3.0 m/s -> 10.8 km/h, normalised to match the other providers. */
    PN_CHECK (c.has_wind);
    PN_CHECK_NEAR  (c.wind_speed, 10.8, 1e-9);
    /* met.no carries no WMO code; the label rides on description. */
    PN_CHECK_FALSE (c.has_code);
    PN_CHECK_CMPSTR (c.description, ==, "Partly cloudy");
    PN_CHECK (c.reason == NULL);

    g_free (c.reason);
    g_free (c.description);
    g_object_unref (keep);
}

static void
test_met_no_temperature_only (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    /* Temperature alone is usable; no forecast window means no symbol, so
     * the description falls through to the generic label and the optional
     * fields stay un-flagged. */
    JsonObject       *o = root_object (
        "{\"properties\":{\"timeseries\":[{"
        "\"data\":{\"instant\":{\"details\":{"
        "\"air_temperature\":-2.5}}}}]}}", &keep);

    PN_CHECK (pn_weather_parse_met_no_current (o, &c));
    PN_CHECK_NEAR (c.temperature, -2.5, 1e-9);
    PN_CHECK_FALSE (c.has_humidity);
    PN_CHECK_FALSE (c.has_wind);
    PN_CHECK_CMPSTR (c.description, ==, "Unknown conditions");

    g_free (c.reason);
    g_free (c.description);
    g_object_unref (keep);
}

static void
test_met_no_six_hour_fallback (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    /* Near the tail of the timeseries only next_6_hours is present; the
     * symbol is read from there when next_1_hours is absent. */
    JsonObject       *o = root_object (
        "{\"properties\":{\"timeseries\":[{"
        "\"data\":{"
        "\"instant\":{\"details\":{\"air_temperature\":9.0}},"
        "\"next_6_hours\":{\"summary\":{\"symbol_code\":\"heavyrain\"}}"
        "}}]}}", &keep);

    PN_CHECK (pn_weather_parse_met_no_current (o, &c));
    PN_CHECK_CMPSTR (c.description, ==, "Rain");

    g_free (c.reason);
    g_free (c.description);
    g_object_unref (keep);
}

static void
test_met_no_no_timeseries_and_null (void)
{
    JsonParser       *keep;
    PnWeatherCurrent  c = { 0 };
    JsonObject       *o = root_object (
        "{\"properties\":{\"timeseries\":[]}}", &keep);

    /* An empty timeseries yields no reading. */
    PN_CHECK_FALSE (pn_weather_parse_met_no_current (o, &c));
    PN_CHECK (c.reason == NULL);
    PN_CHECK (c.description == NULL);
    g_object_unref (keep);

    /* A NULL root (un-parseable body) is a safe no-op. */
    PN_CHECK_FALSE (pn_weather_parse_met_no_current (NULL, &c));

    g_free (c.reason);
    g_free (c.description);
}

static void
test_met_no_description (void)
{
    /* Day/night/polartwilight variant suffixes are ignored. */
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("clearsky_day"),
                     ==, "Clear sky");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("clearsky_polartwilight"),
                     ==, "Clear sky");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("fair_night"),
                     ==, "Fair");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("partlycloudy_day"),
                     ==, "Partly cloudy");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("cloudy"),
                     ==, "Cloudy");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("fog"),
                     ==, "Fog");
    /* Precipitation intensity prefixes collapse to the base type... */
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("lightrain"),
                     ==, "Rain");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("heavysnow"),
                     ==, "Snow");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("sleet"),
                     ==, "Sleet");
    /* ...while a "showers" variant keeps the showers wording. */
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("rainshowers_day"),
                     ==, "Rain showers");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("heavysnowshowers_night"),
                     ==, "Snow showers");
    /* "...andthunder" wins over the precipitation token it rides on. */
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("lightrainandthunder"),
                     ==, "Thunderstorm");
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("heavysleetshowersandthunder_day"),
                     ==, "Thunderstorm");
    /* Unknown / NULL -> generic label. */
    PN_CHECK_CMPSTR (pn_weather_met_no_description ("moonbeam"),
                     ==, "Unknown conditions");
    PN_CHECK_CMPSTR (pn_weather_met_no_description (NULL),
                     ==, "Unknown conditions");
}

static void
test_met_no_trim_raw (void)
{
    /* met.no always ships a full multi-day forecast, but the node only
     * consumes timeseries[0].  The trim keeps that first entry plus the
     * small meta/geometry blocks and drops the rest, so the message's
     * "raw" member is the current-hour slice rather than the whole body. */
    JsonParser *parser = json_parser_new ();
    JsonNode   *root, *trimmed;
    JsonObject *o, *props, *first;
    JsonArray  *series;

    g_assert (json_parser_load_from_data (parser,
        "{\"type\":\"Feature\","
        "\"geometry\":{\"type\":\"Point\",\"coordinates\":[10.75,59.91,0]},"
        "\"properties\":{"
            "\"meta\":{\"updated_at\":\"2026-06-05T05:27:57Z\"},"
            "\"timeseries\":["
              "{\"time\":\"2026-06-05T06:00:00Z\","
                "\"data\":{\"instant\":{\"details\":{\"air_temperature\":12.3}}}},"
              "{\"time\":\"2026-06-05T07:00:00Z\","
                "\"data\":{\"instant\":{\"details\":{\"air_temperature\":13.0}}}},"
              "{\"time\":\"2026-06-05T08:00:00Z\","
                "\"data\":{\"instant\":{\"details\":{\"air_temperature\":14.0}}}}"
            "]}}", -1, NULL));
    root    = json_parser_get_root (parser);
    trimmed = pn_weather_met_no_trim_raw (root);

    PN_CHECK (trimmed != NULL);
    PN_CHECK (JSON_NODE_HOLDS_OBJECT (trimmed));
    o = json_node_get_object (trimmed);

    /* geometry and properties.meta survive the trim. */
    PN_CHECK (json_object_has_member (o, "geometry"));
    props = json_object_get_object_member (o, "properties");
    PN_CHECK (json_object_has_member (props, "meta"));

    /* timeseries is truncated to just the current-hour entry... */
    series = json_object_get_array_member (props, "timeseries");
    PN_CHECK_CMPINT (json_array_get_length (series), ==, 1);

    /* ...and the surviving entry is the original first one. */
    first = json_array_get_object_element (series, 0);
    PN_CHECK_CMPSTR (json_object_get_string_member (first, "time"),
                     ==, "2026-06-05T06:00:00Z");

    /* The trim is a deep copy: the original node still has all 3 entries. */
    PN_CHECK_CMPINT (
        json_array_get_length (
            json_object_get_array_member (
                json_object_get_object_member (
                    json_node_get_object (root), "properties"),
                "timeseries")),
        ==, 3);

    json_node_unref (trimmed);
    g_object_unref (parser);
}

static void
test_met_no_trim_raw_short (void)
{
    /* A response already at or below one entry is returned intact (the
     * trim is a no-op rather than an error), and a non-object node is
     * passed through unchanged. */
    JsonParser *parser = json_parser_new ();
    JsonNode   *root, *trimmed;
    JsonArray  *series;

    g_assert (json_parser_load_from_data (parser,
        "{\"properties\":{\"timeseries\":["
          "{\"time\":\"2026-06-05T06:00:00Z\"}]}}", -1, NULL));
    root    = json_parser_get_root (parser);
    trimmed = pn_weather_met_no_trim_raw (root);

    series = json_object_get_array_member (
        json_object_get_object_member (
            json_node_get_object (trimmed), "properties"),
        "timeseries");
    PN_CHECK_CMPINT (json_array_get_length (series), ==, 1);

    json_node_unref (trimmed);
    g_object_unref (parser);
}

/* ------------------------------------------------------------------ */
/*  Whole ticks on canned replies                                      */
/* ------------------------------------------------------------------ */

#define GEOCODER_REPLY \
    "{\"results\":[{\"name\":\"Testville\",\"country\":\"Testland\"," \
    "\"latitude\":46.5,\"longitude\":18.25}]}"

static PnMessage *g_captured;   /* last message emitted (owned) */
static guint      g_emits;

static void
on_message (PnNode *node, PnMessage *message, gpointer ud)
{
    (void) node;
    (void) ud;
    g_emits++;
    g_clear_object (&g_captured);
    g_captured = g_object_ref (message);
}

/* A node without a worker thread that has its city looked up already, by a
 * tick whose forecast request failed. */
static PnNode *
make_weather (PnWeatherProvider provider)
{
    PnNode *node = g_object_new (PN_TYPE_WEATHER,
                                 "autostart", FALSE,
                                 "provider",  provider,
                                 "city",      "Testville",
                                 NULL);

    pn_canned_reset ();
    pn_canned_reply (200, GEOCODER_REPLY, -1);
    pn_canned_failure ("ignored");
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 2u);
    pn_canned_reset ();

    g_signal_connect (node, "message", G_CALLBACK (on_message), NULL);
    return node;
}

static void
free_weather (PnNode *node)
{
    pn_canned_reset ();
    g_clear_object (&g_captured);
    g_object_unref (node);
}

/* Tick once and return the data of the one message. */
static JsonObject *
tick (PnNode *node)
{
    g_emits = 0;
    g_clear_object (&g_captured);
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
    PN_CHECK_CMPINT (g_emits, ==, 1u);
    PN_CHECK (g_captured != NULL);
    return g_captured != NULL ? pn_message_get_data (g_captured) : NULL;
}

static void
test_tick_reading (void)
{
    PnNode     *node = make_weather (PN_WEATHER_PROVIDER_OPEN_METEO);
    JsonObject *data;

    pn_canned_reply (200, "{\"current\":{\"temperature_2m\":21.5,"
                          "\"weather_code\":3}}", -1);
    data = tick (node);

    /* The place is known, so this is the forecast request, and with a
     * decimal point in every locale. */
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 1u);
    PN_CHECK (strstr (pn_canned_last_url (),
                      "latitude=46.5&longitude=18.25&") != NULL);
    if (data != NULL)
    {
        PN_CHECK (json_object_get_boolean_member (data, "success"));
        PN_CHECK_NEAR (json_object_get_double_member (data, "value"),
                       21.5, 1e-9);
        PN_CHECK_CMPSTR (json_object_get_string_member (data, "city"), ==,
                         "Testville");
        PN_CHECK_CMPSTR (json_object_get_string_member (data, "description"),
                         ==, "Overcast");
        PN_CHECK_CMPINT (json_object_get_int_member (data, "status"), ==, 200);
        PN_CHECK (json_object_has_member (data, "raw"));
    }
    free_weather (node);
}

/* Every failure is one message with success false, a reason that can be
 * read, and no value that could be taken for a temperature. */
static void
test_tick_failures (void)
{
    static const struct
    {
        guint        status;     /* 0: no reply, @body is the reason */
        const gchar *body;
        gssize       len;
        const gchar *output;
    } cases[] = {
        { 0, "Could not connect: Connection refused", -1,
          "Weather fetch failed: Could not connect: Connection refused" },
        { 404, "<html>not here</html>", -1,
          "Weather fetch failed (HTTP 404)." },
        { 404, "", 0,
          "Weather fetch failed (HTTP 404)." },
        { 429, "Too Many Requests", -1,
          "Weather fetch rate-limited by the weather provider (HTTP 429). "
          "Increase the period and try again later." },
        { 429, "{\"error\":true,\"reason\":\"Hourly limit exceeded.\"}", -1,
          "Weather fetch failed (HTTP 429): Hourly limit exceeded." },
        { 200, "", 0,
          "Weather fetch returned an empty response." },
        { 200, "<html>maintenance</html>", -1,
          "Weather fetch returned a non-JSON response." },
        /* JSON cut short, and JSON that is no reading. */
        { 200, "{\"current\":{\"temperature_2m\":21.5", -1,
          "Weather fetch returned a non-JSON response." },
        { 200, "[1,2]", -1,
          "Weather fetch returned no current reading for Testville." },
        { 200, "{\"error\":true,\"reason\":\"caf\xe9\"}", -1,
          "Weather fetch returned a non-JSON response." },
        { 429, "{\"error\":true,\"reason\":\"caf\xe9\"}", -1,
          "Weather fetch rate-limited by the weather provider (HTTP 429). "
          "Increase the period and try again later." },
    };
    PnNode *node = make_weather (PN_WEATHER_PROVIDER_OPEN_METEO);
    guint   i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        JsonObject *data;

        if (cases[i].status == 0)
            pn_canned_failure (cases[i].body);
        else
            pn_canned_reply (cases[i].status, cases[i].body, cases[i].len);

        data = tick (node);
        if (data == NULL)
            continue;
        PN_CHECK_FALSE (json_object_get_boolean_member (data, "success"));
        PN_CHECK_CMPSTR (json_object_get_string_member (data, "output"), ==,
                         cases[i].output);
        PN_CHECK_FALSE (json_object_has_member (data, "value"));
        if (cases[i].status > 0)
            PN_CHECK_CMPINT (json_object_get_int_member (data, "status"), ==,
                             cases[i].status);
        else
            PN_CHECK_FALSE (json_object_has_member (data, "status"));
    }
    free_weather (node);
}

/* A 404 of Bright Sky means that it has no station there. */
static void
test_tick_bright_sky_404 (void)
{
    PnNode     *node = make_weather (PN_WEATHER_PROVIDER_BRIGHT_SKY);
    JsonObject *data;

    pn_canned_reply (404, "{\"detail\":\"No sources match\"}", -1);
    data = tick (node);
    if (data != NULL)
    {
        PN_CHECK_FALSE (json_object_get_boolean_member (data, "success"));
        PN_CHECK (g_str_has_prefix (
                json_object_get_string_member (data, "output"),
                "Weather fetch: Bright Sky has no weather station near "
                "this location."));
    }
    free_weather (node);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-weather");
    pn_test_add ("parse_full_reading",       test_parse_full_reading);
    pn_test_add ("parse_temperature_only",   test_parse_temperature_only);
    pn_test_add ("parse_error_reason",       test_parse_error_reason);
    pn_test_add ("parse_current_no_temp",    test_parse_current_without_temperature);
    pn_test_add ("parse_no_current_and_null", test_parse_no_current_and_null);
    pn_test_add ("code_description",         test_code_description);
    pn_test_add ("bright_sky_full_reading",  test_bright_sky_full_reading);
    pn_test_add ("bright_sky_temp_only",     test_bright_sky_temperature_only);
    pn_test_add ("bright_sky_detail_error",  test_bright_sky_detail_error);
    pn_test_add ("bright_sky_no_weather",    test_bright_sky_no_weather_and_null);
    pn_test_add ("bright_sky_description",   test_bright_sky_description);
    pn_test_add ("met_no_full_reading",      test_met_no_full_reading);
    pn_test_add ("met_no_temp_only",         test_met_no_temperature_only);
    pn_test_add ("met_no_six_hour_fallback", test_met_no_six_hour_fallback);
    pn_test_add ("met_no_no_timeseries",     test_met_no_no_timeseries_and_null);
    pn_test_add ("met_no_description",       test_met_no_description);
    pn_test_add ("met_no_trim_raw",          test_met_no_trim_raw);
    pn_test_add ("met_no_trim_raw_short",    test_met_no_trim_raw_short);
    pn_test_add ("tick_reading",             test_tick_reading);
    pn_test_add ("tick_failures",            test_tick_failures);
    pn_test_add ("tick_bright_sky_404",      test_tick_bright_sky_404);
    return pn_test_run ();
}
