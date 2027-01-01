#!/usr/bin/env python3

# test_dev_setup.py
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

"""Check developer setup scripts, conformance provisioning, and tools layout."""

from __future__ import annotations

import importlib.util
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET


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

            pins.write_text(f"oils {oils_commit}\nyash {yash_commit}\n", encoding="utf-8")
            (dest / "yash/yash").write_text("#!/bin/sh\necho stale\n", encoding="utf-8")
            forced = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(dest), "--pins", str(pins), "--force"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(forced.returncode, 0, forced.stdout + forced.stderr)
            self.assertIn("fake-yash", (dest / "yash/yash").read_text(encoding="utf-8"))

            non_git = root / "non-git-dest"
            (non_git / "oils").mkdir(parents=True)
            (non_git / "oils/keep.txt").write_text("do not delete\n", encoding="utf-8")
            refused = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(non_git), "--pins", str(pins)],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(refused.returncode, 0)
            self.assertIn("Refusing to overwrite non-Git path", refused.stderr)
            self.assertTrue((non_git / "oils/keep.txt").is_file())

            bad_pins = root / "BAD_PINS"
            bad_pins.write_text(f"oils {oils_commit}\n", encoding="utf-8")
            missing_pin = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--dir", str(dest), "--pins", str(bad_pins)],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(missing_pin.returncode, 1)

            bad_opt = subprocess.run(
                ["sh", str(SETUP_CONFORMANCE), "--unknown-flag"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(bad_opt.returncode, 2)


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

        for distro, expected_tool, expected_pkg in (
            ("fedora", "dnf", "ncurses-devel"),
            ("arch", "pacman", "compiler-rt"),
            ("alpine", "apk", "ncurses-dev"),
        ):
            with self.subTest(distro=distro):
                result = subprocess.run(
                    [bash, str(DEV_SETUP), "--all", "--dry-run", "--yes"],
                    env=dict(os.environ, CJSH_DEV_SETUP_OS="Linux", CJSH_DEV_SETUP_DISTRO=distro),
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn(expected_tool, result.stdout)
                self.assertIn(expected_pkg, result.stdout)
                self.assertIn("setup-conformance.sh", result.stdout)

        unsupported_distro = subprocess.run(
            [bash, str(DEV_SETUP), "--core", "--dry-run"],
            env=dict(os.environ, CJSH_DEV_SETUP_OS="Linux", CJSH_DEV_SETUP_DISTRO="plan9"),
            capture_output=True,
            text=True,
        )
        self.assertEqual(unsupported_distro.returncode, 1)
        self.assertIn("Unsupported Linux distribution", unsupported_distro.stderr)

        unsupported_os = subprocess.run(
            [bash, str(DEV_SETUP), "--core", "--dry-run"],
            env=dict(os.environ, CJSH_DEV_SETUP_OS="MSYS_NT"),
            capture_output=True,
            text=True,
        )
        self.assertEqual(unsupported_os.returncode, 1)
        self.assertIn("Unsupported OS", unsupported_os.stderr)

        unknown_opt = subprocess.run(
            [bash, str(DEV_SETUP), "--unknown-flag"],
            capture_output=True,
            text=True,
        )
        self.assertEqual(unknown_opt.returncode, 2)

    @unittest.skipUnless(shutil.which("bash"), "dev-setup.sh tests require bash.")
    def test_check_docs_sanitizers_and_conformance_profiles(self) -> None:
        bash = shutil.which("bash")
        assert bash is not None
        with tempfile.TemporaryDirectory(prefix="cjsh-profiles-") as directory:
            root = Path(directory).resolve()
            bin_dir = make_fake_bin(root, extra_system_tools=("git",))
            env = {
                "PATH": str(bin_dir),
                "HOME": str(root),
                "CJSH_DEV_SETUP_CONFORMANCE_DIR": str(root / "missing-conformance"),
            }

            san_missing = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--sanitizers"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(san_missing.returncode, 1)
            self.assertIn("FAIL Clang", san_missing.stdout)

            write_executable(bin_dir / "clang", "#!/bin/sh\necho 'clang version 19.0.0'\n")
            write_executable(bin_dir / "clang++", "#!/bin/sh\necho 'clang version 19.0.0'\n")
            san_ok = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--sanitizers"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(san_ok.returncode, 0, san_ok.stdout + san_ok.stderr)
            self.assertIn("OK   Clang", san_ok.stdout)

            docs_missing = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--docs"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(docs_missing.returncode, 1)
            self.assertIn("FAIL MkDocs", docs_missing.stdout)
            self.assertIn("FAIL Node.js", docs_missing.stdout)

            write_executable(bin_dir / "mkdocs", "#!/bin/sh\necho 'mkdocs, version 1.6.1'\n")
            write_executable(bin_dir / "node", "#!/bin/sh\necho 'v22.11.0'\n")
            docs_old_node = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--docs"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(docs_old_node.returncode, 1)
            self.assertIn("FAIL Node.js", docs_old_node.stdout)

            write_executable(bin_dir / "node", "#!/bin/sh\necho 'v24.1.0'\n")
            docs_ok = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--docs"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(docs_ok.returncode, 0, docs_ok.stdout + docs_ok.stderr)
            self.assertIn("OK   MkDocs", docs_ok.stdout)
            self.assertIn("OK   Node.js", docs_ok.stdout)

            conf_missing = subprocess.run(
                [bash, str(DEV_SETUP), "--check", "--conformance"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(conf_missing.returncode, 1)
            self.assertIn("FAIL Conformance", conf_missing.stdout)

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
            cmake_args = root / "cmake-args.txt"
            write_executable(bin_dir / "cmake", f'#!/bin/sh\nprintf "%s\\n" "$*" >> "{cmake_args}"\n')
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
            configure = cmake_args.read_text(encoding="utf-8").splitlines()[0]
            self.assertIn("-DCJSH_DIALECTS=all", configure.split())
            args = log_file.read_text(encoding="utf-8").splitlines()
            self.assertIn("--clang-format", args)
            self.assertIn(str(bin_dir / "clang-format-23"), args)
            self.assertIn("--clang-tidy", args)
            self.assertIn(str(bin_dir / "clang-tidy-23"), args)


class ToolsLayoutTests(unittest.TestCase):
    def test_dev_setup_matches_ci_llvm_fingerprint(self) -> None:
        ci_workflow = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        ci_fpr = re.search(r"test \"\$fingerprint\" = ([0-9A-F]{40})", ci_workflow)
        self.assertIsNotNone(ci_fpr)
        assert ci_fpr is not None
        fingerprint = ci_fpr.group(1)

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


class DemoRenderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        spec = importlib.util.spec_from_file_location("cjsh_demo_render", ROOT / "tools/demos/render.py")
        assert spec is not None and spec.loader is not None
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        cls.render_mod = module

    def test_colors_and_sgr_parsing(self) -> None:
        mod = self.render_mod
        self.assertEqual(mod.xterm256(1), mod.ANSI[1])
        self.assertEqual(mod.xterm256(196), "#ff0000")
        self.assertEqual(mod.xterm256(232), "#080808")
        self.assertEqual(mod.color([38, 5, 196], 0), ("#ff0000", 3))
        self.assertEqual(mod.color([38, 2, 18, 52, 86], 0), ("#123456", 5))

        runs = mod.parse_row("\x1b[1;4:3;38;2;1;2;3mhi\x1b[0m \u6f22")
        self.assertEqual(runs[0][0], 0)
        self.assertEqual(runs[0][1], "hi")
        self.assertEqual(runs[0][2][0], "#010203")
        self.assertIn("b", runs[0][2][2])
        self.assertIn("u", runs[0][2][2])
        # Wide CJK character starts at col 3 (after "hi" + " ") and keeps its own run.
        self.assertEqual(runs[-1][0], 3)
        self.assertEqual(runs[-1][1], "\u6f22")

    def test_render_produces_valid_svg_with_escaped_text(self) -> None:
        mod = self.render_mod
        data = {
            "w": 20,
            "h": 2,
            "end": 2.0,
            "frames": [
                {"t": 0.0, "rows": ["", ""], "cur": False, "cx": 0, "cy": 0},
                {"t": 0.6, "rows": ["\x1b[32m$ echo <a&b>\x1b[0m", ""], "cur": True, "cx": 12, "cy": 0},
                {"t": 1.2, "rows": ["\x1b[32m$ echo <a&b>\x1b[0m", "<a&b>"], "cur": True, "cx": 0, "cy": 1},
            ],
        }
        with tempfile.TemporaryDirectory(prefix="cjsh-demo-svg-") as directory:
            out_path = Path(directory) / "sample.svg"
            mod.render(data, str(out_path))
            svg_text = out_path.read_text(encoding="utf-8")
            self.assertIn("sample.svg", svg_text)
            self.assertIn("MIT License", svg_text)
            self.assertIn("&lt;a&amp;b&gt;", svg_text)
            self.assertEqual(svg_text.count("$ echo"), 1, "draw a row again only after it changes")
            self.assertIn(".reel{animation:1.40s", svg_text, "start with the first output")
            root = ET.fromstring(svg_text)
            self.assertTrue(root.tag.endswith("svg"))

    def test_render_draws_equal_rows_once(self) -> None:
        # Terminals can describe the same visible row with different escape sequences.
        rows = ["\x1b[32mrow\x1b[0m", "other", "\x1b[1m\x1b[0m\x1b[32mrow\x1b[39m \x1b[0m"]
        frames = [{"t": float(t), "rows": [row], "cur": False, "cx": 0, "cy": 0} for t, row in enumerate(rows)]
        with tempfile.TemporaryDirectory(prefix="cjsh-demo-svg-") as directory:
            out_path = Path(directory) / "sample.svg"
            self.render_mod.render({"w": 20, "h": 1, "end": 3.0, "frames": frames}, str(out_path))
            self.assertEqual(out_path.read_text(encoding="utf-8").count(">row</text>"), 1)

    def test_recordings_match_their_scenes(self) -> None:
        spec = importlib.util.spec_from_file_location("cjsh_demo_scenes", ROOT / "tools/demos/scenes.py")
        assert spec is not None and spec.loader is not None
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)

        def ignore(*_args: object, **_options: object) -> None:
            pass

        for name, scene in module.SCENES.items():
            with self.subTest(scene=name):
                self.assertNotIn("agent-mode", scene.get("rc", ""), "show the agent setup in the recording")
                titles: list[str] = []
                scene["run"](typ=ignore, key=ignore, wait=ignore, wait_for=ignore, part=titles.append)
                # The tour shows many features briefly. Every other scene covers one feature in depth.
                if name == "tour":
                    self.assertEqual(titles, [])
                else:
                    self.assertGreaterEqual(len(titles), 4)
                svg = (ROOT / scene["output"]).read_text(encoding="utf-8")
                self.assertIn("Created 2024 @ ", svg, "keep the startup lines in the recording")
                for title in titles:
                    self.assertIn(f"># {title}</text>", svg, "record the scene again")
                self.assertNotIn("<use", svg, "a browser lays out each copy of a row, which delays the first frame")
                rows = re.findall(r'<svg y="[-\d]+" height="(\d+)">(.*?)</svg>', svg)
                self.assertGreater(len(rows), 1)
                for height, reel in rows:
                    offsets, contents = zip(*re.findall(r'<g transform="translate\(0 (\d+)\)">(.*?)</g>', reel))
                    self.assertEqual(len(set(contents)), len(contents), "draw a row again only after it changes")
                    for first, second in zip(offsets, offsets[1:]):
                        self.assertGreater(int(second) - int(first), int(height), "leave a gap between the contents")


if __name__ == "__main__":
    unittest.main()
