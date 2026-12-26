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

/* Unit tests for PnAstronomical's pure solar-position seam,
 * pn_astronomical_compute().  The node's city -> coordinates step does
 * network I/O and is exercised live in the app; the maths below is the
 * part with a deterministic contract, so it is pinned here against
 * known mid-latitude and polar cases with fixed inputs. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-astronomical.h"

/* Berlin, to a few decimals. */
#define BERLIN_LAT  52.5200
#define BERLIN_LON  13.4050

static gint64
utc (gint year, gint month, gint day, gint hour, gint minute, gint second)
{
    GDateTime *dt = g_date_time_new_utc (year, month, day,
                                         hour, minute, second);
    gint64     t  = g_date_time_to_unix (dt);

    g_date_time_unref (dt);
    return t;
}

/* Summer solstice midday over Berlin: Sun high, a long day, the events
 * ordered sunrise < noon < sunset. */
static void
test_berlin_summer_noon (void)
{
    PnAstronomicalResult r = { 0 };

    pn_astronomical_compute (BERLIN_LAT, BERLIN_LON,
                             utc (2024, 6, 21, 12, 0, 0), NULL, &r);

    PN_CHECK       (r.sun_up);
    PN_CHECK       (r.altitude > 50.0);
    PN_CHECK       (r.azimuth >= 0.0 && r.azimuth < 360.0);
    PN_CHECK       (r.azimuth > 150.0 && r.azimuth < 220.0);  /* ~south */
    PN_CHECK       (r.has_sunrise && r.has_sunset);
    PN_CHECK       (r.day_length > 16.0 && r.day_length < 17.5);
    PN_CHECK       (r.sunrise < r.solar_noon);
    PN_CHECK       (r.solar_noon < r.sunset);
}

/* Winter solstice, small hours over Berlin: Sun below the horizon and a
 * short day. */
static void
test_berlin_winter_night (void)
{
    PnAstronomicalResult r = { 0 };

    pn_astronomical_compute (BERLIN_LAT, BERLIN_LON,
                             utc (2024, 12, 21, 2, 0, 0), NULL, &r);

    PN_CHECK_FALSE (r.sun_up);
    PN_CHECK       (r.altitude < 0.0);
    PN_CHECK       (r.has_sunrise && r.has_sunset);
    PN_CHECK       (r.day_length > 7.0 && r.day_length < 9.0);
}

/* High Arctic at the summer solstice: the Sun never sets. */
static void
test_polar_day (void)
{
    PnAstronomicalResult r = { 0 };

    pn_astronomical_compute (80.0, 0.0,
                             utc (2024, 6, 21, 12, 0, 0), NULL, &r);

    PN_CHECK       (r.sun_up);
    PN_CHECK       (r.altitude > 0.0);
    PN_CHECK_FALSE (r.has_sunrise);
    PN_CHECK_FALSE (r.has_sunset);
    PN_CHECK_NEAR  (r.day_length, 24.0, 1e-9);
}

/* High Arctic at the winter solstice: the Sun never rises. */
static void
test_polar_night (void)
{
    PnAstronomicalResult r = { 0 };

    pn_astronomical_compute (80.0, 0.0,
                             utc (2024, 12, 21, 12, 0, 0), NULL, &r);

    PN_CHECK_FALSE (r.sun_up);
    PN_CHECK       (r.altitude < 0.0);
    PN_CHECK_FALSE (r.has_sunrise);
    PN_CHECK_FALSE (r.has_sunset);
    PN_CHECK_NEAR  (r.day_length, 0.0, 1e-9);
}

/* Solar noon is, by construction, when the Sun is highest: the altitude
 * sampled at the reported solar_noon must beat the altitude an hour to
 * either side. */
static void
test_solar_noon_is_peak (void)
{
    PnAstronomicalResult noon = { 0 }, before = { 0 }, after = { 0 };
    gint64               t = utc (2024, 3, 20, 9, 0, 0);  /* equinox-ish */

    pn_astronomical_compute (BERLIN_LAT, BERLIN_LON, t, NULL, &noon);
    pn_astronomical_compute (BERLIN_LAT, BERLIN_LON,
                             (gint64) noon.solar_noon, NULL, &noon);
    pn_astronomical_compute (BERLIN_LAT, BERLIN_LON,
                             (gint64) noon.solar_noon - 3600, NULL, &before);
    pn_astronomical_compute (BERLIN_LAT, BERLIN_LON,
                             (gint64) noon.solar_noon + 3600, NULL, &after);

    PN_CHECK (noon.altitude > before.altitude);
    PN_CHECK (noon.altitude > after.altitude);
}

