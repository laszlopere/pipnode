#!/usr/bin/env python3
"""Functional test: activating a node in the palette adds it to the sheet.

A double click or Enter on a palette row makes the tree view "activate"
the row.  The same is done here through the row's AT-SPI action, without
the mouse or the keyboard, so the user's pointer and focus are left
alone.  Where the node lands is covered by test-pn-palette-add; this test
is about the window passing the choice on to the right sheet.

Run directly:

    python3 tests/test_palette_activate.py

Set $PIPNODE to override the path to the binary; defaults to the in-tree
build at ``src/pipnode-editor``.
"""

from __future__ import annotations

import os
import sys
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

# What the palette row and the class name of the node both say.
LABEL = "Inverter"


def fail(msg: str) -> None:
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def walk(node):
    yield node
    for i in range(node.get_child_count()):
        child = node.get_child_at_index(i)
        if child is not None:
            yield from walk(child)


def find_app(pid: int, timeout: float = 15.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        desktop = Atspi.get_desktop(0)
        for i in range(desktop.get_child_count()):
            app = desktop.get_child_at_index(i)
            try:
                if app is not None and app.get_process_id() == pid \
                        and app.get_child_count() > 0:
                    return app
            except Exception:       # an application that is just leaving
                continue
        time.sleep(0.1)
    fail("the editor did not show up in the accessibility tree")


def activate(cell) -> bool:
    for i in range(cell.get_n_actions()):
        if Atspi.Action.get_action_name(cell, i) == "activate":
            return cell.do_action(i)
    return False


def showing_cell(app):
    """The palette row on the sheet tab that is in front."""
    for node in walk(app):
        if node.get_name() == LABEL and node.get_role_name() == "table cell" \
                and node.get_state_set().contains(Atspi.StateType.SHOWING):
            return node
    # The row may be scrolled out of sight; there is one palette per tab.
    for node in walk(app):
        if node.get_role_name() == "page tab" and \
                node.get_state_set().contains(Atspi.StateType.SELECTED):
            for cell in walk(node):
                if cell.get_name() == LABEL and \
                        cell.get_role_name() == "table cell":
                    return cell
    return None


def main() -> None:
    os.environ["GTK_MODULES"] = "gail:atk-bridge"

    with PipnodeEditor.launch() as ed:
        ed.new_document()
        ed.pump(0.5)
        app = find_app(ed._proc.pid)

        cell = showing_cell(app)
        if cell is None:
            fail(f"no '{LABEL}' row in the palette")

        for want in (1, 2):
            if not activate(cell):
                fail("the palette row cannot be activated")
            ed.pump(0.5)
            if ed.node_count() != want:
                fail(f"{ed.node_count()} nodes after activation {want}")

        nodes = ed.list_nodes()
        if any(n["class_name"] != LABEL for n in nodes):
            fail(f"wrong type of node: {nodes!r}")

        a, b = (ed.get_node_geometry(n["uuid"]) for n in nodes)
        if a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and \
                a[1] < b[1] + b[3] and b[1] < a[1] + a[3]:
            fail(f"the two nodes overlap: {a} {b}")

    print("PASS: activating a palette row adds the node")


if __name__ == "__main__":
    main()
