#!/usr/bin/env python3

# test_prompt_path.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2026 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.


import os
from pathlib import Path
import socket
import sys
import tempfile
import time
from unittest.mock import patch

from test_idle_hook_interactive import IdleHookSession


def check_prompt(binary: str, injector: str, root: Path, options: list[str]) -> None:
    drive = root / "drive"
    local = root / "local"
    drive.mkdir()
    local.mkdir()
    mounts = root / "mounts"
    mount_path = str(drive).replace(" ", r"\040")
    mounts.write_text(f"fixture {mount_path} 9p rw 0 0\n")
    for directory, name in [(local, "qtool"), (drive, "qtool"), (drive, "qremote")]:
        tool = directory / name
        tool.write_text(f"#!/bin/sh\necho selected-{directory.name}\n")
        tool.chmod(0o755)

    parent, child = socket.socketpair()
    with parent, child:
        parent.settimeout(5)
        child.set_inheritable(True)
        env = {
            "PATH": f"{drive}:{local}:/usr/bin:/bin",
            "LD_PRELOAD": injector,
            "CJSH_TEST_CONTROL": str(child.fileno()),
            "CJSH_TEST_MOUNT": str(drive),
            "CJSH_TEST_MOUNTS": str(mounts),
            "PS1": "ready> ",
        }
        with patch.dict(os.environ, env):
            session = IdleHookSession(binary, str(root), editor_args=["--no-history", *options],
                                      terminal_size=(24, 160))
        try:
            session.wait_for_prompt(0)
            for attempt in range(2):
                (local / f"change{attempt}").touch()
                start = len(session.output)
                session.write(b"q")
                session.wait_for_normalized(b"ready> q", start)
                if attempt == 0:
                    if parent.recv(1) != b"?":
                        raise AssertionError("The shell did not scan the simulated drive.")
                    start = len(session.output)
                    session.write(b"\x03")
                    session.wait_for_prompt(start)

            # The editor only knows the local match. Execution must respect PATH order.
            start = len(session.output)
            session.write(b"tool\r")
            session.wait_for(b"selected-drive", start)
            session.wait_for_prompt(start, command_completed=True)
            parent.sendall(b"!")
            parent.close()
            # Check that the next redraw can use the result without Tab.
            deadline = time.monotonic() + 5
            start = len(session.output)
            session.write(b"qremote")
            while b"/drive/qremote" not in session.output[start:]:
                if time.monotonic() >= deadline:
                    raise AssertionError("The status line did not show the remote command.")
                session.wait_for_normalized(b"ready> qremote", start)
                if b"/drive/qremote" not in session.output[start:]:
                    start = len(session.output)
                    session.write(b"\x7fe")
            if "--no-completions" not in options:
                (drive / "qremote").rename(drive / "qremote_new")
                start = len(session.output)
                session.write(b"\t")
                session.wait_for_normalized(b"ready> qremote_new", start)
        finally:
            session.close()


if __name__ == "__main__":
    if os.environ.get("CJSH_TEST_SKIP_PRELOAD_INJECTION") == "1":
        print("CJSH_TEST_COUNTS passed=0 failed=0 skipped=2")
        sys.exit(0)
    for args in ([], ["--no-completions"]):
        with tempfile.TemporaryDirectory(prefix="cjsh-prompt-") as temp:
            check_prompt(sys.argv[1], sys.argv[2], Path(temp), args)
    print("CJSH_TEST_COUNTS passed=2 failed=0 skipped=0")
