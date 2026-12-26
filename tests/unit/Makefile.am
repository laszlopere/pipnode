# C unit tests for individual nodes.  Each program drives one node in
# process — constructing it, feeding it messages, and asserting on what
# it emits — without the network or a display (gtk_init() is never
# called), and with no files but temporary ones of its own.  Built and
# run by `make check`.
#
# The shared harness (pntest.[ch]) layers a minimal, one-line-per-binary
# reporter on top of GLib's GTest helpers; pass --verbose to a test for
# the per-check breakdown.

AM_CPPFLAGS = \
	-I$(top_srcdir)/lib \
	-I$(top_srcdir)/plugins/shell \
	-I$(top_srcdir)/plugins/host-monitoring \
	-I$(top_srcdir)/plugins/tasmota \
	-I$(top_srcdir)/plugins/network \
	-I$(top_srcdir)/plugins/ollama \
	-I$(top_srcdir)/plugins/sound-effects \
	-I$(top_srcdir)/plugins/image \
	$(GTK_CFLAGS) \
	$(JSON_GLIB_CFLAGS) \
	$(LIBSOUP_CFLAGS)

# Every test exercises GTK-free core logic, so they link libpipnode-core
# ONLY — core is self-contained since Phase 5 (no undefined gui symbols),
# so the gui library and -Wl,--no-as-needed are no longer needed.  The one
# exception is test-pn-color, which cross-checks PnColor against
# gdk_rgba_parse/to_string: GTK_LIBS stays on the line for it (and --as-
# needed drops it from every test that does not reference a gdk symbol).
# GTK_CFLAGS stays in AM_CPPFLAGS for that test's <gtk/gtk.h> include.  No
# display is ever opened because gtk_init() is never called.
# -lm: some tests call the math library themselves; with optimisation the
# compiler may fold those calls away, without it (-O0) they stay.
LDADD = \
	$(top_builddir)/lib/libpipnode-core.la \
	$(GTK_LIBS) \
	$(JSON_GLIB_LIBS) \
	$(LIBSOUP_LIBS) \
	-lm

check_PROGRAMS = \
	test-pn-expression \
	test-pn-format \
	test-pn-comparator \
	test-pn-clock-divider \
	test-pn-counter \
	test-pn-register \
	test-pn-ram \
	test-pn-mux \
	test-pn-comment \
	test-pn-dedup \
	test-pn-delay \
	test-pn-threshold \
	test-pn-inverter \
	test-pn-auto-switch \
	test-pn-icon \
	test-pn-throttle \
	test-pn-prom \
	test-pn-parse \
	test-pn-query \
	test-pn-edge \
	test-pn-jump \
	test-pn-success \
	test-pn-failure \
	test-pn-switch \
	test-pn-daily-timer \
	test-pn-panel-input \
	test-pn-panel-display \
	test-pn-set \
	test-pn-sheet-geometry \
	test-pn-shift-register \
	test-pn-tapped-delay \
	test-pn-text \
	test-pn-topic \
	test-pn-topic-demux \
	test-pn-round-robin \
	test-pn-value-router \
	test-pn-value-trend \
	test-pn-value \
	test-pn-filter \
	test-pn-rewrite \
	test-pn-ramp \
	test-pn-reduce \
	test-pn-expression2 \
	test-pn-stats \
	test-pn-inject \
	test-pn-knob \
	test-pn-keypad \
	test-pn-burglar-alarm \
	test-pn-calc-engine \
	test-pn-table-model \
	test-pn-auto-injector \
	test-pn-auto-random \
	test-pn-astronomical \
	test-pn-sun-path \
	test-pn-geocode \
	test-pn-help-text \
	test-pn-rtc \
	test-pn-deadline \
	test-pn-watchdog \
	test-pn-flow \
	test-pn-history \
	test-pn-debug \
	test-pn-logger \
	test-pn-path \
	test-pn-pipe-reader \
	test-pn-pipe-writer \
	test-pn-placeholder \
	test-pn-text-view \
	test-pn-rate \
	test-pn-fiat \
	test-pn-bridge-converter \
	test-pn-bridge-quote \
	test-pn-led \
	test-pn-dial \
	test-pn-graph \
	test-pn-xy-graph \
	test-pn-oscilloscope \
	test-pn-figure \
	test-pn-plot \
	test-pn-table \
	test-pn-chat \
	test-pn-analog-meter \
	test-pn-countdown \
	test-pn-numeric \
	test-pn-tz-table \
	test-pn-digital-clock \
	test-pn-analog-clock \
	test-pn-label \
	test-pn-load \
	test-pn-memory \
	test-pn-cpu \
	test-pn-temp \
	test-pn-weather \
	test-pn-tts \
	test-pn-net-io \
	test-pn-disk-io \
	test-pn-host-rates \
	test-pn-var-store \
	test-pn-expr-parser \
	test-pn-json-path \
	test-pn-jmespath \
	test-pn-subst \
	test-pn-staircase \
	test-pn-auto-trigger \
	test-pn-free-command \
	test-pn-df-command \
	test-pn-lxc-ls-command \
	test-pn-color \
	test-pn-vector \
	test-pn-message \
	test-pn-settings-schema \
	test-pn-profile-schema \
	test-pn-ssh-profile \
	test-pn-ssh-build-argv \
	test-pn-vault \
	test-pn-plugin-load \
	test-pn-plugin-reject \
	test-pn-secret-scrub \
	test-pn-wire \
	test-pn-http \
	test-pn-ws \
	test-pn-mesh-pb \
	test-pn-mesh-frame \
	test-pn-mesh-qr \
	test-pn-mesh-inuse \
	test-pn-mesh-discover \
	test-pn-mesh-node \
	test-pn-mqtt \
	test-pn-mqtt-sink \
	test-pn-mqtt-profile \
	test-pn-ethereum-profile \
	test-pn-mqtt-util \
	test-pn-mqtt-resolve \
	test-pn-tasmota-probe \
	test-pn-tasmota-concentrator \
	test-pn-tasmota-topic \
	test-pn-node-log \
	test-pn-node-error \
	test-pn-odd-input \
	test-pn-node-collate \
	test-pn-node-processing \
	test-pn-tasmota-energy-meter \
	test-pn-tasmota-power \
	test-pn-tasmota-voltage \
	test-pn-tasmota-current \
	test-pn-tasmota-apparent-power \
	test-pn-tasmota-reactive-power \
	test-pn-tasmota-power-factor \
	test-pn-tasmota-humidity \
	test-pn-tasmota-temperature \
	test-pn-tasmota-relay-command \
	test-pn-tasmota-relay-status \
	test-pn-tasmota-status-request \
	test-pn-tasmota-switch \
	test-pn-ambient \
	test-pn-remote-sensors \
	test-pn-connections \
	test-pn-ping \
	test-pn-dns \
	test-pn-ollama \
	test-pn-https-tunnel-sender \
	test-pn-https-tunnel-receiver \
	test-pn-shell-command \
	test-pn-shell-script \
	test-pn-shell-output \
	test-pn-shell-host \
	test-pn-shell-remote \
	test-pn-tmux-delta \
	test-pn-image-unsharp-mask \
	test-pn-image-rotate \
	test-pn-image-filters \
	test-pn-shell-run \
	test-pn-tmux-monitor \
	test-pn-sci-fi-sound \
	test-pn-matrix57 \
	test-pn-segment16 \
	test-pn-table-view \
	test-pn-file-viewer \
	test-pn-filedrop \
	test-pn-sound \
	test-pn-notify \
	test-pn-weather-report \
	test-pn-meshtastic

