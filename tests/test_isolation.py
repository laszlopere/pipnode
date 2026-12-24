#!/usr/bin/env python3
"""The functional tests run apart from the user's own pipnode.

  1. Every test in Python imports pnisolate, before gi.
  2. The XDG directories in the environment are temporary ones.
  3. With PIPNODE_PLUGIN_PATH_ONLY set, as pnisolate does, a plugin in the
     per-user directory is not loaded, and one on PIPNODE_PLUGIN_PATH is.

Run directly:
    ./tests/test_isolation.py
"""

from __future__ import annotations

import glob
import json
import os
import re
import shutil
import subprocess
import sys

import pnisolate

HERE        = os.path.dirname(os.path.abspath(__file__))
ROOT        = os.path.dirname(HERE)
PIPNODE_RUN = os.environ.get("PIPNODE_RUN",
                             os.path.join(ROOT, "src", "pipnode-run"))
ECHO_DIR    = os.environ.get("PIPNODE_PLUGIN_DIR",
                             os.path.join(HERE, "plugins", "echo", ".libs"))


def fail(msg: str) -> None:
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def check_imports() -> None:
    names = glob.glob(os.path.join(glob.escape(HERE), "test_*.py"))
    if not names:
        fail(f"no tests in {HERE}")
    for name in names:
        with open(name, encoding="utf-8") as f:
            text = f.read()
        ours = re.search(r"^import pnisolate\b", text, re.M)
        if ours is None:
            fail(f"{os.path.basename(name)} does not import pnisolate")
        others = re.search(r"^(import gi\b|from (gi|pndbus)\b)", text, re.M)
        if others is not None and others.start() < ours.start():
            fail(f"{os.path.basename(name)} imports pnisolate too late")


def check_directories() -> None:
    for name in ("CONFIG", "DATA", "CACHE", "STATE"):
        path = os.environ[f"XDG_{name}_HOME"]
        if os.path.dirname(path) != pnisolate.directory:
            fail(f"XDG_{name}_HOME is {path}")


def echo_is_known(plugin_path: str) -> bool:
    """Whether pipnode-run knows the node type of the echo plugin."""
    sheet = os.path.join(pnisolate.directory, "sheet.json")
    with open(sheet, "w", encoding="utf-8") as f:
        json.dump({"format": "pipnode", "version": 1, "connections": [],
                   "nodes": [{"type": "PnEcho", "name": "Echo",
                              "position": {"x": 100, "y": 100},
                              "properties": {}}]}, f)
    env = dict(os.environ, PIPNODE_PLUGIN_PATH=plugin_path)
    proc = subprocess.run([PIPNODE_RUN, "--timeout", "1", sheet], env=env,
                          capture_output=True, text=True, timeout=15)
    return 'unknown node type "PnEcho"' not in proc.stdout + proc.stderr


def check_plugins() -> None:
    user_dir = os.path.join(os.environ["XDG_DATA_HOME"], "pipnode", "plugins")
    os.makedirs(user_dir)
    plugin = os.path.join(ECHO_DIR, "pn_echo.so")
    if not os.path.isfile(plugin):
        fail(f"no {plugin}; build the tests first")
    shutil.copy(plugin, user_dir)

    if not echo_is_known(ECHO_DIR):
        fail("a plugin on PIPNODE_PLUGIN_PATH was not loaded")
    if echo_is_known(os.environ["PIPNODE_PLUGIN_PATH"]):
        fail("a plugin of the per-user directory was loaded")


check_imports()
check_directories()
check_plugins()
print("PASS: the functional tests run apart from the user's own pipnode")
