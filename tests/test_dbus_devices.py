#!/usr/bin/env python3
"""Functional test: the org.pipas.pipnode.Devices interface.

The interface is the Devices menu and the device dialogs for programs.
Tested here is every method of it, on the two made-up device kinds of the
plugin in tests/plugins/testdevice:

  "testdevice"  scans when it opens; each scan answers a little later and
                finds other devices: busy (in use), one and two, then busy,
                two and three, then busy and three, then none.  After
                that busy, two and three are back, and two and three go
                away one by one.
  "testplain"   has no list of devices, no scan and no details.

Also that DevicesChanged tells of each change, with the id of the provider,
and that a method that needs an open dialog fails without one.

Run directly:

    python3 tests/test_dbus_devices.py

Set $PIPNODE to override the path to the binary; defaults to the in-tree
build at ``src/pipnode-editor``.
"""

from __future__ import annotations

import os
import sys
import time

import pnisolate  # noqa: F401  (before gi: sets the environment)

from gi.repository import Gio, GLib  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from pndbus import (DEVICES_IFACE, PipnodeEditor,  # noqa: E402
                    PipnodeError)


ROOT       = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLUGIN_DIR = os.path.join(os.environ.get("PIPNODE_BUILD_DIR", ROOT),
                          "tests", "plugins", "testdevice", ".libs")

BUSY  = ("busy",  "Device busy",  "port 0", "In use")
ONE   = ("one",   "Device one",   "port 1", "")
TWO   = ("two",   "Device two",   "",       "")
THREE = ("three", "Device three", "port 3", "")


def fail(msg: str) -> None:
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def expect(what: str, got, want) -> None:
    if got != want:
        fail(f"{what}: got {got!r}, want {want!r}")


def expect_not_open(ed: PipnodeEditor, provider: str) -> None:
    """Every method that needs an open dialog fails for @provider."""
    for fn, args in ((ed.list_devices,      (provider,)),
                     (ed.get_device_status, (provider,)),
                     (ed.selected_device,   (provider,)),
                     (ed.select_device,     (provider, "one")),
                     (ed.scan_devices,      (provider,)),
                     (ed.get_device_detail, (provider, "one"))):
        try:
            fn(*args)
        except PipnodeError as e:
            expect(f"{fn.__name__}{args!r}: error", e.short, "Failed")
            if provider not in e.remote_message:
                fail(f"{fn.__name__}{args!r}: the error does not name the "
                     f"provider: {e.remote_message!r}")
        else:
            fail(f"{fn.__name__}{args!r} worked without an open dialog")


def expect_changed(ed: PipnodeEditor, what: str, provider: str) -> None:
    """DevicesChanged came since the last call, for @provider only."""
    ed.pump(0.3)
    ids = {a[0] for n, a in ed.events if n == "DevicesChanged"}
    expect(f"DevicesChanged after {what}", ids, {provider})
    ed.clear_events()


def wait_for_scan(ed: PipnodeEditor, number: int) -> None:
    """Follow the scan by its signals, as DBUS-API.md advises."""
    want     = f"Scan {number} done"
    deadline = time.monotonic() + 10.0
    while ed.get_device_status("testdevice") != want:
        ed.clear_events()
        while not ed.seen("DevicesChanged"):
            if time.monotonic() > deadline:
                fail(f"no {want!r}; the status is "
                     f"{ed.get_device_status('testdevice')!r}")
            # The status may have changed just before clear_events().
            if ed.get_device_status("testdevice") == want:
                break
            ed.pump(0.05)
    expect_changed(ed, want, "testdevice")


def check_providers(ed: PipnodeEditor) -> None:
    rows = ed.list_device_providers()
    for want in (("testdevice", "Test Device", "network-wireless"),
                 ("testplain", "Plain Test Device", "")):
        if want not in rows:
            fail(f"ListProviders lacks {want!r}: {rows!r}")
    ids = [r[0] for r in rows]
    if not ids.index("meshtastic") < ids.index("testdevice") \
            < ids.index("testplain"):
        fail(f"the providers are not in the order of registration: {ids!r}")


