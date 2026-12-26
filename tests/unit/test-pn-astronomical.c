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
 * published values and polar cases with fixed inputs. */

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

/* Places the published values below are for; @utc_offset is the standard
 * time there, in hours, without daylight saving. */
enum { PLACE_BERLIN, PLACE_AUCKLAND, PLACE_LOS_ANGELES, PLACE_USHUAIA };

static const struct
{
    const gchar *name;
    gdouble      lat, lon;
    gint         utc_offset;
} published_places[] = {
    { "Berlin", BERLIN_LAT, BERLIN_LON, 1 },
    { "Auckland", -36.8485, 174.7633, 12 },
    { "Los Angeles", 34.0522, -118.2437, -8 },
    { "Ushuaia", -54.8019, -68.3030, -3 },
};

/* Sunrise, solar noon and sunset as the US Naval Observatory publishes them
 * (aa.usno.navy.mil, "Rise, Set, and Twilight for One Day"), in standard
 * time, rounded to the minute.  The days include the four extremes of the
 * equation of time, -14, +4, -7 and +16 minutes, in February, May, July and
 * November: without it the solar noon is wrong by that much. */
static void
test_published_times (void)
{
    static const struct
    {
        guint place;
        gint  month, day;
        gint  rise[2], noon[2], set[2];
    } rows[] = {
        { PLACE_BERLIN,  2, 11, {  7, 31 }, { 12, 21 }, { 17, 11 } },
        { PLACE_BERLIN,  3, 20, {  6,  9 }, { 12, 14 }, { 18, 19 } },
        { PLACE_BERLIN,  5, 14, {  4, 12 }, { 12,  3 }, { 19, 54 } },
        { PLACE_BERLIN,  6, 21, {  3, 43 }, { 12,  8 }, { 20, 33 } },
        { PLACE_BERLIN,  7, 26, {  4, 17 }, { 12, 13 }, { 20,  8 } },
        { PLACE_BERLIN,  9, 23, {  5, 54 }, { 11, 59 }, { 18,  3 } },
        { PLACE_BERLIN, 11,  3, {  7,  6 }, { 11, 50 }, { 16, 33 } },
        { PLACE_BERLIN, 12, 21, {  8, 15 }, { 12,  4 }, { 15, 54 } },
        { PLACE_AUCKLAND,  2, 11, {  5, 47 }, { 12, 35 }, { 19, 23 } },
        { PLACE_AUCKLAND,  3, 20, {  6, 23 }, { 12, 29 }, { 18, 33 } },
        { PLACE_AUCKLAND,  5, 14, {  7, 11 }, { 12, 17 }, { 17, 23 } },
        { PLACE_AUCKLAND,  6, 21, {  7, 34 }, { 12, 23 }, { 17, 12 } },
        { PLACE_AUCKLAND,  7, 26, {  7, 25 }, { 12, 28 }, { 17, 31 } },
        { PLACE_AUCKLAND,  9, 23, {  6, 10 }, { 12, 13 }, { 18, 18 } },
        { PLACE_AUCKLAND, 11,  3, {  5, 14 }, { 12,  5 }, { 18, 56 } },
        { PLACE_AUCKLAND, 12, 21, {  4, 58 }, { 12, 19 }, { 19, 40 } },
        { PLACE_LOS_ANGELES,  2, 11, {  6, 41 }, { 12,  7 }, { 17, 33 } },
        { PLACE_LOS_ANGELES,  3, 20, {  5, 56 }, { 12,  0 }, { 18,  5 } },
        { PLACE_LOS_ANGELES,  5, 14, {  4, 52 }, { 11, 49 }, { 18, 47 } },
        { PLACE_LOS_ANGELES,  6, 21, {  4, 42 }, { 11, 55 }, { 19,  8 } },
        { PLACE_LOS_ANGELES,  7, 26, {  5,  0 }, { 12,  0 }, { 18, 58 } },
        { PLACE_LOS_ANGELES,  9, 23, {  5, 42 }, { 11, 45 }, { 17, 48 } },
        { PLACE_LOS_ANGELES, 11,  3, {  6, 15 }, { 11, 37 }, { 16, 58 } },
        { PLACE_LOS_ANGELES, 12, 21, {  6, 55 }, { 11, 51 }, { 16, 48 } },
        { PLACE_USHUAIA,  2, 11, {  6, 18 }, { 13, 47 }, { 21, 15 } },
        { PLACE_USHUAIA,  3, 20, {  7, 35 }, { 13, 41 }, { 19, 46 } },
        { PLACE_USHUAIA,  5, 14, {  9, 17 }, { 13, 30 }, { 17, 41 } },
        { PLACE_USHUAIA,  6, 21, {  9, 59 }, { 13, 35 }, { 17, 11 } },
        { PLACE_USHUAIA,  7, 26, {  9, 32 }, { 13, 40 }, { 17, 48 } },
        { PLACE_USHUAIA,  9, 23, {  7, 19 }, { 13, 26 }, { 19, 33 } },
        { PLACE_USHUAIA, 11,  3, {  5, 40 }, { 13, 17 }, { 20, 55 } },
        { PLACE_USHUAIA, 12, 21, {  4, 51 }, { 13, 31 }, { 22, 11 } },
    };
    /* Half a minute is the rounding of the published time.  Sunrise and
     * sunset are computed with the declination of the instant asked for,
     * here 12:00, though it changes until then: up to 3/4 of a minute on a
     * long spring day in Ushuaia. */
    const gdouble noon_tolerance  = 60.0;
    const gdouble event_tolerance = 90.0;
    guint i;

    for (i = 0; i < G_N_ELEMENTS (rows); i++)
    {
        guint                p   = rows[i].place;
        gint                 off = published_places[p].utc_offset * 3600;
        GTimeZone           *tz  = g_time_zone_new_offset (off);
        gint64               t0  = utc (2026, rows[i].month, rows[i].day,
                                        0, 0, 0) - off;
        PnAstronomicalResult r   = { 0 };
        gdouble              rise, noon, set;

        pn_astronomical_compute (published_places[p].lat,
                                 published_places[p].lon,
                                 t0 + 12 * 3600, tz, &r);

        rise = r.sunrise    - (t0 + rows[i].rise[0] * 3600 + rows[i].rise[1] * 60);
        noon = r.solar_noon - (t0 + rows[i].noon[0] * 3600 + rows[i].noon[1] * 60);
        set  = r.sunset     - (t0 + rows[i].set[0]  * 3600 + rows[i].set[1]  * 60);

        if (fabs (rise) > event_tolerance || fabs (noon) > noon_tolerance ||
            fabs (set) > event_tolerance)
            g_printerr ("%s, 2026-%02d-%02d: sunrise %+.0f s, noon %+.0f s, "
                        "sunset %+.0f s\n", published_places[p].name,
                        rows[i].month, rows[i].day, rise, noon, set);

        PN_CHECK      (r.has_sunrise && r.has_sunset);
        PN_CHECK_NEAR (rise, 0.0, event_tolerance);
        PN_CHECK_NEAR (noon, 0.0, noon_tolerance);
        PN_CHECK_NEAR (set,  0.0, event_tolerance);

        g_time_zone_unref (tz);
    }
}

