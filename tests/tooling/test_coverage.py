#!/usr/bin/env python3

# test_coverage.py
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

"""Check coverage line counts and comparisons of function timings."""

from contextlib import nullcontext
import importlib.util
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("cjsh_coverage", ROOT / "tests/coverage.py")
coverage = importlib.util.module_from_spec(SPEC)
with patch.object(sys, "path", [str(ROOT / "tests"), *sys.path]):
    SPEC.loader.exec_module(coverage)

SOURCE = """\
#include <assert.h>
#include <sys/wait.h>
#include <unistd.h>

__attribute__((noinline)) static int classify(int n) {
    if (n < 1) {
        return -2;
    }
    assert(n < 10);
    return n + 1;  // hit
}

int main(void) {
    pid_t child = fork();
    if (child < 0) {
        return 2;  // miss
    }
    if (child == 0) {
        for (int i = 1; i <= 4; ++i) {
            if (classify(i) != i + 1) {  // hit
                _exit(1);
            }
        }
        _exit(0);  // hit
    }
    int status;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        return 3;
    }
    return classify(0) != -2;  // hit
}
"""


class CoverageTimingTests(unittest.TestCase):
    def test_compare_each_suite_before_the_runner_speed_changes(self):
        runs = []

        def run(args, **kwargs):
            if args[0] == "cmake":
                return subprocess.CompletedProcess(args, 0)
            binary = args[1]
            build, suite = binary.parents[1], binary.name
            # The runner changes speed after every two executions of a suite binary.
            ns = 10 if len(runs) % 4 < 2 else 20
            runs.append((build, suite))
            if build == coverage.BUILD and suite == "slower":
                ns *= 1.5
            return subprocess.CompletedProcess(args, 0, f"CJSH_METRIC,parse,{suite},{ns}\n")

        suites = ("same", "slower")
        keys = {("parse", suite) for suite in suites}
        with tempfile.TemporaryDirectory() as tmp:
            checkout = Path(tmp) / "base"
            base = checkout / "build/coverage"
            with patch.object(coverage, "base_worktree", return_value=nullcontext(checkout)), \
                    patch.object(coverage, "TIMING_SUITES", suites), \
                    patch.object(subprocess, "run", side_effect=run):
                ratios = coverage.paired_timing_ratios("base", keys)

        self.assertEqual(ratios, {("parse", "same"): 1, ("parse", "slower"): 1.5})
        for suite in suites:
            order = [build for build, name in runs if name == suite]
            self.assertEqual(order, [base, coverage.BUILD, coverage.BUILD, base] * 2 +
                             [base, coverage.BUILD])


class CoveragePresetTests(unittest.TestCase):
    def test_coverage_preset_omits_source_dir_from_compile_flags(self):
        presets = json.loads((ROOT / "CMakePresets.json").read_text())
        configure = next(p for p in presets["configurePresets"] if p["name"] == "coverage")
        cache_vars = configure["cacheVariables"]
        for key in ("CMAKE_C_FLAGS", "CMAKE_CXX_FLAGS"):
            flags = shlex.split(cache_vars[key])
            self.assertIn("-fprofile-instr-generate", flags)
            self.assertNotIn("-fcoverage-mapping", flags)
            self.assertNotIn("-mllvm", flags)
            self.assertNotIn("${sourceDir}", cache_vars[key])
        self.assertNotIn("${sourceDir}", cache_vars["CJSH_COVERAGE_COMPILE_OPTIONS"])
        test_preset = next(p for p in presets["testPresets"] if p["name"] == "coverage")
        self.assertIn("LLVM_PROFILE_FILE", test_preset.get("environment", {}))
        coverage_script = (ROOT / "tests/coverage.py").read_text()
        self.assertIn('env["LLVM_PROFILE_FILE"] = str(PROFILES / "%m%c.profraw")', coverage_script)


