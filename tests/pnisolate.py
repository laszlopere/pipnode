"""Keeps a functional test away from whoever runs it.

Importing this module points the environment, which every program the test
starts inherits, at

  * XDG directories of its own, empty and removed when the test ends, so
    that neither the preferences and credentials of the user nor what an
    earlier test left behind can change the result, and the test changes
    nothing of theirs; and

  * the plugins of the source tree, and no others.  A test that needs one
    plugin only sets PIPNODE_PLUGIN_PATH again for the program it starts.

Import it before ``gi``: GLib remembers the XDG directories it sees first.

HOME stays as it is, because the X authority file is usually there, and so
does XDG_RUNTIME_DIR, where the sockets of the session are.
"""

from __future__ import annotations

import atexit
import glob
import os
import shutil
import tempfile

# "make check" names the build tree, which need not be the source tree.
_BUILD_DIR = os.environ.get(
    "PIPNODE_BUILD_DIR",
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

#: The directory that holds the XDG directories of this test.
directory = tempfile.mkdtemp(prefix="pipnode-test-home-")
atexit.register(shutil.rmtree, directory, ignore_errors=True)

for _name in ("config", "data", "cache", "state"):
    _path = os.path.join(directory, _name)
    os.mkdir(_path, 0o700)
    os.environ[f"XDG_{_name.upper()}_HOME"] = _path

# These would lead past the directories above.
for _name in list(os.environ):
    if _name in ("PIPNODE_CREDENTIALS_FILE", "PIPNODE_RECOVERY_DIR",
                 "PIPNODE_HELP_PATH", "PIPNODE_EXAMPLES_PATH") \
            or _name.startswith("PIPNODE_PROFILE_"):
        del os.environ[_name]

os.environ["PIPNODE_PLUGIN_PATH"] = os.pathsep.join(
    sorted(glob.glob(os.path.join(glob.escape(_BUILD_DIR),
                                  "plugins", "*", ".libs"))))
os.environ["PIPNODE_PLUGIN_PATH_ONLY"] = "1"