def check_closed(ed: PipnodeEditor) -> None:
    for provider in ("testdevice", "testplain", "nonsense"):
        expect_not_open(ed, provider)
        expect(f"Close({provider!r}) without a dialog",
               ed.close_device_dialog(provider), False)
    expect("Present of an unknown provider",
           ed.present_device_dialog("nonsense"), False)
    ed.pump(0.3)
    expect("signals so far", ed.seen("DevicesChanged"), False)


def check_scan_and_select(ed: PipnodeEditor) -> None:
    expect("Present", ed.present_device_dialog("testdevice"), True)
    wait_for_scan(ed, 1)
    expect("devices", ed.list_devices("testdevice"), [BUSY, ONE, TWO])

    # The first that can be used, not the busy one.
    expect("selected first", ed.selected_device("testdevice"), "one")

    expect("SelectDevice", ed.select_device("testdevice", "two"), True)
    expect("selected", ed.selected_device("testdevice"), "two")
    expect_changed(ed, "SelectDevice", "testdevice")
    for bad in ("busy", "nonsense", ""):
        expect(f"SelectDevice({bad!r})",
               ed.select_device("testdevice", bad), False)
        expect(f"selected after {bad!r}",
               ed.selected_device("testdevice"), "two")

    # A second Present raises the dialog, with all that is in it.
    expect("Present again", ed.present_device_dialog("testdevice"), True)
    expect("status after that", ed.get_device_status("testdevice"),
           "Scan 1 done")
    expect("selected after that", ed.selected_device("testdevice"), "two")
    ed.pump(0.3)
    ed.clear_events()

    # What is selected stays so while it is there ...
    expect("Scan", ed.scan_devices("testdevice"), True)
    wait_for_scan(ed, 2)
    expect("devices, 2nd scan", ed.list_devices("testdevice"),
           [BUSY, TWO, THREE])
    expect("selected, 2nd scan", ed.selected_device("testdevice"), "two")

    # ... and then another one is.
    expect("Scan", ed.scan_devices("testdevice"), True)
    wait_for_scan(ed, 3)
    expect("devices, 3rd scan", ed.list_devices("testdevice"), [BUSY, THREE])
    expect("selected, 3rd scan", ed.selected_device("testdevice"), "three")


def check_vanished(ed: PipnodeEditor) -> None:
    """A device that is gone from the list is not selected any more."""
    # The scan finds nothing, so there is no other one to select.
    expect("Scan", ed.scan_devices("testdevice"), True)
    wait_for_scan(ed, 4)
    expect("devices, 4th scan", ed.list_devices("testdevice"), [])
    expect("selected, 4th scan", ed.selected_device("testdevice"), "")
    expect("SelectDevice of a vanished device",
           ed.select_device("testdevice", "three"), False)
    expect("selected after that", ed.selected_device("testdevice"), "")

    # When it comes back, it is selected again.
    expect("Scan", ed.scan_devices("testdevice"), True)
    wait_for_scan(ed, 5)
    expect("devices, 5th scan", ed.list_devices("testdevice"),
           [BUSY, TWO, THREE])
    expect("selected, 5th scan", ed.selected_device("testdevice"), "three")

    # Another device goes away on its own: the selection stays.
    expect("Scan", ed.scan_devices("testdevice"), True)
    wait_for_scan(ed, 6)
    expect("devices without two", ed.list_devices("testdevice"),
           [BUSY, THREE])
    expect("selected without two", ed.selected_device("testdevice"), "three")

    # The selected one does.
    expect("Scan", ed.scan_devices("testdevice"), True)
    wait_for_scan(ed, 7)
    expect("devices without three", ed.list_devices("testdevice"), [BUSY])
    expect("selected without three", ed.selected_device("testdevice"), "")
    expect("SelectDevice of a removed device",
           ed.select_device("testdevice", "three"), False)
    expect("selected after that", ed.selected_device("testdevice"), "")

    # The next scan selects the first that can be used instead.
    expect("Scan", ed.scan_devices("testdevice"), True)
    wait_for_scan(ed, 8)
    expect("devices, 8th scan", ed.list_devices("testdevice"), [BUSY, ONE])
    expect("selected, 8th scan", ed.selected_device("testdevice"), "one")


def check_detail(ed: PipnodeEditor) -> None:
    expect("detail", ed.get_device_detail("testdevice", "one"),
           '{"id": "one", "note": "tűzhely"}')
    expect("detail of an unknown device",
           ed.get_device_detail("testdevice", "nonsense"), "")


