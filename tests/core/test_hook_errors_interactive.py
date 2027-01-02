#!/usr/bin/env python3

# test_hook_errors_interactive.py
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

"""Check the commands that run before and after an interactive hook fails."""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile

from pty_support import cjsh_binary_argument, normalize_terminal_output
from test_idle_hook_interactive import IdleHookSession

NESTING_ERROR = b"maximum nesting depth exceeded"
PARAMETER_ERROR = b"nope: bad"
# Each row has the hook to register, its definition, and the error that it prints.
FAILING_HOOKS = (
    (b"f", b"f() { : ${nope?bad}; }", PARAMETER_ERROR),
    (b"f", b"f() { f; }", NESTING_ERROR),
    (b"f", b"f() { return 1; }", b""),
    (b"': ${nope?bad}'", b":", PARAMETER_ERROR),
)


def start_session(binary: str, home: str, *options: str) -> IdleHookSession:
    session = IdleHookSession(
        binary, home,
        ["--no-prompt-vars", "--no-completions", "--no-syntax-highlighting", "--no-history",
         *options],
    )
    session.wait_for_prompt(0)
    session.run_command(b"cjshopt status-line off")
    # Keep the trip to the stack guard short on instrumented builds.
    session.run_command(b"ulimit -S -s 2048")
    return session


def expect(session: IdleHookSession, command: bytes, *expected: bytes) -> None:
    start = session.run_command(command)
    output = normalize_terminal_output(bytes(session.output[start:]))
    for text in expected:
        if text not in output:
            raise AssertionError(f"{command!r} did not print {text!r}: {output!r}")


def check_status(binary: str, home: str, event: bytes) -> None:
    for hook, definition, error in FAILING_HOOKS:
        session = start_session(binary, home)
        try:
            session.run_command(definition)
            session.run_command(b"hook add " + event + b" " + hook)
            expect(session, b"true", error)
            expect(session, b'echo "STATUS:$?"', b"\nSTATUS:0\n", error)
            expect(session, b"(exit 7)", error)
            expect(session, b'echo "STATUS:$?"', b"\nSTATUS:7\n", error)
            expect(session, b'echo "STATUS:$?"', b"\nSTATUS:0\n", error)
        finally:
            session.close()


def check_idle_status(binary: str, home: str) -> None:
    session = start_session(binary, home)
    try:
        session.run_command(b"f() { : ${nope?bad}; }; hook add idle f")
        start = len(session.output)
        session.write(b"cjshopt idle-timeout 1; (exit 7)\r")
        error = session.wait_for(PARAMETER_ERROR, start)
        session.wait_for_prompt(error)
        expect(session, b'echo "STATUS:$?"', b"\nSTATUS:7\n")
    finally:
        session.close()


def check_next_command(session: IdleHookSession, error: bytes) -> None:
    expect(session, b'for i in 1 2; do echo "LOOP:$i"; done', error, b"\nLOOP:1\nLOOP:2\n")
    expect(session, b'echo "STATUS:$?"', b"\nSTATUS:0\n")


def check_native_next_command(binary: str, home: str) -> None:
    for event in (b"precmd", b"preexec"):
        for hook, definition, error in FAILING_HOOKS:
            session = start_session(binary, home)
            try:
                session.run_command(definition)
                session.run_command(b"hook add " + event + b" " + hook)
                check_next_command(session, error)
                expect(session, b"case x in x) echo CASE-RAN;; esac", error, b"\nCASE-RAN\n")
                if event == b"precmd":
                    # The prompt command runs after the failed hook.
                    session.run_command(b"PROMPT_COMMAND='for i in 1; do echo PROMPT:$i; done'")
                    expect(session, b"true", error, b"\nPROMPT:1\n")
            finally:
                session.close()


def check_zsh_next_command(binary: str, home: str) -> None:
    for event in (b"preexec", b"zshaddhistory"):
        session = start_session(binary, home, "--dialect", "zsh")
        try:
            session.run_command(b"r() { r; }")
            session.run_command(event + b"() { unfunction " + event + b"; r; }")
            check_next_command(session, NESTING_ERROR)
            session.run_command(event + b"() { r; }")
            check_next_command(session, NESTING_ERROR)
            expect(session, b"case x in x) echo CASE-RAN;; esac", NESTING_ERROR, b"\nCASE-RAN\n")
            if event == b"zshaddhistory":
                # The preexec hook runs after the failed zshaddhistory hook.
                session.run_command(b"preexec() { for i in 1; do echo PREEXEC:$i; done; }")
                expect(session, b"true", NESTING_ERROR, b"\nPREEXEC:1\n")
        finally:
            session.close()


