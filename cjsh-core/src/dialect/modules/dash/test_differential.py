#!/usr/bin/env python3

# test_differential.py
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


"""Run comparisons with the reference version when the host provides it."""

import argparse
import os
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


SUITES = {
    "stream": stream_input.compare,
    "arithmetic": arithmetic.compare,
    "fields": field_matrix.compare,
    "read": read_fields.compare,
}
GROUPS = (*differential.MODES, "startup", *SUITES)


def compare_group(binary, reference, group):
    skipped = 0
    if group in differential.MODES:
        scripts = differential.collect_cases()
        if differential.SANITIZERS and group != "syntax":
            for name in LOW_DESCRIPTOR_LIMITS:
                del scripts[name]
            skipped = len(LOW_DESCRIPTOR_LIMITS)
        failed, count = differential.compare(binary, reference, cases=scripts, modes=[group])
    elif group == "startup":
        invocations = [name for name, case in startup.CASES.items()
                       if not differential.needs_descriptors(case.descriptor_limit)]
        skipped = len(startup.CASES) - len(invocations)
        failed, count = startup.compare_all(binary, reference, names=invocations)
    else:
        failed, count = SUITES[group](binary, reference)
    return failed, count, skipped


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("group", choices=GROUPS, nargs="?")
    args = parser.parse_args()
    binary = args.binary.resolve()
    if Path(__file__).with_suffix(".groups").read_text().splitlines() != list(GROUPS):
        raise AssertionError("List each comparison group once in test_differential.groups.")
    reference = reference_shell()
    if reference is None:
        message = "Set CJSH_DASH_REFERENCE to the Dash 0.5.12-6ubuntu5 executable."
        if os.environ.get("CJSH_REQUIRE_DIALECT_REFERENCES") == "1":
            raise SystemExit(message)
        print("SKIP", message)
        return 77
    differential.check_reference(binary, reference)
    print(f"Reference executable {reference}", flush=True)
    failures = total = skipped = 0
    groups = (args.group,) if args.group else GROUPS
    for group in groups:
        print(group, flush=True)
        failed, count, omitted = compare_group(binary, reference, group)
        if omitted:
            print(f"SKIP {omitted} executions leave too few descriptors for sanitizers.")
        differential.summary(failed, count)
        failures += failed
        total += count
        skipped += omitted
    print(f"CJSH_TEST_COUNTS passed={total-failures} failed={failures} skipped={skipped}")
    return int(bool(failures))


if __name__ == "__main__":
    sys.exit(main())
