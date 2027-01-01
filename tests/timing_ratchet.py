# timing_ratchet.py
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

"""Apply the same timing rules to coverage and release builds."""

from contextlib import contextmanager
import os
from pathlib import Path
from statistics import median
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MAX_RETRY_RATIO = 1.25
RETRY_SAMPLES = 5


def base_revision() -> str:
    base = os.getenv("BASE_SHA", "")
    return "origin/master" if base and not base.strip("0") else base


def read_base_limits(base: str, path: Path, parse):
    if not base or not subprocess.check_output(["git", "ls-tree", base, "--", path], cwd=ROOT):
        return {}
    return parse(subprocess.check_output(["git", "show", f"{base}:{path}"], cwd=ROOT, text=True))


@contextmanager
def base_worktree(base: str):
    with tempfile.TemporaryDirectory(prefix="cjsh-timing-") as scratch:
        checkout = Path(scratch) / "base"
        subprocess.run(["git", "worktree", "add", "--detach", checkout, base], cwd=ROOT, check=True)
        try:
            yield checkout
        finally:
            subprocess.run(["git", "worktree", "remove", "--force", checkout], cwd=ROOT, check=True)


def label_for(key):
    return key if isinstance(key, str) else " / ".join(key)


def timing_errors(measured, limits, base_limits, retry_ratios=None, *, unit, limits_path):
    errors = []
    for key, previous in sorted(base_limits.items()):
        label = label_for(key)
        if key not in limits:
            errors.append(f"{label} lost its timing limit.")
        elif limits[key] > previous:
            errors.append(f"{label} limit increased from {previous:g} to {limits[key]:g} {unit}.")
    for key, limit in sorted(limits.items()):
        label = label_for(key)
        if key not in measured:
            errors.append(f"{label} has no measurement.")
        elif measured[key] > limit:
            ratio = (retry_ratios or {}).get(key) if base_limits.get(key) == limit else None
            if ratio is None:
                errors.append(f"{label} took {measured[key]:g} {unit} (limit {limit:g} {unit}).")
            elif ratio > MAX_RETRY_RATIO:
                errors.append(f"{label} took {ratio:.3f} times the base time "
                              f"(limit {MAX_RETRY_RATIO:g}).")
    for key in sorted(measured.keys() - limits.keys()):
        errors.append(f"{label_for(key)} needs a limit in {limits_path}.")
    return errors


def retry_keys(measured, limits, base_limits):
    return {
        key for key, value in measured.items()
        if key in limits and limits[key] == base_limits.get(key) and value > limits[key]
    }


def median_paired_ratio(before: list[float], after: list[float]) -> float:
    # Compare adjacent runs so each ratio reflects similar machine load.
    return median(current / base for base, current in zip(before, after, strict=True))