test_pn_node_log_SOURCES     = test-pn-node-log.c     pntest.c pntest.h
test_pn_node_error_SOURCES   = test-pn-node-error.c   pntest.c pntest.h
test_pn_odd_input_SOURCES    = test-pn-odd-input.c    pntest.c pntest.h
test_pn_node_collate_SOURCES = test-pn-node-collate.c pntest.c pntest.h
test_pn_node_processing_SOURCES = test-pn-node-processing.c pntest.c pntest.h
test_pn_color_SOURCES        = test-pn-color.c        pntest.c pntest.h
test_pn_vector_SOURCES       = test-pn-vector.c       pntest.c pntest.h
test_pn_message_SOURCES      = test-pn-message.c      pntest.c pntest.h
test_pn_settings_schema_SOURCES = test-pn-settings-schema.c pntest.c pntest.h
test_pn_profile_schema_SOURCES = test-pn-profile-schema.c pntest.c pntest.h
test_pn_ssh_profile_SOURCES  = test-pn-ssh-profile.c  pntest.c pntest.h
test_pn_ssh_build_argv_SOURCES = test-pn-ssh-build-argv.c pntest.c pntest.h
test_pn_vault_SOURCES        = test-pn-vault.c        pntest.c pntest.h

# Plugins for the tests of the loader, one source built once per case: three
# that load, one without an entry point, and those that the loader must
# refuse, once per reason.
# -rpath makes libtool build a loadable module; they are never installed.
check_LTLIBRARIES = \
	fixture_one.la \
	fixture_two.la \
	fixture_three.la \
	fixture_no_entry.la \
	fixture_empty_name.la \
	fixture_null_name.la \
	fixture_null_info.la \
	fixture_wrong_abi.la

FIXTURE_CPPFLAGS = $(AM_CPPFLAGS) $(GMODULE_CFLAGS)
FIXTURE_LDFLAGS  = -module -avoid-version -shared -rpath $(libdir)
FIXTURE_LIBADD   = $(top_builddir)/lib/libpipnode-core.la

