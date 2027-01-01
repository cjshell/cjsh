#!/usr/bin/env python3

# test_zsh_prompts.py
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

"""Check Zsh prompt expansion and interactive rendering."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "core"))
from test_agent_mode_interactive import COMMAND_OUTPUT_END, PROMPT_INPUT_START, Session

CONFIG = r"""setopt promptsubst
label=box
choice() { print -r -- "called:$?" >> "$HOME/log";print -n -- tag; }
PROMPT='L[$label]$(choice):%(?.OK.ERR-%?)> '
RPROMPT='R-$label:%?'
PROMPT2='CONT-%? '
"""
COMMANDS = ["source ./config", "false", "true", "print 'abc", "def'", "exit"]
EXPECTED = "called:0\ncalled:1\ncalled:0\ncalled:0\n"
COLORS = [
    ("%Bbold%b", "\x1b[1mbold\x1b[0m\n"),
    ("%B%F{green}green%f%b", "\x1b[1m\x1b[32mgreen\x1b[39m\x1b[0m\n"),
    ("%F{red}%Bbold%b%f", "\x1b[31m\x1b[1m\x1b[31mbold\x1b[0m\x1b[31m\x1b[39m\n"),
    ("%F{120}b%f", "\x1b[38;5;120mb\x1b[39m\n"),
    ("%K{blue}bg%k", "\x1b[44mbg\x1b[49m\n"),
    ("%Uunder%u %Srev%s", "\x1b[4munder\x1b[24m \x1b[7mrev\x1b[27m\n"),
]


def exercise(binary, home):
    env = {"HOME": str(home), "PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "xterm-256color"}
    (home / "config").write_text(CONFIG)
    log = home / "log"
    shells = [[binary, "--no-config", "--dialect=zsh"]]
    checks = 0
    if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
        shells.append([reference, "-f"])
        # The test environment selects the reference shell.
        result = subprocess.run([reference, "-f", "-i"], input="\n".join(COMMANDS) + "\n",
                                env={**env, "TERM": "dumb"}, cwd=home, text=True, capture_output=True,
                                timeout=12, check=True)
        if log.read_text() != EXPECTED or not all(
            text in result.stderr for text in ("L[box]tag:OK>", "L[box]tag:ERR-1>", "CONT-0")
        ):
            raise AssertionError(f"Zsh prompts differ\n{result.stderr!r}\n{log.read_text()}")
        log.unlink()
        checks += 1

    for args in shells:
        for pattern, expected in COLORS:
            # The test supplies each prompt string as an argument.
            result = subprocess.run([*args, "-c", 'print -P -- "$1"', "prompt", pattern],
                                    cwd=home, env=env, capture_output=True, text=True, timeout=10)
            if (result.returncode, result.stdout, result.stderr) != (0, expected, ""):
                raise AssertionError(f"{args[0]} wrote {result.stdout!r} {result.stderr!r} for {pattern}")
            checks += 1

    privileged = "yes" if os.geteuid() == 0 else "no"
    group = "yes" if os.getegid() == 0 else "no"
    for pattern, expected in (
        ("%(0!.yes.no):%(0#.yes.no):%(0g.yes.no)", f"{privileged}:{privileged}:{group}"),
        ("%(1j.busy.idle):%(0e.active.inactive)", "idle:active"),
        ("abcd%(4l.long.short)", "abcdlong"),
        ("%N:%x:%i:%I:%L", "prompt:prompt:1:1:4"),
        ("%U%S%Bbold%b%s%u", "\x1b[4m\x1b[7m\x1b[1mbold\x1b[0m\x1b[4m\x1b[7m\x1b[27m\x1b[24m"),
        ("%F{#zz0}bad", "\x1b[39mbad"),
        ("%8<..<short%<<", "short"),
        ("prefix%5<unfinished", "prefix"),
        ("prefix%(", "prefix"),
        ("%(?.<" * 128 + ".no)" * 128, "<" * 127),
    ):
        result = subprocess.run([*shells[0], "-c", 'SHLVL=4; print -P -- "$1"', "prompt", pattern],
                                cwd=home, env=env, capture_output=True, text=True, timeout=10)
        if (result.returncode, result.stdout, result.stderr) != (0, expected + "\n", ""):
            raise AssertionError(f"Prompt {pattern[:50]} gave {result.stdout!r} {result.stderr!r}")
        checks += 1

    result = subprocess.run([*shells[0], "-c", "print -P '%w|%W|%T|%*'"],
                            cwd=home, env=env, capture_output=True, text=True, timeout=10, check=True)
    if not re.fullmatch(r"[A-Z][a-z]{2} [ 0-3]\d\|\d\d/\d\d/\d\d\|\d\d:\d\d\|\d\d:\d\d:\d\d\n",
                        result.stdout):
        raise AssertionError(f"Unexpected date or time in the prompt {result.stdout!r}")
    checks += 1

    with patch.dict(os.environ, env, clear=True):
        session = Session(binary, str(home), cwd=str(home), prompt_vars=True,
                          shell_args=("--dialect=zsh",))
    try:
        session.wait_for(PROMPT_INPUT_START, timeout=10)
        for command, status in zip(COMMANDS[:3], (0, 1, 0)):
            start = len(session.output)
            session.run_command(command.encode())
            end = session.output.index(COMMAND_OUTPUT_END, start)
            session.wait_for_normalized(b"L[box]tag:ERR-1>" if status else b"L[box]tag:OK>", start=end)
            session.wait_for_normalized(f"R-box:{status}".encode(), start=end)
            checks += 2
        start = len(session.output)
        session.enter_text(COMMANDS[3].encode())
        session.wait_for_normalized(b"CONT-0", start=start)
        session.enter_text(COMMANDS[4].encode())
        session.wait_for_next_prompt(start)
        if log.read_text() != EXPECTED:
            raise AssertionError(f"Prompt commands ran in this order\n{log.read_text()}")
        checks += 2
        start = len(session.output)
        session.run_command(b"unsetopt promptsubst; PS1='literal-$label:%?> '; RPS1='SIDE-%?'")
        end = session.output.index(COMMAND_OUTPUT_END, start)
        session.wait_for_normalized(b"literal-$label:0>", start=end)
        session.wait_for_normalized(b"SIDE-0", start=end)
        checks += 2
        start = len(session.output)
        session.enter_text(COMMANDS[-1].encode())
        session.wait_for(b"exit", start=start)
        if session.process.wait(timeout=8) != 0:
            raise AssertionError("The shell did not exit successfully.")
    finally:
        session.close()
    print(f"CJSH_TEST_COUNTS passed={checks} failed=0 skipped=0")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cjsh-prompts-") as tmp:
        exercise(str(Path(sys.argv[1]).resolve()), Path(tmp).resolve())
