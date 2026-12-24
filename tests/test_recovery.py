#!/usr/bin/env python3
"""Functional test: unsaved work survives a killed editor.

An editor with unsaved changes is killed outright; the next one has to
offer them in the bar under the toolbar, and must leave the user's own
file alone until it is told to save.  The buttons of the bar are pressed
through AT-SPI, without the mouse, so the user's pointer is left alone.

Run directly:

    python3 tests/test_recovery.py

Set $PIPNODE to override the path to the binary; defaults to the in-tree
build at ``src/pipnode-editor``.
"""

from __future__ import annotations

import json
import os
import sys
import tempfile
import time
import warnings

import pnisolate  # noqa: F401  (before gi: sets the environment)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import gi  # noqa: E402

gi.require_version("Atspi", "2.0")
from gi.repository import Atspi  # noqa: E402

from pndbus import PipnodeEditor  # noqa: E402

# The replacement of get_action_name() is missing in older AT-SPI.
warnings.filterwarnings("ignore", category=DeprecationWarning)


def check(ok: bool, msg: str) -> None:
    if not ok:
        print(f"FAIL: {msg}", file=sys.stderr)
        sys.exit(1)


def wait_until(pred, msg: str, timeout: float = 15.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = pred()
        if result:
            return result
        time.sleep(0.1)
    check(False, msg)


def walk(node):
    yield node
    for i in range(node.get_child_count()):
        child = node.get_child_at_index(i)
        if child is not None:
            yield from walk(child)


def showing(pid: int, role: str, want):
    """The visible widget of @role whose name satisfies @want, or None."""
    desktop = Atspi.get_desktop(0)
    for i in range(desktop.get_child_count()):
        try:
            app = desktop.get_child_at_index(i)
            if app is None or app.get_process_id() != pid:
                continue
            for node in walk(app):
                if node.get_role_name() == role and \
                        want(node.get_name() or "") and \
                        node.get_state_set().contains(Atspi.StateType.SHOWING):
                    return node
        except Exception:           # something that is just going away
            continue
    return None


def offer(ed, text: str):
    return showing(ed._proc.pid, "label", lambda n: text in n)


def press(ed, name: str) -> None:
    """Press a button of the bar; GTK leaves the closing one nameless."""
    bar = showing(ed._proc.pid, "info bar", lambda n: True)
    check(bar is not None, "the bar is not in the accessibility tree")
    for node in walk(bar):
        if node.get_role_name() == "push button" and node.get_name() == name:
            node.do_action(0)
            return
    check(False, f"no '{name}' button")


def kill(ed) -> None:
    ed._proc.kill()
    ed._proc.wait()


def copies(directory: str) -> list[str]:
    if not os.path.isdir(directory):
        return []
    return [f for f in os.listdir(directory) if f.endswith(".json")]


def nodes_in(directory: str) -> int:
    names = copies(directory)
    if len(names) != 1:
        return -1
    with open(os.path.join(directory, names[0])) as f:
        return len(json.load(f)["nodes"])


def main() -> None:
    os.environ["GTK_MODULES"] = "gail:atk-bridge"

    with tempfile.TemporaryDirectory(prefix="pn-recovery-test-") as tmp:
        recovery = os.path.join(tmp, "recovery")
        sheet = os.path.join(tmp, "sheet.json")
        os.environ["PIPNODE_RECOVERY_DIR"] = recovery

        with PipnodeEditor.launch() as ed:
            ed.add_node("PnInverter", 100, 100)
            ed.save_as(sheet)
            check(not copies(recovery), "a copy of a saved document")
            with open(sheet, "rb") as f:
                saved = f.read()

            ed.add_node("PnInverter", 300, 100)
            wait_until(lambda: nodes_in(recovery) == 2, "no copy written")

            # Later edits, which change no modified flag, get there too.
            ed.add_node("PnInverter", 500, 100)
            wait_until(lambda: nodes_in(recovery) == 3, "copy not refreshed")

            # A second editor leaves the work of a live one alone.
            with PipnodeEditor.launch() as other:
                time.sleep(1)
                check(offer(other, "Unsaved changes") is None,
                      "the work of a running editor is offered")
            kill(ed)

        # Closing the bar decides nothing: the next start offers it again.
        with PipnodeEditor.launch() as ed:
            wait_until(lambda: offer(ed, sheet), "nothing offered")
            check(ed.node_count() == 0, "restored without being asked")
            press(ed, "")
            wait_until(lambda: offer(ed, sheet) is None, "bar still there")
            check(len(copies(recovery)) == 1, "closing the bar lost the copy")

            # Meanwhile the closed offer is free for another editor.
            with PipnodeEditor.launch() as other:
                wait_until(lambda: offer(other, sheet), "not offered again")

        with PipnodeEditor.launch() as ed:
            wait_until(lambda: offer(ed, sheet), "not offered a third time")
            press(ed, "Restore")
            wait_until(lambda: ed.node_count() == 3, "nodes not restored")
            check(offer(ed, sheet) is None, "bar still there after Restore")
            check(ed.is_modified(), "the restored document counts as saved")
            check(ed.current_path() == sheet, "path not restored")
            with open(sheet, "rb") as f:
                check(f.read() == saved, "the user's file was written")
            check(nodes_in(recovery) == 3, "copy gone before the save")

            ed.save()
            check(not os.listdir(recovery), "copy left after the save")
            with open(sheet) as f:
                check(len(json.load(f)["nodes"]) == 3, "save lost nodes")

            # A document without a file, for the last part.
            ed.new_document()
            ed.add_node("PnInverter", 100, 100)
            wait_until(lambda: nodes_in(recovery) == 1, "no second copy")
            kill(ed)

        with PipnodeEditor.launch() as ed:
            wait_until(lambda: offer(ed, "never saved"), "nothing offered")
            press(ed, "Discard")
            wait_until(lambda: not os.listdir(recovery), "not discarded")
            check(ed.node_count() == 0, "Discard restored the document")

    print("PASS: unsaved work survives a killed editor")


if __name__ == "__main__":
    main()
