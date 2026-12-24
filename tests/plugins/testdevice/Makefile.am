# Plugin built only for the test suite (noinst): two made-up kinds of
# device for the Devices menu, so that test_dbus_devices.py can drive the
# Devices D-Bus interface without any hardware or network.
#
# A provider lives in the companion GUI module.  The logic half has no
# nodes; it is there because the editor finds a companion only next to a
# logic plugin it has loaded.
#
# Both are libtool modules, as in ../echo, and are loaded from .libs/ in
# the build tree via PIPNODE_PLUGIN_PATH.
noinst_LTLIBRARIES = pn_testdevice.la pn_testdevice-gui.la

pn_testdevice_la_SOURCES = \
	pn-testdevice.c

pn_testdevice_la_CFLAGS = \
	$(JSON_GLIB_CFLAGS) \
	$(GMODULE_CFLAGS) \
	-I$(top_srcdir)/lib

pn_testdevice_la_LDFLAGS = -module -avoid-version -shared -rpath $(libdir)

pn_testdevice_la_LIBADD = \
	$(top_builddir)/lib/libpipnode-core.la \
	$(JSON_GLIB_LIBS) \
	$(GMODULE_LIBS)

pn_testdevice_gui_la_SOURCES = \
	pn-testdevice-gui.c

pn_testdevice_gui_la_CFLAGS = \
	$(GTK_CFLAGS) \
	$(JSON_GLIB_CFLAGS) \
	$(GMODULE_CFLAGS) \
	-I$(top_srcdir)/lib

pn_testdevice_gui_la_LDFLAGS = -module -avoid-version -shared -rpath $(libdir)

pn_testdevice_gui_la_LIBADD = \
	$(top_builddir)/lib/libpipnode-gui.la \
	$(top_builddir)/lib/libpipnode-core.la \
	$(GTK_LIBS) \
	$(JSON_GLIB_LIBS) \
	$(GMODULE_LIBS)
