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

/* Unit tests for PnRate.  The live rate comes from a network fetch on a
 * worker thread, which the test never starts.  Where a fetch is not the
 * point, the node has no "url", so it is un-configured, while receive()
 * still applies the last-known rate.
 *
 * Covered are:
 *   - pn_currency_get_icon_name(), a pure public lookup;
 *   - receive(), which multiplies data.value by the current rate and
 *     stamps the message with "rate" and the target "currency";
 *   - whole fetches from either provider, run by hand on the thread of the
 *     test, with canned replies (pncannedsoup.h) in place of the network. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "pntest.h"
#include "pncannedsoup.h"
#include "pn-rate.h"

/* A syntactically valid endpoint that is never contacted: the node
 * under test is built with "autostart" = FALSE, so no worker thread
 * exists to fetch it.  It is here only to make is_configured() true. */
#define PN_TEST_RATE_URL "https://api.coingecko.com/api/v3/simple/price"

typedef struct
{
    guint      count;
    PnMessage *last;
} Capture;

static void
on_emit (PnNode *node, PnMessage *message, gpointer user_data)
{
    Capture *cap = user_data;

    (void) node;
    cap->count++;
    g_clear_object (&cap->last);
    cap->last = g_object_ref (message);
}

/* Build a rate node that will never touch the network: an empty URL
 * makes it report itself un-configured, so the auto-trigger worker's
 * periodic fetch is a no-op. */
static PnNode *
make_node (Capture *cap)
{
    PnNode *node = PN_NODE (pn_rate_new ());

    g_object_set (node, "url", "", NULL);

    cap->count = 0;
    cap->last  = NULL;
    g_signal_connect (node, "message", G_CALLBACK (on_emit), cap);
    return node;
}

static void
test_icon_name_lookup (void)
{
    /* Pure table lookup — no node required. */
    PN_CHECK_CMPSTR (pn_currency_get_icon_name (PN_CURRENCY_BTC), ==, "btc");
    PN_CHECK_CMPSTR (pn_currency_get_icon_name (PN_CURRENCY_ETH), ==, "eth");
    PN_CHECK_CMPSTR (pn_currency_get_icon_name (PN_CURRENCY_USD), ==, "usd");
    PN_CHECK_CMPSTR (pn_currency_get_icon_name (PN_CURRENCY_XRP), ==, "xrp");

    /* An out-of-range enum value falls back to the USD row rather than
     * dereferencing past the table — the documented safety net that
     * lets every caller use the result unconditionally. */
    PN_CHECK_CMPSTR (pn_currency_get_icon_name ((PnCurrency) 99999),
                     ==, "usd");
}

static void
test_default_rate_passes_value_through (void)
{
    Capture    cap;
    PnNode    *node = make_node (&cap);          /* default to=USD, rate=1.0 */
    PnMessage *msg  = pn_message_new (NULL, NULL);

    pn_message_set_double (msg, "value", 2.0);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 2.0, 1e-9);   /* ×1.0 */
    PN_CHECK_NEAR   (pn_test_num (cap.last, "rate"),  1.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "currency"), ==, "USD");

    g_clear_object (&cap.last);
    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_applies_configured_rate (void)
{
    Capture    cap;
    PnNode    *node = make_node (&cap);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* A known rate stands in for whatever the last fetch would have
     * stored, so the conversion is deterministic. */
    g_object_set (node, "to", PN_CURRENCY_BTC, "rate", 3.0, NULL);

    pn_message_set_double (msg, "value", 2.0);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 6.0, 1e-9);   /* 2 × 3 */
    PN_CHECK_NEAR   (pn_test_num (cap.last, "rate"),  3.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "currency"), ==, "BTC");

    g_clear_object (&cap.last);
    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_converts_integer_value (void)
{
    Capture    cap;
    PnNode    *node = make_node (&cap);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* An integer data.value (stored as a JSON int, not a double) must
     * convert just like a double — receive() accepts both numeric
     * types.  4 × 3 = 12, emitted back as a double. */
    g_object_set (node, "to", PN_CURRENCY_BTC, "rate", 3.0, NULL);

    pn_message_set_int (msg, "value", 4);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "value"), 12.0, 1e-9);
    PN_CHECK_NEAR   (pn_test_num (cap.last, "rate"),  3.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "currency"), ==, "BTC");

    g_clear_object (&cap.last);
    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_leaves_non_numeric_value_alone (void)
{
    Capture    cap;
    PnNode    *node = make_node (&cap);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* A non-numeric data.value is not something to convert: it passes
     * through untouched (no multiply, no type clobber) while the
     * conversion metadata is still stamped on alongside it. */
    g_object_set (node, "to", PN_CURRENCY_ETH, "rate", 5.0, NULL);

    pn_message_set_string (msg, "value", "hello");
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "value"), ==, "hello");
    PN_CHECK_NEAR   (pn_test_num (cap.last, "rate"), 5.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "currency"), ==, "ETH");

    g_clear_object (&cap.last);
    g_object_unref (msg);
    g_object_unref (node);
}

