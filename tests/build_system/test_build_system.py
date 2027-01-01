#!/usr/bin/env python3

# test_build_system.py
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

from __future__ import annotations

import concurrent.futures
import json
import os
import platform
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from datetime import datetime, timezone
from pathlib import Path
from typing import Mapping


SOURCE_DIR = Path(__file__).resolve().parents[2]
TIMESTAMP_PATTERN = re.compile(r"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$")

METADATA_DEFINITION_KEYS = (
    "CJSH_GIT_HASH",
    "CJSH_GIT_HASH_FULL",
    "CJSH_BUILD_ARCH",
    "CJSH_BUILD_PLATFORM",
    "CJSH_BUILD_TIME",
    "CJSH_BUILD_COMPILER",
    "CJSH_CXX_STANDARD",
    "CJSH_BUILD_TYPE",
)


def parse_cmake_cache(cache_path: Path) -> dict[str, str]:
    cache_values: dict[str, str] = {}
    for raw_line in cache_path.read_text(encoding="utf-8").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or line.startswith("//"):
            continue
        if ":" not in line or "=" not in line:
            continue
        key_with_type, value = line.split("=", 1)
        key, _sep, _value_type = key_with_type.partition(":")
        cache_values[key] = value
    return cache_values


def load_compile_commands_entries(build_dir: Path) -> list[dict[str, object]]:
    compile_commands_path = build_dir / "compile_commands.json"
    if not compile_commands_path.exists():
        raise AssertionError(f"Missing compilation database: {compile_commands_path}")

    entries = json.loads(compile_commands_path.read_text(encoding="utf-8"))
    if not isinstance(entries, list) or not entries:
        raise AssertionError("compile_commands.json was empty")
    return [entry for entry in entries if isinstance(entry, dict)]


def parse_compile_arguments(entry: dict[str, object]) -> list[str]:
    command_args = entry.get("arguments")
    if isinstance(command_args, list):
        return [str(arg) for arg in command_args]

    command = entry.get("command")
    if isinstance(command, str):
        return shlex.split(command)

    raise AssertionError("compile_commands entry did not provide command arguments")


def load_cpp_compile_arguments(build_dir: Path) -> list[str]:
    entries = load_compile_commands_entries(build_dir)

    selected_entry: dict[str, object] | None = None
    fallback_entry: dict[str, object] | None = None

    for entry in entries:
        source_file = Path(str(entry.get("file", "")))
        if source_file.suffix not in {".cpp", ".cc", ".cxx"}:
            continue
        if fallback_entry is None:
            fallback_entry = entry
        source_parts = source_file.parts
        if (
            len(source_parts) >= 3
            and source_parts[-3] == "src"
            and source_parts[-2] == "builtin"
            and source_parts[-1] == "version_command.cpp"
        ):
            selected_entry = entry
            break

    if selected_entry is None:
        selected_entry = fallback_entry
    if selected_entry is None:
        raise AssertionError(
            "No C++ compile command entries found in compile_commands.json"
        )

    return parse_compile_arguments(selected_entry)


def load_compile_arguments_for_source_suffix(
    build_dir: Path,
    source_suffix: str,
) -> list[str]:
    normalized_suffix = source_suffix.replace("\\", "/")
    for entry in load_compile_commands_entries(build_dir):
        source_file = str(entry.get("file", "")).replace("\\", "/")
        if source_file.endswith(normalized_suffix):
            return parse_compile_arguments(entry)

    raise AssertionError(
        "No compile command entry matched source suffix "
        f"'{source_suffix}' in compile_commands.json"
    )


def extract_definitions(args: list[str]) -> dict[str, str]:
    definitions: dict[str, str] = {}
    for arg in args:
        if not arg.startswith("-D"):
            continue
        body = arg[2:]
        if "=" in body:
            key, value = body.split("=", 1)
        else:
            key, value = body, "1"
        if len(value) >= 2 and value[0] == value[-1] and value[0] in {'"', "'"}:
            value = value[1:-1]
        definitions[key] = value
    return definitions


def remove_dirty_suffix(git_hash: str) -> str:
    if git_hash.endswith("-dirty"):
        return git_hash[:-6]
    return git_hash


def expected_platform(system_name: str) -> str:
    if system_name == "Darwin":
        return "apple-darwin"
    if system_name == "Linux":
        return "linux"
    if system_name.lower().startswith("windows"):
        return "windows"
    return "unix"


def expected_arch(system_processor: str, pointer_size: int | None) -> str:
    processor = system_processor.lower()
    if processor in {"aarch64", "arm64"}:
        return "arm64"
    if processor in {"x86_64", "amd64"}:
        return "x86_64"
    if re.match(r"^(i[3-6]86|x86)$", processor):
        return "x86"
    if "ppc" in processor or "power" in processor:
        if pointer_size == 4:
            return "ppc"
        return "ppc64"
    return "unknown"


def write_executable(path: Path, text: str) -> None:
    # The tests run in threads. A process that a thread starts holds each open file of this
    # process until it calls exec, and Linux does not start a script that a process has open
    # for writing. Thus a child process writes the script.
    subprocess.run(["/bin/sh", "-c", 'cat > "$0" && chmod 755 "$0"', str(path)],
                   input=text, encoding="utf-8", check=True)


def create_fake_git_binary(directory: Path) -> Path:
    fake_git_path = directory / "git"
    write_executable(
        fake_git_path,
        """#!/usr/bin/env sh
set -eu

cmd=\"${1:-}\"
arg1=\"${2:-}\"

if [ \"$cmd\" = \"rev-parse\" ] && [ \"$arg1\" = \"--short\" ]; then
    printf '%s\\n' \"${CJSH_FAKE_GIT_SHORT:-fake-short-hash}\"
    exit \"${CJSH_FAKE_GIT_SHORT_EXIT:-0}\"
fi

if [ \"$cmd\" = \"rev-parse\" ] && [ \"$arg1\" = \"HEAD\" ]; then
    printf '%s\\n' \"${CJSH_FAKE_GIT_FULL:-fake-full-hash}\"
    exit \"${CJSH_FAKE_GIT_FULL_EXIT:-0}\"
fi

if [ \"$cmd\" = \"status\" ] && [ \"$arg1\" = \"--porcelain\" ]; then
    printf '%s' \"${CJSH_FAKE_GIT_STATUS:-}\"
    exit \"${CJSH_FAKE_GIT_STATUS_EXIT:-0}\"
fi

exit \"${CJSH_FAKE_GIT_DEFAULT_EXIT:-1}\"
""",
    )
    return fake_git_path


# Keep this count aligned with the CTest PROCESSORS reservation.
TEST_JOBS = 4


def generator_args() -> list[str]:
    if shutil.which("ninja") is not None:
        return ["-G", "Ninja"]
    return []


