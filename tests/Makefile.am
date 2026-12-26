SUBDIRS = plugins unit loopback

PYTHON_TESTS = \
	test_auto_injector_filter_debug.py \
	test_clipboard_ops.py \
	test_clock_debug_format.py \
	test_dbus_batch_properties.py \
	test_dbus_client.py \
	test_dbus_devices.py \
	test_dbus_discovery.py \
	test_dbus_document.py \
	test_dbus_editor_interface.py \
	test_dbus_error_contract.py \
	test_dbus_interactivity.py \
	test_dbus_node_lifecycle.py \
	test_dbus_operate_controls.py \
	test_dbus_port_wiring.py \
	test_dbus_uuid_addressing.py \
	test_figure_wheatstone_bridge.py \
	test_debug_view_toggle.py \
	test_debug_view_wide_window.py \
	test_debug_focus.py \
	test_desktop_engine_run.py \
	test_https_tunnel.py \
	test_isolation.py \
	test_multi_worksheet.py \
	test_node_dialog_dial.py \
	test_node_dialog_led.py \
	test_node_dialog_shell_companion.py \
	test_node_dialog_sound_effects_companion.py \
	test_node_error_text.py \
	test_pipe_nodes_editor.py \
	test_pipe_writer_reader.py \
	test_plugin_load.py \
	test_plugin_gui_companion.py \
	test_devices_menu_providers.py \
	test_credentials_profile.py \
	test_credentials_migration.py \
	test_credentials_broken.py \
	test_no_plugins_flag.py \
	test_palette_activate.py \
	test_panel_engine_run.py \
	test_recovery.py \
	test_topic_demux_route.py

TESTS = $(PYTHON_TESTS) $(check_PROGRAMS)

# These drive the worksheet, the palette and the editor window in process.
# Only the tests of the window (test-pn-window-*) show windows, but GTK
# wants a display for all, so they are not among the unit tests; without a
# display they report themselves as skipped.  test-pn-recovery
# needs none, and could be a unit test too.  test-pn-examples needs none
# either; it is here because it loads the bundled plugins.  Nor does
# test-pn-plugin-companion, which is here because the loader it tests is in
# the gui library: the unit tests link the core library only.
check_PROGRAMS = \
	test-pn-examples \
	test-pn-palette-add \
	test-pn-plugin-companion \
	test-pn-recovery \
	test-pn-window-save \
	test-pn-window-sheets \
	test-pn-window-undo \
	test-pn-worksheet-select

AM_CPPFLAGS = \
	-I$(top_srcdir)/lib \
	$(GTK_CFLAGS) \
	$(JSON_GLIB_CFLAGS)

LDADD = \
	$(top_builddir)/lib/libpipnode-gui.la \
	$(top_builddir)/lib/libpipnode-core.la \
	$(GTK_LIBS) \
	$(JSON_GLIB_LIBS)

test_pn_examples_SOURCES = \
	test-pn-examples.c \
	pnisolate.c \
	pnisolate.h \
	unit/pntest.c \
	unit/pntest.h

test_pn_palette_add_SOURCES = \
	test-pn-palette-add.c \
	pnisolate.c \
	pnisolate.h \
	unit/pntest.c \
	unit/pntest.h

# Plugins that load, each with a GUI companion: three that are refused, once
# per reason, a good one, and one that is refused after it.
# The plugins themselves come from the source of those of the unit tests.
# -rpath makes libtool build a loadable module; they are never installed.
check_LTLIBRARIES = \
	fixture_gui_null_info.la \
	fixture_gui_null_info-gui.la \
	fixture_gui_wrong_abi.la \
	fixture_gui_wrong_abi-gui.la \
	fixture_gui_no_entry.la \
	fixture_gui_no_entry-gui.la \
	fixture_gui_good.la \
	fixture_gui_good-gui.la \
	fixture_gui_late.la \
	fixture_gui_late-gui.la

FIXTURE_CPPFLAGS = $(AM_CPPFLAGS) $(GMODULE_CFLAGS)
FIXTURE_LDFLAGS  = -module -avoid-version -shared -rpath $(libdir)
FIXTURE_LIBADD   = $(top_builddir)/lib/libpipnode-core.la