static void
test_stamps_even_without_value (void)
{
    Capture    cap;
    PnNode    *node = make_node (&cap);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    /* No numeric data.value: nothing to convert, but the message still
     * passes through stamped with the conversion metadata. */
    g_object_set (node, "to", PN_CURRENCY_ETH, "rate", 5.0, NULL);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_FALSE  (pn_test_has (cap.last, "value"));
    PN_CHECK_NEAR   (pn_test_num (cap.last, "rate"), 5.0, 1e-9);
    PN_CHECK_CMPSTR (pn_test_str (cap.last, "currency"), ==, "ETH");

    g_clear_object (&cap.last);
    g_object_unref (msg);
    g_object_unref (node);
}

/* A node that has never recorded a successful fetch (empty last-update)
 * stamps every conversion as `deprecated`, and reports "Never updated"
 * as its status — the user-visible signals that the rate is not to be
 * trusted yet. */
static void
test_deprecated_without_last_update (void)
{
    Capture    cap;
    PnNode    *node = make_node (&cap);
    PnMessage *msg  = pn_message_new (NULL, NULL);
    gchar     *status = NULL;

    g_object_set (node, "to", PN_CURRENCY_BTC, "rate", 3.0, NULL);

    pn_message_set_double (msg, "value", 2.0);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK       (pn_test_bool (cap.last, "deprecated"));
    PN_CHECK_NEAR  (pn_test_num (cap.last, "value"), 6.0, 1e-9);  /* still converts */

    g_object_get (node, "status", &status, NULL);
    PN_CHECK_CMPSTR (status, ==, "Never updated");
    g_free (status);

    g_clear_object (&cap.last);
    g_object_unref (msg);
    g_object_unref (node);
}

/* A recorded last-update timestamp clears the deprecated flag. */
static void
test_not_deprecated_with_last_update (void)
{
    Capture    cap;
    PnNode    *node = make_node (&cap);
    PnMessage *msg  = pn_message_new (NULL, NULL);

    g_object_set (node, "to", PN_CURRENCY_BTC, "rate", 3.0,
                  "last-update", "2026-06-07T08:00:00+00", NULL);

    pn_message_set_double (msg, "value", 2.0);
    pn_node_receive_message (node, msg);

    PN_CHECK_CMPINT (cap.count, ==, 1);
    PN_CHECK_FALSE  (pn_test_bool (cap.last, "deprecated"));

    g_clear_object (&cap.last);
    g_object_unref (msg);
    g_object_unref (node);
}

/* Changing the currency pair deprecates the cached rate at once: the
 * last-update timestamp is dropped and the status falls back to "Never
 * updated" so a stale outcome is not left next to the new pair. */
static void
test_pair_change_deprecates (void)
{
    Capture  cap;
    PnNode  *node = make_node (&cap);
    gchar   *last = NULL;
    gchar   *status = NULL;

    g_object_set (node, "from", PN_CURRENCY_ETH, "to", PN_CURRENCY_USD,
                  "rate", 3000.0, "last-update", "2026-06-07T08:00:00+00",
                  "status", "OK", NULL);

    /* Pick a different source currency. */
    g_object_set (node, "from", PN_CURRENCY_BTC, NULL);

    g_object_get (node, "last-update", &last, "status", &status, NULL);
    PN_CHECK_CMPSTR (last, ==, "");                 /* timestamp dropped */
    PN_CHECK_CMPSTR (status, ==, "Never updated");  /* status reset */
    g_free (last);
    g_free (status);

    g_object_unref (node);
}