def configure_cmake(
    source_dir: Path,
    cmake_args: list[str],
    env_overrides: Mapping[str, str] | None = None,
    parent_dir: Path | None = None,
) -> Path:
    build_dir = Path(tempfile.mkdtemp(prefix="cjsh-build-system-test-", dir=parent_dir))
    command = ["cmake", "-S", str(source_dir), "-B", str(build_dir), *cmake_args]
    env = os.environ.copy()
    if env_overrides:
        env.update(env_overrides)

    completed = subprocess.run(
        command,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        check=False,
    )
    if completed.returncode != 0:
        raise AssertionError(
            "CMake configure failed with non-zero exit status\n"
            f"Command: {' '.join(command)}\n"
            f"Output:\n{completed.stdout}"
        )
    return build_dir


class BuildSystemConfigurationTests(unittest.TestCase):
    source_dir: Path = SOURCE_DIR
    _release_tree_lock = threading.Lock()
    _release_tree: Path | None = None

    @classmethod
    def setUpClass(cls) -> None:
        if shutil.which("cmake") is None:
            raise unittest.SkipTest("cmake is not available in PATH")
        if not (cls.source_dir / "CMakeLists.txt").exists():
            raise unittest.SkipTest(
                f"CMakeLists.txt was not found under {cls.source_dir}"
            )

    @classmethod
    def tearDownClass(cls) -> None:
        if cls._release_tree is not None:
            shutil.rmtree(cls._release_tree, True)
            cls._release_tree = None

    def release_tree_definitions(self) -> tuple[Path, list[str], dict[str, str]]:
        # Tests that only read a plain Release tree share one configure.
        cls = type(self)
        with cls._release_tree_lock:
            if cls._release_tree is None:
                cls._release_tree = configure_cmake(
                    self.source_dir, ["-DCMAKE_BUILD_TYPE=Release"]
                )
        args = load_cpp_compile_arguments(cls._release_tree)
        return cls._release_tree, args, extract_definitions(args)

    def configure_project(
        self,
        cmake_args: list[str],
        env_overrides: Mapping[str, str] | None = None,
        parent_dir: Path | None = None,
    ) -> Path:
        build_dir = configure_cmake(self.source_dir, cmake_args, env_overrides, parent_dir)
        self.addCleanup(shutil.rmtree, build_dir, True)
        return build_dir

    def configure_and_get_definitions(
        self,
        cmake_args: list[str],
        env_overrides: Mapping[str, str] | None = None,
        parent_dir: Path | None = None,
    ) -> tuple[Path, dict[str, str]]:
        build_dir = self.configure_project(cmake_args, env_overrides, parent_dir)
        args = load_cpp_compile_arguments(build_dir)
        return build_dir, extract_definitions(args)

    def build_project(
        self, build_dir: Path, target: str, env_overrides: Mapping[str, str], config: str = "Release"
    ) -> None:
        # This build runs inside CTest alongside other suites. A bare --parallel
        # gives Make an unlimited job count and can starve the interactive tests.
        command = [
            "cmake", "--build", str(build_dir), "--config", config,
            "--parallel", str(TEST_JOBS), "--target", target,
        ]
        # ccache hashes paths relative to the source tree and skips cwd hashing.
        # This lets separate worktrees reuse cached objects directly.
        env = dict(
            os.environ,
            CCACHE_BASEDIR=str(self.source_dir),
            CCACHE_NOHASHDIR="1",
        )
        env.update(env_overrides)
        completed = subprocess.run(
            command,
            env=env,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        if completed.returncode != 0:
            raise AssertionError(
                "CMake build failed with non-zero exit status\n"
                f"Command: {' '.join(command)}\n"
                f"Output:\n{completed.stdout}"
            )

    def run_cjsh_command(self, binary: Path, command_text: str) -> str:
        isolated_home = Path(tempfile.mkdtemp(prefix="cjsh-build-metadata-home-"))
        self.addCleanup(shutil.rmtree, isolated_home, True)

        env = os.environ.copy()
        env.update(
            {
                "HOME": str(isolated_home),
                "XDG_CONFIG_HOME": str(isolated_home),
                "CJSH_CI_MODE": "true",
            }
        )

        command = [
            str(binary),
            "--no-source",
            "--no-history",
            "--no-colors",
            "--no-titleline",
            "-c",
            command_text,
        ]
        completed = subprocess.run(
            command,
            env=env,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        if completed.returncode != 0:
            raise AssertionError(
                "Running cjsh command failed with non-zero exit status\n"
                f"Command: {' '.join(command)}\n"
                f"Output:\n{completed.stdout}"
            )
        return completed.stdout

    def fake_git_env(
        self, extra_overrides: Mapping[str, str] | None = None
    ) -> dict[str, str]:
        fake_git_dir = Path(tempfile.mkdtemp(prefix="cjsh-fake-git-"))
        self.addCleanup(shutil.rmtree, fake_git_dir, True)
        create_fake_git_binary(fake_git_dir)

        path_value = os.environ.get("PATH", "")
        env: dict[str, str] = {
            "PATH": f"{fake_git_dir}{os.pathsep}{path_value}"
            if path_value
            else str(fake_git_dir)
        }
        if extra_overrides:
            env.update(extra_overrides)
        return env

    def test_metadata_injection_uses_hash_override(self) -> None:
        forced_hash = "meta-test-hash-123"
        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=Release"],
            env_overrides={"CJSH_GIT_HASH_OVERRIDE": forced_hash},
        )

        for key in METADATA_DEFINITION_KEYS:
            self.assertIn(key, definitions, f"Missing build metadata definition: {key}")

        self.assertEqual(definitions["CJSH_GIT_HASH"], forced_hash)
        self.assertEqual(definitions["CJSH_GIT_HASH_FULL"], forced_hash)
        self.assertEqual(definitions["CJSH_BUILD_TYPE"], "Release")
        self.assertRegex(definitions["CJSH_BUILD_TIME"], TIMESTAMP_PATTERN)

    def test_metadata_definitions_without_override_have_expected_shape(self) -> None:
        _build_dir, _args, definitions = self.release_tree_definitions()

        for key in METADATA_DEFINITION_KEYS:
            self.assertIn(key, definitions, f"Missing build metadata definition: {key}")
            self.assertNotEqual(
                definitions[key], "", f"Build metadata was empty: {key}"
            )

        short_hash = definitions["CJSH_GIT_HASH"]
        full_hash = definitions["CJSH_GIT_HASH_FULL"]

        if short_hash != "unknown":
            self.assertRegex(short_hash, r"^[0-9a-f]{7,40}(-dirty)?$")
        if full_hash != "unknown":
            self.assertRegex(full_hash, r"^[0-9a-f]{40}(-dirty)?$")
        if short_hash != "unknown" and full_hash != "unknown":
            self.assertTrue(
                remove_dirty_suffix(full_hash).startswith(
                    remove_dirty_suffix(short_hash)
                ),
                "Full hash should include the short hash prefix",
            )

    def test_metadata_build_time_is_recent_utc_timestamp(self) -> None:
        _build_dir, _args, definitions = self.release_tree_definitions()

        build_time = definitions["CJSH_BUILD_TIME"]
        self.assertRegex(build_time, TIMESTAMP_PATTERN)

        parsed_time = datetime.strptime(build_time, "%Y-%m-%dT%H:%M:%SZ").replace(
            tzinfo=timezone.utc
        )
        age_seconds = abs((datetime.now(timezone.utc) - parsed_time).total_seconds())
        self.assertLess(
            age_seconds,
            24 * 60 * 60,
            f"Build timestamp looked stale: {build_time}",
        )

    def test_metadata_build_type_relwithdebinfo(self) -> None:
        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=RelWithDebInfo"]
        )
        self.assertEqual(definitions["CJSH_BUILD_TYPE"], "RelWithDebInfo")

    def test_metadata_build_type_minsizerel(self) -> None:
        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=MinSizeRel"]
        )
        self.assertEqual(definitions["CJSH_BUILD_TYPE"], "MinSizeRel")

    def test_metadata_platform_matches_cmake_system_name(self) -> None:
        _build_dir, _args, definitions = self.release_tree_definitions()

        system_name = platform.system()
        self.assertEqual(
            definitions["CJSH_BUILD_PLATFORM"], expected_platform(system_name)
        )

    def test_metadata_arch_matches_cmake_system_processor(self) -> None:
        _build_dir, _args, definitions = self.release_tree_definitions()

        system_processor = platform.machine()
        self.assertNotEqual(system_processor, "")

        expected = expected_arch(system_processor, struct.calcsize("P"))
        self.assertEqual(definitions["CJSH_BUILD_ARCH"], expected)

    @unittest.skipUnless(platform.system() == "Darwin", "Universal2 is macOS-only")
    def test_metadata_arch_reports_universal2_for_fat_macos_build(self) -> None:
        _build_dir, definitions = self.configure_and_get_definitions(
            [
                "-DCMAKE_BUILD_TYPE=Release",
                "-DCMAKE_OSX_ARCHITECTURES=x86_64;arm64",
            ]
        )

        self.assertEqual(definitions["CJSH_BUILD_ARCH"], "universal2")

    @unittest.skipUnless(platform.system() == "Darwin", "Ad hoc signatures are macOS-only")
    def test_adhoc_signature_depends_on_linker_support(self) -> None:
        def signs_binary(build_dir: Path) -> bool:
            link_files = [*build_dir.glob("build.ninja"), *build_dir.rglob("cjsh.dir/link.txt")]
            self.assertTrue(link_files, f"No link commands under {build_dir}")
            has_flag = any("-adhoc_codesign" in path.read_text(encoding="utf-8")
                           for path in link_files)
            tests = subprocess.run(["ctest", "--test-dir", str(build_dir), "-N"],
                                   text=True, capture_output=True, check=True).stdout
            self.assertEqual("macos_code_signature" in tests, has_flag)
            return has_flag

        release_tree, _args, _definitions = self.release_tree_definitions()
        self.assertTrue(signs_binary(release_tree))

        # Linkers from before macOS 11 stop at the option.
        with tempfile.TemporaryDirectory(prefix="cjsh-old-linker-") as directory:
            compiler = Path(directory) / "c++"
            real_compiler = parse_cmake_cache(release_tree / "CMakeCache.txt")["CMAKE_CXX_COMPILER"]
            write_executable(compiler, f"""#!/bin/sh
case "$*" in
*-adhoc_codesign*)
    echo "ld: unknown option: -adhoc_codesign" >&2
    exit 1
    ;;
esac
exec {shlex.quote(real_compiler)} "$@"
""")
            build_dir = self.configure_project(
                ["-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_CXX_COMPILER={compiler}"]
            )
            self.assertFalse(signs_binary(build_dir))

    def test_metadata_compiler_and_standard_are_populated(self) -> None:
        build_dir, _args, definitions = self.release_tree_definitions()
        cache = parse_cmake_cache(build_dir / "CMakeCache.txt")

        compiler_string = definitions["CJSH_BUILD_COMPILER"]
        self.assertNotEqual(compiler_string, "unknown")
        self.assertNotEqual(compiler_string.strip(), "")

        compiler_id = cache.get("CMAKE_CXX_COMPILER_ID")
        if compiler_id:
            self.assertIn(compiler_id, compiler_string)

        configured_standard = cache.get("CMAKE_CXX_STANDARD")
        if configured_standard:
            self.assertEqual(definitions["CJSH_CXX_STANDARD"], configured_standard)
        else:
            self.assertEqual(definitions["CJSH_CXX_STANDARD"], "17")

    def available_dialects(self) -> set[str]:
        modules = self.source_dir / "cjsh-core/src/dialect/modules"
        return {path.parent.name for path in modules.glob("*/*_dialect.h")}

    def has_mixed_fixtures(self) -> bool:
        return {"cjsh", "posix", "bash", "zsh"} <= self.available_dialects()

    def test_release_preset_omits_dash_by_default(self) -> None:
        available = self.available_dialects()
        if "dash" not in available:
            self.skipTest("Dash module is absent")
        modules = self.source_dir / "cjsh-core/src/dialect/modules"
        defaults = {name for name in available if not (modules / name / "release-opt-in").exists()}
        self.assertNotIn("dash", defaults)
        self.assertLessEqual(available & {"cjsh", "posix", "bash", "zsh"}, defaults)
        with tempfile.TemporaryDirectory(prefix="cjsh-release-dialects-") as directory:
            def configure(name, *options):
                build = Path(directory) / name
                subprocess.run(["cmake", *options, "-S", str(self.source_dir), "-B", str(build),
                                "-DCJSH_BUILD_TESTS=OFF", "-DCJSH_REQUIRE_CONFORMANCE=OFF"],
                               check=True, capture_output=True, timeout=60)
                profiles = build / "modules/cjsh-core/include/dialect_profiles.inc"
                return set(re.findall(r'module_profile\(\w+, "(\w+)"\)', profiles.read_text()))

            self.assertEqual(configure("plain", *generator_args()), defaults)
            self.assertEqual(configure("plain", "-DCMAKE_BUILD_TYPE=Debug"), available)
            self.assertEqual(configure("plain", "-DCMAKE_BUILD_TYPE=Release"), defaults)
            self.assertEqual(configure("artifact", "--preset", "release-artifact"), defaults)
            self.assertEqual(configure("release", "--preset", "release"), defaults)
            entries = load_compile_commands_entries(Path(directory) / "release")
            self.assertFalse(any("/dialect/modules/dash/" in str(item["file"])
                                 for item in entries))
            self.assertEqual(configure("release", "--preset", "release", "-DCJSH_DIALECTS=all"),
                             available)
            self.assertEqual(configure("release", "--preset", "release"), defaults)
            if shutil.which("ninja"):
                self.assertEqual(configure("multi", "-G", "Ninja Multi-Config"), defaults)
                self.assertEqual(configure("multi", "-DCMAKE_CONFIGURATION_TYPES=Debug"), available)
                self.assertEqual(configure("multi", "-DCMAKE_CONFIGURATION_TYPES=Debug;RELEASE"), defaults)

    def test_dialect_workloads_run_in_isolation(self) -> None:
        if not self.has_mixed_fixtures():
            self.skipTest("The benchmark uses all four original dialects.")
        build = self.configure_project([*generator_args(), "-DCJSH_BUILD_TESTS=ON",
                                        "-DBUILD_TESTING=ON", f"-DPython3_EXECUTABLE={sys.executable}"])
        command = ["ctest", "--test-dir", str(build), "--show-only=json-v1",
                   "-R", "^time_test_dialect_tests$"]
        tests = json.loads(subprocess.check_output(command, timeout=60))["tests"]
        self.assertEqual(len(tests), 1)
        properties = {item["name"]: item["value"] for item in tests[0]["properties"]}
        self.assertTrue(properties.get("RUN_SERIAL"))

    def test_dialect_groups(self) -> None:
        build, _, _ = self.release_tree_definitions()
        result = subprocess.check_output(
            ["ctest", "--test-dir", str(build), "--show-only=json-v1", "-R", "^shell_dialect_tests"],
            text=True,
        )
        tests = json.loads(result)["tests"]
        groups = ("runtime", "command", "file", "stdin", "eval", "dot") if self.has_mixed_fixtures() else ()
        self.assertCountEqual([test["name"] for test in tests],
                              [f"shell_dialect_tests.{group}" for group in groups])
        for test in tests:
            properties = {item["name"]: item["value"] for item in test["properties"]}
            self.assertGreater(properties.get("COST", 0), 0, test["name"])

    def test_dialect_modules_are_independent(self) -> None:
        source = self.source_dir / "cjsh-core/src"
        modules = source / "dialect/modules"
        providers = self.available_dialects()
        self.assertTrue(providers)
        for path in source.rglob("*"):
            if path.suffix not in {".cpp", ".h"} or path.is_relative_to(modules):
                continue
            text = path.read_text(encoding="utf-8")
            for include in re.findall(r'^#include "([^"]+)"', text, re.MULTILINE):
                self.assertNotIn("dialect/modules/", include, str(path))
            for selector in re.findall(r"ShellDialect::(\w+)", text):
                self.assertNotIn(selector.lower(), providers, str(path))

    def test_dialect_sources_follow_selection(self) -> None:
        source = self.source_dir / "cjsh-core/src/dialect/modules"
        for name in sorted(self.available_dialects()):
            with self.subTest(name=name):
                build_dir = self.configure_project(
                    [*generator_args(), "-DCJSH_BUILD_TESTS=OFF", f"-DCJSH_DIALECTS={name}"]
                )
                entries = load_compile_commands_entries(build_dir)
                module = source / name
                expected = set(module.rglob("*.cpp")) - set(module.glob("test_*.cpp"))
                sources = {Path(str(entry["file"])) for entry in entries}
                self.assertEqual({path for path in sources if path.is_relative_to(source)}, expected)
                for arg in load_cpp_compile_arguments(build_dir):
                    self.assertFalse(Path(arg.removeprefix("-I")).is_relative_to(source), arg)

    def test_dialect_exclusions_follow_reconfiguration(self) -> None:
        modules = self.source_dir / "cjsh-core/src/dialect/modules"
        selected = min(self.available_dialects())
        build = self.configure_project(
            [*generator_args(), "-DCJSH_BUILD_TESTS=ON", f"-DCJSH_DIALECTS={selected}"]
        )
        manifest = build / "dialect_exclusions.txt"
        excluded = set(map(Path, manifest.read_text(encoding="utf-8").splitlines()))
        expected = {path for path in modules.rglob("*") if path.suffix in {".cpp", ".h"}
                    and not path.is_relative_to(modules / selected)}
        self.assertEqual({path for path in excluded if path.is_relative_to(modules)}, expected)
        self.assertTrue(all(path.is_relative_to(self.source_dir / "tests") for path in excluded - expected))
        self.assertIn(self.source_dir / "tests/core/test_syntax_parser.cpp", excluded)
        self.assertNotIn(self.source_dir / "tests/runner/run_test.c", excluded)

        subprocess.run(["cmake", "-S", str(self.source_dir), "-B", str(build), "-DCJSH_DIALECTS=all"],
                       check=True, capture_output=True, timeout=60)
        restored = set(map(Path, manifest.read_text(encoding="utf-8").splitlines()))
        self.assertFalse(restored & expected)
        self.assertEqual(restored, set() if self.has_mixed_fixtures() else excluded - expected)

    def test_discover_and_remove_dialect(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cjsh-dialect-example-") as directory:
            root = Path(directory)
            source = root / "source"
            source.mkdir()
            shutil.copyfile(self.source_dir / "CMakeLists.txt", source / "CMakeLists.txt")
            for name in ("cmake", "cjsh-core", "cjsh-isocline"):
                shutil.copytree(self.source_dir / name, source / name)
            modules = source / "cjsh-core/src/dialect/modules"
            module = Path(tempfile.mkdtemp(prefix="probe_", dir=modules))
            name = module.name
            selector = "ShellDialect::" + name.capitalize()
            profile = name + "_dialect"
            header = module / f"{profile}.h"
            header.write_text(
                '#pragma once\n#include "dialect_profile.h"\nnamespace config {\n'
                f'inline constexpr DialectProfile {profile}{{\n'
                f'    {selector}, "{name}", "Probe", "Use the test dialect", "{name}-sh"}};\n}}\n',
                encoding="utf-8",
            )
            implementation = module / "probe.cpp"
            implementation.write_text(
                '#include "dialect_registry.h"\n'
                f'static_assert(config::dialect_profile(config::{selector}).id == config::{selector});\n',
                encoding="utf-8",
            )
            probe = module / "test_probe.cpp"
            probe.write_text("int main() { return 0; }\n", encoding="utf-8")
            (module / "test_script.py").write_text("raise SystemExit(0)\n", encoding="utf-8")
            (module / "test_modes.py").write_text("raise SystemExit(0)\n", encoding="utf-8")
            groups = ("COMMAND", "source", "NAME")
            (module / "test_modes.groups").write_text("\n".join(groups) + "\n", encoding="utf-8")
            build = configure_cmake(source, [*generator_args(), "-DCJSH_BUILD_TESTS=OFF"], parent_dir=root)
            self.assertNotIn(str(probe), [item["file"] for item in load_compile_commands_entries(build)])
            registry = build / "modules/cjsh-core/include/dialect_profiles.inc"
            self.assertIn(f"{profile},", registry.read_text())
            commands = [entry for entry in load_compile_commands_entries(build)
                        if entry["file"] == str(implementation)]
            self.assertTrue(commands)
            # Compile only the probe with the same flags as the rest of the shell.
            command = commands[0]
            subprocess.run(parse_compile_arguments(command), cwd=command["directory"], check=True, timeout=90)
            # Check the primary selector before the runner or the documentation uses it.
            valid = header.read_text(encoding="utf-8")
            header.write_text(valid.replace(f'"{name}"', '"different"'), encoding="utf-8")
            invalid = subprocess.run(parse_compile_arguments(command), cwd=command["directory"],
                                     capture_output=True, timeout=90)
            self.assertNotEqual(invalid.returncode, 0)
            header.write_text(valid, encoding="utf-8")

            def registered_tests() -> dict[str, list[str]]:
                result = subprocess.run(["ctest", "--test-dir", str(build), "--show-only=json-v1"],
                                        text=True, capture_output=True, check=True, timeout=60)
                return {test["name"]: test["command"] for test in json.loads(result.stdout)["tests"]
                        if test["name"].startswith(name + ".")}

            shutil.copytree(self.source_dir / "tests", source / "tests")
            subprocess.run(["cmake", "-S", str(source), "-B", str(build),
                            "-DCJSH_BUILD_TESTS=ON", "-DBUILD_TESTING=ON",
                            f"-DPython3_EXECUTABLE={sys.executable}"],
                           check=True, capture_output=True, timeout=60)
            subprocess.run(["cmake", "--build", str(build), "--target", "cjsh_test_runner",
                            "--parallel", "1"], check=True, capture_output=True, timeout=60)
            registered = registered_tests()
            grouped = {name + ".modes." + group: group for group in groups}
            self.assertEqual(set(registered), {name + ".probe", name + ".script", *grouped})
            for test, group in grouped.items():
                self.assertEqual(registered[test][-1], group)
            probes = [entry for entry in load_compile_commands_entries(build)
                      if entry["file"] == str(probe)]
            self.assertEqual(len(probes), 1)
            self.assertIn(f"cjsh_test_{name}_probe.dir", " ".join(parse_compile_arguments(probes[0])))

            shutil.rmtree(module)
            subprocess.run(["cmake", "-S", str(source), "-B", str(build)],
                           check=True, capture_output=True, timeout=60)
            self.assertNotIn(f"{profile},", registry.read_text())
            sources = {entry["file"] for entry in load_compile_commands_entries(build)}
            self.assertNotIn(str(implementation), sources)
            self.assertNotIn(str(probe), sources)
            self.assertEqual(registered_tests(), {})

    def test_reject_empty_dialect_selection(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cjsh-dialects-") as directory:
            with self.assertRaisesRegex(AssertionError, "Select at least one shell dialect"):
                self.configure_project(["-DCJSH_DIALECTS="], parent_dir=Path(directory))

    def test_reject_unknown_dialect(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cjsh-dialects-") as directory:
            with self.assertRaisesRegex(AssertionError, "Unknown dialect.*missing"):
                self.configure_project(["-DCJSH_DIALECTS=missing"], parent_dir=Path(directory))

    def test_metadata_isolated_to_version_command(self) -> None:
        build_dir = self.configure_project(
            [
                "-DCMAKE_BUILD_TYPE=Release",
                "-DCJSH_BUILD_TESTS=ON",
                "-DBUILD_TESTING=ON",
            ],
            env_overrides={"CJSH_GIT_HASH_OVERRIDE": "isolated-meta-hash"},
        )

        version_definitions = extract_definitions(
            load_compile_arguments_for_source_suffix(
                build_dir,
                "cjsh-core/src/builtin/version_command.cpp",
            )
        )
        all_metadata_keys = (
            *METADATA_DEFINITION_KEYS,
            "CJSH_VERSION_BASE",
            "CJSH_PRE_RELEASE",
        )
        for key in all_metadata_keys:
            self.assertIn(key, version_definitions, f"Missing metadata definition: {key}")

        other_sources = (
            "cjsh-core/src/builtin/builtin.cpp",
            "cjsh-isocline/src/core/isocline.c",
            "tests/fuzz/parser_fuzzer.cpp",
        )
        if self.has_mixed_fixtures():
            other_sources += ("tests/completions/test_completions.cpp",)
        for source_suffix in other_sources:
            definitions = extract_definitions(
                load_compile_arguments_for_source_suffix(build_dir, source_suffix)
            )
            for key in all_metadata_keys:
                self.assertNotIn(
                    key,
                    definitions,
                    f"Volatile metadata leaked into {source_suffix}: {key}",
                )

    @unittest.skipUnless(
        shutil.which("ccache") and shutil.which("ninja"),
        "Cross-worktree ccache launcher check requires ccache and ninja",
    )
    def test_ccache_launcher_enables_cross_worktree_reuse(self) -> None:
        build_dir = self.configure_project(
            ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"],
            env_overrides={
                "CMAKE_C_COMPILER_LAUNCHER": "",
                "CMAKE_CXX_COMPILER_LAUNCHER": "",
            },
        )
        ninja_rules = (build_dir / "build.ninja").read_text(encoding="utf-8")
        self.assertIn(f"CCACHE_BASEDIR={self.source_dir.resolve()}", ninja_rules)
        self.assertIn("CCACHE_NOHASHDIR=1", ninja_rules)
        self.assertIn("CCACHE_SLOPPINESS=", ninja_rules)

    @unittest.skipUnless(shutil.which("bash") and shutil.which("git"), "Local CI needs Bash and Git.")
    def test_local_ci_finds_llvm_and_preserves_conformance_paths(self) -> None:
        with tempfile.TemporaryDirectory(prefix="cjsh ci ") as directory:
            root = Path(directory).resolve()
            main = root / "main"
            work = root / "work"
            main.mkdir()
            subprocess.run(["git", "init", "-q", "--separate-git-dir", main / ".git", work],
                           check=True)
            (work / "tools").mkdir()
            shutil.copy(self.source_dir / "tools/ci.sh", work / "tools")
            tools = root / "tools"
            tools.mkdir()
            for tool in ("dirname", "git", "grep"):
                (tools / tool).symlink_to(shutil.which(tool))

            def executable(path: Path, command: str) -> None:
                write_executable(path, "#!/bin/sh\nset -eu\n" + command + "\n")

            llvm = root / "llvm/bin"
            llvm.mkdir(parents=True)
            executable(tools / "brew", 'test "$*" = "--prefix llvm@23"\necho "$PWD/../llvm"')
            for tool in ("clang-format", "clang-tidy"):
                executable(llvm / tool, 'echo "LLVM version 23.0"')
            (tools / "clang-format").symlink_to(llvm / "clang-format")

            # Use the real release preset, then stop before the recursive build.
            executable(tools / "cmake", 'test "$1" != --build || exit 42\n'
                       'clang-tidy --version | grep -q "version 23[.]"\n'
                       'PATH="$ORIGINAL_PATH" exec cmake -S "$SOURCE" -B build/release "$@"')
            env = dict(os.environ, ORIGINAL_PATH=os.environ["PATH"], PATH=str(tools),
                       SOURCE=str(self.source_dir.resolve()))
            env.pop("CJSH_OILS_SPEC_DIR", None)
            env.pop("CJSH_YASH_SRC_DIR", None)

            def configure() -> dict[str, str]:
                result = subprocess.run([shutil.which("bash"), "tools/ci.sh"], cwd=work,
                                        env=env, text=True, capture_output=True)
                self.assertEqual(result.returncode, 42, result.stdout + result.stderr)
                return parse_cmake_cache(work / "build/release/CMakeCache.txt")

            oils = main / "build/conformance/oils"
            oils.mkdir(parents=True)
            cache = configure()
            self.assertEqual(cache["CJSH_OILS_SPEC_DIR"], str(oils))
            self.assertEqual(cache["CJSH_YASH_SRC_DIR"], "")

            yash = oils.parent / "yash"
            yash.mkdir()
            executable(tools / "clang-tidy", 'echo "LLVM version 22.0"')
            env["CJSH_OILS_SPEC_DIR"] = str(root / "custom oils")
            cache = configure()
            self.assertEqual(cache["CJSH_OILS_SPEC_DIR"], env["CJSH_OILS_SPEC_DIR"])
            self.assertEqual(cache["CJSH_YASH_SRC_DIR"], str(yash))
            del env["CJSH_OILS_SPEC_DIR"]
            self.assertEqual(configure()["CJSH_OILS_SPEC_DIR"], str(root / "custom oils"))

    @unittest.skipUnless(os.name == "posix", "The external suites require POSIX.")
    def test_release_tests_fail_when_conformance_checkouts_are_missing(self) -> None:
        build_dir = self.configure_project(
            ["--preset", "release", "-DCJSH_OILS_SPEC_DIR=", "-DCJSH_YASH_SRC_DIR="]
        )
        command = ["ctest", "--test-dir", str(build_dir), "-j", "2", "--output-on-failure",
                   "-R", r"^conformance\.(oils|yash|corpus)"]
        if not self.has_mixed_fixtures():
            result = subprocess.run([*command, "-N"], check=True, capture_output=True, text=True)
            self.assertIn("Total Tests: 0", result.stdout)
            return
        subprocess.run(
            ["cmake", "--build", str(build_dir), "--target", "cjsh_test_runner", "--parallel", "2"],
            check=True,
        )
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("6 tests failed out of 6", result.stdout)
        self.assertIn("conformance.oils.bash", result.stdout)
        self.assertIn("sh tools/setup-conformance.sh", result.stdout)
        self.assertIn("-DCJSH_OILS_SPEC_DIR=", result.stdout)
        self.assertIn("-DCJSH_YASH_SRC_DIR=", result.stdout)

    def test_metadata_fake_git_dirty_status_appends_dirty_suffix(self) -> None:
        fake_full_hash = "1234567890abcdef1234567890abcdef12345678"
        fake_short_hash = fake_full_hash[:10]
        env = self.fake_git_env(
            {
                "CJSH_FAKE_GIT_SHORT": fake_short_hash,
                "CJSH_FAKE_GIT_FULL": fake_full_hash,
                "CJSH_FAKE_GIT_STATUS": " M src/cjsh.cpp",
            }
        )

        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=Release"],
            env_overrides=env,
        )

        self.assertEqual(definitions["CJSH_GIT_HASH"], f"{fake_short_hash}-dirty")
        self.assertEqual(definitions["CJSH_GIT_HASH_FULL"], f"{fake_full_hash}-dirty")

    def test_metadata_fake_git_clean_status_has_no_dirty_suffix(self) -> None:
        fake_full_hash = "fedcba9876543210fedcba9876543210fedcba98"
        fake_short_hash = fake_full_hash[:9]
        env = self.fake_git_env(
            {
                "CJSH_FAKE_GIT_SHORT": fake_short_hash,
                "CJSH_FAKE_GIT_FULL": fake_full_hash,
                "CJSH_FAKE_GIT_STATUS": "",
            }
        )

        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=Release"],
            env_overrides=env,
        )

        self.assertEqual(definitions["CJSH_GIT_HASH"], fake_short_hash)
        self.assertEqual(definitions["CJSH_GIT_HASH_FULL"], fake_full_hash)

    def test_metadata_fake_git_failures_fall_back_to_unknown_hashes(self) -> None:
        env = self.fake_git_env(
            {
                "CJSH_FAKE_GIT_SHORT": "abcdef0",
                "CJSH_FAKE_GIT_FULL": "abcdef0123456789abcdef0123456789abcdef01",
                "CJSH_FAKE_GIT_SHORT_EXIT": "1",
                "CJSH_FAKE_GIT_FULL_EXIT": "1",
                "CJSH_FAKE_GIT_STATUS": "",
            }
        )

        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=Release"],
            env_overrides=env,
        )

        self.assertEqual(definitions["CJSH_GIT_HASH"], "unknown")
        self.assertEqual(definitions["CJSH_GIT_HASH_FULL"], "unknown")

    def test_metadata_fake_git_short_hash_failure_keeps_full_hash(self) -> None:
        fake_full_hash = "1234567890abcdef1234567890abcdef12345678"
        env = self.fake_git_env(
            {
                "CJSH_FAKE_GIT_SHORT": "abcdef0",
                "CJSH_FAKE_GIT_FULL": fake_full_hash,
                "CJSH_FAKE_GIT_SHORT_EXIT": "1",
                "CJSH_FAKE_GIT_STATUS": "",
            }
        )

        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=Release"],
            env_overrides=env,
        )

        self.assertEqual(definitions["CJSH_GIT_HASH"], "unknown")
        self.assertEqual(definitions["CJSH_GIT_HASH_FULL"], fake_full_hash)

    def test_metadata_fake_git_full_hash_failure_keeps_short_hash(self) -> None:
        fake_short_hash = "abcdef123"
        env = self.fake_git_env(
            {
                "CJSH_FAKE_GIT_SHORT": fake_short_hash,
                "CJSH_FAKE_GIT_FULL": "1234567890abcdef1234567890abcdef12345678",
                "CJSH_FAKE_GIT_FULL_EXIT": "1",
                "CJSH_FAKE_GIT_STATUS": "",
            }
        )

        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=Release"],
            env_overrides=env,
        )

        self.assertEqual(definitions["CJSH_GIT_HASH"], fake_short_hash)
        self.assertEqual(definitions["CJSH_GIT_HASH_FULL"], "unknown")

    def test_metadata_hash_override_takes_priority_over_git_status(self) -> None:
        forced_hash = "priority-override-hash"
        env = self.fake_git_env(
            {
                "CJSH_FAKE_GIT_SHORT": "aaaaaaaa",
                "CJSH_FAKE_GIT_FULL": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                "CJSH_FAKE_GIT_STATUS": " M src/cjsh.cpp",
                "CJSH_GIT_HASH_OVERRIDE": forced_hash,
            }
        )

        _build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=Release"],
            env_overrides=env,
        )

        self.assertEqual(definitions["CJSH_GIT_HASH"], forced_hash)
        self.assertEqual(definitions["CJSH_GIT_HASH_FULL"], forced_hash)

    def test_runtime_version_fields_match_compiled_metadata(self) -> None:
        # Use the one runtime build to test the complete source package.
        temporary = tempfile.TemporaryDirectory(prefix="cjsh-source-release-")
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        repo = root / "repo"
        repo.mkdir()
        for name in ("CMakeLists.txt", "LICENSE", "THIRD_PARTY_NOTICES", "README.md"):
            shutil.copyfile(self.source_dir / name, repo / name)
        for name in ("cmake", "cjsh-core", "cjsh-isocline", "docs/man", "tests"):
            shutil.copytree(
                self.source_dir / name, repo / name, symlinks=True,
                ignore=shutil.ignore_patterns("node_modules", "__pycache__", "build"),
            )

        def git(*args: str) -> None:
            subprocess.run(["git", *args], cwd=repo, check=True, timeout=30)

        tag = "v9.8.7"
        git("init", "-q")
        git("add", ".")
        git("-c", "user.name=Test", "-c", "user.email=test@example.invalid",
            "commit", "-qm", "source", "--no-gpg-sign")
        git("-c", "tag.gpgsign=false", "tag", tag)
        script = self.source_dir / ".github/scripts/create-source-archive.sh"
        subprocess.run(["sh", str(script), tag, str(root)], cwd=repo, check=True, timeout=30)
        archive = root / f"cjsh-{tag}-source.tar.gz"
        subprocess.run(["tar", "-xzf", str(archive)], cwd=root, check=True, timeout=30)
        self.source_dir = root / f"cjsh-{tag[1:]}"
        self.assertFalse((self.source_dir / ".git").exists())
        metadata_env = {
            "CJSH_RELEASE_TAG": "",
            "CJSH_GIT_HASH_OVERRIDE": "runtime-meta-hash-42",
            "SOURCE_DATE_EPOCH": "1767225600",
        }
        build_dir, definitions = self.configure_and_get_definitions(
            ["-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_DISABLE_FIND_PACKAGE_Git=ON", *generator_args()],
            env_overrides=metadata_env,
            parent_dir=root,
        )
        # CMake can regenerate the build during compilation. It must keep the same metadata.
        self.build_project(build_dir, "rebuild_cache", metadata_env)
        regenerated = extract_definitions(load_cpp_compile_arguments(build_dir))
        for key in METADATA_DEFINITION_KEYS:
            self.assertEqual(regenerated[key], definitions[key], key)
        self.build_project(build_dir, "cjsh", metadata_env)
        stage = root / "stage"
        subprocess.run(
            ["cmake", "--install", str(build_dir), "--prefix", str(stage)], check=True, timeout=30,
        )
        cjsh_binary = stage / "bin/cjsh"
        self.assertEqual(
            (stage / "share/man/man1/cjsh.1").read_bytes(),
            (self.source_dir / "docs/man/cjsh.1").read_bytes(),
        )
        version = subprocess.check_output([str(cjsh_binary), "--version"], text=True, timeout=30)
        self.assertTrue(version.startswith(f"cjsh {tag} (git "), version)
        self.assertNotRegex(version, r"dev|pre-release")

        summary_output = self.run_cjsh_command(cjsh_binary, "version")
        summary_lines = [
            line.strip() for line in summary_output.splitlines() if line.strip()
        ]
        self.assertGreaterEqual(len(summary_lines), 1)

        summary_header = summary_lines[0]
        match = re.match(
            r"^cjsh v.+ \(git ([^)]+)\) \(([^-]+)-([^)]+)\)$", summary_header
        )
        self.assertIsNotNone(match, f"Unexpected version output: {summary_header}")
        assert match is not None
        self.assertEqual(match.group(1), definitions["CJSH_GIT_HASH"])
        self.assertEqual(match.group(2), definitions["CJSH_BUILD_ARCH"])
        self.assertEqual(match.group(3), definitions["CJSH_BUILD_PLATFORM"])

        all_output = self.run_cjsh_command(cjsh_binary, "version -a")
        self.assertIn(f"Build time: {definitions['CJSH_BUILD_TIME']}", all_output)
        self.assertIn(f"Git hash: {definitions['CJSH_GIT_HASH_FULL']}", all_output)
        self.assertIn(f"Compiler: {definitions['CJSH_BUILD_COMPILER']}", all_output)
        self.assertIn(
            f"C++ standard: C++{definitions['CJSH_CXX_STANDARD']}", all_output
        )
        self.assertIn(f"Build type: {definitions['CJSH_BUILD_TYPE']}", all_output)

    def test_edge_case_default_build_type_and_strip_env_override(self) -> None:
        build_dir = self.configure_project([], env_overrides={"CJSH_STRIP_BINARY": "0"})
        cache = parse_cmake_cache(build_dir / "CMakeCache.txt")

        self.assertEqual(cache.get("CJSH_STRIP_BINARY"), "OFF")

        configuration_types = cache.get("CMAKE_CONFIGURATION_TYPES", "")
        if not configuration_types:
            self.assertEqual(cache.get("CMAKE_BUILD_TYPE"), "Release")
            args = load_cpp_compile_arguments(build_dir)
            self.assertIn("-DNDEBUG", args)

    def test_edge_case_cjsh_build_tests_forces_build_testing(self) -> None:
        build_dir = self.configure_project(
            [
                "-DCMAKE_BUILD_TYPE=Release",
                "-DCJSH_BUILD_TESTS=ON",
                "-DBUILD_TESTING=OFF",
            ],
        )
        cache = parse_cmake_cache(build_dir / "CMakeCache.txt")

        self.assertEqual(cache.get("CJSH_BUILD_TESTS"), "ON")
        self.assertEqual(cache.get("BUILD_TESTING"), "ON")

    def test_release_preset_settings(self) -> None:
        _build_dir, args, definitions = self.release_tree_definitions()

        self.assertIn("-O3", args)
        self.assertIn("-DNDEBUG", args)
        self.assertNotIn("-O0", args)
        self.assertNotIn("-O2", args)
        self.assertNotIn("-Oz", args)
        self.assertIn("IC_NO_DEBUG_MSG", definitions)
        self.assertNotIn("DEBUG", definitions)
        self.assertNotIn("CJSH_MINIMAL_BUILD", definitions)
        self.assertEqual(definitions.get("_FORTIFY_SOURCE"), "2")
        self.assertNotIn("-U_FORTIFY_SOURCE", args)

    def test_debug_preset_settings(self) -> None:
        build_dir = self.configure_project(["-DCMAKE_BUILD_TYPE=Debug"])
        args = load_cpp_compile_arguments(build_dir)
        definitions = extract_definitions(args)

        self.assertIn("-O0", args)
        self.assertIn("-g", args)
        self.assertIn("-fsanitize=address", args)
        self.assertIn("-fno-omit-frame-pointer", args)
        self.assertIn(f"-ffile-prefix-map={self.source_dir.resolve()}=.", args)
        self.assertNotIn("-O3", args)
        self.assertIn("CJSH_ENABLE_DEBUG", definitions)
        self.assertNotIn("DEBUG", definitions)
        self.assertNotIn("IC_NO_DEBUG_MSG", definitions)
        self.assertNotIn("NDEBUG", definitions)
        self.assertNotIn("_FORTIFY_SOURCE", definitions)
        self.assertNotIn("-U_FORTIFY_SOURCE", args)

    def test_optimized_sanitizer_debug_settings(self) -> None:
        presets = json.loads((self.source_dir / "CMakePresets.json").read_text(encoding="utf-8"))
        ci_debug = next(
            p for p in presets["configurePresets"] if p["name"] == "ci-linux-clang-debug"
        )
        self.assertEqual(ci_debug["cacheVariables"].get("CJSH_ENABLE_UBSAN"), "ON")
        self.assertEqual(ci_debug["cacheVariables"].get("CJSH_DEBUG_OPTIMIZE"), "ON")

        build_dir = self.configure_project(
            [
                "-DCMAKE_BUILD_TYPE=Debug",
                "-DCJSH_ENABLE_UBSAN=ON",
                "-DCJSH_DEBUG_OPTIMIZE=ON",
            ]
        )
        args = load_cpp_compile_arguments(build_dir)
        self.assertIn("-O1", args)
        self.assertNotIn("-O0", args)
        self.assertIn("-g", args)
        self.assertIn("-fno-omit-frame-pointer", args)
        self.assertIn("-fsanitize=address", args)
        self.assertIn("-fsanitize=undefined", args)
        self.assertIn("-fno-sanitize-recover=undefined", args)
        self.assertIn(f"-ffile-prefix-map={self.source_dir.resolve()}=.", args)

        if self.has_mixed_fixtures():
            result = subprocess.check_output(
                ["ctest", "--test-dir", str(build_dir), "--show-only=json-v1"],
                text=True,
            )
            tests = {
                t["name"]: {item["name"]: item["value"] for item in t["properties"]}
                for t in json.loads(result)["tests"]
            }
            for suite in ("shell.test_tree_execution", "syntax_parser_tests", "completion_latency_tests"):
                if suite in tests:
                    self.assertFalse(tests[suite].get("RUN_SERIAL", False), suite)

    def test_include_dirs_are_sorted(self) -> None:
        _build_dir, args, _definitions = self.release_tree_definitions()
        include_dirs = [arg[2:] for arg in args if arg.startswith("-I")]
        core_src = str((self.source_dir / "cjsh-core/src").resolve())
        core_includes = [path for path in include_dirs if path.startswith(core_src)]
        self.assertGreater(len(core_includes), 1)
        self.assertEqual(core_includes, sorted(core_includes))

        isocline_src = str((self.source_dir / "cjsh-isocline/src").resolve())
        isocline_includes = [path for path in include_dirs if path.startswith(isocline_src)]
        self.assertGreater(len(isocline_includes), 1)
        self.assertEqual(isocline_includes, sorted(isocline_includes))

    def test_minimal_preset_settings(self) -> None:
        build_dir = self.configure_project(
            ["-DCMAKE_BUILD_TYPE=Release", "-DCJSH_MINIMAL_BUILD=ON"],
        )
        args = load_cpp_compile_arguments(build_dir)
        definitions = extract_definitions(args)

        self.assertIn("-Oz", args)
        self.assertNotIn("-O2", args)
        self.assertIn("-DNDEBUG", args)
        self.assertNotIn("CJSH_MINIMAL_BUILD", definitions)
        self.assertNotIn("CJSH_NO_FANCY_FEATURES", definitions)
        self.assertEqual(definitions.get("IC_NO_DEBUG_MSG"), "1")


