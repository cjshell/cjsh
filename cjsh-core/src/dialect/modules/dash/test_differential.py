#!/usr/bin/env python3

# test_differential.py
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


"""Run comparisons with the reference version when the host provides it."""

import os
from functools import partial
from pathlib import Path
import shutil
import subprocess
import sys

import arithmetic
import differential
import field_matrix
import read_fields
from redirection_cases import LOW_DESCRIPTOR_LIMITS
import startup
import stream_input


def reference_shell():
    if path := os.environ.get("CJSH_DASH_REFERENCE"):
        return Path(path).resolve(strict=True)
    path = Path("/usr/bin/dash")
    if path.is_file() and shutil.which("dpkg-query"):
        package = subprocess.run(["dpkg-query", "-W", "-f=${Version}", "dash"],
                                 capture_output=True, text=True, timeout=10)
        if not package.returncode and package.stdout == "0.5.12-6ubuntu5":
            return path
    return None


def compare_scripts(binary, reference):
    if not differential.SANITIZERS:
        return differential.compare(binary, reference)
    scripts = differential.collect_cases()
    for name in LOW_DESCRIPTOR_LIMITS:
        del scripts[name]
    failures, total = differential.compare(binary, reference, cases=scripts)
    failed, count = differential.compare(binary, reference, modes=["syntax"], cases=LOW_DESCRIPTOR_LIMITS)
    return failures + failed, total + count


def main(binary):
    reference = reference_shell()
    if reference is None:
        print("SKIP Set CJSH_DASH_REFERENCE to the Dash 0.5.12-6ubuntu5 executable.")
        return 77
    differential.check_reference(binary, reference)
    print(f"Reference executable {reference}")
    invocations = [name for name, case in startup.CASES.items()
                   if not differential.needs_descriptors(case.descriptor_limit)]
    skipped = len(startup.CASES) - len(invocations)
    if differential.SANITIZERS:
        skipped += len(LOW_DESCRIPTOR_LIMITS) * (len(differential.MODES) - 1)
        print(f"SKIP {skipped} executions leave too few descriptors for sanitizers.")
    failures = total = 0
    for label, suite in (("Script and mode pairs", compare_scripts),
                         ("Startup invocations", partial(startup.compare_all, names=invocations)),
                         ("Streaming input", stream_input.compare),
                         ("Arithmetic expressions", arithmetic.compare),
                         ("Field splitting combinations", field_matrix.compare),
                         ("Read inputs and destinations", read_fields.compare)):
        failed, count = suite(binary, reference)
        print(label, end="  ")
        differential.summary(failed, count)
        failures += failed
        total += count
    print(f"CJSH_TEST_COUNTS passed={total-failures} failed={failures} skipped={skipped}")
    return int(bool(failures))


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]).resolve()))