/* Reloading a saved worksheet must not leave the node marked in error.
 * pn-flow replays the properties bag in file order — `from` / `to`
 * before `last-update` — so a saved pair that differs from the
 * constructor default first trips the pair-change branch (which drops
 * the timestamp and paints the error marker) and only then restores the
 * cached timestamp.  The node is built quiescent (autostart off) with a
 * plausible URL so it counts as configured without any worker thread
 * ever reaching the network. */
static void
test_load_order_clears_error_marker (void)
{
    PnNode *node = PN_NODE (g_object_new (PN_TYPE_RATE,
                                          "autostart", FALSE,
                                          "url", PN_TEST_RATE_URL,
                                          NULL));

    /* Property bag, in the order pn-flow applies it. */
    g_object_set (node, "from", PN_CURRENCY_BNB, NULL);
    PN_CHECK (pn_node_get_has_error (node));        /* pair change deprecates */

    g_object_set (node, "to", PN_CURRENCY_USD, NULL);
    g_object_set (node, "rate", 720.19, NULL);
    g_object_set (node, "last-update", "2026-06-07T08:00:00+00", NULL);

    PN_CHECK_FALSE (pn_node_get_has_error (node));  /* cache restored */

    g_object_unref (node);
}

/* Switching the provider follows the stock endpoint along and drops
 * the cache, since the cached rate is the other provider's answer. */
static void
test_provider_switch_swaps_endpoint (void)
{
    PnNode *node = PN_NODE (g_object_new (PN_TYPE_RATE,
                                          "autostart", FALSE, NULL));
    gchar  *url  = NULL;
    gchar  *last = NULL;

    g_object_get (node, "url", &url, NULL);
    PN_CHECK_CMPSTR (url, ==, PN_TEST_RATE_URL);   /* CoinGecko default */
    g_free (url);

    g_object_set (node, "rate", 3000.0,
                  "last-update", "2026-06-07T08:00:00+00", NULL);
    g_object_set (node, "provider", PN_RATE_PROVIDER_GECKOTERMINAL, NULL);

    g_object_get (node, "url", &url, "last-update", &last, NULL);
    PN_CHECK_CMPSTR (url, ==,
                     "https://api.geckoterminal.com/api/v2/simple/networks");
    PN_CHECK_CMPSTR (last, ==, "");                 /* cache dropped */
    g_free (url);
    g_free (last);

    g_object_set (node, "provider", PN_RATE_PROVIDER_COINGECKO, NULL);
    g_object_get (node, "url", &url, NULL);
    PN_CHECK_CMPSTR (url, ==, PN_TEST_RATE_URL);   /* and back */
    g_free (url);

    g_object_unref (node);
}

/* A user-customised endpoint (a proxy, a paid tier) is left alone. */
static void
test_provider_switch_keeps_custom_url (void)
{
    PnNode *node = PN_NODE (g_object_new (PN_TYPE_RATE,
                                          "autostart", FALSE,
                                          "url", "https://proxy.example/p",
                                          NULL));
    gchar  *url  = NULL;

    g_object_set (node, "provider", PN_RATE_PROVIDER_GECKOTERMINAL, NULL);
    g_object_get (node, "url", &url, NULL);
    PN_CHECK_CMPSTR (url, ==, "https://proxy.example/p");
    g_free (url);

    g_object_unref (node);
}

/* A saved GeckoTerminal node reloads with its cache intact: `provider`
 * is replayed before `rate` / `last-update`, and the saved URL already
 * is the GeckoTerminal one, so nothing is swapped or dropped. */
static void
test_provider_load_order_keeps_cache (void)
{
    PnNode *node = PN_NODE (g_object_new (PN_TYPE_RATE,
                                          "autostart", FALSE, NULL));
    gchar  *url  = NULL;

    g_object_set (node, "url",
                  "https://api.geckoterminal.com/api/v2/simple/networks",
                  NULL);
    g_object_set (node, "provider", PN_RATE_PROVIDER_GECKOTERMINAL, NULL);
    g_object_set (node, "from", PN_CURRENCY_PLS, NULL);
    g_object_set (node, "to", PN_CURRENCY_USD, NULL);
    g_object_set (node, "rate", 0.00001, NULL);
    g_object_set (node, "last-update", "2026-06-07T08:00:00+00", NULL);

    g_object_get (node, "url", &url, NULL);
    PN_CHECK_CMPSTR (url, ==,
                     "https://api.geckoterminal.com/api/v2/simple/networks");
    g_free (url);
    PN_CHECK_FALSE (pn_node_get_has_error (node));

    g_object_unref (node);
}

