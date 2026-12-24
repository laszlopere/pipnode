#!/usr/bin/env python3
"""Functional test: a node in its error state tells what is wrong.

  1. EDITOR: the "error-text" property of a node is readable over D-Bus,
     is listed read-only, follows the state of the node, and is neither
     saved nor marks the document as changed.
  2. RUNNER: ``pipnode-run`` prints the errors of the loaded worksheet on
     standard error with the name of the node, each once, leaves disabled
     nodes out, and keeps standard output clean.

Exits 0 on success, non-zero on the first failure.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile

import pnisolate  # noqa: F401  (before gi: sets the environment)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))

from pndbus import PipnodeEditor  # noqa: E402

PIPNODE_RUN = os.environ.get(
        "PIPNODE_RUN", os.path.join(ROOT, "src", "pipnode-run"))

NO_FILE = "No log file is set."


def fail(msg: str) -> None:
    print(f"FAIL: {msg}")
    sys.exit(1)


def check_editor(ed: PipnodeEditor) -> None:
    ed.new_document()
    uuid = ed.add_node("PnLogger", 100, 100)

    text = ed.get_node_property(uuid, "error-text")
    if text != NO_FILE:
        fail(f"a Logger without a file says {text!r}")
    if NO_FILE in ed.get_document_json():
        fail("the error text is in the saved document")

    rows = [p for p in ed.list_node_properties(uuid)
            if p["name"] == "error-text"]
    if len(rows) != 1 or rows[0]["writable"]:
        fail(f"error-text is listed as {rows!r}")

    ed.set_node_property(uuid, "file-path", "/tmp/never-written.log")
    if ed.get_node_property(uuid, "error-text") != "" or \
       ed.get_node_property(uuid, "has-error") != "false":
        fail("the error is still there after a file was set")
    print("editor: error-text follows the state of the node")


def node(name: str, **extra) -> dict:
    return {"type": "PnLogger", "name": name,
            "position": {"x": 100.0, "y": 100.0}, "properties": {}, **extra}


def run(document: dict, seconds: int) -> subprocess.CompletedProcess:
    with tempfile.TemporaryDirectory(prefix="pipnode-error-") as tmp:
        path = os.path.join(tmp, "sheet.json")
        with open(path, "w", encoding="utf-8") as fh:
            json.dump(document, fh)
        return subprocess.run([PIPNODE_RUN, f"--timeout={seconds}", path],
                              capture_output=True, text=True, timeout=30)


def check_runner() -> None:
    got = run({"format": "pipnode", "version": 1,
               "nodes": [node("Broken"), node("Off", disabled=True),
                         node("Fine",
                              properties={"file-path": "/tmp/never.log"})],
               "connections": []}, 2)
    if got.returncode != 0:
        fail(f"pipnode-run exited {got.returncode}: {got.stderr}")
    lines = [l for l in got.stderr.splitlines() if NO_FILE in l]
    if lines != [f"pipnode-run: Broken: {NO_FILE}"]:
        fail(f"pipnode-run printed {lines!r}")
    if got.stdout != "":
        fail(f"pipnode-run wrote {got.stdout!r} on standard output")
    print("runner: the error is printed once, with the name of the node")


def check_loop() -> None:
    def fmt(name: str) -> dict:
        return {**node(name), "type": "PnFormat"}

    got = run({"format": "pipnode", "version": 1,
               "nodes": [{**node("Tick"), "type": "PnAutoInjector",
                          "properties": {"period": 1.0}},
                         fmt("Round"), fmt("About")],
               "connections": [{"source": "Tick", "target": "Round"},
                               {"source": "Round", "target": "About"},
                               {"source": "About", "target": "Round"}]}, 4)
    if got.returncode != 0:
        fail(f"pipnode-run exited {got.returncode}: {got.stderr}")
    lines = [l for l in got.stderr.splitlines() if "loop" in l]
    if len(lines) != 1 or \
       not lines[0].startswith("pipnode-run: Round: Message loop:"):
        fail(f"a loop of wires printed {got.stderr!r}")
    print("loop: told once, on a node of the loop")


def main() -> None:
    os.environ.setdefault("NO_AT_BRIDGE", "1")
    check_runner()
    check_loop()
    with PipnodeEditor.launch() as ed:
        check_editor(ed)
    print("PASS: a node in its error state tells what is wrong.")


if __name__ == "__main__":
    main()
