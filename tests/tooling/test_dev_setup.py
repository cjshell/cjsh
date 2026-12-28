#!/usr/bin/env python3

# test_dev_setup.py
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

"""Check developer setup scripts, conformance provisioning, and devcontainer files."""

from __future__ import annotations

import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
DEV_SETUP = ROOT / "tools/dev-setup.sh"
SETUP_CONFORMANCE = ROOT / "tools/setup-conformance.sh"
LOCAL_CI = ROOT / "tools/ci.sh"


def write_executable(path: Path, content: str) -> None:
    path.write_text(content, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


def make_fake_bin(directory: Path, extra_system_tools: tuple[str, ...] = ()) -> Path:
    bin_dir = directory / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    base_tools = (
        "awk",
        "dirname",
        "grep",
        "head",
        "id",
        "mkdir",
        "rm",
        "sh",
        "uname",
    ) + extra_system_tools
    for tool in base_tools:
        resolved = shutil.which(tool)
        if resolved is not None and not (bin_dir / tool).exists():
            (bin_dir / tool).symlink_to(resolved)
    return bin_dir


class SetupConformanceTests(unittest.TestCase):
    @unittest.skipUnless(
        shutil.which("git") and shutil.which("make") and shutil.which("sh"),
        "setup-conformance.sh tests require git, make, and sh.",
    )
    def test_clones_pinned_repos_builds_yash_and_checks_idempotency(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cjsh-conformance-") as directory:
            root = Path(directory).resolve()
            oils_src = root / "oils-origin"
            yash_src = root / "yash-origin"
            oils_src.mkdir()
            yash_src.mkdir()

            def init_and_commit(repo: Path, files: dict[str, str], exec_files: set[str] = set()) -> str:
                subprocess.run(["git", "init", "-q", "-b", "main"], cwd=repo, check=True)
                subprocess.run(["git", "config", "user.name", "Test"], cwd=repo, check=True)
                subprocess.run(["git", "config", "user.email", "test@example.com"], cwd=repo, check=True)
                for rel, text in files.items():
                    target = repo / rel
                    target.parent.mkdir(parents=True, exist_ok=True)
                    if rel in exec_files:
                        write_executable(target, text)
                    else:
                        target.write_text(text, encoding="utf-8")
                subprocess.run(["git", "add", "."], cwd=repo, check=True)
                subprocess.run(["git", "commit", "-q", "-m", "init"], cwd=repo, check=True)
                return subprocess.check_output(
                    ["git", "rev-parse", "HEAD"], cwd=repo, text=True
                ).strip()

            oils_commit = init_and_commit(oils_src, {"spec/sample.test.sh": "echo ok\n"})
            yash_commit = init_and_commit(
                yash_src,
                {
                    "configure": "#!/bin/sh\nset -eu\ntest \"$1\" = --disable-nls\necho configured > .configured\n",
                    "Makefile": "yash:\n\tprintf '#!/bin/sh\\necho fake-yash\\n' > yash\n\tchmod +x yash\n",
                },
                exec_files={"configure"},
            )

            pins = root / "PINS"
            pins.write_text(f"oils {oils_commit}\nyash {yash_commit}\n", encoding="utf-8")
            dest = root / "out"
            env = dict(
                os.environ,
                CJSH_OILS_REPO_URL=str(oils_src),
                CJSH_YASH_REPO_URL=str(yash_src),
            )
            env.pop("GITHUB_ENV", None)
            env.pop("GITHUB_ACTIONS", None)
            env.pop("RUNNER_TEMP", None)

            before = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(dest), "--pins", str(pins), "--check"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(before.returncode, 0)

            first = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(dest), "--pins", str(pins), "--jobs", "2"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(first.returncode, 0, first.stdout + first.stderr)
            self.assertTrue((dest / "oils/spec/sample.test.sh").is_file())
            self.assertTrue(os.access(dest / "yash/yash", os.X_OK))

            check_ok = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(dest), "--pins", str(pins), "--check"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(check_ok.returncode, 0, check_ok.stdout + check_ok.stderr)

            second = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(dest), "--pins", str(pins)],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(second.returncode, 0, second.stdout + second.stderr)
            self.assertIn("Using existing oils checkout", second.stdout)
            self.assertIn("Using existing yash harness", second.stdout)

            gh_env = root / "github.env"
            gh_run = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(dest), "--pins", str(pins), "--github-env"],
                env=dict(env, GITHUB_ENV=str(gh_env)),
                capture_output=True,
                text=True,
            )
            self.assertEqual(gh_run.returncode, 0, gh_run.stdout + gh_run.stderr)
            gh_text = gh_env.read_text(encoding="utf-8")
            self.assertIn(f"CJSH_OILS_SPEC_DIR={dest / 'oils'}\n", gh_text)
            self.assertIn(f"CJSH_YASH_SRC_DIR={dest / 'yash'}\n", gh_text)

            pins.write_text(f"oils {'0' * 40}\nyash {yash_commit}\n", encoding="utf-8")
            mismatch = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(dest), "--pins", str(pins), "--check"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(mismatch.returncode, 0)
            self.assertIn("FAIL: oils checkout", mismatch.stderr)


class DevSetupTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("bash"), "dev-setup.sh tests require bash.")
    def test_help_and_check_core_versions(self) -> None:
        bash = shutil.which("bash")
        assert bash is not None
        help_run = subprocess.run([bash, str(DEV_SETUP), "--help"], capture_output=True, text=True)
        self.assertEqual(help_run.returncode, 0, help_run.stderr)
        self.assertIn("--core", help_run.stdout)
        self.assertIn("--lint", help_run.stdout)
        self.assertIn("--conformance", help_run.stdout)
        self.assertIn("--check", help_run.stdout)

        with tempfile.TemporaryDirectory(prefix="cjsh-devsetup-") as directory:
            root = Path(directory).resolve()
            bin_dir = make_fake_bin(root)
            env = {
                "PATH": str(bin_dir),
                "HOME": str(root),
            }

            missing = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--core"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(missing.returncode, 1, missing.stdout + missing.stderr)
            self.assertIn("FAIL CMake", missing.stdout)
            self.assertIn("FAIL Ninja", missing.stdout)

            write_executable(bin_dir / "cc", "#!/bin/sh\necho cc\n")
            write_executable(bin_dir / "c++", "#!/bin/sh\necho c++\n")
            write_executable(bin_dir / "cmake", "#!/bin/sh\necho 'cmake version 3.24.4'\n")
            write_executable(bin_dir / "ninja", "#!/bin/sh\necho '1.12.1'\n")
            write_executable(bin_dir / "python3", "#!/bin/sh\necho 'Python 3.9.18'\n")
            write_executable(bin_dir / "git", "#!/bin/sh\necho 'git version 2.45.0'\n")

            old_versions = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--core"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(old_versions.returncode, 1, old_versions.stdout + old_versions.stderr)
            self.assertIn("FAIL CMake", old_versions.stdout)
            self.assertIn("FAIL Python", old_versions.stdout)

            write_executable(bin_dir / "cmake", "#!/bin/sh\necho 'cmake version 3.28.3'\n")
            write_executable(bin_dir / "python3", "#!/bin/sh\necho 'Python 3.13.1'\n")
            good = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--core"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(good.returncode, 0, good.stdout + good.stderr)
            self.assertIn("OK   CMake", good.stdout)
            self.assertIn("OK   Python", good.stdout)

    @unittest.skipUnless(shutil.which("bash"), "dev-setup.sh tests require bash.")
    def test_check_lint_accepts_unsuffixed_and_versioned_llvm23(self) -> None:
        bash = shutil.which("bash")
        assert bash is not None
        with tempfile.TemporaryDirectory(prefix="cjsh-llvm23-") as directory:
            root = Path(directory).resolve()
            bin_dir = make_fake_bin(root)
            env = {"PATH": str(bin_dir), "HOME": str(root)}

            write_executable(bin_dir / "clang-format", "#!/bin/sh\necho 'clang-format version 22.1.0'\n")
            write_executable(bin_dir / "clang-tidy", "#!/bin/sh\necho 'LLVM version 22.1.0'\n")
            wrong = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--lint"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(wrong.returncode, 1, wrong.stdout + wrong.stderr)

            write_executable(bin_dir / "clang-format-23", "#!/bin/sh\necho 'clang-format version 23.0.1'\n")
            write_executable(bin_dir / "clang-tidy-23", "#!/bin/sh\necho 'LLVM version 23.0.1'\n")
            suffixed = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--lint"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(suffixed.returncode, 0, suffixed.stdout + suffixed.stderr)
            self.assertIn("clang-format-23", suffixed.stdout)
            self.assertIn("clang-tidy-23", suffixed.stdout)

    @unittest.skipUnless(shutil.which("bash"), "dev-setup.sh tests require bash.")
    def test_dry_run_for_macos_and_ubuntu(self) -> None:
        bash = shutil.which("bash")
        assert bash is not None

        macos = subprocess.run(
            [bash, str(DEV_SETUP), "--all", "--dry-run"],
            env=dict(os.environ, CJSH_DEV_SETUP_OS="Darwin"),
            capture_output=True,
            text=True,
        )
        self.assertEqual(macos.returncode, 0, macos.stdout + macos.stderr)
        self.assertIn("brew install", macos.stdout)
        self.assertIn("llvm@23", macos.stdout)
        self.assertIn("setup-conformance.sh", macos.stdout)

        ubuntu = subprocess.run(
            [bash, str(DEV_SETUP), "--all", "--dry-run", "--yes"],
            env=dict(
                os.environ,
                CJSH_DEV_SETUP_OS="Linux",
                CJSH_DEV_SETUP_DISTRO="ubuntu",
                CJSH_DEV_SETUP_CODENAME="noble",
            ),
            capture_output=True,
            text=True,
        )
        self.assertEqual(ubuntu.returncode, 0, ubuntu.stdout + ubuntu.stderr)
        self.assertIn("apt-get", ubuntu.stdout)
        self.assertIn("clang-format-23", ubuntu.stdout)
        self.assertIn("clang-tidy-23", ubuntu.stdout)
        self.assertIn("6084F3CF814B57C1CF12EFD515CF4D18AF4F7421", ubuntu.stdout)
        self.assertIn("libclang-rt-dev", ubuntu.stdout)
        self.assertIn("libncurses-dev", ubuntu.stdout)
        self.assertIn("setup-conformance.sh", ubuntu.stdout)

    @unittest.skipUnless(shutil.which("bash"), "tools/ci.sh test requires bash.")
    def test_local_ci_accepts_versioned_llvm23_binaries(self) -> None:
        bash = shutil.which("bash")
        assert bash is not None
        with tempfile.TemporaryDirectory(prefix="cjsh-ci-llvm23-") as directory:
            root = Path(directory).resolve()
            work = root / "work"
            (work / "tools").mkdir(parents=True)
            (work / "tests").mkdir(parents=True)
            shutil.copy(LOCAL_CI, work / "tools/ci.sh")
            bin_dir = make_fake_bin(root, extra_system_tools=("git",))

            write_executable(bin_dir / "clang-format-23", "#!/bin/sh\necho 'clang-format version 23.0.1'\n")
            write_executable(bin_dir / "clang-tidy-23", "#!/bin/sh\necho 'LLVM version 23.0.1'\n")
            write_executable(bin_dir / "cmake", "#!/bin/sh\nexit 0\n")
            write_executable(bin_dir / "ctest", "#!/bin/sh\nexit 0\n")
            log_file = root / "lint-args.txt"
            write_executable(
                bin_dir / "python3",
                f'#!/bin/sh\nif [ "$1" = "tests/lint.py" ]; then printf "%s\\n" "$@" > "{log_file}"; fi\nexit 0\n',
            )

            result = subprocess.run(
                [bash, "tools/ci.sh"],
                cwd=work,
                env={"PATH": str(bin_dir), "HOME": str(root)},
                capture_output=True,
                text=True,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            args = log_file.read_text(encoding="utf-8").splitlines()
            self.assertIn("--clang-format", args)
            self.assertIn(str(bin_dir / "clang-format-23"), args)
            self.assertIn("--clang-tidy", args)
            self.assertIn(str(bin_dir / "clang-tidy-23"), args)


class DevContainerAndToolsLayoutTests(unittest.TestCase):
    def test_devcontainer_matches_ci_llvm_fingerprint_and_conformance_setup(self) -> None:
        config_path = ROOT / ".devcontainer/devcontainer.json"
        dockerfile_path = ROOT / ".devcontainer/Dockerfile"
        self.assertTrue(config_path.is_file(), "Missing .devcontainer/devcontainer.json")
        self.assertTrue(dockerfile_path.is_file(), "Missing .devcontainer/Dockerfile")

        config = json.loads(config_path.read_text(encoding="utf-8"))
        self.assertEqual(config["build"]["dockerfile"], "Dockerfile")
        self.assertEqual(config["postCreateCommand"], "sh tools/setup-conformance.sh")
        self.assertIn("--cap-add=SYS_PTRACE", config["runArgs"])

        ci_workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        ci_fpr = re.search(r"test \"\$fingerprint\" = ([0-9A-F]{40})", ci_workflow)
        self.assertIsNotNone(ci_fpr)
        assert ci_fpr is not None
        fingerprint = ci_fpr.group(1)

        dockerfile = dockerfile_path.read_text(encoding="utf-8")
        self.assertIn("FROM ubuntu:24.04", dockerfile)
        self.assertIn(fingerprint, dockerfile)
        for pkg in ("clang-format-23", "clang-tidy-23", "libclang-rt-dev", "libncurses-dev"):
            self.assertIn(pkg, dockerfile)

        dev_setup = DEV_SETUP.read_text(encoding="utf-8")
        self.assertIn(fingerprint, dev_setup)

    def test_workflows_use_tools_setup_conformance(self) -> None:
        for rel in (
            ".github/workflows/ci.yml",
            ".github/workflows/release.yml",
            ".github/workflows/deploy-docs.yml",
        ):
            text = (ROOT / rel).read_text(encoding="utf-8")
            self.assertIn("tools/setup-conformance.sh", text, rel)
            self.assertNotIn(".github/scripts/setup-conformance.sh", text, rel)
        self.assertFalse((ROOT / ".github/scripts/setup-conformance.sh").exists())
        self.assertFalse((ROOT / "tests/ci.sh").exists())
        self.assertFalse((ROOT / ".github/scripts/demos").exists())

    def test_demos_record_resolves_repo_root(self) -> None:
        record_py = ROOT / "tools/demos/record.py"
        self.assertTrue(record_py.is_file())
        resolved = subprocess.check_output(
            [
                "python3",
                "-c",
                f"import os; p={str(record_py)!r}; print(os.path.abspath(os.path.join(os.path.dirname(p), '..', '..')))",
            ],
            text=True,
        ).strip()
        self.assertEqual(Path(resolved), ROOT.resolve())
        self.assertIn('os.path.join(os.path.dirname(__file__), "..", "..")', record_py.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