/* The events are those of the calendar day at the place, at every hour of
 * that day, and the Sun is up exactly between its sunrise and its sunset.
 * In these zones the UTC day changes while the Sun is up, or, at Kiritimati
 * and Apia, the date is that of the other side of the date line. */
static void
test_local_day (void)
{
    static const struct
    {
        const gchar *zone;
        gdouble      lat, lon;
    } places[] = {
        { "Europe/Berlin",        BERLIN_LAT,  BERLIN_LON },
        { "Pacific/Auckland",       -36.8485,    174.7633 },
        { "America/Los_Angeles",     34.0522,   -118.2437 },
        { "Pacific/Kiritimati",       1.8721,   -157.4278 },
        { "Pacific/Apia",           -13.8333,   -171.7667 },
        { "Pacific/Pago_Pago",      -14.2756,   -170.7020 },
        { "Asia/Kolkata",            22.5726,     88.3639 },
    };
    static const gint months[] = { 3, 6, 9, 12 };
    guint i, m, q;

    for (i = 0; i < G_N_ELEMENTS (places); i++)
    {
        GTimeZone *tz = g_time_zone_new_identifier (places[i].zone);

        PN_CHECK (tz != NULL);
        if (tz == NULL)
            continue;

        for (m = 0; m < G_N_ELEMENTS (months); m++)
        {
            GDateTime *start = g_date_time_new (tz, 2026, months[m], 15,
                                                0, 0, 0.0);
            gint64     t0    = g_date_time_to_unix (start);
            guint      bad   = 0;

            /* Every quarter of an hour, from 00:00 to 23:45. */
            for (q = 0; q < 96; q++)
            {
                PnAstronomicalResult r = { 0 };
                gint64               t = t0 + q * 900;

                pn_astronomical_compute (places[i].lat, places[i].lon,
                                         t, tz, &r);
                if (!r.has_sunrise || !r.has_sunset ||
                    r.sunrise < t0 || r.sunset >= t0 + 86400 ||
                    r.solar_noon <= r.sunrise || r.solar_noon >= r.sunset ||
                    r.sun_up != (t > r.sunrise && t < r.sunset))
                    bad++;
            }
            if (bad > 0)
                g_printerr ("%s, month %d: wrong at %u of 96 times\n",
                            places[i].zone, months[m], bad);
            PN_CHECK_CMPINT (bad, ==, 0);
            g_date_time_unref (start);
        }
        g_time_zone_unref (tz);
    }
}

/* The time zone picks the day of the events and nothing else. */
static void
test_zone_keeps_position (void)
{
    PnAstronomicalResult a = { 0 }, b = { 0 };
    GTimeZone           *tz = g_time_zone_new_identifier ("Pacific/Auckland");
    gint64               t  = utc (2026, 6, 14, 20, 0, 0);  /* 08:00 there */

    PN_CHECK (tz != NULL);
    pn_astronomical_compute (-36.8485, 174.7633, t, NULL, &a);
    pn_astronomical_compute (-36.8485, 174.7633, t, tz,   &b);

    PN_CHECK_NEAR (a.altitude,   b.altitude,   1e-12);
    PN_CHECK_NEAR (a.azimuth,    b.azimuth,    1e-12);
    PN_CHECK_NEAR (a.day_length, b.day_length, 1e-12);
    PN_CHECK_NEAR (b.sunrise - a.sunrise, 86400.0, 1e-3);
    PN_CHECK_NEAR (b.sunset  - a.sunset,  86400.0, 1e-3);

    g_clear_pointer (&tz, g_time_zone_unref);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-astronomical");
    pn_test_add ("berlin_summer_noon",  test_berlin_summer_noon);
    pn_test_add ("berlin_winter_night", test_berlin_winter_night);
    pn_test_add ("polar_day",           test_polar_day);
    pn_test_add ("polar_night",         test_polar_night);
    pn_test_add ("solar_noon_is_peak",  test_solar_noon_is_peak);
    pn_test_add ("local_day",           test_local_day);
    pn_test_add ("zone_keeps_position", test_zone_keeps_position);
    return pn_test_run ();
}