def check_zsh_hook_array(binary: str, home: str) -> None:
    # An error in one function of an event skips the later functions, but not the command.
    for event in (b"precmd", b"preexec", b"zshaddhistory"):
        for first in (b"function", b"array"):
            session = start_session(binary, home, "--dialect", "zsh")
            try:
                session.run_command(b"b() { : ${nope?bad}; }")
                session.run_command(b"g() { for i in 1; do echo LATER; done; echo LATER; }")
                if first == b"function":
                    setup = event + b"() { b; }; " + event + b"_functions=(g)"
                else:
                    setup = event + b"_functions=(b g)"
                session.run_command(setup)
                start = session.run_command(b'for i in 1; do echo "LOOP:$i"; done')
                output = normalize_terminal_output(bytes(session.output[start:]))
                if PARAMETER_ERROR not in output or b"\nLOOP:1\n" not in output:
                    raise AssertionError(f"{setup!r} changed the command: {output!r}")
                if b"LATER" in output:
                    raise AssertionError(f"{setup!r} ran a function after an error: {output!r}")
            finally:
                session.close()


def check_zsh_earlier_error(binary: str, home: str) -> None:
    # An error from before an event does not skip the functions of the event.
    both = b"\nHOOK:1\nHOOK:2\n"
    for error in (b": ${nope?bad}", b"f", b"echo $((1 / 0))"):
        session = start_session(binary, home, "--dialect", "zsh")
        try:
            session.run_command(b"f() { : ${nope?bad}; }; g() { echo HOOK:1; }; h() { echo HOOK:2; }")
            session.run_command(b"precmd_functions=(g h)")
            expect(session, error, both)
        finally:
            session.close()
    for failed, event in ((b"precmd", b"zshaddhistory"), (b"precmd", b"preexec"),
                          (b"zshaddhistory", b"preexec")):
        session = start_session(binary, home, "--dialect", "zsh")
        try:
            session.run_command(b"g() { echo HOOK:1; }; h() { echo HOOK:2; }")
            session.run_command(failed + b"() { : ${nope?bad}; }")
            session.run_command(event + b"_functions=(g h)")
            expect(session, b"true", PARAMETER_ERROR, both)
        finally:
            session.close()


def check_zsh_exit_hooks(binary: str, home: str) -> None:
    setup = "g() { echo HOOK:1; }; h() { echo HOOK:2; }; b() { : ${nope?bad}; }; "
    for script, expected in (
        ("zshexit_functions=(g h); : ${nope?bad}", "HOOK:1\nHOOK:2\n"),
        ("zshexit_functions=(g h); set -u; echo $nope", "HOOK:1\nHOOK:2\n"),
        ("zshexit_functions=(g h); trap ': ${nope?bad}' EXIT; exit 3", "HOOK:1\nHOOK:2\n"),
        ("zshexit_functions=(g b h); exit 3", "HOOK:1\n"),
    ):
        result = subprocess.run(
            [binary, "--no-config", "--dialect", "zsh", "-c", setup + script],
            env={"HOME": home, "PATH": os.defpath}, stdin=subprocess.DEVNULL,
            capture_output=True, text=True, timeout=20, check=False,
        )
        if result.stdout != expected:
            raise AssertionError(f"{script!r} printed {result.stdout!r}, expected {expected!r}")


def check_chpwd_status(binary: str, home: str) -> None:
    # The hook runs inside cd, so its error stays the status of cd.
    session = start_session(binary, home)
    try:
        session.run_command(b"f() { : ${nope?bad}; }; hook add chpwd f")
        expect(session, b"cd /", PARAMETER_ERROR)
        expect(session, b'echo "STATUS:$?"', b"\nSTATUS:1\n")
    finally:
        session.close()


def check_exit(binary: str, home: str) -> None:
    for event in (b"precmd", b"preexec"):
        session = start_session(binary, home)
        try:
            session.run_command(b"f() { exit 9; }")
            start = len(session.output)
            session.write(b"hook add " + event + b" f\r")
            if event == b"preexec":
                session.wait_for_prompt(start, command_completed=True)
                session.write(b"echo NO-$((40 + 2))\r")
            status = session.wait_for_exit()
            if status != 9 or b"NO-42" in session.output[start:]:
                raise AssertionError(
                    f"exit 9 in a {event!r} hook ended with {status}: "
                    f"{bytes(session.output[start:])!r}"
                )
        finally:
            session.close()


def main() -> int:
    binary = cjsh_binary_argument()
    if binary is None:
        return 2
    with tempfile.TemporaryDirectory(prefix="cjsh-hook-errors-") as home:
        check_status(binary, home, b"precmd")
        check_status(binary, home, b"preexec")
        check_idle_status(binary, home)
        check_native_next_command(binary, home)
        check_zsh_next_command(binary, home)
        check_zsh_hook_array(binary, home)
        check_zsh_earlier_error(binary, home)
        check_zsh_exit_hooks(binary, home)
        check_chpwd_status(binary, home)
        check_exit(binary, home)
    print("Interactive hook error test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
