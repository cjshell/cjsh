#!/usr/bin/env python3

# test_copyright_year.py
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

"""Check the automated copyright year updater script."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / ".github/scripts/update-copyright-year.py"

SPEC = importlib.util.spec_from_file_location("update_copyright_year", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


def make_notice(prefix: str, year: str, holder: str = "Caden Finley") -> str:
    return f"{prefix} {year} {holder}"


class CopyrightYearTests(unittest.TestCase):
    def _init_repo(self, root: Path) -> None:
        subprocess.check_call(["git", "init", "-q"], cwd=root)

    def _run_script(self, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(SCRIPT), *args],
            capture_output=True,
            text=True,
            check=False,
        )

    def test_updates_all_caden_notice_variants_and_preserves_third_party(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            repo = Path(directory)
            self._init_repo(repo)

            old_year = "2026"
            new_year = "2027"
            header = repo / "header.h"
            help_c = repo / "help.c"
            docs_yml = repo / "mkdocs.yml"
            third_party = repo / "third_party.c"
            binary = repo / "blob.bin"
            untracked = repo / "untracked.txt"

            header.write_bytes(
                (make_notice("Copyright (c)", old_year) + "\r\n").encode("utf-8")
            )
            help_c.write_text(
                f'"{make_notice("copyright (c)", old_year)}.\\n"\n',
                encoding="utf-8",
            )
            docs_yml.write_text(
                f"copyright: '{make_notice('©', old_year)}. Licensed under MIT License.'\n",
                encoding="utf-8",
            )
            third_party.write_text(
                make_notice("Copyright (c)", "2021", "Daan Leijen") + "\n",
                encoding="utf-8",
            )
            binary.write_bytes(
                b"\x00" + make_notice("Copyright (c)", old_year).encode("utf-8")
            )
            untracked.write_text(
                make_notice("Copyright (c)", old_year) + "\n",
                encoding="utf-8",
            )

            subprocess.check_call(
                ["git", "add", "header.h", "help.c", "mkdocs.yml", "third_party.c", "blob.bin"],
                cwd=repo,
            )

            check_before = self._run_script("--repo", str(repo), "--year", new_year, "--check")
            self.assertEqual(check_before.returncode, 1)
            self.assertIn("3 file(s) need copyright year update", check_before.stdout)

            dry_run = self._run_script("--repo", str(repo), "--year", new_year, "--dry-run")
            self.assertEqual(dry_run.returncode, 0)
            self.assertIn("Would update 3 file(s)", dry_run.stdout)
            self.assertIn(old_year, header.read_text(encoding="utf-8"))

            apply_run = self._run_script("--repo", str(repo), "--year", new_year)
            self.assertEqual(apply_run.returncode, 0)
            self.assertIn("Updated 3 file(s)", apply_run.stdout)

            self.assertEqual(
                header.read_bytes(),
                (make_notice("Copyright (c)", new_year) + "\r\n").encode("utf-8"),
            )
            self.assertEqual(
                help_c.read_text(encoding="utf-8"),
                f'"{make_notice("copyright (c)", new_year)}.\\n"\n',
            )
            self.assertEqual(
                docs_yml.read_text(encoding="utf-8"),
                f"copyright: '{make_notice('©', new_year)}. Licensed under MIT License.'\n",
            )
            self.assertEqual(
                third_party.read_text(encoding="utf-8"),
                make_notice("Copyright (c)", "2021", "Daan Leijen") + "\n",
            )
            self.assertEqual(
                binary.read_bytes(),
                b"\x00" + make_notice("Copyright (c)", old_year).encode("utf-8"),
            )
            self.assertEqual(
                untracked.read_text(encoding="utf-8"),
                make_notice("Copyright (c)", old_year) + "\n",
            )

            check_after = self._run_script("--repo", str(repo), "--year", new_year, "--check")
            self.assertEqual(check_after.returncode, 0)

    def test_updates_startup_title(self) -> None:
        # Keep the year apart from the name, so that the script does not rewrite this test.
        year = "2099"
        source = (ROOT / "cjsh-core/src/interactive/main_loop.cpp").read_text(encoding="utf-8")
        updated, _ = MODULE.update_text(source, year)
        self.assertIn(f'Caden J Finley (c) {year}"', updated)
        self.assertNotRegex(updated, rf"Finley \(c\) (?!{year})\d{{4}}")

    def test_excludes_matching_paths_and_directories(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            repo = Path(directory)
            self._init_repo(repo)

            old_year = "2026"
            new_year = "2027"
            workflow = repo / ".github/workflows/ci.yml"
            workflow_sibling = repo / ".github/workflows-extra/note.txt"
            script = repo / ".github/scripts/helper.py"
            license_file = repo / "LICENSE"

            for path in (workflow, workflow_sibling, script, license_file):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(make_notice("Copyright (c)", old_year) + "\n", encoding="utf-8")

            subprocess.check_call(
                [
                    "git",
                    "add",
                    ".github/workflows/ci.yml",
                    ".github/workflows-extra/note.txt",
                    ".github/scripts/helper.py",
                    "LICENSE",
                ],
                cwd=repo,
            )

            apply_run = self._run_script(
                "--repo",
                str(repo),
                "--year",
                new_year,
                "--exclude",
                ".github/workflows/",
                "--exclude",
                "./LICENSE",
            )
            self.assertEqual(apply_run.returncode, 0, apply_run.stderr)
            self.assertIn("Updated 2 file(s)", apply_run.stdout)

            self.assertIn(old_year, workflow.read_text(encoding="utf-8"))
            self.assertIn(old_year, license_file.read_text(encoding="utf-8"))
            self.assertIn(new_year, workflow_sibling.read_text(encoding="utf-8"))
            self.assertIn(new_year, script.read_text(encoding="utf-8"))

            check_excluded = self._run_script(
                "--repo",
                str(repo),
                "--year",
                new_year,
                "--exclude",
                ".github/workflows",
                "--exclude",
                "LICENSE",
                "--check",
            )
            self.assertEqual(check_excluded.returncode, 0, check_excluded.stdout + check_excluded.stderr)

            check_all = self._run_script("--repo", str(repo), "--year", new_year, "--check")
            self.assertEqual(check_all.returncode, 1)
            self.assertIn(".github/workflows/ci.yml", check_all.stdout)
            self.assertIn("LICENSE", check_all.stdout)

    def test_rejects_invalid_year(self) -> None:
        for bad_year in ("2019", "27", "abcd"):
            result = self._run_script("--year", bad_year, "--dry-run")
            self.assertNotEqual(result.returncode, 0, bad_year)

    def test_rejects_invalid_exclude(self) -> None:
        for bad_exclude in (
            "",
            "/",
            ".",
            "/.github/workflows",
            "/etc/passwd",
            "\\LICENSE",
            "C:\\repo\\.github\\workflows",
            "../outside",
            ".github/../workflows",
        ):
            result = self._run_script("--exclude", bad_exclude, "--dry-run")
            self.assertNotEqual(result.returncode, 0, bad_exclude)


if __name__ == "__main__":
    unittest.main()