fixture_one_la_SOURCES  = plugin-fixture.c
fixture_one_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureOne"' -DFIXTURE_NAME='"One"'
fixture_one_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_one_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_two_la_SOURCES  = plugin-fixture.c
fixture_two_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureTwo"' -DFIXTURE_NAME='"Two"'
fixture_two_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_two_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_three_la_SOURCES  = plugin-fixture.c
fixture_three_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureThree"' -DFIXTURE_NAME='"Three"' \
	-DFIXTURE_PLUGIN_NAME='"Pinned"'
fixture_three_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_three_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_no_entry_la_SOURCES  = plugin-fixture.c
fixture_no_entry_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureNoEntry"' -DFIXTURE_NO_ENTRY
fixture_no_entry_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_no_entry_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_empty_name_la_SOURCES  = plugin-fixture.c
fixture_empty_name_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureEmptyName"' -DFIXTURE_NAME='""'
fixture_empty_name_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_empty_name_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_null_name_la_SOURCES  = plugin-fixture.c
fixture_null_name_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureNullName"' -DFIXTURE_NAME=NULL
fixture_null_name_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_null_name_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_null_info_la_SOURCES  = plugin-fixture.c
fixture_null_info_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureNullInfo"' -DFIXTURE_NULL_INFO
fixture_null_info_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_null_info_la_LIBADD   = $(FIXTURE_LIBADD)

fixture_wrong_abi_la_SOURCES  = plugin-fixture.c
fixture_wrong_abi_la_CPPFLAGS = $(FIXTURE_CPPFLAGS) \
	-DFIXTURE_TYPE='"PnFixtureWrongAbi"' -DFIXTURE_ABI=1
fixture_wrong_abi_la_LDFLAGS  = $(FIXTURE_LDFLAGS)
fixture_wrong_abi_la_LIBADD   = $(FIXTURE_LIBADD)

test_pn_plugin_load_SOURCES  = test-pn-plugin-load.c pntest.c pntest.h
test_pn_plugin_load_CPPFLAGS = $(AM_CPPFLAGS) $(GMODULE_CFLAGS) \
	-DFIXTURE_DIR='"$(abs_builddir)/.libs"'

test_pn_plugin_reject_SOURCES  = test-pn-plugin-reject.c pntest.c pntest.h
test_pn_plugin_reject_CPPFLAGS = $(AM_CPPFLAGS) $(GMODULE_CFLAGS) \
	-DFIXTURE_DIR='"$(abs_builddir)/.libs"'

test_pn_secret_scrub_SOURCES = test-pn-secret-scrub.c pntest.c pntest.h
test_pn_wire_SOURCES         = test-pn-wire.c         pntest.c pntest.h
test_pn_http_SOURCES         = test-pn-http.c         pntest.c pntest.h \
	pncannedsoup.c pncannedsoup.h
test_pn_ws_SOURCES           = test-pn-ws.c           pntest.c pntest.h
test_pn_mesh_pb_SOURCES      = test-pn-mesh-pb.c      pntest.c pntest.h
test_pn_mesh_frame_SOURCES   = test-pn-mesh-frame.c   pntest.c pntest.h
test_pn_mesh_qr_SOURCES      = test-pn-mesh-qr.c      pntest.c pntest.h
test_pn_mesh_inuse_SOURCES   = test-pn-mesh-inuse.c   pntest.c pntest.h
test_pn_mesh_discover_SOURCES = test-pn-mesh-discover.c pntest.c pntest.h
test_pn_mesh_node_SOURCES    = test-pn-mesh-node.c    pntest.c pntest.h
test_pn_expression_SOURCES   = test-pn-expression.c   pntest.c pntest.h
test_pn_format_SOURCES       = test-pn-format.c       pntest.c pntest.h
test_pn_comparator_SOURCES   = test-pn-comparator.c   pntest.c pntest.h
test_pn_clock_divider_SOURCES = test-pn-clock-divider.c pntest.c pntest.h
test_pn_counter_SOURCES      = test-pn-counter.c      pntest.c pntest.h
test_pn_register_SOURCES     = test-pn-register.c     pntest.c pntest.h
test_pn_ram_SOURCES          = test-pn-ram.c          pntest.c pntest.h
test_pn_mux_SOURCES          = test-pn-mux.c          pntest.c pntest.h
test_pn_comment_SOURCES      = test-pn-comment.c      pntest.c pntest.h
test_pn_ramp_SOURCES         = test-pn-ramp.c         pntest.c pntest.h
test_pn_reduce_SOURCES       = test-pn-reduce.c       pntest.c pntest.h
test_pn_dedup_SOURCES        = test-pn-dedup.c        pntest.c pntest.h \
	pnmanualclock.c pnmanualclock.h
