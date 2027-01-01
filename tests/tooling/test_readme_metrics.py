#!/usr/bin/env python3

# test_readme_metrics.py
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

import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import readme_metrics as metrics


class ReportTests(unittest.TestCase):
    def test_oils_uses_the_physical_path_for_cd(self):
        def run(args, **kwargs):
            if "--work" in args:
                path = Path(args[args.index("--work") + 1])
                self.assertEqual(path, path.resolve())
            return metrics.subprocess.CompletedProcess(
                args, 0, "CJSH_TEST_COUNTS passed=1 failed=0 skipped=0\nBASH_MATCH passed=1 failed=0 skipped=0"
            )

        with tempfile.TemporaryDirectory() as root:
            alias = Path(root) / "link"
            alias.symlink_to(root, target_is_directory=True)
            with patch.object(tempfile, "tempdir", str(alias)), patch.object(metrics, "OUTPUT", Path(root)), \
                    patch.dict(metrics.os.environ, CJSH_OILS_SPEC_DIR=root, CJSH_YASH_SRC_DIR=root), \
                    patch.object(metrics.subprocess, "run", run):
                metrics.conformance()

    def test_equal_workload_weights_and_slowdowns(self):
        rows = [{"cjsh": 1, "fish": 8}, {"cjsh": 100, "fish": 50}]
        self.assertAlmostEqual(metrics.speedup(rows, "fish"), 2)
        self.assertAlmostEqual(metrics.speedup(rows[1:], "fish"), 0.5)

    def test_comparison_shells(self):
        self.assertEqual(metrics.SHELLS, {"bash": "Bash", "zsh": "Zsh", "fish": "fish"})

    def test_missing_shell_blocks_publication(self):
        with self.assertRaises(ValueError):
            metrics.medians([])

    def test_skips_do_not_change_the_denominator(self):
        self.assertEqual(metrics.rate(9, 1, 3), "90.0%")
        with self.assertRaises(ValueError):
            metrics.rate(0, 0, 3)


if __name__ == "__main__":
    unittest.main()