def resolve_source_dir(argv: list[str]) -> Path:
    if len(argv) >= 2:
        return Path(argv[1]).resolve()
    return SOURCE_DIR


class ConcurrentSuite(unittest.TestSuite):
    """Run each test in a worker thread and report the results in order."""

    def run(self, result: unittest.TestResult, debug: bool = False) -> unittest.TestResult:
        cls = BuildSystemConfigurationTests
        try:
            cls.setUpClass()
        except unittest.SkipTest as skip:
            for test in self:
                result.addSkip(test, str(skip))
            return result

        def run_one(test: unittest.TestCase) -> tuple[unittest.TestResult, float]:
            own_result = unittest.TestResult()
            started = time.monotonic()
            test(own_result)
            return own_result, time.monotonic() - started

        try:
            with concurrent.futures.ThreadPoolExecutor(TEST_JOBS) as pool:
                for test, (own_result, seconds) in zip(self, pool.map(run_one, self)):
                    if own_result.failures:
                        status = "FAIL"
                    elif own_result.errors:
                        status = "ERROR"
                    elif own_result.skipped:
                        status = f"skipped {own_result.skipped[0][1]!r}"
                    else:
                        status = "ok"
                    result.stream.writeln(f"{test} ... {status} ({seconds:.1f}s)")
                    result.testsRun += own_result.testsRun
                    for name in ("failures", "errors", "skipped",
                                 "expectedFailures", "unexpectedSuccesses"):
                        getattr(result, name).extend(getattr(own_result, name))
        finally:
            cls.tearDownClass()
        return result


def main(argv: list[str]) -> int:
    source_dir = resolve_source_dir(argv)
    BuildSystemConfigurationTests.source_dir = source_dir

    tests = unittest.defaultTestLoader.loadTestsFromTestCase(
        BuildSystemConfigurationTests
    )
    # The compile case takes longest. Start it first so the other cases overlap it.
    first = "test_runtime_version_fields_match_compiled_metadata"
    ordered = sorted(tests, key=lambda test: test.id().rpartition(".")[2] != first)
    result = unittest.TextTestRunner(verbosity=2).run(ConcurrentSuite(ordered))
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