test_pn_delay_SOURCES        = test-pn-delay.c        pntest.c pntest.h
test_pn_threshold_SOURCES    = test-pn-threshold.c    pntest.c pntest.h
test_pn_inverter_SOURCES     = test-pn-inverter.c     pntest.c pntest.h
test_pn_auto_switch_SOURCES  = test-pn-auto-switch.c  pntest.c pntest.h
# Vector icons live in the gui library but need cairo only: compile them in.
test_pn_icon_SOURCES         = test-pn-icon.c         pntest.c pntest.h \
	$(top_srcdir)/lib/pn-icon.c
test_pn_throttle_SOURCES     = test-pn-throttle.c     pntest.c pntest.h \
	pnmanualclock.c pnmanualclock.h
test_pn_prom_SOURCES         = test-pn-prom.c         pntest.c pntest.h
test_pn_parse_SOURCES        = test-pn-parse.c        pntest.c pntest.h
test_pn_query_SOURCES        = test-pn-query.c        pntest.c pntest.h \
	jmespath-cases.h
test_pn_edge_SOURCES         = test-pn-edge.c         pntest.c pntest.h
test_pn_jump_SOURCES         = test-pn-jump.c         pntest.c pntest.h
test_pn_success_SOURCES      = test-pn-success.c      pntest.c pntest.h
test_pn_failure_SOURCES      = test-pn-failure.c      pntest.c pntest.h
test_pn_switch_SOURCES       = test-pn-switch.c       pntest.c pntest.h
test_pn_panel_input_SOURCES  = test-pn-panel-input.c  pntest.c pntest.h
test_pn_panel_display_SOURCES = test-pn-panel-display.c pntest.c pntest.h
test_pn_set_SOURCES          = test-pn-set.c          pntest.c pntest.h
test_pn_sheet_geometry_SOURCES = test-pn-sheet-geometry.c pntest.c pntest.h
test_pn_shift_register_SOURCES = test-pn-shift-register.c pntest.c pntest.h
test_pn_tapped_delay_SOURCES = test-pn-tapped-delay.c pntest.c pntest.h
test_pn_daily_timer_SOURCES  = test-pn-daily-timer.c  pntest.c pntest.h \
	pnmanualclock.c pnmanualclock.h
test_pn_text_SOURCES         = test-pn-text.c         pntest.c pntest.h
test_pn_topic_SOURCES        = test-pn-topic.c        pntest.c pntest.h
test_pn_topic_demux_SOURCES  = test-pn-topic-demux.c  pntest.c pntest.h
test_pn_round_robin_SOURCES  = test-pn-round-robin.c  pntest.c pntest.h
test_pn_value_router_SOURCES = test-pn-value-router.c pntest.c pntest.h
test_pn_value_trend_SOURCES  = test-pn-value-trend.c  pntest.c pntest.h
test_pn_value_SOURCES        = test-pn-value.c        pntest.c pntest.h
test_pn_filter_SOURCES       = test-pn-filter.c       pntest.c pntest.h
test_pn_rewrite_SOURCES      = test-pn-rewrite.c      pntest.c pntest.h
test_pn_expression2_SOURCES  = test-pn-expression2.c  pntest.c pntest.h
test_pn_stats_SOURCES        = test-pn-stats.c        pntest.c pntest.h \
	pnmanualclock.c pnmanualclock.h
test_pn_inject_SOURCES       = test-pn-inject.c       pntest.c pntest.h
test_pn_knob_SOURCES         = test-pn-knob.c         pntest.c pntest.h
test_pn_keypad_SOURCES       = test-pn-keypad.c       pntest.c pntest.h
test_pn_burglar_alarm_SOURCES = test-pn-burglar-alarm.c pntest.c pntest.h
test_pn_calc_engine_SOURCES  = test-pn-calc-engine.c  pntest.c pntest.h
test_pn_table_model_SOURCES  = test-pn-table-model.c  pntest.c pntest.h
test_pn_auto_injector_SOURCES = test-pn-auto-injector.c pntest.c pntest.h pntimer.h
test_pn_auto_random_SOURCES   = test-pn-auto-random.c   pntest.c pntest.h pntimer.h
test_pn_astronomical_SOURCES  = test-pn-astronomical.c  pntest.c pntest.h
test_pn_sun_path_SOURCES      = test-pn-sun-path.c      pntest.c pntest.h
test_pn_geocode_SOURCES       = test-pn-geocode.c       pntest.c pntest.h \
	pncannedsoup.c pncannedsoup.h
