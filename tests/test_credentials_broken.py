#!/usr/bin/env python3
"""Functional test: a damaged credentials file is kept, and the user is told.

An editor is started with a credentials file that is cut off in the middle.
It has to say so in a bar of the window and leave the file alone.  Opening a
worksheet of the old kind, with a password in it, then stores a new profile;
the damaged file must be kept under another name, which the bar and the
credentials manager tell.  pipnode-run reports the file on stderr.

Run directly:

    python3 tests/test_credentials_broken.py
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile

import pnisolate  # noqa: F401  (before gi: sets the environment)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from pndbus import PipnodeEditor  # noqa: E402
from test_credentials_migration import (  # noqa: E402
    PIPNODE_RUN, build_flow_json)
from test_recovery import check, showing, walk, wait_until  # noqa: E402

DAMAGED = '{\n  "profiles": {\n    "home": { "type": "mqtt-broker", "na'


def read(path: str) -> str:
    with open(path, encoding="utf-8") as f:
        return f.read()


def label(ed, text: str):
    return showing(ed._proc.pid, "label", lambda n: text in n)


def press_menu_item(ed, name: str) -> None:
    """Menu items are not showing while their menu is closed."""
    window = showing(ed._proc.pid, "frame", lambda n: True)
    check(window is not None, "no editor window")
    for node in walk(window):
        if node.get_role_name() == "menu item" and \
                (node.get_name() or "").startswith(name):
            node.do_action(0)
            return
    check(False, f"no menu item '{name}'")


def check_run(sheet: str, path: str) -> None:
    proc = subprocess.run([PIPNODE_RUN, "--timeout", "2", sheet],
                          capture_output=True, text=True, timeout=15)
    check(proc.returncode == 0, f"pipnode-run failed:\n{proc.stderr}")
    check("could not be loaded" in proc.stderr,
          f"pipnode-run did not report the file:\n{proc.stderr}")
    check(read(path + ".broken") == DAMAGED, "pipnode-run lost the file")


def main() -> None:
    os.environ["GTK_MODULES"] = "gail:atk-bridge"

    with tempfile.TemporaryDirectory(prefix="pn-broken-cred-") as tmp:
        sheet = os.path.join(tmp, "sheet.json")
        with open(sheet, "w", encoding="utf-8") as f:
            json.dump(build_flow_json(), f)

        for name in ("editor.json", "run.json"):
            with open(os.path.join(tmp, name), "w", encoding="utf-8") as f:
                f.write(DAMAGED)

        path = os.path.join(tmp, "editor.json")
        kept = path + ".broken"
        os.environ["PIPNODE_CREDENTIALS_FILE"] = path
        with PipnodeEditor.launch() as ed:
            wait_until(lambda: label(ed, "could not be loaded"),
                       "the window does not tell of the damaged file")
            check(read(path) == DAMAGED, "the file was changed by loading it")
            check(not os.path.exists(kept), "the file was moved too early")

            ed.open(sheet)
            wait_until(lambda: label(ed, f"was kept as {kept}"),
                       "the window does not tell where the file is")
            check(read(kept) == DAMAGED, "the damaged file was not kept")
            check(len(json.loads(read(path))["profiles"]) == 1,
                  "the new profile was not saved")

            press_menu_item(ed, "Credentials")
            dialog = wait_until(
                lambda: showing(ed._proc.pid, "frame",
                                lambda n: n == "Credentials")
                or showing(ed._proc.pid, "dialog",
                           lambda n: n == "Credentials"),
                "the credentials manager did not open")
            check(any(f"was kept as {kept}" in (n.get_name() or "")
                      for n in walk(dialog)),
                  "the credentials manager does not tell of the file")

        path = os.path.join(tmp, "run.json")
        os.environ["PIPNODE_CREDENTIALS_FILE"] = path
        check_run(sheet, path)

    print("PASS: a damaged credentials file is reported and kept.")


if __name__ == "__main__":
    main()
