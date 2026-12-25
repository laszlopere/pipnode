# Contributing to Pipnode

Thanks for your interest in improving Pipnode! This document covers how to
build, how to propose changes, and the licensing terms your contributions are
made under.

## Licensing of contributions — please read first

Pipnode is **open core**. The core (the `src/` application and the `lib/` host
library) is GPLv3 *with the Pipnode Plugin Exception* (see `LICENSE`,
`COPYING`, and `LICENSE.PLUGIN-EXCEPTION`). The project also ships some
**proprietary, sponsor-only plugins**, and may offer commercial builds.

To keep that model possible, **every contributor must sign the Contributor
License Agreement in [`CLA.md`](CLA.md) before their first contribution can be
merged.** The CLA lets you keep the copyright to your work while granting the
project maintainer the rights needed to (re)license it — including in
proprietary builds. We expect to automate signature collection with the
CLA-Assistant GitHub app; until then, indicate your agreement in your first
pull request as described in `CLA.md`.

> You do **not** need a CLA to write your own plugin — the Plugin Exception
> already lets plugins use any license. The CLA only applies to changes to the
> Pipnode core in this repository.

## Building from source

Pipnode uses the GNU autotools. From a clean checkout:

```sh
autoreconf -fi
./configure
make
```

Runtime/build dependencies (GTK 3, GLib/GModule, GtkSourceView 4, JSON-GLib,
libsoup 3, GnuTLS, PLplot, libmosquitto; WebKit2GTK optional) are listed in
`configure.ac`. See `INSTALL` for notes on optional voice/TTS data.

## Running the tests

The unit tests are C programs in `tests/unit/`. They need no display and no
network. A test may write files, but only temporary ones, and should remove them:

```sh
./run-unit-tests.sh        # builds what is needed first; -v lists every check
```

The script runs them a second time with a decimal comma, if one of the locales
on your machine has it (German or French, for example). To run one test that
way, name the locale: `PIPNODE_TEST_LC_NUMERIC=de_DE.UTF-8 ./test-pn-knob`. Text
that is saved or sent has a decimal point in every locale; text shown to the
user follows the locale, and a test compares it with `pn_test_localized ()`.

The tests in `tests/loopback/` run the network nodes against real servers: what
happens when a connection is refused, breaks, comes back, or ends in the middle
of a handshake. They need no display, and nothing leaves your machine, because
each test starts its own server on a free port of 127.0.0.1:

```sh
make -C tests/loopback -j2 check      # after make
```

The MQTT test uses the `mosquitto` broker with its dynamic security plugin (both
in the `mosquitto` package on Debian and Ubuntu), and is skipped without it. A
test belongs here only when canned replies in a unit test cannot show the same.

The GUI tests in `tests/` start the editor and talk to it over D-Bus. They need
a display; to keep their windows off your own, run them under Xvfb, after a
full `make`:

```sh
xvfb-run -a -s '-screen 0 1920x1080x24' \
    dbus-run-session -- make -C tests SUBDIRS= check
```

They need the Python bindings of GTK 3 and AT-SPI as well (`python3-gi`,
`gir1.2-gtk-3.0`, `gir1.2-atspi-2.0` and `at-spi2-core` on Debian and Ubuntu).

They use temporary XDG directories and the plugins of the source tree only, so
your settings, credentials and installed plugins stay out of them. A new test in
Python gets this from `import pnisolate`, placed before `import gi`; one in C
calls `pn_isolate ()` first in `main ()`.

Two configure options are meant for the tests. Use them in a separate clone, so
that your normal build stays as it is:

- `--enable-sanitizers` builds with AddressSanitizer and
  UndefinedBehaviorSanitizer; `--enable-sanitizers=LIST` takes others. Memory
  leaks fail a test too; set `ASAN_OPTIONS=detect_leaks=0` to see the other
  faults only.
- `--enable-coverage` records which lines the tests run. After the tests,
  `lcov --capture --directory . --output-file coverage.info` collects the
  result and `genhtml coverage.info --output-directory coverage` makes web
  pages of it.

GitHub runs the unit tests, the loopback tests and the GUI tests, and the first
two with the sanitizers as well, for every pull request (`.github/workflows/tests.yml`).

## Writing plugins vs. changing the core

- **New node types or other plugin functionality** should usually be a
  *plugin*, not a core change. Read [`PLUGINS`](PLUGINS) — it documents the
  plugin ABI, the loader, and how to build and install a plugin. Plugins can
  live outside this repository and under any license.
- **Core changes** (anything in `src/` or `lib/`) require the CLA and should
  come with a clear rationale.

## Pull request checklist

- [ ] I have read and agreed to [`CLA.md`](CLA.md).
- [ ] `autoreconf -fi && ./configure && make` builds cleanly.
- [ ] The tests pass, and new behaviour has a test where one is possible.
- [ ] New source files carry the standard license header (see any existing
      file for the exact block).
- [ ] Code matches the style of the surrounding code.
- [ ] User-visible or ABI changes are documented (and `PN_PLUGIN_ABI_VERSION`
      is bumped if the plugin contract changed — see `PLUGINS`).

## Reporting bugs

Open a GitHub issue with steps to reproduce, your platform, and the relevant
worksheet (`.json`) if applicable.