test_pn_help_text_SOURCES     = test-pn-help-text.c     pntest.c pntest.h
test_pn_rtc_SOURCES           = test-pn-rtc.c           pntest.c pntest.h pntimer.h
test_pn_deadline_SOURCES      = test-pn-deadline.c      pntest.c pntest.h pntimer.h
test_pn_watchdog_SOURCES      = test-pn-watchdog.c      pntest.c pntest.h pntimer.h
test_pn_flow_SOURCES          = test-pn-flow.c          pntest.c pntest.h
test_pn_history_SOURCES       = test-pn-history.c       pntest.c pntest.h
test_pn_debug_SOURCES         = test-pn-debug.c         pntest.c pntest.h
test_pn_logger_SOURCES        = test-pn-logger.c        pntest.c pntest.h
test_pn_path_SOURCES          = test-pn-path.c          pntest.c pntest.h
test_pn_pipe_reader_SOURCES   = test-pn-pipe-reader.c   pntest.c pntest.h
test_pn_pipe_writer_SOURCES   = test-pn-pipe-writer.c   pntest.c pntest.h
test_pn_placeholder_SOURCES   = test-pn-placeholder.c   pntest.c pntest.h
test_pn_text_view_SOURCES     = test-pn-text-view.c     pntest.c pntest.h
test_pn_rate_SOURCES          = test-pn-rate.c          pntest.c pntest.h \
	pncannedsoup.c pncannedsoup.h
test_pn_fiat_SOURCES          = test-pn-fiat.c          pntest.c pntest.h
test_pn_bridge_converter_SOURCES = test-pn-bridge-converter.c pntest.c pntest.h
test_pn_bridge_quote_SOURCES  = test-pn-bridge-quote.c  pntest.c pntest.h
test_pn_led_SOURCES           = test-pn-led.c           pntest.c pntest.h \
	pnmanualclock.c pnmanualclock.h
test_pn_dial_SOURCES          = test-pn-dial.c          pntest.c pntest.h \
	pnmanualclock.c pnmanualclock.h
test_pn_graph_SOURCES         = test-pn-graph.c         pntest.c pntest.h
test_pn_xy_graph_SOURCES      = test-pn-xy-graph.c      pntest.c pntest.h
test_pn_oscilloscope_SOURCES  = test-pn-oscilloscope.c  pntest.c pntest.h
test_pn_figure_SOURCES        = test-pn-figure.c        pntest.c pntest.h
test_pn_plot_SOURCES          = test-pn-plot.c          pntest.c pntest.h
test_pn_table_SOURCES         = test-pn-table.c         pntest.c pntest.h
test_pn_chat_SOURCES          = test-pn-chat.c          pntest.c pntest.h
test_pn_analog_meter_SOURCES  = test-pn-analog-meter.c  pntest.c pntest.h
test_pn_countdown_SOURCES     = test-pn-countdown.c     pntest.c pntest.h
test_pn_numeric_SOURCES       = test-pn-numeric.c       pntest.c pntest.h
test_pn_tz_table_SOURCES      = test-pn-tz-table.c      pntest.c pntest.h
test_pn_digital_clock_SOURCES = test-pn-digital-clock.c pntest.c pntest.h
test_pn_analog_clock_SOURCES  = test-pn-analog-clock.c  pntest.c pntest.h
test_pn_label_SOURCES         = test-pn-label.c         pntest.c pntest.h
# The host-monitoring nodes live in their own loadable module
# (pipnode_host_monitoring.la), not in libpipnode, so their /proc and
# /sys parsers reach the test binary by compiling the node .c directly —
# the same arrangement the shell-plugin node tests below use.
test_pn_load_SOURCES          = test-pn-load.c          pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-load.c
test_pn_memory_SOURCES        = test-pn-memory.c        pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-memory.c
test_pn_cpu_SOURCES           = test-pn-cpu.c           pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-cpu.c
test_pn_temp_SOURCES          = test-pn-temp.c          pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-temp.c
test_pn_weather_SOURCES       = test-pn-weather.c       pntest.c pntest.h \
	pncannedsoup.c pncannedsoup.h
test_pn_tts_SOURCES           = test-pn-tts.c           pntest.c pntest.h
test_pn_net_io_SOURCES        = test-pn-net-io.c        pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-net-io.c
test_pn_disk_io_SOURCES       = test-pn-disk-io.c        pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-disk-io.c
test_pn_host_rates_SOURCES    = test-pn-host-rates.c     pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-cpu.c \
	$(top_srcdir)/plugins/host-monitoring/pn-disk-io.c \
	$(top_srcdir)/plugins/host-monitoring/pn-net-io.c
test_pn_var_store_SOURCES     = test-pn-var-store.c     pntest.c pntest.h
test_pn_expr_parser_SOURCES   = test-pn-expr-parser.c   pntest.c pntest.h
test_pn_json_path_SOURCES     = test-pn-json-path.c     pntest.c pntest.h
test_pn_jmespath_SOURCES      = test-pn-jmespath.c      pntest.c pntest.h \
	jmespath-cases.h
test_pn_subst_SOURCES         = test-pn-subst.c         pntest.c pntest.h
test_pn_staircase_SOURCES     = test-pn-staircase.c     pntest.c pntest.h
test_pn_auto_trigger_SOURCES  = test-pn-auto-trigger.c  pntest.c pntest.h

