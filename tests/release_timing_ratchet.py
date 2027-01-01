#!/usr/bin/env python3

# release_timing_ratchet.py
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

"""Check child CPU time for native cjsh workloads in the release build."""

import argparse
import math
import os
from pathlib import Path
import subprocess
import sys

import time_test_binaries as timer
from timing_ratchet import (
    MAX_RETRY_RATIO, RETRY_SAMPLES, ROOT, base_revision, base_worktree, median_paired_ratio,
    read_base_limits, retry_keys, timing_errors,
)

BUILD = Path("build/release-artifact")
LIMITS = Path("tests/release-timing-limits.csv")
HEADER = "workload,cpu_ms"
WORKLOADS = ("arithmetic", "branching", "function_calls", "loop", "parameter_expansion")


def parse_limits(contents: str) -> dict[str, float]:
    rows = (row for row in contents.splitlines() if not row.startswith("#"))
    if next(rows, None) != HEADER:
        raise ValueError(f"Expected the CSV header {HEADER}.")
    limits = {}
    for row in rows:
        name, value = row.split(",")
        ms = float(value)
        if not name.strip() or name in limits or not math.isfinite(ms) or ms <= 0:
            raise ValueError(f"Invalid or duplicate timing limit ({row}).")
        limits[name] = ms
    if not limits:
        raise ValueError("Specify at least one CPU timing limit.")
    return limits


def cpu_ms(binary: Path, command: str) -> float:
    sample = timer.run_command_with_timing(str(binary), command)
    # wait4 reports whole microseconds. Keep the comparison and CSV at that precision.
    ms = round(sample.user_cpu_ms + sample.system_cpu_ms, 3)
    if not math.isfinite(ms) or ms <= 0:
        raise ValueError(f"{binary} reported invalid CPU time ({ms} ms).")
    return ms


def prepare(binary: Path, name: str) -> str:
    command = timer.get_shell_command(timer.NATIVE, name)
    if not command:
        raise ValueError(f"Missing native workload ({name}).")
    valid, error = timer.validate_command_output(str(binary), command, name)
    if not valid:
        raise ValueError(f"{binary} failed {name} validation. {error}")
    cpu_ms(binary, command)
    return command


def measure(binary: Path, name: str) -> float:
    command = prepare(binary, name)
    return min(cpu_ms(binary, command) for _ in range(3))


def paired_ratios(base: str, current: Path, names: set[str], jobs: int) -> dict[str, float]:
    print(f"Comparing CPU times with {base} on this runner.", flush=True)
    with base_worktree(base) as checkout:
        subprocess.run(["cmake", "--preset", "release-artifact"], cwd=checkout, check=True)
        subprocess.run(
            ["cmake", "--build", "--preset", "release-artifact", "--target", "cjsh",
             "--parallel", str(jobs)], cwd=checkout, check=True,
        )
        previous = checkout / BUILD / "cjsh"
        ratios = {}
        for name in sorted(names):
            command = prepare(previous, name)
            cpu_ms(current, command)
            samples = {previous: [], current: []}
            for index in range(RETRY_SAMPLES):
                order = (previous, current) if index % 2 == 0 else (current, previous)
                for binary in order:
                    samples[binary].append(cpu_ms(binary, command))
            ratios[name] = median_paired_ratio(samples[previous], samples[current])
        return ratios


def check(args, report: list[str]) -> bool:
    binary = args.binary.absolute()
    if args.output.resolve() in (binary.resolve(), args.limits.resolve(), ROOT / LIMITS):
        raise ValueError("Choose an output file separate from the binary and timing limits.")
    limits = parse_limits(args.limits.read_text(encoding="utf-8"))
    base = base_revision()
    base_limits = read_base_limits(base, LIMITS, parse_limits)
    measured = {name: measure(binary, name) for name in WORKLOADS}
    rows = [f"{name},{ms:.3f}" for name, ms in measured.items()]
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text("\n".join([HEADER, *rows]) + "\n", encoding="utf-8")
    for name, ms in measured.items():
        ceiling = f"{limits[name]:g} ms" if name in limits else "missing"
        report.append(f"{name} took {ms:.3f} ms (limit {ceiling}).")

    keys = retry_keys(measured, limits, base_limits)
    ratios = paired_ratios(base, binary, keys, args.jobs) if keys else {}
    errors = timing_errors(measured, limits, base_limits, ratios, unit="ms", limits_path=args.limits)
    report.extend(f"{name} took {ratio:.3f} times the base time (limit {MAX_RETRY_RATIO:g})."
                  for name, ratio in ratios.items() if ratio <= MAX_RETRY_RATIO)
    report.extend(errors)
    return not errors


def self_test():
    limits = parse_limits(f"{HEADER}\nloop,10\n")
    measured = {"loop": 11}
    assert retry_keys(measured, limits, limits) == {"loop"}
    assert not retry_keys(measured, limits, {"loop": 12})
    for base, ratio, fails in (({}, 1, True), (limits, 1.25, False), (limits, 1.26, True)):
        errors = timing_errors(measured, limits, base, {"loop": ratio}, unit="ms", limits_path=LIMITS)
        assert bool(errors) == fails
    assert median_paired_ratio([10, 20, 10, 10, 20], [12, 24, 16, 12, 30]) == 1.2


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=ROOT / BUILD / "cjsh",
                        help="Measure this cjsh executable.")
    parser.add_argument("--limits", type=Path, default=ROOT / LIMITS,
                        help="Read the current ceilings from this CSV file.")
    parser.add_argument("--output", type=Path, default=ROOT / BUILD / "release-timings.csv",
                        help="Write the fastest CPU times to this CSV file.")
    parser.add_argument("--jobs", type=int, default=2, help="Limit workers for the base build.")
    parser.add_argument("--self-test", action="store_true", help="Check the ratchet without a build.")
    args = parser.parse_args(argv)
    if args.self_test:
        self_test()
        return 0
    if args.jobs < 1:
        parser.error("--jobs must exceed zero.")
    if not hasattr(os, "wait4"):
        parser.error("CPU measurements require os.wait4.")
    report = []
    try:
        passed = check(args, report)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report.append(f"Cannot check release CPU timings. {error}")
        passed = False
    print("\n".join(report), flush=True)
    if path := os.getenv("GITHUB_STEP_SUMMARY"):
        with Path(path).open("a", encoding="utf-8") as summary:
            print("### Release CPU timing ratchet\n", file=summary)
            for line in report:
                print(f"- {line}", file=summary)
    return int(not passed)


if __name__ == "__main__":
    sys.exit(main())
