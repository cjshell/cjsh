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


def wait_for_remote(session: IdleHookSession) -> None:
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


def check_menu(session: IdleHookSession, parent: socket.socket, drive: Path) -> None:
    wait_for_remote(session)
    start = len(session.output)
    session.write(b"\x03")
    session.wait_for_prompt(start)
    session.run_command(b"cjshopt completion-learning off; cjshopt completion-auto-menu on")
    start = len(session.output)
    session.write(b"z")
    if parent.recv(1) != b"?":
        raise AssertionError("The automatic menu did not check the remote executable.")
    session.wait_for_normalized(b"ready> z", start)
    start = len(session.output)
    session.write(b"z")
    session.wait_for_normalized(b"ready> zz", start)
    session.wait_for_normalized(b"zzlocal", start)
    if b"zzremote" in session.output[start:]:
        raise AssertionError("The menu offered a command before the permission check finished.")
    # The next prompt must accept input while the first check still waits.
    start = len(session.output)
    session.write(b"\x03")
    session.wait_for_prompt(start)
    start = len(session.output)
    session.write(b"zz")
    session.wait_for_normalized(b"ready> zz", start)
    session.wait_for_normalized(b"zzlocal", start)
    parent.sendall(b"!")
    if parent.recv(1) != b"?":
        raise AssertionError("The new prompt reused the previous permission check.")
    parent.sendall(b"!")
    parent.close()

    # A later edit must include checked commands and omit nonexecutable files.
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        start = len(session.output)
        session.write(b"\x7fz")
        session.wait_for_normalized(b"ready> zz", start)
        if b"zzremote" in session.output[start:]:
            if b"zzplain" in session.output[start:]:
                raise AssertionError("The automatic menu offered a nonexecutable file.")
            break
    else:
        raise AssertionError("The automatic menu did not show the remote executable.")

    # Permission changes alone do not change a directory timestamp.
    (drive / "zzremote").chmod(0o644)
    (drive / "zzplain").chmod(0o755)
    start = len(session.output)
    session.write(b"\t")
    session.wait_for_normalized(b"zzplain", start)
    session.wait_for_normalized(b"zzlocal", start)
    if b"zzremote" in session.output[start:]:
        raise AssertionError("Tab still offered a command without execute permission.")


def check_prompt(
    binary: str, injector: str, root: Path, options: list[str], *, menu: bool = False
) -> None:
    drive = root / "drive"
    local = root / "local"
    drive.mkdir()
    local.mkdir()
    mounts = root / "mounts"
    mount_path = str(drive).replace(" ", r"\040")
    mounts.write_text(f"fixture {mount_path} 9p rw 0 0\n")
    tools = [(local, "qtool"), (drive, "qtool"), (drive, "qremote")]
    if menu:
        tools.extend([(local, "zzlocal"), (drive, "zzremote")])
        (drive / "zzplain").touch()
    for directory, name in tools:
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
        if menu:
            env["CJSH_TEST_FILE"] = str(drive / "zzremote")
        with patch.dict(os.environ, env):
            session = IdleHookSession(binary, str(root), editor_args=["--no-history", *options],
                                      terminal_size=(24, 160))
        try:
            session.wait_for_prompt(0)
            if menu:
                check_menu(session, parent, drive)
                return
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
            wait_for_remote(session)
            if "--no-completions" not in options:
                (drive / "qremote").rename(drive / "qremote_new")
                start = len(session.output)
                session.write(b"\t")
                session.wait_for_normalized(b"ready> qremote_new", start)
        finally:
            session.close()


if __name__ == "__main__":
    if os.environ.get("CJSH_TEST_SKIP_PRELOAD_INJECTION") == "1":
        print("CJSH_TEST_COUNTS passed=0 failed=0 skipped=3")
        sys.exit(0)
    for args in ([], ["--no-completions"]):
        with tempfile.TemporaryDirectory(prefix="cjsh-prompt-") as temp:
            check_prompt(sys.argv[1], sys.argv[2], Path(temp), args)
    with tempfile.TemporaryDirectory(prefix="cjsh-menu-") as temp:
        check_prompt(sys.argv[1], sys.argv[2], Path(temp), [], menu=True)
    print("CJSH_TEST_COUNTS passed=3 failed=0 skipped=0")
