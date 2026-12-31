#!/usr/bin/env python3

# stream_input.py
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


"""Compare execution before the writer closes a script stream."""

from contextlib import ExitStack
import os
from pathlib import Path
import select
import shlex
import signal
import subprocess
import sys
import tempfile
import time

from differential import check_reference, report, summary

BUFFER_SIZE = 1024 if sys.platform == "darwin" else 8192


def buffered_prefix(first):
    """End the first comment at the host Dash reader's BUFSIZ boundary."""
    return first + "#" + "x" * (BUFFER_SIZE - len(first.encode()) - 2) + "\n"


def exchange(binary, flags, arguments, root, fifo, profile):
    env = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb", "HOME": str(root)}
    if profile:
        env["ENV"] = "./script"
    with ExitStack() as stack:
        writer = None
        if fifo:
            path = root / "script"
            os.mkfifo(path)
            writer = stack.enter_context(os.fdopen(os.open(path, os.O_RDWR), "wb", buffering=0))
        proc = stack.enter_context(subprocess.Popen(
            ["dash", *flags, *arguments], executable=binary, cwd=root, env=env,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            start_new_session=True, umask=0o022,
        ))
        try:
            output = writer or proc.stdin
            syntax = "-n" in arguments
            if syntax:
                output.write(b":\nif then\n")
            else:
                output.write(b"v=first\nif true; then\necho ready\nfi\n")
            output.flush()
            # The writer needs an acknowledgement before it can send the next command.
            channel = proc.stderr if syntax else proc.stdout
            ready = bool(select.select([channel], [], [], 5)[0])
            if not syntax:
                output.write(b'echo "next=$v"\nreturn 7\necho unreachable\n')
                output.flush()
            if writer:
                writer.close()
            stdout, stderr = proc.communicate(timeout=10)
        except (BrokenPipeError, subprocess.TimeoutExpired):
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGKILL)
            proc.wait(timeout=5)
            raise
        return proc.returncode, stdout, stderr, ready



def recover_after_syntax_error(binary, flags, root):
    """Send the next command after the shell reports the earlier syntax error."""
    env = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb", "HOME": str(root), "ENV": ""}
    with subprocess.Popen(["dash", *flags, "-i", "-s"], executable=binary,
                          cwd=root, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, start_new_session=True) as proc:
        try:
            proc.stdin.write(b"if then\necho DISCARD_ME_12345678901234567890\n")
            proc.stdin.flush()
            diagnostic = b""
            while b"Syntax error" not in diagnostic:
                if not select.select([proc.stderr], [], [], 5)[0]:
                    raise AssertionError(f"No syntax error from {binary}. {diagnostic!r}")
                diagnostic += os.read(proc.stderr.fileno(), 4096)
            proc.stdin.write(b"echo OK\n")
            proc.stdin.flush()
            stdout, stderr = proc.communicate(timeout=10)
            return proc.returncode, stdout, diagnostic + stderr
        except (BrokenPipeError, subprocess.TimeoutExpired, AssertionError):
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGKILL)
            proc.wait(timeout=5)
            raise


def transition_target(binary):
    """Select another compiled dialect, or Dash when it is the only module."""
    with tempfile.TemporaryDirectory() as home:
        env = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb", "HOME": home}
        result = subprocess.run([binary, "--no-config", "--dialect", "dash", "-c",
                                 "cjshopt dialect --list"], cwd=home, env=env,
                                capture_output=True, text=True, check=True, timeout=10)
    names = result.stdout.splitlines()
    if "dash" not in names:
        raise AssertionError(f"Dash is absent from the selected binary: {names!r}")
    return next((name for name in ("bash", "zsh", "posix", "cjsh") if name in names), "dash")


def read_after_external(binary, flags, root, target=None):
    """Read beyond the parser buffer while the input pipe remains open."""
    env = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb", "HOME": str(root)}
    command = (f"cjshopt dialect {target} {{ /usr/bin/true; }}; " if target
               else "/usr/bin/true; ")
    first = command + 'read v; echo "got:$v"\n'
    script = buffered_prefix(first) + ": payload\necho end\n"
    with subprocess.Popen(["dash", *flags, "-s"], executable=binary, cwd=root, env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, start_new_session=True) as proc:
        try:
            proc.stdin.write(script.encode())
            proc.stdin.flush()
            output = b""
            deadline = time.monotonic() + 5
            while b"end\n" not in output and time.monotonic() < deadline:
                ready = select.select([proc.stdout], [], [],
                                      max(0, deadline - time.monotonic()))[0]
                if ready:
                    output += os.read(proc.stdout.fileno(), 4096)
            before_eof = b"end\n" in output
            proc.stdin.close()
            proc.stdin = None
            suffix, stderr = proc.communicate(timeout=10)
            return proc.returncode, output + suffix, stderr, before_eof
        except (BrokenPipeError, subprocess.TimeoutExpired):
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGKILL)
            proc.wait(timeout=5)
            raise