/* Altitude and azimuth of the centre of the Sun, without refraction, as the
 * US Naval Observatory publishes them ("Celestial Navigation Data"), at a
 * full hour of UTC. */
static void
test_published_positions (void)
{
    static const struct
    {
        guint   place;
        gint    month, day, hour;
        gdouble altitude, azimuth;
    } rows[] = {
        { PLACE_BERLIN,  2, 11,  8,  10.7602, 130.6953 },
        { PLACE_BERLIN,  2, 11, 14,  15.2340, 220.1522 },
        { PLACE_BERLIN,  6, 21,  8,  44.1152, 110.7323 },
        { PLACE_BERLIN,  6, 21, 14,  46.4108, 245.0417 },
        { PLACE_BERLIN, 11,  3,  8,  13.0931, 137.9743 },
        { PLACE_BERLIN, 11,  3, 14,  10.8867, 226.4519 },
        { PLACE_AUCKLAND,  2, 10, 21,  37.2259,  79.2707 },
        { PLACE_AUCKLAND,  2, 11,  3,  50.5220, 295.6346 },
        { PLACE_AUCKLAND,  6, 20, 21,  13.1164,  46.7664 },
        { PLACE_AUCKLAND,  6, 21,  3,  19.2313, 321.9861 },
        { PLACE_AUCKLAND, 11,  2, 21,  43.6776,  74.3544 },
        { PLACE_AUCKLAND, 11,  3,  3,  45.4517, 287.4127 },
        { PLACE_LOS_ANGELES,  2, 11, 17,  24.6242, 128.8867 },
        { PLACE_LOS_ANGELES,  2, 11, 23,  26.9453, 228.2453 },
        { PLACE_LOS_ANGELES,  6, 21, 17,  50.5527,  93.7739 },
        { PLACE_LOS_ANGELES,  6, 21, 23,  48.4281, 267.7926 },
        { PLACE_LOS_ANGELES, 11,  3, 17,  28.2417, 136.2686 },
        { PLACE_LOS_ANGELES, 11,  3, 23,  20.8972, 233.2162 },
        { PLACE_USHUAIA,  2, 11, 12,  21.7765,  83.2981 },
        { PLACE_USHUAIA,  2, 11, 18,  46.6640, 333.8451 },
        { PLACE_USHUAIA,  6, 21, 12,  -7.6673,  59.6401 },
        { PLACE_USHUAIA,  6, 21, 18,   9.6680, 340.3054 },
        { PLACE_USHUAIA, 11,  3, 12,  27.1165,  77.4934 },
        { PLACE_USHUAIA, 11,  3, 18,  45.6707, 323.0474 },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (rows); i++)
    {
        guint                p = rows[i].place;
        PnAstronomicalResult r = { 0 };

        pn_astronomical_compute (published_places[p].lat,
                                 published_places[p].lon,
                                 utc (2026, rows[i].month, rows[i].day,
                                      rows[i].hour, 0, 0), NULL, &r);

        PN_CHECK_NEAR (r.altitude, rows[i].altitude, 0.02);
        PN_CHECK_NEAR (r.azimuth,  rows[i].azimuth,  0.02);
    }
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
    pn_test_add ("published_times",     test_published_times);
    pn_test_add ("published_positions", test_published_positions);
    return pn_test_run ();
}
