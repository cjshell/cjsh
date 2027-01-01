#!/usr/bin/env python3

# test_release_timing_ratchet.py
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

"""Check release workload measurement and the CPU timing rules."""

from contextlib import nullcontext, redirect_stdout
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import call, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import release_timing_ratchet as release
import timing_ratchet as ratchet


class ReleaseTimingTests(unittest.TestCase):
    def test_limits_cover_the_native_workloads(self):
        limits = release.parse_limits((release.ROOT / release.LIMITS).read_text())
        self.assertEqual(tuple(limits), release.WORKLOADS)
        for name in limits:
            self.assertTrue(release.timer.get_shell_command(release.timer.NATIVE, name))
            self.assertIn("stdout", release.timer.EXPECTED_OUTPUTS[name])

    def test_reject_invalid_limits(self):
        for row in ("", "loop,0", "loop,-1", "loop,nan", "loop,inf", ",1", "loop,1,2",
                    "loop,1\nloop,1"):
            with self.subTest(row=row), self.assertRaises(ValueError):
                release.parse_limits(f"{release.HEADER}\n{row}")
        with self.assertRaises(ValueError):
            release.parse_limits("workload,seconds\nloop,1")

    def test_validate_warm_and_select_fastest_cpu_sum(self):
        binary = Path("/test/cjsh")
        command = release.timer.get_shell_command(release.timer.NATIVE, "loop")
        samples = [release.timer.RunMetrics(*row, 0) for row in (
            (1, 0.1, 0.1), (10, 1, 7), (20, 3, 2), (6, 5, 1),
        )]
        with patch.object(release.timer, "validate_command_output", return_value=(True, "")) as validate, \
                patch.object(release.timer, "run_command_with_timing", side_effect=samples) as run:
            self.assertEqual(release.measure(binary, "loop"), 5)
            validate.assert_called_once_with(str(binary), command, "loop")
            self.assertEqual(run.call_args_list, [call(str(binary), command)] * 4)

    def test_failed_validation_prevents_timing(self):
        with patch.object(release.timer, "validate_command_output", return_value=(False, "wrong output")), \
                patch.object(release.timer, "run_command_with_timing") as run:
            with self.assertRaisesRegex(ValueError, "wrong output"):
                release.measure(Path("cjsh"), "loop")
            run.assert_not_called()

    def test_reject_invalid_cpu_time(self):
        for value in (0, -1, float("nan"), float("inf")):
            sample = release.timer.RunMetrics(1, value, 0, 0)
            with patch.object(release.timer, "run_command_with_timing", return_value=sample), \
                    self.assertRaises(ValueError):
                release.cpu_ms(Path("cjsh"), "command")

    def test_compare_at_wait4_precision(self):
        sample = release.timer.RunMetrics(1, 0.1, 0.2, 0)
        with patch.object(release.timer, "run_command_with_timing", return_value=sample):
            self.assertEqual(release.cpu_ms(Path("cjsh"), "command"), 0.3)

    def test_only_unchanged_overruns_can_retry(self):
        base = {"removed": 1, "higher": 1, "lower": 3, "same": 2, "exact": 2}
        limits = {"higher": 2, "lower": 2, "same": 2, "exact": 2, "new": 2, "missing": 2}
        measured = {"higher": 1, "lower": 3, "same": 3, "exact": 2, "new": 3, "extra": 2}
        self.assertEqual(ratchet.retry_keys(measured, limits, base), {"same"})
        self.assertFalse(ratchet.retry_keys(measured, limits, {}))
        errors = ratchet.timing_errors(
            measured, limits, base, {"lower": 1, "same": 1.25, "new": 1},
            unit="ms", limits_path=release.LIMITS,
        )
        self.assertEqual(errors, [
            "higher limit increased from 1 to 2 ms.",
            "removed lost its timing limit.",
            "lower took 3 ms (limit 2 ms).",
            "missing has no measurement.",
            "new took 3 ms (limit 2 ms).",
            f"extra needs a limit in {release.LIMITS}.",
        ])

    def test_alternate_five_pairs_and_compare_each_pair(self):
        checkout = Path("/base")
        previous = checkout / release.BUILD / "cjsh"
        current = Path("/current/cjsh")
        # Warm both binaries. The five current/base ratios are 1.2, 1.2, 3, 1.2 and 3.
        samples = [1, 1, 10, 12, 24, 20, 10, 30, 48, 40, 10, 30]
        with patch.object(release, "base_worktree", return_value=nullcontext(checkout)), \
                patch.object(release.subprocess, "run") as run, \
                patch.object(release.timer, "validate_command_output", return_value=(True, "")), \
                patch.object(release, "cpu_ms", side_effect=samples) as measure:
            self.assertEqual(release.paired_ratios("base", current, {"loop"}, 4), {"loop": 1.2})
        self.assertEqual(run.call_args_list, [
            call(["cmake", "--preset", "release-artifact"], cwd=checkout, check=True),
            call(["cmake", "--build", "--preset", "release-artifact", "--target", "cjsh",
                  "--parallel", "4"], cwd=checkout, check=True),
        ])
        forward = [previous, current]
        reverse = [current, previous]
        self.assertEqual([entry.args[0] for entry in measure.call_args_list],
                         forward + forward + reverse + forward + reverse + forward)

    def test_remove_worktree_after_build_failure(self):
        failure = subprocess.CalledProcessError(1, "cmake")
        with patch.object(subprocess, "run", side_effect=[None, failure, None]) as run:
            with self.assertRaises(subprocess.CalledProcessError):
                release.paired_ratios("base", Path("cjsh"), {"loop"}, 2)
        checkout = run.call_args_list[0].args[0][-2]
        self.assertEqual(run.call_args_list[-1].args[0],
                         ["git", "worktree", "remove", "--force", checkout])

    def test_base_limits_and_zero_revision(self):
        with patch.dict(os.environ, BASE_SHA="0" * 40):
            self.assertEqual(ratchet.base_revision(), "origin/master")
        with patch.object(subprocess, "check_output", side_effect=[b"", b"blob", "workload,cpu_ms\nloop,1"]) as git:
            self.assertEqual(ratchet.read_base_limits("base", release.LIMITS, release.parse_limits), {})
            self.assertEqual(ratchet.read_base_limits("base", release.LIMITS, release.parse_limits), {"loop": 1})
            self.assertEqual(git.call_args.args[0], ["git", "show", f"base:{release.LIMITS}"])

    def test_output_cannot_replace_the_limits(self):
        with tempfile.TemporaryDirectory() as temp, redirect_stdout(io.StringIO()), \
                patch.dict(os.environ, GITHUB_STEP_SUMMARY=""), patch.object(release, "measure") as measure:
            limits = Path(temp) / "limits.csv"
            limits.write_text("workload,cpu_ms\nloop,10\n")
            self.assertEqual(release.main(["--limits", str(limits), "--output", str(limits)]), 1)
            measure.assert_not_called()
            self.assertEqual(limits.read_text(), "workload,cpu_ms\nloop,10\n")

    def test_cli_preserves_measurements_and_summary_on_regression(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            summary = root / "summary"
            summary.write_text("Earlier results\n")
            output = root / "build/results.csv"
            limits = root / "limits.csv"
            limits.write_text("workload,cpu_ms\nloop,10\n")
            args = ["--binary", "/current/cjsh", "--limits", str(limits), "--output", str(output)]
            with patch.dict(os.environ, GITHUB_STEP_SUMMARY=str(summary), BASE_SHA="base"), \
                    patch.object(release, "WORKLOADS", ("loop",)), \
                    patch.object(release, "read_base_limits", return_value={"loop": 10}), \
                    patch.object(release, "measure", return_value=12.345), \
                    patch.object(release, "paired_ratios", return_value={"loop": 1.251}) as compare, \
                    redirect_stdout(io.StringIO()):
                self.assertEqual(release.main(args), 1)
                compare.assert_called_once_with("base", Path("/current/cjsh"), {"loop"}, 2)
                self.assertEqual(output.read_text(), "workload,cpu_ms\nloop,12.345\n")
                self.assertIn("Earlier results\n### Release CPU timing ratchet", summary.read_text())
                self.assertIn("1.251 times the base time", summary.read_text())
                compare.return_value = {"loop": 1.25}
                self.assertEqual(release.main(args), 0)


if __name__ == "__main__":
    unittest.main()