def read_after_external_refill(binary, flags, root, target=None):
    """Supply the input line after an external command announces readiness."""
    env = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb", "HOME": str(root)}
    utility = (f"{shlex.quote(sys.executable)} -c 'import sys,time; "
               "sys.stdout.write(\"READY\"); sys.stdout.flush(); time.sleep(.3)'")
    prefix = (f"cjshopt dialect {target} {{ {utility}; }}; "
              if target else f"{utility}; ")
    first = prefix + 'read v; echo "got:$v"\n'
    script = buffered_prefix(first)
    with subprocess.Popen(["dash", *flags, "-s"], executable=binary, cwd=root, env=env,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, start_new_session=True) as proc:
        try:
            proc.stdin.write(script.encode())
            proc.stdin.flush()
            ready = bool(select.select([proc.stdout], [], [], 5)[0])
            first = os.read(proc.stdout.fileno(), 4096) if ready else b""
            proc.stdin.write(b": payload\necho end\n")
            proc.stdin.flush()
            output = first
            deadline = time.monotonic() + 5
            while b"end\n" not in output and time.monotonic() < deadline:
                readable = select.select([proc.stdout], [], [],
                                         max(0, deadline - time.monotonic()))[0]
                if readable:
                    output += os.read(proc.stdout.fileno(), 4096)
            before_eof = b"end\n" in output
            proc.stdin.close()
            proc.stdin = None
            suffix, stderr = proc.communicate(timeout=10)
            return proc.returncode, output + suffix, stderr, ready and before_eof
        except (BrokenPipeError, subprocess.TimeoutExpired):
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGKILL)
            proc.wait(timeout=5)
            raise


def compare(binary, reference):
    check_reference(binary, reference)
    target = transition_target(binary)
    cases = (
        ("standard input", ("-s",), False, False),
        ("named standard input", ("/dev/stdin",), False, False),
        ("source standard input", ("-c", ". /dev/stdin; echo result=$?"), False, False),
        ("fifo", ("./script",), True, False),
        ("source fifo", ("-c", ". ./script; echo result=$?"), True, False),
        ("interactive initialization", ("-ic", "echo result=$?"), True, True),
        ("syntax on standard input", ("-n", "-s"), False, False),
        ("syntax in named input", ("-n", "/dev/stdin"), False, False),
        ("syntax in fifo", ("-n", "./script"), True, False),
    )
    failures = 0
    for name, args, fifo, profile in cases:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            expected = exchange(reference, [], args, root, fifo, profile)
            acknowledged = (b"Syntax error" in expected[2] if "-n" in args
                            else expected[1].startswith(b"ready\n"))
            if not expected[3] or not acknowledged:
                raise AssertionError(f"Reference did not acknowledge {name}. {expected!r}")
            if fifo:
                (root / "script").unlink()
            actual = exchange(binary, ["--dialect", "dash"], args, root, fifo, profile)
            failures += report(f"streaming {name}", expected, actual,
                               ("status", "stdout", "stderr", "output before EOF"))
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp).resolve()
        expected = recover_after_syntax_error(reference, [], root)
        actual = recover_after_syntax_error(binary, ["--dialect", "dash"], root)
        failures += report("interactive syntax recovery", expected, actual,
                           ("status", "stdout", "stderr"))
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp).resolve()
        expected = read_after_external(reference, [], root)
        actual = read_after_external(binary, ["--dialect", "dash"], root, target)
        failures += report("buffered input after an external command", expected, actual,
                           ("status", "stdout", "stderr", "output before EOF"))
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp).resolve()
        expected = read_after_external_refill(reference, [], root)
        actual = read_after_external_refill(binary, ["--dialect", "dash"], root, target)
        failures += report("refilled input after an external command", expected, actual,
                           ("status", "stdout", "stderr", "output before EOF"))
    return failures, len(cases) + 3


if __name__ == "__main__":
    sys.exit(summary(*compare(Path(sys.argv[1]).resolve(), Path("/usr/bin/dash"))))
