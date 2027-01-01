#!/usr/bin/env python3

# test_time_test_binaries.py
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

"""time_test_binaries.py runs every workload in every cjsh dialect."""

import contextlib
import csv
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
import time_test_binaries as timer  # noqa: E402

CJSH = str(Path(sys.argv.pop(1)).resolve())
if len(sys.argv) > 1 and sys.argv[1].startswith("--dialects="):
    ENABLED = sys.argv.pop(1).split("=", 1)[1].split(",")
else:
    ENABLED = timer.compiled_dialects(CJSH)


class TimeTestDialectTests(unittest.TestCase):
    def test_shell_discovery(self):
        self.assertEqual(timer.BASELINE_SHELLS, [
            "cjsh", "bash", "zsh", "dash", "fish", "nu", "osh", "yash", "elvish", "ion", "shed",
        ])
        output = io.StringIO()
        with patch.object(timer, "CJSH_BINARY", CJSH), patch.object(
            timer.shutil, "which", return_value=None
        ), contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            timer.main(["--workload", "exit", "--runs", "1", "--warmup", "0"])
            self.assertIn("Skipping bash", output.getvalue())
            self.assertIn("Skipping dash", output.getvalue())
            for args in (["--shell", "bash"], ["--shell", "dash"], ["--warmup", "-1"]):
                with self.subTest(args=args), self.assertRaises(SystemExit) as error:
                    timer.main(args)
                self.assertEqual(error.exception.code, 2)
            self.assertIn("Cannot find dash on PATH.", output.getvalue())

    def test_new_workloads_check_the_answer(self):
        for key in ("exit", "arithmetic", "parameter_expansion", "command_substitution",
                    "pipeline", "external_commands"):
            with self.subTest(key=key):
                self.assertIn(key, [spec["key"] for spec in timer.COMMAND_PLAN])
                self.assertIn("stdout", timer.EXPECTED_OUTPUTS[key])
                self.assertEqual(timer.get_shell_command("bash", key),
                                 timer.get_shell_command("./cjsh", key))
                valid, _ = timer.validate_command_output(CJSH, "-c 'echo wrong'", key)
                self.assertFalse(valid)

    def test_native_workloads(self):
        for shell in ("dash", "ion", "elvish"):
            for spec in timer.COMMAND_PLAN:
                command = timer.get_shell_command(shell, spec["key"])
                if spec["key"] != "vampire_numbers":
                    self.assertIsNotNone(command)
                    self.assertNotIn("sh -c", command)

    def test_loop_output_checks_each_value(self):
        valid, _ = timer.validate_command_output(
            CJSH, "-c 'i=1; while [ $i -le 5000 ]; do echo 1; i=$((i+1)); done'", "loop"
        )
        self.assertFalse(valid)

    def test_comparison(self):
        output = io.StringIO()
        commands = []
        samples = {}

        def measure(path, command):
            commands.append(command)
            times = [99, 4, 8, 12] if command == "-c 'exit 0'" else [99, 1, 2, 100]
            return timer.RunMetrics(next(samples.setdefault(command, iter(times))), 1, 2, 3)

        with tempfile.TemporaryDirectory() as directory, contextlib.redirect_stdout(output):
            path = Path(directory) / "samples.csv"
            with patch.object(timer, "CJSH_BINARY", CJSH), patch.object(
                timer.shutil, "which", return_value=CJSH
            ), patch.object(
                timer, "run_command_with_timing", side_effect=measure
            ) as timed:
                timer.main(["--shell", "bash", "--workload", "exit", "--warmup", "1",
                            "--runs", "3", "--csv", str(path)])
            with path.open() as stream:
                rows = list(csv.DictReader(stream))
        width = len(ENABLED) + 1
        self.assertEqual(timed.call_count, 4 * width)
        self.assertEqual(commands[width:2 * width], commands[1:width] + commands[:1])
        self.assertEqual(len(rows), 3 * width)
        self.assertEqual({row["workload"] for row in rows}, {"exit"})
        self.assertEqual({row["shell"] for row in rows},
                         {"bash", *(f"./cjsh --dialect {d}" for d in ENABLED)})
        self.assertNotIn(99, [float(row["elapsed_ms"]) for row in rows])
        self.assertIn("4.00x", output.getvalue())
        self.assertIn("100.000", output.getvalue())

    def test_incomplete_samples(self):
        sample = timer.RunMetrics(1, 2, 3, 4)
        with contextlib.redirect_stdout(io.StringIO()), patch.object(
            timer, "run_command_with_timing", side_effect=[sample, subprocess.CalledProcessError(1, "exit")]
        ):
            results = timer.test_command("exit", [(timer.NATIVE, CJSH)], 2, 0, 1)
        self.assertEqual(results, [])

    def test_nearest_rank_and_missing_baseline(self):
        output = io.StringIO()
        result = timer.ShellResult("bash", [timer.RunMetrics(i, 1, 2, 3) for i in range(1, 21)])
        with contextlib.redirect_stdout(output):
            timer.print_summary({"exit": [result]}, {"exit": "Exit"})
        row = output.getvalue().splitlines()[-1].split()
        self.assertEqual(row[:4], ["bash", "10.500", "n/a", "19.000"])

    def test_every_dialect_runs_every_workload(self):
        os.chdir(ROOT)
        # Sanitizers slow each workload.
        timeout = 180 if os.environ.get("CJSH_TEST_SANITIZERS") == "1" else 30
        self.assertEqual(timer.compiled_dialects(CJSH), ENABLED)
        self.assertEqual([d for d in ENABLED if d in {"cjsh", "posix", "bash", "zsh"}],
                         ["cjsh", "posix", "bash", "zsh"])
        for spec in timer.COMMAND_PLAN:
            for dialect in ENABLED:
                key = spec["key"]
                with self.subTest(workload=key, dialect=dialect):
                    command = timer.get_shell_command(f"./cjsh --dialect {dialect}", key)
                    if key == "vampire_numbers" and dialect not in {"cjsh", "bash", "zsh"}:
                        self.assertIsNone(command)
                        continue
                    self.assertTrue(command.startswith(f"--dialect {dialect} "))
                    valid, error = timer.validate_command_output(
                        CJSH, command, key, timeout
                    )
                    self.assertTrue(valid, error)


if __name__ == "__main__":
    unittest.main()
