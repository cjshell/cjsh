#!/usr/bin/env python3

# test_zsh_traps.py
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

"""Check Zsh trap functions in an interactive shell."""

import os
from pathlib import Path
import signal
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "core"))
from test_agent_mode_interactive import PROMPT_INPUT_START, Session


SETUP = """log() { print -r -- "$*" >> "$HOME/events"; }
TRAPDEBUG() { :; }
TRAPINT() { log int; return 7; }
TRAPUSR1() { log usr1; return 5; }
TRAPUSR2() { log usr2; }
"""
# The functions TRAPINT and TRAPUSR1 stop only the commands that run when the signal arrives.
EXPECTED = """int
7
after int 1
after int 2
usr1
after usr1 1
after usr1 2
usr1
5
usr1
always 5
5
usr2
after usr2 0
zerr
6
next line
hook
loop 1
loop 2
loop 0
hook
function
after function
true 0
widget
usr1
loop 1
loop 2
usr1
loop 3
true 0
completion
usr1
loop 4
true 0
hook
usr1
loop 5
after error 1
after error 2
loop status 0
case ran
"""


def wait_for_event(session, home, text):
    deadline = time.monotonic() + 8
    while not (home / "events").read_text().endswith(text):
        if time.monotonic() > deadline:
            raise AssertionError(f"The shell did not log {text!r}.")
        session.pump()


def main(binary):
    with tempfile.TemporaryDirectory() as tmp:
        home = Path(tmp).resolve()
        (home / "setup").write_text(SETUP)
        session = Session(binary, str(home), cwd=str(home), shell_args=("--no-config", "--dialect=zsh"))
        try:
            session.wait_for(PROMPT_INPUT_START, timeout=10)
            session.run_command(b"source ./setup")
            start = len(session.output)
            session.write(b"\x03")
            session.wait_for_next_prompt(start)
            session.run_command(b"log $?")
            session.run_command(b"log after int 1; log after int 2")
            # The shell waits at the prompt for this signal.
            os.kill(session.process.pid, signal.SIGUSR1)
            session.run_command(b"log after usr1 1; log after usr1 2")
            session.run_command(b"kill -USR1 $$; log no")
            session.run_command(b"log $?")
            session.run_command(b"{ kill -USR1 $$; log no } always { log always $? }; log no")
            session.run_command(b"log $?")
            session.run_command(b"kill -USR2 $$; log after usr2 $?")
            session.run_command(b"TRAPZERR() { log zerr; return 6; }")
            session.run_command(b"false; log no")
            session.run_command(b"log $?")
            session.run_command(b"unfunction TRAPZERR; log next line")
            # An interrupt in a hook, a widget, or a nested trap ends there.
            session.run_command(b"unfunction TRAPDEBUG; TRAPZERR() { return 6; }; precmd() { log hook; false; log no; }")
            session.run_command(b"for i in 1 2; do log loop $i; done; log loop $?")
            session.run_command(b"unfunction precmd; f() { log function; }; f; log after function")
            session.run_command(b"true; log true $?")
            session.run_command(b"unfunction TRAPZERR; w() { log widget; kill -USR1 $$; log no; }")
            session.run_command(b"zle -N w; bindkey '^T' w")
            session.write(b"\x14")
            wait_for_event(session, home, "widget\nusr1\n")
            session.run_command(b"for i in 1 2; do log loop $i; done")
            session.run_command(b"TRAPUSR2() { kill -USR1 $$; }")
            os.kill(session.process.pid, signal.SIGUSR2)
            session.run_command(b"for i in 3; do log loop $i; done")
            session.run_command(b"true; log true $?")
            session.run_command(b"c() { log completion; kill -USR1 $$; log no; }")
            session.run_command(b"zle -C c .complete-word c; bindkey '^T' c")
            session.write(b"\x14")
            wait_for_event(session, home, "completion\nusr1\n")
            session.run_command(b"for i in 4; do log loop $i; done")
            session.run_command(b"true; log true $?")
            # An eval in a hook does not end the interrupt before the hook ends.
            session.run_command(b"precmd() { log hook; eval 'kill -USR1 $$; log no'; log no; }")
            session.run_command(b"unfunction precmd; for i in 5; do log loop $i; done")
            # A failing precmd must not stop the next line before it starts.
            # Keep the trip to the stack guard short on instrumented builds.
            session.run_command(b"ulimit -S -s 2048; recurse() { recurse; }")
            start = len(session.output)
            session.run_command(b"precmd() { recurse; }")
            if b"maximum nesting depth exceeded" not in session.output[start:]:
                raise AssertionError("precmd did not hit the nesting limit")
            session.run_command(b"for i in 1 2; do log after error $i; done")
            session.run_command(b"log loop status $?")
            session.run_command(b"case x in x) log case ran;; esac")
            session.run_command(b"unfunction precmd")
            session.enter_text(b"exit 0")
            if session.process.wait(timeout=8) != 0:
                raise AssertionError("The shell did not exit with status 0.")
            events = (home / "events").read_text()
            if events != EXPECTED:
                raise AssertionError(f"Unexpected events:\n{events}")
        finally:
            session.close()
    print("All Zsh trap function checks passed")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