def check_plain(ed: PipnodeEditor) -> None:
    """A dialog with nothing in it, next to the other one."""
    expect("Present", ed.present_device_dialog("testplain"), True)
    expect_changed(ed, "Present", "testplain")
    expect("devices", ed.list_devices("testplain"), [])
    expect("status", ed.get_device_status("testplain"), "")
    expect("selected", ed.selected_device("testplain"), "")
    expect("SelectDevice", ed.select_device("testplain", "one"), False)
    expect("Scan", ed.scan_devices("testplain"), True)
    expect("detail", ed.get_device_detail("testplain", "one"), "")

    expect("Close", ed.close_device_dialog("testplain"), True)
    expect_changed(ed, "Close", "testplain")
    expect_not_open(ed, "testplain")
    expect("the other dialog", ed.selected_device("testdevice"), "one")


def check_close(ed: PipnodeEditor) -> None:
    def expect_closed(times: str) -> None:
        expect("runs of the close callback",
               ed.get_device_detail("testdevice", "n-closed"), times)

    expect_closed("0")
    expect("Close", ed.close_device_dialog("testdevice"), True)
    expect_changed(ed, "Close", "testdevice")
    expect("Close again", ed.close_device_dialog("testdevice"), False)
    expect_not_open(ed, "testdevice")

    # Opened anew it starts from the beginning, and it can be closed in the
    # middle of a scan.
    expect("Present", ed.present_device_dialog("testdevice"), True)
    wait_for_scan(ed, 1)
    expect_closed("1")
    expect("selected first", ed.selected_device("testdevice"), "one")
    ed.scan_devices("testdevice")
    expect("status", ed.get_device_status("testdevice"), "Scanning")
    expect("Close", ed.close_device_dialog("testdevice"), True)
    ed.pump(0.5)
    expect_not_open(ed, "testdevice")

    expect("Present", ed.present_device_dialog("testdevice"), True)
    wait_for_scan(ed, 1)
    expect_closed("2")
    expect("Close", ed.close_device_dialog("testdevice"), True)


def check_close_at_once(ed: PipnodeEditor) -> None:
    """Closed before its first scan has begun, a dialog scans no more."""
    replies = []

    def on_reply(bus, result, method):
        try:
            replies.append((method, bus.call_finish(result).unpack()[0]))
        except GLib.Error as e:
            replies.append((method, e.message))

    # Sent without waiting, so that the editor has the Close at hand when it
    # is done with the Present.  Many, as it may still get to scan between.
    want = [("Present", True), ("Close", True)] * 20
    for method, _ in want:
        ed._bus.call(ed.bus_name, ed.object_path, DEVICES_IFACE, method,
                     GLib.Variant("(s)", ("testdevice",)), None,
                     Gio.DBusCallFlags.NONE, 5000, None, on_reply, method)
    deadline = time.monotonic() + 10.0
    while len(replies) < len(want) and time.monotonic() < deadline:
        ed.pump(0.05)
    expect("replies to Present and Close sent at once", replies, want)

    # The editor is alive, and a dialog left open scans as ever.
    ed.pump(0.3)
    expect("editor exit code", ed._proc.poll(), None)
    expect_not_open(ed, "testdevice")
    expect("Present", ed.present_device_dialog("testdevice"), True)
    wait_for_scan(ed, 1)
    expect("Close", ed.close_device_dialog("testdevice"), True)


def run_test() -> None:
    if not os.path.isdir(PLUGIN_DIR):
        fail(f"plugin directory does not exist: {PLUGIN_DIR}\n"
             f"(build it with make first)")
    os.environ["PIPNODE_PLUGIN_PATH"] = PLUGIN_DIR
    # Freed memory is overwritten, so that using it does not go unnoticed.
    os.environ["G_SLICE"]         = "always-malloc"
    os.environ["MALLOC_PERTURB_"] = "85"

    with PipnodeEditor.launch() as ed:
        ed.subscribe()
        check_providers(ed)
        check_closed(ed)
        check_scan_and_select(ed)
        check_vanished(ed)
        check_detail(ed)
        check_plain(ed)
        check_close(ed)
        check_close_at_once(ed)

    print("PASS: all methods of the Devices interface work on a made-up "
          "provider, and DevicesChanged follows its dialog.")


if __name__ == "__main__":
    run_test()