fixture_gui_null_info_la_SOURCES  = unit/plugin-fixture.c
fixture_gui_null_info_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiNullInfo"'
fixture_gui_null_info_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_null_info_la_LIBADD   = $(FIXTURE_LIBADD)
fixture_gui_null_info_gui_la_SOURCES  = plugin-gui-fixture.c
fixture_gui_null_info_gui_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiNullInfo"' -DFIXTURE_NULL_INFO
fixture_gui_null_info_gui_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_null_info_gui_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_gui_wrong_abi_la_SOURCES  = unit/plugin-fixture.c
fixture_gui_wrong_abi_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiWrongAbi"'
fixture_gui_wrong_abi_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_wrong_abi_la_LIBADD   = $(FIXTURE_LIBADD)
fixture_gui_wrong_abi_gui_la_SOURCES  = plugin-gui-fixture.c
fixture_gui_wrong_abi_gui_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiWrongAbi"' -DFIXTURE_ABI=1
fixture_gui_wrong_abi_gui_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_wrong_abi_gui_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_gui_no_entry_la_SOURCES  = unit/plugin-fixture.c
fixture_gui_no_entry_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiNoEntry"'
fixture_gui_no_entry_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_no_entry_la_LIBADD   = $(FIXTURE_LIBADD)
fixture_gui_no_entry_gui_la_SOURCES  = plugin-gui-fixture.c
fixture_gui_no_entry_gui_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiNoEntry"' -DFIXTURE_NO_ENTRY
fixture_gui_no_entry_gui_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_no_entry_gui_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_gui_good_la_SOURCES  = unit/plugin-fixture.c
fixture_gui_good_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiGood"'
fixture_gui_good_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_good_la_LIBADD   = $(FIXTURE_LIBADD)
fixture_gui_good_gui_la_SOURCES  = plugin-gui-fixture.c
fixture_gui_good_gui_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiGood"'
fixture_gui_good_gui_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_good_gui_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_gui_late_la_SOURCES  = unit/plugin-fixture.c
fixture_gui_late_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiLate"'
fixture_gui_late_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_late_la_LIBADD   = $(FIXTURE_LIBADD)
fixture_gui_late_gui_la_SOURCES  = plugin-gui-fixture.c
fixture_gui_late_gui_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureGuiLate"' -DFIXTURE_NULL_INFO
fixture_gui_late_gui_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_gui_late_gui_la_LIBADD   = $(FIXTURE_LIBADD)

test_pn_plugin_companion_SOURCES = \
	test-pn-plugin-companion.c \
	unit/pntest.c \
	unit/pntest.h
test_pn_plugin_companion_CPPFLAGS = $(AM_CPPFLAGS) $(GMODULE_CFLAGS) \
	-DFIXTURE_DIR='"$(abs_builddir)/.libs"'

test_pn_recovery_SOURCES = \
	test-pn-recovery.c \
	unit/pntest.c \
	unit/pntest.h

# The editor window belongs to the editor, not to a library, so the tests
# of it compile it once more.
WINDOW_SOURCES = \
	../src/pn-devices-menu.c \
	../src/pn-devices-menu.h \
	../src/pn-window.c \
	../src/pn-window.h \
	pnisolate.c \
	pnisolate.h \
	unit/pntest.c \
	unit/pntest.h

WINDOW_CPPFLAGS = \
	$(AM_CPPFLAGS) \
	-I$(top_srcdir)/src \
	-DPKGDATADIR=\"$(pkgdatadir)\" \
	-DSRCDIR=\"$(abs_top_srcdir)\" \
	-DGIT_VERSION=\"$(GIT_VERSION)\"

test_pn_window_save_SOURCES  = test-pn-window-save.c $(WINDOW_SOURCES)
test_pn_window_save_CPPFLAGS = $(WINDOW_CPPFLAGS)

test_pn_window_sheets_SOURCES  = test-pn-window-sheets.c $(WINDOW_SOURCES)
test_pn_window_sheets_CPPFLAGS = $(WINDOW_CPPFLAGS)

test_pn_window_undo_SOURCES  = test-pn-window-undo.c $(WINDOW_SOURCES)
test_pn_window_undo_CPPFLAGS = $(WINDOW_CPPFLAGS)

test_pn_worksheet_select_SOURCES = \
	test-pn-worksheet-select.c \
	pnisolate.c \
	pnisolate.h \
	unit/pntest.c \
	unit/pntest.h

# pndbus.py is the shared reference client the D-Bus tests import, and
# pnisolate.py gives every test XDG directories of its own and the plugins
# of the source tree.  Neither is a test itself, so they ship in the
# tarball but are not in TESTS.
#
# data/ holds sheets the functional tests open: copies of examples, so
# editing an example never breaks a test.
EXTRA_DIST = $(PYTHON_TESTS) pndbus.py pnisolate.py \
	data/figure-wheatstone-bridge.json \
	data/figure-wheatstone-bridge-blocks.json

# Point the test at the in-tree binary regardless of where automake's
# test driver runs us from (in-tree vs VPATH builds).
#
# The plugin tests look for the in-tree sample plugin under
# tests/plugins/echo/.libs/, where libtool drops the loadable .so for
# a -module -avoid-version build.  Forwarding the path here keeps the
# tests independent of make's working directory and lets a developer
# also drive them by hand with the same env vars set.
#
# PIPNODE_BUILD_DIR tells pnisolate.py where the bundled plugins are built.
# It puts them all on PIPNODE_PLUGIN_PATH, the variable the host's plugin
# loader reads at startup, and keeps installed plugins out.  The echo
# plugin is not among them, because the dedicated plugin tests set their
# own PIPNODE_PLUGIN_PATH.  So do the tests of the shell and sound-effects
# dialogs, each with the directory of its plugin.
TESTS_ENVIRONMENT = \
	PIPNODE='$(abs_top_builddir)/src/pipnode-editor' \
	PIPNODE_RUN='$(abs_top_builddir)/src/pipnode-run' \
	PIPNODE_BUILD_DIR='$(abs_top_builddir)' \
	PIPNODE_EXAMPLES_DIR='$(abs_top_srcdir)/examples' \
	PIPNODE_PLUGIN_DIR='$(abs_top_builddir)/tests/plugins/echo/.libs' \
	PIPNODE_SHELL_DIR='$(abs_top_builddir)/plugins/shell/.libs' \
	PIPNODE_SOUND_EFFECTS_DIR='$(abs_top_builddir)/plugins/sound-effects/.libs'
