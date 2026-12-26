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


/* Unit tests for the table of time zones that the Deadline and the two
 * clocks share.  The offsets are compared with the time zone database of the
 * system, at a place that keeps the zone and on a day it is in force. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pn-tz-table.h"

#include <string.h>

static const struct
{
    const gchar *label;
    const gchar *place;
    gint         month;      /* of 2026, a month the zone is in force */
} zones[] = {
    { "HST — Hawaii Standard Time",              "Pacific/Honolulu",     1 },
    { "AKST — Alaska Standard Time",             "America/Anchorage",    1 },
    { "PST — Pacific Standard Time",             "America/Los_Angeles",  1 },
    { "PDT — Pacific Daylight Time",             "America/Los_Angeles",  7 },
    { "MST — Mountain Standard Time",            "America/Denver",       1 },
    { "MDT — Mountain Daylight Time",            "America/Denver",       7 },
    { "CST — Central Standard Time",             "America/Chicago",      1 },
    { "CDT — Central Daylight Time",             "America/Chicago",      7 },
    { "EST — Eastern Standard Time",             "America/New_York",     1 },
    { "EDT — Eastern Daylight Time",             "America/New_York",     7 },
    { "AST — Atlantic Standard Time",            "America/Halifax",      1 },
    { "BRT — Brasília Time",                     "America/Sao_Paulo",    1 },
    { "UTC — Coordinated Universal Time",        "UTC",                  1 },
    { "GMT — Greenwich Mean Time",               "Europe/London",        1 },
    { "WET — Western European Time",             "Europe/Lisbon",        1 },
    { "WEST — Western European Summer Time",     "Europe/Lisbon",        7 },
    { "CET — Central European Time",             "Europe/Berlin",        1 },
    { "CEST — Central European Summer Time",     "Europe/Berlin",        7 },
    { "EET — Eastern European Time",             "Europe/Athens",        1 },
    { "EEST — Eastern European Summer Time",     "Europe/Athens",        7 },
    { "MSK — Moscow Standard Time",              "Europe/Moscow",        1 },
    { "GST — Gulf Standard Time",                "Asia/Dubai",           1 },
    { "IST — India Standard Time",               "Asia/Kolkata",         1 },
    { "CST — China Standard Time",               "Asia/Shanghai",        1 },
    { "JST — Japan Standard Time",               "Asia/Tokyo",           1 },
    { "AEST — Australian Eastern Standard Time", "Australia/Sydney",     7 },
    { "AEDT — Australian Eastern Daylight Time", "Australia/Sydney",     1 },
    { "NZST — New Zealand Standard Time",        "Pacific/Auckland",     7 },
};

static void
test_offsets (void)
{
    guint i;

    for (i = 0; i < G_N_ELEMENTS (zones); i++)
    {
        GTimeZone *tz = g_time_zone_new_identifier (zones[i].place);
        GDateTime *noon;
        gint       offset, expected;

        PN_CHECK (tz != NULL);
        if (tz == NULL)
        {
            g_printerr ("no time zone %s on this system\n", zones[i].place);
            continue;
        }
        noon     = g_date_time_new (tz, 2026, zones[i].month, 15, 12, 0, 0.0);
        expected = (gint) (g_date_time_get_utc_offset (noon)
                           / G_TIME_SPAN_MINUTE);
        offset   = pn_tz_table_offset_minutes (zones[i].label);

        if (offset != expected)
            g_printerr ("%s: %d minutes, %s has %d\n", zones[i].label,
                        offset, zones[i].place, expected);
        PN_CHECK_CMPINT (offset, ==, expected);

        g_date_time_unref (noon);
        g_time_zone_unref (tz);
    }
}

/* Whatever is not a label of the table counts as GMT. */
static void
test_unknown_label_is_gmt (void)
{
    PN_CHECK_CMPINT (pn_tz_table_offset_minutes (NULL),          ==, 0);
    PN_CHECK_CMPINT (pn_tz_table_offset_minutes (""),            ==, 0);
    PN_CHECK_CMPINT (pn_tz_table_offset_minutes (PN_TZ_NOT_SET), ==, 0);
    PN_CHECK_CMPINT (pn_tz_table_offset_minutes ("Nowhere"),     ==, 0);
    /* An abbreviation is not a label. */
    PN_CHECK_CMPINT (pn_tz_table_offset_minutes ("CEST"),        ==, 0);
}

/* The two lists hold the same labels, each once, and none that
 * test_offsets() leaves out. */
static void
test_choices (void)
{
    const gchar * const *plain = pn_tz_table_choices ();
    const gchar * const *more  = pn_tz_table_choices_with_not_set ();
    guint                n     = g_strv_length ((gchar **) plain);
    guint                i, k;

    PN_CHECK_CMPINT (n, ==, G_N_ELEMENTS (zones));
    PN_CHECK_CMPINT (g_strv_length ((gchar **) more), ==, n + 1);
    PN_CHECK_CMPSTR (more[0], ==, PN_TZ_NOT_SET);

    for (i = 0; i < n; i++)
    {
        guint found = 0;

        for (k = 0; k < G_N_ELEMENTS (zones); k++)
            if (g_strcmp0 (plain[i], zones[k].label) == 0)
                found++;
        PN_CHECK_CMPINT (found, ==, 1);
        PN_CHECK_CMPSTR (more[i + 1], ==, plain[i]);
    }
}

/* An abbreviation leads to the label that starts with it.  Only "CST" has
 * two, and there China wins. */
static void
test_abbreviations (void)
{
    guint i;

    for (i = 0; i < G_N_ELEMENTS (zones); i++)
    {
        gchar       *abbr = g_strndup (zones[i].label,
                                       strcspn (zones[i].label, " "));
        const gchar *want = g_strcmp0 (abbr, "CST") == 0
                            ? "CST — China Standard Time" : zones[i].label;

        PN_CHECK_CMPSTR (pn_tz_table_lookup_by_abbreviation (abbr), ==, want);
        g_free (abbr);
    }

    PN_CHECK (pn_tz_table_lookup_by_abbreviation (NULL)   == NULL);
    PN_CHECK (pn_tz_table_lookup_by_abbreviation ("")     == NULL);
    PN_CHECK (pn_tz_table_lookup_by_abbreviation ("XYZ")  == NULL);
    PN_CHECK (pn_tz_table_lookup_by_abbreviation ("CES")  == NULL);
    PN_CHECK (pn_tz_table_lookup_by_abbreviation ("CESTX") == NULL);
    PN_CHECK (pn_tz_table_lookup_by_abbreviation ("cest") == NULL);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-tz-table");
    pn_test_add ("offsets",              test_offsets);
    pn_test_add ("unknown_label_is_gmt", test_unknown_label_is_gmt);
    pn_test_add ("choices",              test_choices);
    pn_test_add ("abbreviations",        test_abbreviations);
    return pn_test_run ();
}
