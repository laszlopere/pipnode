# Tests of the network nodes with real servers on the loopback interface:
# what the unit tests, which stay without network, cannot reach.  They need no
# display, and nothing leaves this machine: every server is started by the
# test itself, on a free port of 127.0.0.1.  Built and run by `make check`.
#
# The WebSocket server is libsoup's.  The MQTT broker is mosquitto with its
# dynamic security plugin; where it is not installed, that test is skipped.

AM_CPPFLAGS = \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/tests/unit \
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
	test-pn-mqtt-loopback \
	test-pn-ws-loopback

TESTS = $(check_PROGRAMS)

COMMON_SOURCES = \
	pnloopback.c \
	pnloopback.h \
	../unit/pntest.c \
	../unit/pntest.h

test_pn_mqtt_loopback_SOURCES = test-pn-mqtt-loopback.c $(COMMON_SOURCES)
test_pn_ws_loopback_SOURCES   = test-pn-ws-loopback.c   $(COMMON_SOURCES)