# The shell-plugin nodes live in their own loadable module (pipnode_shell.la),
# not in libpipnode, so their table parsers reach the test binary by compiling
# the node .c directly.  pn-shell-host.c comes along because the node's trigger
# (linked whole, object-file granularity) references pn_shell_wrap_argv; the
# parser under test itself only needs json-glib.
test_pn_free_command_SOURCES = test-pn-free-command.c pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-free-command.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c
test_pn_df_command_SOURCES = test-pn-df-command.c pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-df-command.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c
test_pn_lxc_ls_command_SOURCES = test-pn-lxc-ls-command.c pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-lxc-ls-command.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c

test_pn_mqtt_SOURCES         = test-pn-mqtt.c         pntest.c pntest.h \
	pncannedmosquitto.c pncannedmosquitto.h
test_pn_mqtt_sink_SOURCES    = test-pn-mqtt-sink.c    pntest.c pntest.h \
	pncannedmosquitto.c pncannedmosquitto.h
test_pn_mqtt_profile_SOURCES = test-pn-mqtt-profile.c pntest.c pntest.h
test_pn_ethereum_profile_SOURCES = test-pn-ethereum-profile.c pntest.c pntest.h
test_pn_mqtt_util_SOURCES    = test-pn-mqtt-util.c    pntest.c pntest.h
test_pn_mqtt_resolve_SOURCES = test-pn-mqtt-resolve.c pntest.c pntest.h

# The tasmota-plugin nodes live in their own loadable module
# (pipnode_tasmota.la), not in libpipnode, so the probe node and its
# shared helpers reach the test binary by compiling those .c directly —
# the same arrangement the shell / host-monitoring node tests use above.
test_pn_tasmota_probe_SOURCES = test-pn-tasmota-probe.c pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-probe.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c

test_pn_tasmota_concentrator_SOURCES = test-pn-tasmota-concentrator.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-concentrator.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c

test_pn_tasmota_topic_SOURCES = test-pn-tasmota-topic.c pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-status.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c

# The tasmota energy-meter family (power / voltage / current / apparent /
# reactive / factor) subclasses PnTasmotaEnergyMeter -> PnAnalogMeter; each
# leaf compiles the energy-meter base + the topic/device helper in
# pn-tasmota-common.c.  humidity / temperature subclass PnNode directly and
# need only pn-tasmota-common.c.  Same arrangement as the probe / topic tests.
test_pn_tasmota_energy_meter_SOURCES = test-pn-tasmota-energy-meter.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-power.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-energy-meter.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_power_SOURCES = test-pn-tasmota-power.c pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-power.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-energy-meter.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_voltage_SOURCES = test-pn-tasmota-voltage.c pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-voltage.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-energy-meter.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_current_SOURCES = test-pn-tasmota-current.c pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-current.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-energy-meter.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_apparent_power_SOURCES = test-pn-tasmota-apparent-power.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-apparent-power.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-energy-meter.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_reactive_power_SOURCES = test-pn-tasmota-reactive-power.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-reactive-power.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-energy-meter.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_power_factor_SOURCES = test-pn-tasmota-power-factor.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-power-factor.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-energy-meter.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_humidity_SOURCES = test-pn-tasmota-humidity.c pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-humidity.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_temperature_SOURCES = test-pn-tasmota-temperature.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-temperature.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_relay_command_SOURCES = test-pn-tasmota-relay-command.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-relay-command.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_relay_status_SOURCES = test-pn-tasmota-relay-status.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-relay-status.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_status_request_SOURCES = test-pn-tasmota-status-request.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-status-request.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c
test_pn_tasmota_switch_SOURCES = test-pn-tasmota-switch.c pntest.c pntest.h \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-switch.c \
	$(top_srcdir)/plugins/tasmota/pn-tasmota-common.c

# host-monitoring nodes: compile the node .c directly (their parse seams
# live in the loadable module, not libpipnode-core).
test_pn_ambient_SOURCES       = test-pn-ambient.c       pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-ambient.c
test_pn_remote_sensors_SOURCES = test-pn-remote-sensors.c pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-temp.c \
	$(top_srcdir)/plugins/host-monitoring/pn-ambient.c
test_pn_connections_SOURCES   = test-pn-connections.c   pntest.c pntest.h \
	$(top_srcdir)/plugins/host-monitoring/pn-connections.c

# network-plugin nodes.  The https-tunnel pair pulls in the shared profile
# helper (pn-network-profiles.c); the receiver additionally references
# gnutls symbols, so it gets a per-test CPPFLAGS/LDADD override.
# test-pn-ping.c and test-pn-dns.c #include their node's .c to reach its
# static command builder and reply parser, and test-pn-https-tunnel-sender.c
# to reach its request builder, whose body the receiver's parser reads back.
test_pn_ping_SOURCES          = test-pn-ping.c          pntest.c pntest.h
test_pn_dns_SOURCES           = test-pn-dns.c           pntest.c pntest.h
test_pn_https_tunnel_sender_SOURCES = test-pn-https-tunnel-sender.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/network/pn-https-tunnel-receiver.c \
	$(top_srcdir)/plugins/network/pn-network-profiles.c
