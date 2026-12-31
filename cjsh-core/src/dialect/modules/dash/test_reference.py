#!/usr/bin/env python3

# test_reference.py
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


"""Check reference selection without a system package database."""

from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    binary = Path(sys.argv[1]).resolve()
    runner = Path(__file__).with_name("test_differential.py")
    with tempfile.TemporaryDirectory() as root:
        alias = Path(root) / "reference"
        alias.symlink_to(binary)
        checks = (
            ({}, 77, "SKIP"),
            ({"CJSH_REQUIRE_DIALECT_REFERENCES": "1"}, 1, "CJSH_DASH_REFERENCE"),
            ({"CJSH_DASH_REFERENCE": str(alias)}, 1, "differs from the shell under test"),
        )
        for settings, status, detail in checks:
            result = subprocess.run(
                [sys.executable, "-B", runner, binary, "command"],
                cwd=root, env={"PATH": root, "HOME": root, "LC_ALL": "C", **settings},
                capture_output=True, text=True, timeout=30,
            )
            if result.returncode != status or detail not in result.stdout + result.stderr:
                raise AssertionError((settings, status, detail, result))
    print(f"CJSH_TEST_COUNTS passed={len(checks)} failed=0 skipped=0")


if __name__ == "__main__":
    main()