/* The CoinGecko reply path: a canned `simple/price` body handed to
 * emit_message computes from/to through the USD pivot. */
static void
test_coingecko_reply_sets_rate (void)
{
    PnNode *node = PN_NODE (g_object_new (PN_TYPE_RATE,
                                          "autostart", FALSE,
                                          "from", PN_CURRENCY_BTC,
                                          "to", PN_CURRENCY_ETH, NULL));
    gdouble rate   = 0.0;
    gchar  *status = NULL;

    PN_HTTP_GET_CLASS (node)->emit_message (
            PN_HTTP (node), TRUE, 200,
            "{\"bitcoin\":{\"usd\":60000},\"ethereum\":{\"usd\":3000}}",
            NULL);

    g_object_get (node, "rate", &rate, "status", &status, NULL);
    PN_CHECK_NEAR   (rate, 20.0, 1e-9);
    PN_CHECK_CMPSTR (status, ==, "OK");
    g_free (status);

    g_object_unref (node);
}

#define GT_URL "https://api.geckoterminal.com/api/v2/simple/networks"
#define WETH   "0xc02aaa39b223fe8d0a0e5c4f27ead9083c756cc2"
#define USDC   "0xa0b86991c6218b36c1d19d4a2e9eb0ce3606eb48"
#define WBTC   "0x2260fac5e5542a773aa44fbcfedf7c193bc2c599"
#define WBNB   "0xbb4cdb9cbd36b01bd1cbaebf2de08d9173bc095c"
#define WSOL   "So11111111111111111111111111111111111111112"

#define GT_REPLY(prices) \
    "{\"data\":{\"id\":\"x\",\"type\":\"simple_token_price\"," \
    "\"attributes\":{\"token_prices\":{" prices "}}}}"

/* A node with a rate of 3 that was never updated, for ticks by hand. */
static PnNode *
make_fetcher (PnRateProvider provider, PnCurrency from, PnCurrency to)
{
    PnNode *node = PN_NODE (g_object_new (PN_TYPE_RATE,
                                          "autostart", FALSE, NULL));

    g_object_set (node, "provider", provider, "from", from, "to", to, NULL);
    g_object_set (node, "rate", 3.0, NULL);
    pn_canned_reset ();
    return node;
}

/* One tick, with the canned replies queued before. */
static void
fetch (PnNode *node)
{
    pn_auto_trigger_run_once_sync (PN_AUTO_TRIGGER (node));
}

static void
check_updated (PnNode *node, gdouble expected)
{
    gdouble  rate   = 0.0;
    gchar   *status = NULL;
    gchar   *last   = NULL;

    g_object_get (node, "rate", &rate, "status", &status,
                  "last-update", &last, NULL);
    PN_CHECK_NEAR   (rate / expected, 1.0, 1e-12);
    PN_CHECK_CMPSTR (status, ==, "OK");
    PN_CHECK        (last != NULL && *last != '\0');
    g_free (status);
    g_free (last);
}

/* The rate is the old one, marked as out of date, and the reason is in the
 * status and in the log. */
