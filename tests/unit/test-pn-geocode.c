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

/* Unit tests for the shared geocoder: its parse seam, pn_geocode_parse(),
 * and whole lookups with pn_geocode_resolve_sync() on canned HTTP replies
 * (pncannedsoup.h), so nothing reaches the network. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pncannedsoup.h"
#include "pntest.h"
#include "pn-geocode.h"

#include <string.h>

/* Parse @text and return its root object, keeping the owning parser in
 * *@keep so the caller can unref it after inspecting the result. */
static JsonObject *
root_object (const gchar *text, JsonParser **keep)
{
    JsonParser *parser = json_parser_new ();
    JsonNode   *root;

    g_assert (json_parser_load_from_data (parser, text, -1, NULL));
    root  = json_parser_get_root (parser);
    *keep = parser;
    return JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
}

static void
test_parse_first_hit (void)
{
    JsonParser      *keep = NULL;
    PnGeocodeResult  r    = { 0 };
    JsonObject      *o    = root_object (
            "{\"results\":[{\"name\":\"Berlin\",\"country\":\"Germany\","
            "\"timezone\":\"Europe/Berlin\","
            "\"latitude\":52.52437,\"longitude\":13.41053},"
            "{\"name\":\"Berlin\",\"country\":\"United States\","
            "\"latitude\":44.46,\"longitude\":-71.18}]}", &keep);

    PN_CHECK       (pn_geocode_parse (o, "Berlin", &r));
    PN_CHECK       (r.resolved);
    PN_CHECK_NEAR  (r.latitude,  52.52437, 1e-6);
    PN_CHECK_NEAR  (r.longitude, 13.41053, 1e-6);
    PN_CHECK_CMPSTR (r.name,     ==, "Berlin");
    PN_CHECK_CMPSTR (r.country,  ==, "Germany");
    PN_CHECK_CMPSTR (r.timezone, ==, "Europe/Berlin");
    PN_CHECK       (r.error == NULL);

    pn_geocode_result_clear (&r);
    g_object_unref (keep);
}

static void
test_parse_no_results_member (void)
{
    JsonParser      *keep = NULL;
    PnGeocodeResult  r    = { 0 };
    JsonObject      *o    = root_object ("{\"generationtime_ms\":0.21}", &keep);

    /* Open-Meteo's "place not found" answer is an absent results array. */
    PN_CHECK_FALSE (pn_geocode_parse (o, "Nowhereville", &r));
    PN_CHECK_FALSE (r.resolved);
    PN_CHECK       (r.error != NULL);

    pn_geocode_result_clear (&r);
    g_object_unref (keep);
}

static void
test_parse_empty_results (void)
{
    JsonParser      *keep = NULL;
    PnGeocodeResult  r    = { 0 };
    JsonObject      *o    = root_object ("{\"results\":[]}", &keep);

    PN_CHECK_FALSE (pn_geocode_parse (o, "Atlantis", &r));
    PN_CHECK       (r.error != NULL);

    pn_geocode_result_clear (&r);
    g_object_unref (keep);
}

static void
test_parse_hit_without_coords (void)
{
    JsonParser      *keep = NULL;
    PnGeocodeResult  r    = { 0 };
    JsonObject      *o    = root_object (
            "{\"results\":[{\"name\":\"Ghost\"}]}", &keep);

    PN_CHECK_FALSE (pn_geocode_parse (o, "Ghost", &r));
    PN_CHECK       (r.error != NULL);

    pn_geocode_result_clear (&r);
    g_object_unref (keep);
}

static void
test_parse_null_root (void)
{
    PnGeocodeResult r = { 0 };

    /* A NULL root (un-parseable body) is a safe failure, not a crash. */
    PN_CHECK_FALSE (pn_geocode_parse (NULL, "X", &r));
    PN_CHECK       (r.error != NULL);

    pn_geocode_result_clear (&r);
}

/* ------------------------------------------------------------------ */
/*  Whole lookups on canned replies                                    */
/* ------------------------------------------------------------------ */