@unittest.skipUnless(sys.platform == "darwin", "requires the macOS coverage toolchain")
class CoverageAccountingTests(unittest.TestCase):
    def check_line_counts(self, language, suffix):
        presets = json.loads((ROOT / "CMakePresets.json").read_text())["configurePresets"]
        preset = next(p for p in presets if p["name"] == "coverage")["cacheVariables"]
        compiler = shutil.which(preset[f"CMAKE_{language}_COMPILER"])
        version = subprocess.check_output([compiler, "--version"], text=True) if compiler else ""
        major = re.search(r"clang version (\d+)\.", version)
        if "Apple clang" in version or not major or int(major[1]) < 23:
            self.skipTest("requires upstream Clang 23 or later on PATH")
        llvm_bin = Path(compiler).parent
        flags = shlex.split(preset[f"CMAKE_{language}_FLAGS"])
        compile_options = preset["CJSH_COVERAGE_COMPILE_OPTIONS"].split(";")
        self.assertNotIn("${sourceDir}", preset[f"CMAKE_{language}_FLAGS"])
        with tempfile.TemporaryDirectory(prefix="cjsh coverage ") as tmp:
            root = Path(tmp)
            profiles = root / "build/coverage/profiles"
            profiles.mkdir(parents=True)
            source = root / f"probe.{suffix}"
            source.write_text(SOURCE)
            obj = root / "probe.o"
            binary = root / "probe"
            subprocess.run([compiler, *flags, *compile_options, "-c", source, "-o", obj], check=True)
            subprocess.run(
                [compiler, *flags, "-Werror=unused-command-line-argument", obj, "-o", binary],
                check=True,
            )
            env = os.environ.copy()
            env["LLVM_PROFILE_FILE"] = str(profiles / "%m%c.profraw")
            subprocess.run([binary], check=True, env=env)
            profile = root / "probe.profdata"
            subprocess.run(
                [llvm_bin / "llvm-profdata", "merge", "-sparse", profiles, "-o", profile], check=True
            )
            report = subprocess.check_output(
                [llvm_bin / "llvm-cov", "export", "-format=lcov", f"-instr-profile={profile}", binary],
                text=True,
            )
        counts = {int(n): int(c) for n, c in re.findall(r"^DA:(\d+),(\d+)", report, re.M)}
        self.assertRegex(report, r"(?m)^BRF:[1-9]\d*$")
        for number, line in enumerate(SOURCE.splitlines(), 1):
            if line.endswith(("// hit", "// miss")):
                self.assertEqual(counts[number], int(line.endswith("// hit")), line)

    def test_c_line_counts(self):
        self.check_line_counts("C", "c")

    def test_cpp_line_counts(self):
        self.check_line_counts("CXX", "cpp")

    def test_main_fallback_profile_path_survives_dead_strip_without_env(self):
        presets = json.loads((ROOT / "CMakePresets.json").read_text())["configurePresets"]
        preset = next(p for p in presets if p["name"] == "coverage")["cacheVariables"]
        compiler = shutil.which(preset["CMAKE_CXX_COMPILER"])
        version = subprocess.check_output([compiler, "--version"], text=True) if compiler else ""
        major = re.search(r"clang version (\d+)\.", version)
        if "Apple clang" in version or not major or int(major[1]) < 23:
            self.skipTest("requires upstream Clang 23 or later on PATH")
        llvm_bin = Path(compiler).parent
        flags = shlex.split(preset["CMAKE_CXX_FLAGS"]) + preset["CJSH_COVERAGE_COMPILE_OPTIONS"].split(";")
        with tempfile.TemporaryDirectory(prefix="cjsh coverage fallback ") as tmp:
            root = Path(tmp)
            profiles = root / "profiles"
            profiles.mkdir()
            helper = root / "helper.cpp"
            helper.write_text("int helper_fn(int x) { return x + 1; }\n")
            main_src = root / "main.cpp"
            main_src.write_text("int helper_fn(int); int main() { return helper_fn(1) != 2; }\n")
            helper_obj = root / "helper.o"
            main_obj = root / "main.o"
            binary = root / "probe"
            subprocess.run([compiler, *flags, "-c", helper, "-o", helper_obj], check=True)
            subprocess.run(
                [
                    compiler,
                    *flags,
                    f"-fprofile-instr-generate={profiles}/%m%c.profraw",
                    "-c",
                    main_src,
                    "-o",
                    main_obj,
                ],
                check=True,
            )
            subprocess.run(
                [compiler, "-fprofile-instr-generate", "-Wl,-dead_strip", helper_obj, main_obj, "-o", binary],
                check=True,
            )
            env = os.environ.copy()
            env.pop("LLVM_PROFILE_FILE", None)
            subprocess.run([binary], cwd=root, check=True, env=env)
            self.assertEqual(list(root.glob("*.profraw")), [])
            self.assertTrue(list(profiles.glob("*.profraw")))
            profile = root / "probe.profdata"
            subprocess.run(
                [llvm_bin / "llvm-profdata", "merge", "-sparse", profiles, "-o", profile], check=True
            )
            report = subprocess.check_output(
                [llvm_bin / "llvm-cov", "export", "-format=lcov", f"-instr-profile={profile}", binary],
                text=True,
            )
            self.assertIn("helper.cpp", report)
            self.assertIn("DA:1,1", report)


if __name__ == "__main__":
    unittest.main()
