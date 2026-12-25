# Tests of the network nodes with real servers on the loopback interface:
# what the unit tests, which stay without network, cannot reach.  They need no
# display, and nothing leaves this machine: every server is started by the
# test itself, on a free port of 127.0.0.1.  Built and run by `make check`.
#
# The HTTPS tunnel is a sender and a receiver node, talking to each other.
# The WebSocket server is libsoup's.  The MQTT broker is mosquitto with its
# dynamic security plugin; where it is not installed, that test is skipped.

AM_CPPFLAGS = \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/tests/unit \
	-I$(top_srcdir)/plugins/network \
	$(GLIB_CFLAGS) \
	$(JSON_GLIB_CFLAGS) \
	$(LIBSOUP_CFLAGS)

LDADD = \
	$(top_builddir)/lib/libpipnode-core.la \
	$(GLIB_LIBS) \
	$(JSON_GLIB_LIBS) \
	$(LIBSOUP_LIBS) \
	-lm

check_PROGRAMS = \
	test-pn-https-tunnel-loopback \
	test-pn-mqtt-loopback \
	test-pn-ws-loopback

TESTS = $(check_PROGRAMS)

COMMON_SOURCES = \
	pnloopback.c \
	pnloopback.h \
	../unit/pntest.c \
	../unit/pntest.h

# The test #includes the receiver's .c, to keep its server on 127.0.0.1.
test_pn_https_tunnel_loopback_SOURCES = test-pn-https-tunnel-loopback.c \
	$(top_srcdir)/plugins/network/pn-https-tunnel-sender.c \
	$(top_srcdir)/plugins/network/pn-network-profiles.c \
	$(COMMON_SOURCES)
test_pn_https_tunnel_loopback_CPPFLAGS = $(AM_CPPFLAGS) $(GNUTLS_CFLAGS)
test_pn_https_tunnel_loopback_LDADD    = $(LDADD) $(GNUTLS_LIBS)

test_pn_mqtt_loopback_SOURCES = test-pn-mqtt-loopback.c $(COMMON_SOURCES)
test_pn_ws_loopback_SOURCES   = test-pn-ws-loopback.c   $(COMMON_SOURCES)