static void
check_failed (PnNode *node, const gchar *reason)
{
    gdouble     rate   = 0.0;
    gchar      *status = NULL;
    gchar      *last   = NULL;
    gchar      *want   = g_strconcat ("Update failed: ", reason, NULL);
    GPtrArray  *log    = pn_node_get_log (node);
    Capture     cap    = { 0 };
    PnMessage  *msg    = pn_message_new (NULL, NULL);

    g_object_get (node, "rate", &rate, "status", &status,
                  "last-update", &last, NULL);
    PN_CHECK_NEAR (rate, 3.0, 1e-12);
    if (g_strcmp0 (status, want) != 0)
        g_printerr ("got \"%s\", not \"%s\"\n", status, want);
    PN_CHECK_CMPSTR (status, ==, want);
    PN_CHECK (last == NULL || *last == '\0');
    PN_CHECK (log != NULL && log->len > 0);

    g_signal_connect (node, "message", G_CALLBACK (on_emit), &cap);
    pn_message_set_double (msg, "value", 2.0);
    pn_node_receive_message (node, msg);
    PN_CHECK_NEAR (pn_test_num (cap.last, "value"), 6.0, 1e-12);
    PN_CHECK      (pn_test_bool (cap.last, "deprecated"));

    /* The node outlives the capture on this stack. */
    g_signal_handlers_disconnect_by_data (node, &cap);
    g_clear_object (&cap.last);
    g_object_unref (msg);
    g_free (want);
    g_free (status);
    g_free (last);
}

/* Both tokens on one network: one request brings both prices. */
static void
test_geckoterminal_one_network (void)
{
    PnNode *node = make_fetcher (PN_RATE_PROVIDER_GECKOTERMINAL,
                                 PN_CURRENCY_ETH, PN_CURRENCY_USDC);

    pn_canned_reply (200, GT_REPLY ("\"" WETH "\":\"3000.5\","
                                    "\"" USDC "\":\"0.5\""), -1);
    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 1);
    PN_CHECK_CMPSTR (pn_canned_last_url (), ==,
                     GT_URL "/eth/token_price/" WETH "," USDC);
    check_updated (node, 6001.0);

    /* The rate is fresh now, so the next tick asks nobody. */
    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 1);

    g_object_unref (node);
}

/* The dollar is the unit of the prices: nothing to ask for. */
static void
test_geckoterminal_dollar (void)
{
    PnNode *node = make_fetcher (PN_RATE_PROVIDER_GECKOTERMINAL,
                                 PN_CURRENCY_ETH, PN_CURRENCY_USD);

    /* The address in the spelling with a checksum, and a price that is a
     * number, not a text. */
    pn_canned_reply (200, GT_REPLY (
            "\"0xC02aaA39b223FE8D0A0e5C4F27eAD9083C756Cc2\":2500.25"), -1);
    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 1);
    PN_CHECK_CMPSTR (pn_canned_last_url (), ==,
                     GT_URL "/eth/token_price/" WETH);
    check_updated (node, 2500.25);
    g_object_unref (node);

    /* The other way round, with a slash at the end of the endpoint. */
    node = make_fetcher (PN_RATE_PROVIDER_GECKOTERMINAL,
                         PN_CURRENCY_USD, PN_CURRENCY_SOL);
    g_object_set (node, "url", "https://proxy.example/gt/", NULL);
    pn_canned_reply (200, GT_REPLY ("\"" WSOL "\":\"125\""), -1);
    fetch (node);
    PN_CHECK_CMPSTR (pn_canned_last_url (), ==,
                     "https://proxy.example/gt/solana/token_price/" WSOL);
    check_updated (node, 1.0 / 125.0);
    g_object_unref (node);

    /* Upper and lower case differ in an address of Solana. */
    node = make_fetcher (PN_RATE_PROVIDER_GECKOTERMINAL,
                         PN_CURRENCY_SOL, PN_CURRENCY_USD);
    pn_canned_reply (200, GT_REPLY (
            "\"sO11111111111111111111111111111111111111112\":\"125\""), -1);
    fetch (node);
    check_failed (node, "no usable SOL/USD price in the reply");
    g_object_unref (node);
}

/* Tokens on two networks take a request each. */
static void
test_geckoterminal_two_networks (void)
{
    PnNode *node = make_fetcher (PN_RATE_PROVIDER_GECKOTERMINAL,
                                 PN_CURRENCY_BTC, PN_CURRENCY_BNB);

    /* The first one fails: the second is not sent. */
    pn_canned_reply (429, "{\"status\":{\"error_code\":429}}", -1);
    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 1);
    PN_CHECK_CMPSTR (pn_canned_last_url (), ==,
                     GT_URL "/eth/token_price/" WBTC);
    check_failed (node, "exchange-rate API returned HTTP 429");

    /* The second one fails: the first price alone is no rate. */
    pn_canned_reset ();
    pn_canned_reply (200, GT_REPLY ("\"" WBTC "\":\"60000\""), -1);
    pn_canned_reply (503, "busy", -1);
    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 2);
    check_failed (node, "exchange-rate API returned HTTP 503");

    /* Both arrive. */
    pn_canned_reset ();
    pn_canned_reply (200, GT_REPLY ("\"" WBTC "\":\"60000\""), -1);
    pn_canned_reply (200, GT_REPLY ("\"" WBNB "\":\"600\""), -1);
    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 2);
    PN_CHECK_CMPSTR (pn_canned_last_url (), ==,
                     GT_URL "/bsc/token_price/" WBNB);
    check_updated (node, 100.0);

    g_object_unref (node);
}

