#!/usr/bin/env python3

# test_interactive.py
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

"""Check interactive behavior against transcripts from Dash 0.5.12-6ubuntu5."""

import errno
import fcntl
import os
from pathlib import Path
import pty
import select
import signal
import subprocess
import sys
import tempfile
import termios
import time
import unittest


PROMPT = b"primary> "
MORE = b"continue> "
TIMEOUT = 10


def attach_terminal():
    fcntl.ioctl(0, termios.TIOCSCTTY, 0)


class Terminal:
    """Give each shell its own controlling terminal and session."""

    def __init__(self, binary, flags, home, env, echo=True):
        self.at_prompt = False
        self.master, slave = pty.openpty()
        try:
            if not echo:
                attrs = termios.tcgetattr(slave)
                attrs[3] &= ~termios.ECHO
                termios.tcsetattr(slave, termios.TCSANOW, attrs)
            self.proc = subprocess.Popen(
                ["dash", *flags], executable=binary, cwd=home, env=env,
                stdin=slave, stdout=slave, stderr=slave, start_new_session=True,
                preexec_fn=attach_terminal,
            )
        except BaseException:
            os.close(self.master)
            raise
        finally:
            os.close(slave)

    def close(self):
        try:
            if self.at_prompt and self.proc.poll() is None:
                output = self.exchange(b"exit 0\n", None)
                if self.proc.wait(timeout=TIMEOUT) != 0:
                    raise AssertionError(f"The shell failed at exit. Received {output!r}.")
        finally:
            # A test failure can leave the terminal with a foreground reader.
            os.close(self.master)
            if self.proc.poll() is None:
                self.proc.kill()
            self.proc.wait(timeout=TIMEOUT)

    def exchange(self, data=b"", marker=PROMPT):
        self.at_prompt = False
        if data:
            os.write(self.master, data)
        deadline = time.monotonic() + TIMEOUT
        output = b""
        while marker is None or not output.endswith(marker):
            left = deadline - time.monotonic()
            if left <= 0 or not select.select([self.master], [], [], left)[0]:
                raise AssertionError(f"Timeout waiting for {marker!r}. Received {output!r}.")
            try:
                chunk = os.read(self.master, 4096)
            except OSError as error:
                if error.errno != errno.EIO:
                    raise
                chunk = b""
            if not chunk:
                if marker is None:
                    break
                raise AssertionError(f"The shell exited before {marker!r}. Received {output!r}.")
            output = (output + chunk).replace(b"\r\n", b"\n")
        self.at_prompt = marker == PROMPT
        return output

    def command(self, line, marker=PROMPT):
        echoed = line + b"\n"
        output = self.exchange(echoed, marker)
        if not output.startswith(echoed):
            raise AssertionError(f"Expected the terminal to echo {echoed!r}. Received {output!r}.")
        return output[len(echoed):]


class DashInteractiveTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="cjsh-dash-pty-")
        self.addCleanup(temp.cleanup)
        self.home = Path(temp.name)
        self.env = {
            "HOME": temp.name, "PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb",
            "PS1": PROMPT.decode(), "PS2": MORE.decode(), "ENV": "$HOME/startup",
        }

    def terminal(self, *args, echo=True):
        session = Terminal(self.binary, [*self.flags, *args], self.home, self.env, echo)
        self.addCleanup(session.close)
        return session

    def session(self):
        shell = self.terminal("-i")
        self.assertEqual(shell.exchange(), PROMPT)
        return shell

    def test_interactive_env_only(self):
        for name in (".profile", ".cjshrc", ".bashrc", ".zshrc"):
            (self.home / name).write_text("echo unrelated\n")
        (self.home / "startup").write_text('echo "boot:$-"\nwho=initial\n')
        result = subprocess.run(
            ["dash", *self.flags, "-c", 'echo "${who-unset}"'], executable=self.binary,
            cwd=self.home, env=self.env, stdin=subprocess.DEVNULL, capture_output=True,
            timeout=TIMEOUT, check=False,
        )
        self.assertEqual((result.returncode, result.stdout, result.stderr), (0, b"unset\n", b""))
        shell = self.terminal()
        self.assertEqual(shell.exchange(), b"boot:smi\n" + PROMPT)
        self.assertEqual(shell.command(b'echo "$who"'), b"initial\n" + PROMPT)

    def test_disable_automatic_interactive_mode(self):
        (self.home / "startup").write_text("echo unexpected\n")
        for flags in (("+i",), ("-i", "+i"), ("+o", "interactive"), ("+i", "+s")):
            with self.subTest(flags=flags):
                shell = self.terminal(*flags, echo=False)
                self.assertEqual(shell.exchange(b'echo "$-"; exit\n', None), b"s\n")
                self.assertEqual(shell.proc.wait(timeout=TIMEOUT), 0)

    def test_prompt_expansion(self):
        self.env["PS1"] = "! !! $who $(printf sub) " + PROMPT.decode()
        (self.home / "startup").write_text("who=first\n")
        shell = self.terminal("-i")
        self.assertEqual(shell.exchange(), b"! !! first sub " + PROMPT)
        self.assertEqual(shell.command(b"who=next"), b"! !! next sub " + PROMPT)

    def test_prompt_quoting(self):
        self.env["PS1"] = r"\u|\w|\n|\$|`printf cmd` " + PROMPT.decode()
        shell = self.terminal("-i")
        self.assertEqual(shell.exchange(), rb"\u|\w|\n|$|cmd " + PROMPT)

    def test_keep_terminal_echo_disabled(self):
        shell = self.terminal("-i", echo=False)
        self.assertEqual(shell.exchange(), PROMPT)
        self.assertEqual(shell.exchange(b"echo ready\n"), b"ready\n" + PROMPT)

    def test_continuation_prompts(self):
        self.env["PS2"] = "$(printf next) " + MORE.decode()
        continuation = b"next " + MORE
        shell = self.session()
        for line, expected in (
            (b"if true; then", continuation),
            (b"echo complete", continuation),
            (b"fi", b"complete\n" + PROMPT),
            (b"cat <<END", continuation),
            (b"value=$((3 + 4))", continuation),
            (b"END", b"value=7\n" + PROMPT),
        ):
            self.assertEqual(shell.command(line, MORE if expected == continuation else PROMPT), expected)

    def test_substitution_descriptors(self):
        shell = self.session()
        for index, descriptor in enumerate((b"01", b"1-", b"1", b"-", b"10"), 2):
            line = b'fd=' + descriptor + b'; x=$(/bin/echo ok 2>&$fd); echo "$?:<$x>"'
            if descriptor in (b"1", b"-"):
                expected = b"0:<ok>\n"
            else:
                expected = f"dash: {index}: Syntax error: Bad fd number\n2:<>\n".encode()
            with self.subTest(descriptor=descriptor):
                self.assertEqual(shell.command(line), expected + PROMPT)

    def test_error_recovery(self):
        shell = self.session()
        for line, diagnostic in (
            (b"if then", b'dash: 1: Syntax error: "then" unexpected\n'),
            (b'set -u; echo "$missing"', b"dash: 2: missing: parameter not set\n"),
            (b"set -o pipefail", b"dash: 4: set: Illegal option -o pipefail\n"),
        ):
            with self.subTest(command=line):
                self.assertEqual(shell.command(line), diagnostic + PROMPT)
            self.assertEqual(shell.command(b"echo status=$?"), b"status=2\n" + PROMPT)

    def test_interrupt_and_term(self):
        shell = self.session()
        self.assertEqual(shell.command(b"if true; then", MORE), MORE)
        shell.exchange(b"\x03")
        self.assertEqual(shell.command(b"echo status=$?"), b"status=130\n" + PROMPT)
        self.assertEqual(shell.command(b"kill -TERM $$; echo alive"), b"alive\n" + PROMPT)

    def test_errexit(self):
        shell = self.session()
        self.assertEqual(shell.exchange(b"set -e; false\n", None), b"set -e; false\n")
        self.assertEqual(shell.proc.wait(timeout=TIMEOUT), 1)

    def test_eof(self):
        shell = self.session()
        # The Darwin terminal echoes and erases Ctrl-D before the shell receives EOF.
        echo = b"^D\b\b" if sys.platform == "darwin" else b""
        self.assertEqual(shell.command(b"set -o ignoreeof"), PROMPT)
        with self.subTest(ignoreeof=True):
            self.assertEqual(shell.exchange(b"\x04"), echo + b'\nUse "exit" to leave shell.\n' + PROMPT)
        self.assertEqual(shell.command(b"set +o ignoreeof"), PROMPT)
        self.assertEqual(shell.exchange(b"\x04", None), echo + b"\n")
        self.assertEqual(shell.proc.wait(timeout=TIMEOUT), 0)

    def test_background_wait(self):
        shell = self.session()
        self.assertEqual(shell.command(b'set +m; echo "$-"'), b"si\n" + PROMPT)
        self.assertEqual(shell.command(b'set -m; echo "$-"'), b"smi\n" + PROMPT)
        output = shell.command(b'(exit 23) & wait "$!"; echo waited=$?')
        self.assertEqual(output, b"waited=23\n[1] + Done(23)                   (exit 23)\n" + PROMPT)
        self.assertEqual(shell.command(b"jobs"), PROMPT)

    def test_background_pipeline(self):
        shell = self.session()
        output = shell.command(b'true | false & wait "$!"; echo waited=$?')
        self.assertEqual(output, b"waited=1\n[1] + Done(1)                    true | false\n" + PROMPT)
        self.assertEqual(shell.command(b"jobs"), PROMPT)
        details = shell.command(b"false | true | false & wait; jobs -l")
        lines = details.removesuffix(PROMPT).splitlines()
        self.assertEqual(len(lines), 3)
        for index, (line, stage) in enumerate(zip(lines, (b"false |", b"true |", b"false"))):
            header = b"[1] + " if index == 0 else b"      "
            pid = line[6:].split()[0]
            self.assertTrue(pid.isdigit(), pid)
            status = b" Done(1)" if index == 0 else b""
            self.assertEqual(line, (header + pid + status).ljust(33) + stage)
        self.assertEqual(shell.command(b"jobs"), PROMPT)

    def test_foreground_stop_resume_interrupt(self):
        # Python retries interrupted reads. Some versions of cat exit after SIGCONT.
        reader = self.home / "reader"
        reader.write_text(
            f"#!{sys.executable}\n"
            "import os, signal\n"
            "assert signal.getsignal(signal.SIGINT) != signal.SIG_IGN\n"
            "signal.signal(signal.SIGINT, signal.SIG_DFL)\n"
            "while data := os.read(0, 4096):\n"
            "    assert os.tcgetpgrp(0) == os.getpgrp()\n"
            "    os.write(1, data)\n"
        )
        reader.chmod(0o700)
        shell = self.session()
        # Wait for the terminal echo and the reader's copy before each signal.
        shell.exchange(b"./reader\n", b"./reader\n")
        shell.exchange(b"ready\n", b"ready\nready\n")
        stop = shell.exchange(b"\x1a")
        stopped = f"status={128 + signal.SIGTSTP}\n".encode()
        self.assertEqual(shell.command(b"echo status=$?"), stopped + PROMPT)
        listing = shell.command(b"jobs")
        pid = shell.command(b"jobs -p").removesuffix(PROMPT).strip()
        self.assertTrue(pid.isdigit(), pid)
        details = shell.command(b"jobs -l")
        self.assertEqual(shell.command(b"fg", b"./reader\n"), b"./reader\n")
        shell.exchange(b"resumed\n", b"resumed\nresumed\n")
        interrupt = shell.exchange(b"\x03")
        self.assertEqual(shell.command(b"echo status=$?"), b"status=130\n" + PROMPT)
        self.assertEqual(shell.command(b"jobs"), PROMPT)
        # The terminal can echo a control key in caret notation or as a raw byte.
        with self.subTest(command="Ctrl-Z"):
            self.assertEqual(stop.removeprefix(b"^Z").removeprefix(b"\x1a"), listing)
        state = signal.strsignal(signal.SIGTSTP).encode()
        with self.subTest(command="jobs"):
            self.assertEqual(listing, (b"[1] + " + state).ljust(33) + b"./reader\n" + PROMPT)
        with self.subTest(command="jobs -l"):
            self.assertEqual(details, (b"[1] + " + pid + b" " + state).ljust(33) + b"./reader\n" + PROMPT)
        with self.subTest(command="Ctrl-C"):
            self.assertEqual(interrupt.removeprefix(b"^C").removeprefix(b"\x03"), b"\n" + PROMPT)


if __name__ == "__main__":
    DashInteractiveTests.binary = str(Path(sys.argv[1]).resolve())
    DashInteractiveTests.flags = [] if "--reference" in sys.argv[2:] else ["--dialect", "dash"]
    unittest.main(argv=[sys.argv[0]], verbosity=2)