static void
test_resolve_found (void)
{
    PnGeocodeResult r = { 0 };

    pn_canned_reset ();
    pn_canned_reply (200, "{\"results\":[{\"name\":\"Pécs\","
                          "\"country\":\"Hungary\","
                          "\"timezone\":\"Europe/Budapest\","
                          "\"latitude\":46.0725,\"longitude\":18.2323}]}", -1);

    PN_CHECK        (pn_geocode_resolve_sync ("Pécs", 5, &r));
    PN_CHECK        (r.resolved);
    PN_CHECK_NEAR   (r.latitude,  46.0725, 1e-9);
    PN_CHECK_NEAR   (r.longitude, 18.2323, 1e-9);
    PN_CHECK_CMPSTR (r.name,     ==, "Pécs");
    PN_CHECK_CMPSTR (r.country,  ==, "Hungary");
    PN_CHECK_CMPSTR (r.timezone, ==, "Europe/Budapest");
    PN_CHECK        (r.error == NULL);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 1u);

    pn_geocode_result_clear (&r);
    pn_canned_reset ();
}

/* The name of the city is one parameter of the query, whatever is in it. */
static void
test_resolve_escapes_city (void)
{
    PnGeocodeResult r = { 0 };

    pn_canned_reset ();
    pn_canned_reply (200, "{}", -1);
    pn_geocode_resolve_sync ("Pécs & Co?count=9#x", 5, &r);
    PN_CHECK (strstr (pn_canned_last_url (),
                      "?name=P%C3%A9cs%20%26%20Co%3Fcount%3D9%23x&count=1&")
              != NULL);

    pn_geocode_result_clear (&r);
    pn_canned_reset ();
}

/* Every reply without a place in it gives a reason, and no place. */
static void
test_resolve_failures (void)
{
    static const struct
    {
        guint        status;      /* 0: no reply, @body is the reason */
        const gchar *body;
        gssize       len;
        const gchar *error;       /* a part of the expected error text */
    } cases[] = {
        { 0,   "Connection refused", -1, "Connection refused" },
        { 404, "{}",                 -1, "HTTP 404" },
        { 429, "{\"error\":true}",   -1, "HTTP 429" },
        { 500, "",                    0, "HTTP 500" },
        /* An error status counts, even with a place in the body. */
        { 503, "{\"results\":[{\"latitude\":1,\"longitude\":2}]}", -1,
                                         "HTTP 503" },
        { 200, "<html>busy</html>",  -1, "non-JSON" },
        { 200, "{\"results\":[{\"name\":\"P\xe9" "cs\"}]}", -1, "non-JSON" },
        { 200, "{\"results\":[",      -1, "non-JSON" },
        { 200, "[1, 2]",             -1, "\"Pécs\"" },
        { 200, "{\"results\":null}", -1, "\"Pécs\"" },
        { 200, "{\"results\":[]}",   -1, "\"Pécs\"" },
        { 200, "{\"results\":[7]}",  -1, "no coordinates" },
        { 200, "{\"results\":[{\"latitude\":\"46\",\"longitude\":18}]}", -1,
                                         "no coordinates" },
    };

    for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        PnGeocodeResult r = { 0 };

        pn_canned_reset ();
        if (cases[i].status == 0)
            pn_canned_failure (cases[i].body);
        else
            pn_canned_reply (cases[i].status, cases[i].body, cases[i].len);

        PN_CHECK_FALSE (pn_geocode_resolve_sync ("Pécs", 5, &r));
        PN_CHECK_FALSE (r.resolved);
        PN_CHECK (r.error != NULL && strstr (r.error, cases[i].error) != NULL);
        PN_CHECK_CMPINT (pn_canned_requests (), ==, 1u);

        pn_geocode_result_clear (&r);
    }
    pn_canned_reset ();
}

/* An empty body with a good status is no answer: there is an error text. */
static void
test_resolve_empty_body (void)
{
    PnGeocodeResult r = { 0 };

    pn_canned_reset ();
    pn_canned_reply (200, "", 0);
    PN_CHECK_FALSE (pn_geocode_resolve_sync ("Pécs", 5, &r));
    PN_CHECK (r.error != NULL && *r.error != '\0');

    pn_geocode_result_clear (&r);
    pn_canned_reset ();
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-geocode");
    pn_test_add ("parse_first_hit",         test_parse_first_hit);
    pn_test_add ("parse_no_results_member", test_parse_no_results_member);
    pn_test_add ("parse_empty_results",     test_parse_empty_results);
    pn_test_add ("parse_hit_without_coords", test_parse_hit_without_coords);
    pn_test_add ("parse_null_root",         test_parse_null_root);
    pn_test_add ("resolve_found",           test_resolve_found);
    pn_test_add ("resolve_escapes_city",    test_resolve_escapes_city);
    pn_test_add ("resolve_failures",        test_resolve_failures);
    pn_test_add ("resolve_empty_body",      test_resolve_empty_body);
    return pn_test_run ();
}