/* A currency without a token on any network is refused without a request. */
static void
test_geckoterminal_no_token (void)
{
    PnNode *node = make_fetcher (PN_RATE_PROVIDER_GECKOTERMINAL,
                                 PN_CURRENCY_XMR, PN_CURRENCY_USD);

    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 0);
    check_failed (node, "XMR has no on-chain price on GeckoTerminal");
    g_object_unref (node);

    node = make_fetcher (PN_RATE_PROVIDER_GECKOTERMINAL,
                         PN_CURRENCY_ETH, PN_CURRENCY_XLM);
    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 0);
    check_failed (node, "XLM has no on-chain price on GeckoTerminal");
    g_object_unref (node);
}

static void
test_geckoterminal_odd_replies (void)
{
    static const struct
    {
        const gchar *body;
        const gchar *reason;
    } cases[] = {
        { "{}",             "unexpected shape in the exchange-rate reply" },
        { "{\"data\":[]}",  "unexpected shape in the exchange-rate reply" },
        { "{\"data\":{\"attributes\":{\"token_prices\":null}}}",
          "unexpected shape in the exchange-rate reply" },
        { GT_REPLY (""),    "no usable ETH/USDC price in the reply" },
        { GT_REPLY ("\"" WETH "\":\"3000\""),
          "no usable ETH/USDC price in the reply" },
        { GT_REPLY ("\"" WETH "\":\"3000\",\"" USDC "\":null"),
          "no usable ETH/USDC price in the reply" },
        { GT_REPLY ("\"" WETH "\":\"3000\",\"" USDC "\":\"\""),
          "no usable ETH/USDC price in the reply" },
        { GT_REPLY ("\"" WETH "\":\"3000\",\"" USDC "\":\"1 USD\""),
          "no usable ETH/USDC price in the reply" },
        { GT_REPLY ("\"" WETH "\":\"3000\",\"" USDC "\":\"0\""),
          "no usable ETH/USDC price in the reply" },
    };
    guint i;

    for (i = 0; i < G_N_ELEMENTS (cases); i++)
    {
        PnNode *node = make_fetcher (PN_RATE_PROVIDER_GECKOTERMINAL,
                                     PN_CURRENCY_ETH, PN_CURRENCY_USDC);

        pn_canned_reply (200, cases[i].body, -1);
        fetch (node);
        check_failed (node, cases[i].reason);
        g_object_unref (node);
    }
}