test_pn_https_tunnel_sender_CPPFLAGS = $(AM_CPPFLAGS) $(GNUTLS_CFLAGS)
test_pn_https_tunnel_sender_LDADD    = $(LDADD) $(GNUTLS_LIBS)
test_pn_https_tunnel_receiver_SOURCES = test-pn-https-tunnel-receiver.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/network/pn-https-tunnel-receiver.c \
	$(top_srcdir)/plugins/network/pn-network-profiles.c
test_pn_https_tunnel_receiver_CPPFLAGS = $(AM_CPPFLAGS) $(GNUTLS_CFLAGS)
test_pn_https_tunnel_receiver_LDADD    = $(LDADD) $(GNUTLS_LIBS)

# ollama node: test-pn-ollama.c #includes both halves, the logic for its
# request builder and reply parser, the gui companion for the model list
# parser.  No widget is ever created.
test_pn_ollama_SOURCES        = test-pn-ollama.c        pntest.c pntest.h

# shell-plugin nodes: compile the node .c plus pn-shell-host.c (argv wrap).
test_pn_shell_command_SOURCES = test-pn-shell-command.c pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-shell-command.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c \
	$(top_srcdir)/plugins/shell/pn-shell-output.c
test_pn_shell_script_SOURCES  = test-pn-shell-script.c  pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-shell-script.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c \
	$(top_srcdir)/plugins/shell/pn-shell-output.c
# the program runner, the one shell test that starts (short) programs.
test_pn_shell_run_SOURCES     = test-pn-shell-run.c     pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-shell-run.c
# output-shaping helper: needs a PnNode to source a message, so it pulls
# the shell-command node (+ its host helper) in alongside the helper.
test_pn_shell_output_SOURCES  = test-pn-shell-output.c  pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-shell-output.c \
	$(top_srcdir)/plugins/shell/pn-shell-command.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c
# where the six shell nodes run their commands; ssh and the commands are
# stand-ins the test writes.
test_pn_shell_host_SOURCES    = test-pn-shell-host.c    pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-df-command.c \
	$(top_srcdir)/plugins/shell/pn-free-command.c \
	$(top_srcdir)/plugins/shell/pn-lxc-ls-command.c \
	$(top_srcdir)/plugins/shell/pn-shell-command.c \
	$(top_srcdir)/plugins/shell/pn-shell-script.c \
	$(top_srcdir)/plugins/shell/pn-tmux-monitor.c \
	$(top_srcdir)/plugins/shell/pn-shell-output.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c
test_pn_shell_remote_SOURCES  = test-pn-shell-remote.c  pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-shell-command.c \
	$(top_srcdir)/plugins/shell/pn-shell-script.c \
	$(top_srcdir)/plugins/shell/pn-tmux-monitor.c \
	$(top_srcdir)/plugins/shell/pn-shell-output.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c
test_pn_tmux_delta_SOURCES    = test-pn-tmux-delta.c    pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-tmux-monitor.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c
test_pn_tmux_monitor_SOURCES  = test-pn-tmux-monitor.c  pntest.c pntest.h \
	$(top_srcdir)/plugins/shell/pn-tmux-monitor.c \
	$(top_srcdir)/plugins/shell/pn-shell-run.c \
	$(top_srcdir)/plugins/shell/pn-shell-host.c

# sound-effects: the GTK-free clip helpers (pn-sci-fi-clips.c) plus the node.
test_pn_sci_fi_sound_SOURCES  = test-pn-sci-fi-sound.c  pntest.c pntest.h \
	$(top_srcdir)/plugins/sound-effects/pn-sci-fi-sound.c \
	$(top_srcdir)/plugins/sound-effects/pn-sci-fi-clips.c

# image: the nodes live in their own loadable module (pipnode_image.la), so
# they and their shared pixel helpers are compiled in directly.
test_pn_image_unsharp_mask_SOURCES = test-pn-image-unsharp-mask.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/image/pn-image-unsharp-mask.c \
	$(top_srcdir)/plugins/image/pn-image-crop.c \
	$(top_srcdir)/plugins/image/pn-image-ops.c
test_pn_image_rotate_SOURCES = test-pn-image-rotate.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/image/pn-image-rotate.c \
	$(top_srcdir)/plugins/image/pn-image-ops.c
