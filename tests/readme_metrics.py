#!/usr/bin/env python3

# readme_metrics.py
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

"""Measure the README badges on one macOS release build."""

import json
import os
from pathlib import Path
import platform
import re
import shutil
import statistics
import subprocess
import sys
import tempfile

import time_test_binaries as timer


OUTPUT = Path("build/metrics")
SHELLS = {"bash": "Bash", "zsh": "Zsh", "dash": "dash", "fish": "fish"}
WORKLOADS = [item for item in timer.COMMAND_PLAN if item["key"] != "vampire_numbers"]
WARMUP = 5


def badge(name, label, message):
    data = {"schemaVersion": 1, "label": label, "message": message, "color": "087f73"}
    (OUTPUT / f"{name}.json").write_text(json.dumps(data) + "\n")


def rate(passed, failed, skipped):
    if not passed + failed:
        raise ValueError("The suite ran no cases.")
    return f"{passed / (passed + failed):.1%}"


def conformance():
    rows = ["| Dialect | Suite | Passed / run | Skipped | Rate |", "| --- | --- | ---: | ---: | ---: |"]
    for name, label, suite in (("posix", "POSIX", "yash"), ("bash", "Bash", "Oils"),
                               ("native", "Native", "Oils"), ("bash-match", "Bash", "Bash 5.3")):
        with tempfile.TemporaryDirectory() as work:
            if name == "bash-match":
                args = ["tests/bash/test_bash_mode.py", timer.CJSH_BINARY]
                prefix = "BASH_MATCH"
            else:
                directory = "CJSH_OILS_SPEC_DIR" if suite == "Oils" else "CJSH_YASH_SRC_DIR"
                # Oils compares the physical path from pwd -P with the work directory.
                args = ["tests/conformance/run_conformance.py", suite.lower(), "--report-only",
                        "--cjsh", str(Path(timer.CJSH_BINARY).resolve()), "--dialect", name,
                        "--suite-dir", os.environ[directory], "--work", str(Path(work).resolve() / "cases")]
                prefix = "CJSH_TEST_COUNTS"
            run = subprocess.run([sys.executable, "-I", *args], stdout=subprocess.PIPE, text=True)
            print(run.stdout, flush=True)
            match = re.search(rf"^{prefix} passed=(\d+) failed=(\d+) skipped=(\d+)$", run.stdout, re.M)
            if not match or (run.returncode and not (name == "bash-match" and run.returncode == 1)):
                raise RuntimeError(f"Check the {label} results for {suite}.")
            passed, failed, skipped = map(int, match.groups())
            score = rate(passed, failed, skipped)
            badge(name, "Bash stdout + status" if name == "bash-match" else f"{label} · {suite}", score)
            rows.append(f"| {label} | {suite} | {passed:,} / {passed + failed:,} | {skipped} | {score} |")
    return rows


def medians(group):
    row = {("cjsh" if result.shell == timer.NATIVE else result.shell): result.median_ms
           for result in group if len(result.runs) == timer.RUNS}
    if set(row) != {"cjsh", *SHELLS}:
        raise ValueError("Each shell must complete every timing run.")
    return row


def speedup(rows, shell):
    return statistics.geometric_mean(row[shell] / row["cjsh"] for row in rows)


def performance():
    shells = [(timer.NATIVE, timer.CJSH_BINARY)] + [(name, shutil.which(name)) for name in SHELLS]
    results = {}
    rows = []
    table = ["| Task | cjsh | Bash | Zsh | dash | fish |", "| --- | ---: | ---: | ---: | ---: | ---: |"]
    for task in WORKLOADS:
        key = task["key"]
        results[key] = timer.test_command(key, shells, timer.RUNS, WARMUP, jobs=1)
        row = medians(results[key])
        rows.append(row)
        times = " | ".join(f"{row[name]:.2f}" for name in ("cjsh", *SHELLS))
        table.append(f'| {task["description"]} | {times} |')
    timer.write_csv(OUTPUT / "samples.csv", results)
    ratios = []
    for name, label in SHELLS.items():
        ratio = f"{speedup(rows, name):.2f}×"
        badge("vs-" + name, "cjsh vs " + label, ratio)
        ratios.append(ratio)
    table.append("| **Speedup** | 1.00× | " + " | ".join(ratios) + " |")
    return table


def main():
    OUTPUT.mkdir(exist_ok=True, parents=True)
    os.environ["CJSH_BASH_REFERENCE"] = shutil.which("bash")
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    cpu = subprocess.check_output(["sysctl", "-n", "machdep.cpu.brand_string"], text=True).strip()
    versions = subprocess.check_output(["brew", "list", "--versions", "bash", "dash-shell", "fish"], text=True)
    zsh = subprocess.check_output(["zsh", "--version"], text=True).strip()
    report = [
        f"[cjsh {commit[:8]}](https://github.com/cjshell/cjsh/tree/{commit}) · macOS {platform.mac_ver()[0]} · {cpu}",
        "", ", ".join([*versions.strip().splitlines(), zsh]), "",
        *conformance(), "", "### Median elapsed time in milliseconds", "", *performance(),
        "", "[Download all timing samples](../metrics/samples.csv)", "",
    ]
    (OUTPUT / "report.txt").write_text("\n".join(report))


if __name__ == "__main__":
    main()
