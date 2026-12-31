#!/usr/bin/env python3

# read_fields.py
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


"""Compare all short combinations of raw, escaped and separator bytes in read."""

import itertools
from pathlib import Path
import sys

from differential import compare_rows


def compare(binary, reference):
    alphabet = ["x", " ", ":", r"\ ", r"\q"]
    lines = [
        "".join(chars)
        for n in range(1, 6)
        for chars in itertools.product(alphabet, repeat=n)
    ]
    data = ("\n".join(lines) + "\n").encode()
    failures = 0
    for names in (["x"], ["x", "y"], ["x", "y", "z"]):
        script = (
            "while IFS=': ' read " + " ".join(names)
            + "; do printf '" + "<%s>" * len(names) + "\\n' "
            + " ".join('"$' + name + '"' for name in names) + "; done"
        )
        failures += compare_rows(binary, reference, "read " + " ".join(names), script, lines, data)
    return failures, 3 * len(lines)


if __name__ == "__main__":
    sys.exit(int(bool(compare(Path(sys.argv[1]).resolve(), "/usr/bin/dash")[0])))