/* What can go wrong with a request, the same with either provider. */
static void
test_http_errors (void)
{
    static const struct
    {
        guint        status;         /* 0: no reply, @body is the reason */
        const gchar *body;
        const gchar *reason;
    } cases[] = {
        /* The body of an error can look like prices. */
        { 403, "{\"ethereum\":{\"usd\":1},\"usd-coin\":{\"usd\":1}}",
          "exchange-rate API returned HTTP 403" },
        { 404, "",                "exchange-rate API returned HTTP 404" },
        { 429, "{\"status\":{}}", "exchange-rate API returned HTTP 429" },
        { 500, "<html></html>",   "exchange-rate API returned HTTP 500" },
        { 304, "",                "exchange-rate API returned HTTP 304" },
        { 200, "",       "empty reply from the exchange-rate API" },
        { 200, "[1,2]",  "unexpected shape in the exchange-rate reply" },
        { 0,   "Connection refused",
                         "Request failed: Connection refused" },
    };
    static const PnRateProvider providers[] = {
        PN_RATE_PROVIDER_COINGECKO, PN_RATE_PROVIDER_GECKOTERMINAL,
    };
    guint i, p;

    for (p = 0; p < G_N_ELEMENTS (providers); p++)
    {
        for (i = 0; i < G_N_ELEMENTS (cases); i++)
        {
            PnNode *node = make_fetcher (providers[p], PN_CURRENCY_ETH,
                                         PN_CURRENCY_USDC);

            if (cases[i].status == 0)
                pn_canned_failure (cases[i].body);
            else
                pn_canned_reply (cases[i].status, cases[i].body, -1);
            fetch (node);
            PN_CHECK_CMPINT (pn_canned_requests (), ==, 1);
            check_failed (node, cases[i].reason);
            g_object_unref (node);
        }

        /* Not JSON; the rest of the reason is the text of the parser. */
        {
            PnNode *node   = make_fetcher (providers[p], PN_CURRENCY_ETH,
                                           PN_CURRENCY_USDC);
            gchar  *status = NULL;

            pn_canned_reply (200, "<html></html>", -1);
            fetch (node);
            g_object_get (node, "status", &status, NULL);
            PN_CHECK (status != NULL && g_str_has_prefix (status,
                      "Update failed: could not parse the exchange-rate "
                      "reply: "));
            g_free (status);
            g_object_unref (node);
        }
    }
}

/* A failure is not the end: the next tick asks again, though the period is
 * not over, as long as there is no rate for the pair. */
static void
test_recovers_after_error (void)
{
    PnNode *node = make_fetcher (PN_RATE_PROVIDER_COINGECKO,
                                 PN_CURRENCY_ETH, PN_CURRENCY_USDC);

    pn_canned_reply (429, "", -1);
    fetch (node);
    check_failed (node, "exchange-rate API returned HTTP 429");

    pn_canned_reply (200, "{\"ethereum\":{\"usd\":3000}}", -1);
    fetch (node);
    check_failed (node, "no usable ETH/USDC price in the reply");

    pn_canned_reply (200, "{\"ethereum\":{\"usd\":3000},"
                          "\"usd-coin\":{\"usd\":2}}", -1);
    fetch (node);
    PN_CHECK_CMPINT (pn_canned_requests (), ==, 3);
    PN_CHECK_CMPSTR (pn_canned_last_url (), ==, PN_TEST_RATE_URL
                     "?ids=ethereum,usd-coin&vs_currencies=usd");
    check_updated (node, 1500.0);

    g_object_unref (node);
}

int
main (int argc, char **argv)
{
    pn_test_init (&argc, &argv, "pn-rate");
    pn_test_add ("icon_name_lookup",       test_icon_name_lookup);
    pn_test_add ("default_passthrough",    test_default_rate_passes_value_through);
    pn_test_add ("applies_rate",           test_applies_configured_rate);
    pn_test_add ("converts_integer",       test_converts_integer_value);
    pn_test_add ("non_numeric_value",      test_leaves_non_numeric_value_alone);
    pn_test_add ("stamps_without_value",   test_stamps_even_without_value);
    pn_test_add ("deprecated_no_update",   test_deprecated_without_last_update);
    pn_test_add ("not_deprecated_update",  test_not_deprecated_with_last_update);
    pn_test_add ("pair_change_deprecates", test_pair_change_deprecates);
    pn_test_add ("load_order_no_error",    test_load_order_clears_error_marker);
    pn_test_add ("provider_swaps_url",     test_provider_switch_swaps_endpoint);
    pn_test_add ("provider_custom_url",    test_provider_switch_keeps_custom_url);
    pn_test_add ("provider_load_order",    test_provider_load_order_keeps_cache);
    pn_test_add ("coingecko_reply",        test_coingecko_reply_sets_rate);
    pn_test_add ("geckoterminal_one_net",  test_geckoterminal_one_network);
    pn_test_add ("geckoterminal_dollar",   test_geckoterminal_dollar);
    pn_test_add ("geckoterminal_two_nets", test_geckoterminal_two_networks);
    pn_test_add ("geckoterminal_no_token", test_geckoterminal_no_token);
    pn_test_add ("geckoterminal_odd",      test_geckoterminal_odd_replies);
    pn_test_add ("http_errors",            test_http_errors);
    pn_test_add ("recovers_after_error",   test_recovers_after_error);
    return pn_test_run ();
}