# All of them with the entry point of the plugin, which registers them.
test_pn_image_filters_SOURCES = test-pn-image-filters.c \
	pntest.c pntest.h \
	$(top_srcdir)/plugins/image/pn-image-add.c \
	$(top_srcdir)/plugins/image/pn-image-bilateral.c \
	$(top_srcdir)/plugins/image/pn-image-black-white.c \
	$(top_srcdir)/plugins/image/pn-image-blend.c \
	$(top_srcdir)/plugins/image/pn-image-box-blur.c \
	$(top_srcdir)/plugins/image/pn-image-brightness.c \
	$(top_srcdir)/plugins/image/pn-image-color-burn.c \
	$(top_srcdir)/plugins/image/pn-image-color-dodge.c \
	$(top_srcdir)/plugins/image/pn-image-contrast.c \
	$(top_srcdir)/plugins/image/pn-image-crop.c \
	$(top_srcdir)/plugins/image/pn-image-crosshatch.c \
	$(top_srcdir)/plugins/image/pn-image-darken.c \
	$(top_srcdir)/plugins/image/pn-image-difference.c \
	$(top_srcdir)/plugins/image/pn-image-dither.c \
	$(top_srcdir)/plugins/image/pn-image-edge-enhance.c \
	$(top_srcdir)/plugins/image/pn-image-emboss.c \
	$(top_srcdir)/plugins/image/pn-image-exclusion.c \
	$(top_srcdir)/plugins/image/pn-image-find-edges.c \
	$(top_srcdir)/plugins/image/pn-image-flip-h.c \
	$(top_srcdir)/plugins/image/pn-image-flip-v.c \
	$(top_srcdir)/plugins/image/pn-image-gamma.c \
	$(top_srcdir)/plugins/image/pn-image-gaussian-blur.c \
	$(top_srcdir)/plugins/image/pn-image-grayscale.c \
	$(top_srcdir)/plugins/image/pn-image-hard-light.c \
	$(top_srcdir)/plugins/image/pn-image-hist-equalize.c \
	$(top_srcdir)/plugins/image/pn-image-hue-rotate.c \
	$(top_srcdir)/plugins/image/pn-image-invert.c \
	$(top_srcdir)/plugins/image/pn-image-laplacian.c \
	$(top_srcdir)/plugins/image/pn-image-levels.c \
	$(top_srcdir)/plugins/image/pn-image-lighten.c \
	$(top_srcdir)/plugins/image/pn-image-median.c \
	$(top_srcdir)/plugins/image/pn-image-motion-blur.c \
	$(top_srcdir)/plugins/image/pn-image-multiply.c \
	$(top_srcdir)/plugins/image/pn-image-noise.c \
	$(top_srcdir)/plugins/image/pn-image-oil-paint.c \
	$(top_srcdir)/plugins/image/pn-image-ops.c \
	$(top_srcdir)/plugins/image/pn-image-overlay.c \
	$(top_srcdir)/plugins/image/pn-image-pixelate.c \
	$(top_srcdir)/plugins/image/pn-image-plugin.c \
	$(top_srcdir)/plugins/image/pn-image-posterize.c \
	$(top_srcdir)/plugins/image/pn-image-prewitt.c \
	$(top_srcdir)/plugins/image/pn-image-resize.c \
	$(top_srcdir)/plugins/image/pn-image-rotate-180.c \
	$(top_srcdir)/plugins/image/pn-image-rotate-270.c \
	$(top_srcdir)/plugins/image/pn-image-rotate-90.c \
	$(top_srcdir)/plugins/image/pn-image-rotate.c \
	$(top_srcdir)/plugins/image/pn-image-saturation.c \
	$(top_srcdir)/plugins/image/pn-image-screen.c \
	$(top_srcdir)/plugins/image/pn-image-sepia.c \
	$(top_srcdir)/plugins/image/pn-image-sharpen.c \
	$(top_srcdir)/plugins/image/pn-image-sobel.c \
	$(top_srcdir)/plugins/image/pn-image-soft-light.c \
	$(top_srcdir)/plugins/image/pn-image-solarize.c \
	$(top_srcdir)/plugins/image/pn-image-threshold.c \
	$(top_srcdir)/plugins/image/pn-image-unsharp-mask.c \
	$(top_srcdir)/plugins/image/pn-image-vibrance.c \
	$(top_srcdir)/plugins/image/pn-image-vignette.c

# core display / sink / source nodes (in libpipnode-core; no extra .c).
test_pn_matrix57_SOURCES      = test-pn-matrix57.c      pntest.c pntest.h
test_pn_segment16_SOURCES     = test-pn-segment16.c     pntest.c pntest.h
test_pn_table_view_SOURCES    = test-pn-table-view.c    pntest.c pntest.h
test_pn_file_viewer_SOURCES   = test-pn-file-viewer.c   pntest.c pntest.h
test_pn_filedrop_SOURCES      = test-pn-filedrop.c      pntest.c pntest.h
test_pn_sound_SOURCES         = test-pn-sound.c         pntest.c pntest.h
test_pn_notify_SOURCES        = test-pn-notify.c        pntest.c pntest.h
test_pn_weather_report_SOURCES = test-pn-weather-report.c pntest.c pntest.h
test_pn_meshtastic_SOURCES    = test-pn-meshtastic.c    pntest.c pntest.h

TESTS = $(check_PROGRAMS)
