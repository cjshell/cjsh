#!/usr/bin/env python3

# test_zsh_plugins.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2027 Caden Finley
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

"""Exercise generated Zsh plugins through a real terminal."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import termios
import time
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "core"))
from plugin_support import plugin_environment
from pty_support import normalize_terminal_output
from test_agent_mode_interactive import PROMPT_INPUT_START, Session


INIT = {
    "atuin": "atuin init zsh",
    "starship": "starship init zsh",
    "zoxide": "zoxide init zsh",
    "fzf": "fzf --zsh",
    "oh-my-posh": "oh-my-posh init zsh",
    "direnv": "direnv hook zsh",
}
MARKERS = {"starship": b"STAR_MARK", "oh-my-posh": b"POSH_MARK"}
SETUP = r"""
print -r -- "init:$?" >>"$HOME/trace"
step=0
test_ready() { (( ++step )); print -r -- "READY-$step." }
precmd_functions+=(test_ready)
"""


INSPECT = r"""
inspect_line() {
  print -r -- "line:$BUFFER:$CURSOR:$KEYMAP" >>"$HOME/trace"
  BUFFER=:
  zle accept-line
}
zle -N inspect_line
bindkey '^X^T' inspect_line
"""


def exercise(binary, name, home, reference=False, real_picker=False):
    env = plugin_environment(home, name, binary, real_picker=real_picker)
    setup = "bindkey -e\n"
    if name == "zoxide":
        setup += "autoload -Uz compinit\ncompinit -D\n"
    setup += 'eval "$(' + INIT[name] + ')"\n' + SETUP
    (home / "config").write_text(setup + (INSPECT if real_picker else ""))
    with patch.dict(os.environ, env, clear=True):
        session = Session(binary, str(home), cwd=str(home), prompt_vars=True,
                          controlling_terminal=True, shell_args=("--dialect=zsh",),
                          reference_args=("-f", "-i") if reference else None)
    trace = home / "trace"
    expected = ["init:0"]
    ready = b"\x1b[?2004h" if reference else PROMPT_INPUT_START
    count = 0

    def submit(keys, *, reply=False, pick=None, cancel=None):
        nonlocal count
        start = len(session.output)
        if isinstance(keys, str):
            session.enter_text(keys.encode())
        else:
            session.write(keys)
        if pick:
            session.wait_for_normalized(pick, start=start, timeout=12)
            selected = len(session.output)
            session.write(cancel or b"\r")
            if name == "fzf" or (name == "atuin" and cancel):
                session.wait_for(b"\x1b[?1049l", start=selected, timeout=12)
                # The picker can leave its alternate screen before the shell regains the PTY.
                deadline = time.monotonic() + 12
                while (os.tcgetpgrp(session.master_fd) != session.process.pid or
                       termios.tcgetattr(session.master_fd)[3] & (termios.ECHO | termios.ICANON)):
                    if time.monotonic() >= deadline:
                        raise AssertionError("The shell did not restore the foreground editor.")
                    session.pump()
                session.write(b"\x18\x14" if cancel else b' >>"$HOME/trace"\r')
        if reply:
            session.wait_for(b"\x1b[5n", start=start, timeout=12)
            session.write(b"\x1b[0n")
        count += 1
        marker = f"READY-{count}.".encode()
        session.wait_for(marker, start=start, timeout=15)
        prompt = session.output.index(marker, start)
        session.wait_for(ready, start=prompt, timeout=12)
        if name in MARKERS and MARKERS[name] not in session.output[prompt:]:
            raise AssertionError(f"The {name} prompt lacks its marker.")

    def cancellations(keys, pick, line=None):
        submit('command stty -g >"$HOME/before"')
        original = (home / "before").read_bytes()
        for key in (b"\x1b", b"\x03"):
            foreground = os.getpgid(session.process.pid)
            state = termios.tcgetattr(session.master_fd)
            if os.tcgetpgrp(session.master_fd) != foreground or state[3] & (termios.ECHO | termios.ICANON):
                raise AssertionError("The shell needs a foreground editor in raw mode.")
            submit(keys, pick=pick, cancel=key)
            if os.tcgetpgrp(session.master_fd) != foreground or termios.tcgetattr(session.master_fd) != state:
                raise AssertionError(f"The editor lost its terminal after {key!r}.")
            if line is not None:
                expected.append(f"line:{line}:{len(line)}:main")
            submit('command stty -g >"$HOME/after"')
            if not original or (home / "after").read_bytes() != original:
                raise AssertionError(f"The terminal settings changed after {key!r}.")
            submit('[[ $PWD == "$HOME" ]] && print -r -- restored >>"$HOME/trace"')
            expected.append("restored")

    try:
        session.wait_for(ready, timeout=12)
        submit("source ./config")
        submit("false")
        status = {"starship": "$STARSHIP_CMD_STATUS", "oh-my-posh": "$_omp_status"}.get(name, "")
        submit('print -r -- "status:$?:' + status + '" >>"$HOME/trace"')
        expected.append("status:1:" + ("1" if status else ""))
        if real_picker and name == "atuin":
            submit('print -r -- ATUIN_SELECTION >>"$HOME/trace"')
            submit(":")
            expected.append("ATUIN_SELECTION")
            cancellations(b"SELECTION\x12", b"ATUIN_SELECTION", "SELECTION")
            submit(b"SELECTION\x12", pick=b"ATUIN_SELECTION")
            expected.append("ATUIN_SELECTION")
        elif real_picker and name == "fzf":
            cancellations(b"unchanged \x14", b"chosen file", "unchanged ")
            submit(b"print -r -- \x14", pick=b"chosen file")
            expected.append("chosen file")
        elif real_picker and name == "zoxide":
            submit('zoxide add -- "$HOME/chosen dir"')
            cancellations("zi chosen", b"chosen dir")
            submit("zi chosen", pick=b"chosen dir")
            submit('print -r -- "$PWD" >>"$HOME/trace"')
            expected.append(str(home / "chosen dir"))
        elif name == "atuin":
            submit('[[ -n $ATUIN_SESSION && -n $ATUIN_HISTORY_ID ]] && echo recorded >>"$HOME/trace"')
            submit(b"needle\x12")
            if (home / "query").read_text() != "needle":
                raise AssertionError("Ctrl+R did not pass the current line to the picker.")
            submit(b"other\x1b[A")
            if (home / "query").read_text() != "other":
                raise AssertionError("The Up key did not pass the current line to the picker.")
            expected += ["recorded", "SELECTED", "SELECTED"]
        elif name == "direnv":
            submit('print -r -- "precmd:$PLUGIN_VALUE" >>"$HOME/trace"')
            submit('export DIRENV_DIFF=$TEST_DIFF DIRENV_DIR="-$HOME/previous" '
                   'DIRENV_FILE="$HOME/previous/.envrc" DIRENV_WATCHES=$TEST_WATCHES PLUGIN_VALUE=current; '
                   'cd "chosen dir"; print -r -- "chpwd:$PLUGIN_VALUE" >>"$HOME/trace"')
            expected += ["precmd:earlier", "chpwd:earlier"]
        elif name == "fzf":
            submit(b'print -r -- \x14>>"$HOME/trace"\r')
            submit('echo FROM_HISTORY >>"$HOME/trace"')
            submit(b"\x12\r")
            submit(b"\x1bc")
            submit('print -r -- "dir:$PWD" >>"$HOME/trace"')
            expected += ["chosen file", "FROM_HISTORY", "FROM_HISTORY", f"dir:{home}/chosen dir"]
        elif name == "zoxide":
            submit("zi choice")
            submit('print -r -- "picker:$PWD" >>"$HOME/trace"')
            submit("cd ..")
            submit(b"z choice \t", reply=True)
            submit('print -r -- "completion:$PWD" >>"$HOME/trace"')
            submit("cd ..")
            submit('zoxide query -- chosen >>"$HOME/trace"')
            selected = str(home / "chosen dir")
            expected += [f"picker:{selected}", f"completion:{selected}", selected]
        session.write(b"exit 0\r")
        # Drain the terminal while the shell restores terminal settings on exit.
        deadline = time.monotonic() + 12
        while session.process.poll() is None and time.monotonic() < deadline:
            session.pump()
        if session.process.wait(timeout=1) != 0:
            raise AssertionError("The plugin session exited with an error.")
        recorded = trace.read_text().splitlines()
        if recorded != expected:
            raise AssertionError(f"Expected {expected!r}, received {recorded!r}.")
    except (OSError, AssertionError, subprocess.TimeoutExpired) as error:
        text = normalize_terminal_output(bytes(session.output))
        log = trace.read_text() if trace.exists() else ""
        raise AssertionError(f"{name} failed in {binary} at step {count}\n"
                             f"{str(error)[:175]}\n{log}\n{text[-900:]!r}") from None
    finally:
        session.close()
    return count + len(expected)


def main(binary, test):
    name, _, mode = test.partition(".")
    real_picker = mode == "picker"
    if real_picker and name == "zoxide" and not shutil.which("fzf"):
        print("Skip this test because zoxide needs fzf for interactive selection.")
        return 77
    if not shutil.which(name):
        print(f"Skip this test because {name} is unavailable.")
        return 77
    checks = 0
    if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
        with tempfile.TemporaryDirectory(prefix="cjsh-plugin-ref-") as tmp:
            checks += exercise(reference, name, Path(tmp).resolve(), True, real_picker)
    with tempfile.TemporaryDirectory(prefix="cjsh-plugin-") as tmp:
        checks += exercise(binary, name, Path(tmp).resolve(), real_picker=real_picker)
    print(f"CJSH_TEST_COUNTS passed={checks} failed=0 skipped=0")
    return 0


if __name__ == "__main__":
    sys.exit(main(str(Path(sys.argv[1]).resolve()), sys.argv[2]))
