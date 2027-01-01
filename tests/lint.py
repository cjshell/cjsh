#!/usr/bin/env python3

# lint.py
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

"""Check C/C++ formatting and static analysis without modifying source files."""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE_ROOTS = ("cjsh-core", "cjsh-isocline", "tests")
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx"}
HEADER_SUFFIXES = {".h", ".hh", ".hpp", ".hxx"}
CORE_LINE_LIMIT = 2000
# Lower each cap as the file shrinks. Remove the entry when the file meets the limit.
CORE_LINE_EXCEPTIONS = {
    "cjsh-core/src/interactive/completion/cjsh_completions.cpp": 2476,
}
DIALECT_MODULES = "cjsh-core/src/dialect/modules"
# Shared code can name the native dialect and the POSIX standard.
SHARED_DIALECTS = {"cjsh", "posix"}
# These names refer to the hyphen character, not to the Dash shell.
HYPHEN_NAMES = {
    "DashOrNumber", "DoubleDash", "dash_pos", "first_non_dash", "has_dash", "invoked_with_dash_c",
    "options_need_dash", "reject_dash_paths", "running_dash_c", "starts_with_dash",
}
# These counts cover names of one dialect in shared code. Move the code into its module.
# Then lower the count. Remove the entry at zero. Never raise a count.
DIALECT_NAME_EXCEPTIONS = {
    "cjsh-core/src/builtin/cd_command.cpp": 9,
    "cjsh-core/src/builtin/declare_command.cpp": 23,
    "cjsh-core/src/builtin/declare_command.h": 1,
    "cjsh-core/src/builtin/directory_stack_commands.cpp": 16,
    "cjsh-core/src/builtin/job_control_commands.cpp": 52,
    "cjsh-core/src/builtin/printf_command.cpp": 6,
    "cjsh-core/src/builtin/read_command.cpp": 36,
    "cjsh-core/src/builtin/set_command.cpp": 18,
    "cjsh-core/src/builtin/trap_command.cpp": 24,
    "cjsh-core/src/dialect/shell_dialect.cpp": 4,
    "cjsh-core/src/expansion/expansion_engine.cpp": 11,
    "cjsh-core/src/expansion/parameter_expansion_evaluator.cpp": 15,
    "cjsh-core/src/expansion/parameter_expansion_evaluator.h": 4,
    "cjsh-core/src/expansion/parser.cpp": 25,
    "cjsh-core/src/expansion/parser.h": 2,
    "cjsh-core/src/expansion/pattern_matcher.cpp": 27,
    "cjsh-core/src/interactive/completion/builtins_completions_handler.cpp": 2,
    "cjsh-core/src/interactive/prompt.cpp": 1,
    "cjsh-core/src/interactive/prompt.h": 1,
    "cjsh-core/src/interpreter/arithmetic_evaluator.cpp": 6,
    "cjsh-core/src/interpreter/arithmetic_evaluator.h": 1,
    "cjsh-core/src/interpreter/associative_array.cpp": 4,
    "cjsh-core/src/interpreter/interpreter.cpp": 15,
    "cjsh-core/src/interpreter/interpreter.h": 12,
    "cjsh-core/src/interpreter/tree_assignments.cpp": 1,
    "cjsh-core/src/interpreter/tree_compound_executor.cpp": 3,
    "cjsh-core/src/interpreter/tree_executor.cpp": 13,
    "cjsh-core/src/interpreter/tree_executor_internal.h": 4,
    "cjsh-core/src/interpreter/tree_parameter_expansion.cpp": 13,
    "cjsh-core/src/interpreter/tree_word_expansion.cpp": 3,
    "cjsh-core/src/interpreter/tree_word_values.cpp": 4,
    "cjsh-core/src/interpreter/variable_arrays.cpp": 3,
    "cjsh-core/src/interpreter/variable_manager.cpp": 3,
    "cjsh-core/src/parsing/grammar_rules.cpp": 3,
    "cjsh-core/src/parsing/grammar_rules.h": 10,
    "cjsh-core/src/parsing/parser_utils.cpp": 2,
    "cjsh-core/src/parsing/syntax_lexer.cpp": 25,
    "cjsh-core/src/parsing/syntax_parser.cpp": 58,
    "cjsh-core/src/parsing/syntax_parser.h": 4,
    "cjsh-core/src/parsing/syntax_parser_internal.h": 2,
    "cjsh-core/src/parsing/syntax_printer.cpp": 8,
    "cjsh-core/src/parsing/word_scanner.cpp": 1,
    "cjsh-core/src/shell/shell_env.cpp": 8,
    "cjsh-core/src/validation/command_analysis.cpp": 4,
    "cjsh-core/src/validation/validation.cpp": 2,
}
# These implementation fragments require their owner's private types and macros.
# Analyze them through that translation unit, not as independent C programs.
INCLUDED_SOURCES = {
    "cjsh-isocline/src/edit/editline_help.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_menu.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_history.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_command_palette.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_custom_menu.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_completion.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_layout.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_spell.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_prompt.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_refresh.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_ops.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_vi.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_mouse.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_loop.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/editline_api.c": "cjsh-isocline/src/edit/editline.c",
    "cjsh-isocline/src/edit/history_search.c": "cjsh-isocline/src/edit/history.c",
    "cjsh-isocline/src/edit/history_file.c": "cjsh-isocline/src/edit/history.c",
    "cjsh-isocline/src/terminal/bbcode_colors.c": "cjsh-isocline/src/terminal/bbcode.c",
    "cjsh-isocline/src/terminal/term_color.c": "cjsh-isocline/src/terminal/term.c",
}
INCLUDE = re.compile(r"^[ \t]*#[ \t]*(?:include|include_next|import)\b[ \t]*(.?)(.*)$", re.MULTILINE)
HAS_INCLUDE = re.compile(r"__has_include(?:_next)?\s*\(\s*[\"<]([^\">]+)[\">]")
SEARCH_FLAGS = ("-iquote", "-isystem", "-idirafter", "-I")
FORCED_FLAGS = ("-include", "-imacros")
PATH_PREFIX_FLAGS = ("-iquote", "-isystem", "-idirafter", "-include", "-imacros", "-I")
CONFIG_NAMES = (".clang-format", "_clang-format")
# These variables change how the tools find headers and SDKs.
TOOL_ENVIRONMENT = (
    "CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH",
    "SDKROOT", "DEVELOPER_DIR", "MACOSX_DEPLOYMENT_TARGET",
)
# A deferral marker records a defect that the change did not correct.
DEFERRAL = re.compile(r"\b(?i:todo|fixme|shortcut|ponytail)\s*:|\b(?:TODO|FIXME)\b")
# Match comments and literals, so that only code remains.
NON_CODE = re.compile(
    r'R"([^\s()\\]{0,16})\(.*?\)\1"'
    r"|//(?:\\\r?\n|[^\n])*|/\*.*?\*/"
    r'|"(?:\\.|[^"\\\n])*"'
    # A digit separator is not the start of a character literal.
    r"|(?:(?<![0-9A-Fa-f])|(?<=\bu8))'(?:\\.|[^'\\\n])*'",
    re.DOTALL,
)
# A file-name header is a comment line near the start that contains only a file name.
# C and C++ headers put the name on the line after "/*".
NAME_HEADER_SUFFIXES = SOURCE_SUFFIXES | HEADER_SUFFIXES | {".py", ".sh"}
NAME_HEADER = re.compile(
    r"^(?:#|//|/\*|\*)?\s*([\w.+-]+(?:"
    + "|".join(re.escape(suffix) for suffix in sorted(NAME_HEADER_SUFFIXES))
    + r"))\s*$"
)


def discover_files(root: Path) -> list[Path]:
    return sorted(
        path.resolve()
        for directory in SOURCE_ROOTS
        for path in (root / directory).rglob("*")
        if path.is_file() and path.suffix in SOURCE_SUFFIXES | HEADER_SUFFIXES
    )


def analysis_files(build_dir: Path, files: list[Path]) -> list[Path]:
    manifest = build_dir / "dialect_exclusions.txt"
    if not manifest.is_file():
        return files
    excluded = {Path(line).resolve() for line in manifest.read_text(encoding="utf-8").splitlines()}
    return [path for path in files if path not in excluded]


def load_database(build_dir: Path, files: list[Path]) -> dict[Path, dict]:
    database = build_dir / "compile_commands.json"
    if not database.is_file():
        raise ValueError(
            f"Missing {database}; run cmake --preset release first "
            "(CJSH_BUILD_TESTS and CJSH_GENERATE_COMPILE_COMMANDS must be ON)."
        )
    entries = json.loads(database.read_text(encoding="utf-8"))
    if not isinstance(entries, list) or not entries:
        raise ValueError(f"Empty or invalid compilation database: {database}")
    wanted = set(files)
    commands = {}
    for entry in entries:
        directory = Path(entry["directory"])
        if not directory.is_absolute():
            directory = build_dir / directory
        directory = directory.resolve()
        source = (directory / entry["file"]).resolve()
        if source not in wanted:
            continue
        arguments = entry.get("arguments")
        if arguments is None:
            arguments = shlex.split(entry["command"])
        if not isinstance(arguments, list) or not arguments or not all(
            isinstance(arg, str) for arg in arguments
        ):
            raise ValueError(f"Invalid compile arguments for {source}")
        normalized = {
            "directory": str(directory),
            "file": str(source),
            "arguments": list(arguments),
        }
        if source in commands and commands[source] != normalized:
            raise ValueError(f"Multiple compile commands for {source}; use a single-config build.")
        commands[source] = normalized
    return commands


def verify_source_coverage(root: Path, files: list[Path], commands: dict[Path, dict]) -> None:
    missing = []
    for source in files:
        if source.suffix not in SOURCE_SUFFIXES or source in commands:
            continue
        owner_name = INCLUDED_SOURCES.get(source.relative_to(root).as_posix())
        owner = (root / owner_name).resolve() if owner_name else None
        if owner in commands:
            includes = re.findall(r'^\s*#\s*include\s+"([^"]+)"', owner.read_text(), re.MULTILINE)
            if any((owner.parent / name).resolve() == source for name in includes):
                continue
        missing.append(str(source.relative_to(root)))
    if missing:
        raise ValueError(
            "Sources missing from compilation database (reconfigure with tests enabled):\n  "
            + "\n  ".join(missing)
        )


def header_command(header: Path, commands: dict[Path, dict], root: Path) -> dict:
    # Isocline headers and their test headers use the C build; other headers use C++.
    use_c = any(header.is_relative_to(root / directory)
                for directory in ("cjsh-isocline", "tests/isocline"))
    candidates = [
        source for source in commands
        if (source.suffix == ".c") == use_c and source.suffix in SOURCE_SUFFIXES
    ]
    if not candidates:
        raise ValueError(f"No {'C' if use_c else 'C++'} compile command for {header}")
    source = max(
        sorted(candidates),
        key=lambda path: (
            path.with_suffix("") == header.with_suffix(""),
            len(Path(os.path.commonpath([path.parent, header.parent])).parts),
        ),
    )
    entry = commands[source]
    arguments = [entry["arguments"][0]]
    skip_next = False
    for arg in entry["arguments"][1:]:
        if skip_next:
            skip_next = False
            continue
        if arg in {"-o", "-MF", "-MT", "-MQ", "-x"}:
            skip_next = True
        elif arg in {"-c", "-MD", "-MMD", "-MP"}:
            continue
        elif not arg.startswith("-") and (Path(entry["directory"]) / arg).resolve() == source:
            continue
        else:
            arguments.append(arg)
    arguments.extend(["-x", "c-header" if use_c else "c++-header", str(header)])
    return {"directory": entry["directory"], "file": str(header), "arguments": arguments}


def add_macos_sdk(commands: dict[Path, dict]) -> None:
    if platform.system() != "Darwin":
        return
    result = subprocess.run(
        ["xcrun", "--sdk", "macosx", "--show-sdk-path"],
        check=True, capture_output=True, text=True, timeout=30,
    )
    default_sdk = result.stdout.strip()
    for source, entry in commands.items():
        args = entry["arguments"]
        sdk = default_sdk
        for index, arg in enumerate(args):
            if arg in {"-isysroot", "--sysroot"}:
                sdk = args[index + 1]
                break
            if arg.startswith("--sysroot="):
                sdk = arg.split("=", 1)[1]
                break
        else:
            args.extend(["-isysroot", sdk])
        # Homebrew LLVM does not always discover Apple's libc++ headers when
        # CMake's compiler is AppleClang. Keep the configured SDK authoritative.
        cxx = source.suffix in {".cc", ".cpp", ".cxx"} or "c++-header" in args
        if cxx:
            include_dir = Path(sdk) / "usr/include/c++/v1"
            if not include_dir.is_dir():
                raise ValueError(f"Cannot find libc++ headers in SDK: {include_dir}")
            args.extend(["-isystem", str(include_dir)])


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def flag_values(arguments: list[str], flags: tuple[str, ...]) -> list[str]:
    values = []
    for index, arg in enumerate(arguments):
        for flag in flags:
            if arg == flag and index + 1 < len(arguments):
                values.append(arguments[index + 1])
            elif arg.startswith(flag) and arg != flag:
                values.append(arg[len(flag):])
    return values


class Dependencies:
    """Find the project files that a translation unit can read.

    The scan follows every include line, including lines in inactive
    preprocessor branches. It tries each search directory, not only the first
    match. Thus it can find more files than the compiler reads, but never fewer.
    """

    def __init__(self, roots: list[Path]):
        self.roots = roots
        self.scanned: dict[Path, tuple[str, list[str]] | None] = {}
        self.found: dict[Path, bool] = {}
        self.neighbors: dict[tuple[Path, tuple[Path, ...]], list[Path]] = {}

    def scan(self, path: Path) -> tuple[str, list[str]] | None:
        if path not in self.scanned:
            data = path.read_bytes()
            text = data.decode("utf-8", errors="replace")
            names = []
            result: tuple[str, list[str]] | None = (digest(data), names)
            for opener, rest in INCLUDE.findall(text):
                closer = {'"': '"', "<": ">"}.get(opener)
                if closer is None or closer not in rest:
                    # A macro names this include. Text alone cannot show the file.
                    result = None
                    break
                names.append(rest.split(closer, 1)[0])
            if result is not None:
                names.extend(HAS_INCLUDE.findall(text))
            self.scanned[path] = result
        return self.scanned[path]

    def is_project_file(self, path: Path) -> bool:
        if path not in self.found:
            self.found[path] = path.is_file() and any(path.is_relative_to(root) for root in self.roots)
        return self.found[path]

    def files(self, entry: dict) -> dict[str, str] | None:
        """Return a content digest for each project file, or None if the scan is incomplete."""
        directory = Path(entry["directory"])
        arguments = entry["arguments"]
        search = [(directory / value).resolve() for value in flag_values(arguments, SEARCH_FLAGS)]
        pending = [Path(entry["file"])]
        pending += [(directory / value).resolve() for value in flag_values(arguments, FORCED_FLAGS)]
        result = {}
        while pending:
            path = pending.pop()
            if str(path) in result:
                continue
            if not path.is_file():
                result[str(path)] = "missing"
                continue
            scanned = self.scan(path)
            if scanned is None:
                return None
            result[str(path)] = scanned[0]
            pending.extend(self.includes(path, tuple(search)))
        return result

    def includes(self, path: Path, search: tuple[Path, ...]) -> list[Path]:
        key = (path, search)
        if key not in self.neighbors:
            names = self.scan(path)[1]
            self.neighbors[key] = [
                candidate for name in names for base in (path.parent, *search)
                if self.is_project_file(candidate := Path(os.path.normpath(base / name)))
            ]
        return self.neighbors[key]


def config_files(path: Path, names: tuple[str, ...]) -> dict[str, str]:
    found = {}
    for directory in (path.parent, *path.parent.parents):
        for name in names:
            config = directory / name
            if config.is_file():
                found[str(config)] = digest(config.read_bytes())
    return found


def tool_version(tool: str) -> str | None:
    try:
        result = subprocess.run([tool, "--version"], capture_output=True, text=True,
                                errors="replace", timeout=30)
    except (OSError, subprocess.SubprocessError):
        return None
    return result.stdout + result.stderr if result.returncode == 0 else None


def sdk_versions(arguments: list[str]) -> dict[str, str]:
    versions = {}
    for value in flag_values(arguments, ("-isysroot", "--sysroot")):
        sdk = value.removeprefix("=")
        settings = Path(sdk) / "SDKSettings.json"
        versions[os.path.realpath(sdk)] = (
            digest(settings.read_bytes()) if settings.is_file() else "unknown"
        )
    return versions


def cache_key(label: str, command: list[str], files: dict[str, str] | None,
              configs: dict[str, str], extra: object = None) -> str | None:
    """Hash every input that can change the result of one check, or return None."""
    if files is None:
        return None
    return digest(json.dumps({
        "label": label,
        "script": digest(Path(__file__).read_bytes()),
        "command": command,
        "files": files,
        "configs": configs,
        "environment": {name: os.environ.get(name) for name in TOOL_ENVIRONMENT},
        "extra": extra,
    }, sort_keys=True).encode())


def default_cache_dir(root: Path, build_dir: Path) -> Path:
    override = os.environ.get("CJSH_LINT_CACHE_DIR")
    if override:
        return Path(override).expanduser().resolve()
    try:
        result = subprocess.run(
            ["git", "rev-parse", "--path-format=absolute", "--show-toplevel", "--git-common-dir"],
            cwd=root, capture_output=True, text=True, timeout=10,
        )
    except (OSError, subprocess.SubprocessError):
        result = None
    if result is not None and result.returncode == 0:
        lines = [line.strip() for line in result.stdout.splitlines() if line.strip()]
        if len(lines) == 2 and Path(lines[0]).resolve() == root.resolve():
            common_dir = Path(lines[1]).resolve()
            if common_dir.name == ".git":
                return common_dir.parent / "build/lint-cache"
            return common_dir / "lint-cache"
    return build_dir.resolve() / "lint-cache"


def path_replacements(root: Path, build_dir: Path) -> list[tuple[str, str]]:
    pairs: dict[str, str] = {}
    for path, token in ((build_dir, "<build>"), (root, "<root>")):
        for candidate in (path, path.resolve()):
            key = str(candidate).rstrip("/")
            if key and key not in pairs:
                pairs[key] = token
    return sorted(pairs.items(), key=lambda item: len(item[0]), reverse=True)


def normalize_path_text(text: str, replacements: list[tuple[str, str]]) -> str:
    for prefix, token in replacements:
        if text == prefix:
            return token
        if text.startswith(prefix + "/"):
            return token + text[len(prefix):]
    return text


def normalize_arg(arg: str, replacements: list[tuple[str, str]]) -> str:
    normalized = normalize_path_text(arg, replacements)
    if normalized != arg:
        return normalized
    for flag in PATH_PREFIX_FLAGS:
        if arg.startswith(flag) and len(arg) > len(flag):
            tail = arg[len(flag):]
            normalized_tail = normalize_path_text(tail, replacements)
            if normalized_tail != tail:
                return flag + normalized_tail
    if "=" in arg:
        head, sep, tail = arg.partition("=")
        normalized_tail = normalize_path_text(tail, replacements)
        if normalized_tail != tail:
            return head + sep + normalized_tail
    return arg


def normalize_command(command: list[str], replacements: list[tuple[str, str]],
                      temporary: str | None = None) -> list[str]:
    normalized = []
    for index, arg in enumerate(command):
        if temporary is not None and arg == temporary:
            normalized.append("<database>")
            continue
        value = os.path.realpath(arg) if index == 0 else arg
        normalized.append(normalize_arg(value, replacements))
    return normalized


def normalize_entry(entry: dict, replacements: list[tuple[str, str]]) -> dict:
    return {
        "directory": normalize_arg(entry["directory"], replacements),
        "file": normalize_arg(entry["file"], replacements),
        "arguments": [normalize_arg(arg, replacements) for arg in entry["arguments"]],
    }


def normalize_path_map(values: dict[str, str] | None,
                       replacements: list[tuple[str, str]]) -> dict[str, str] | None:
    if values is None:
        return None
    return {
        normalize_path_text(path, replacements): value
        for path, value in values.items()
    }


def cache_marker(cache_dir: Path, label: str, key: str) -> Path:
    return cache_dir / "v2" / label / key[:2] / key


def has_cached_pass(cache_dir: Path, label: str, key: str) -> bool:
    try:
        return cache_marker(cache_dir, label, key).is_file()
    except OSError:
        return False


def store_cached_pass(cache_dir: Path, label: str, key: str) -> None:
    marker = cache_marker(cache_dir, label, key)
    marker.parent.mkdir(parents=True, exist_ok=True)
    with open(marker, "ab"):
        pass


def check_core_line_limits(files: list[Path]) -> bool:
    failures = []
    for path in files:
        if not path.is_relative_to(ROOT / "cjsh-core/src"):
            continue
        name = path.relative_to(ROOT).as_posix()
        limit = CORE_LINE_EXCEPTIONS.get(name, CORE_LINE_LIMIT)
        count = len(path.read_bytes().splitlines())
        if count > limit:
            failures.append(f"{name} has {count} lines. The limit is {limit}.")
    if failures:
        print("\nFAIL core file length\n" + "\n".join(failures) +
              "\nSplit each file by responsibility.", flush=True)
    return not failures


def dialect_names(root: Path, files: list[Path]) -> dict[str, list[str]]:
    """Return the names of one dialect that each shared core file contains."""
    modules = root / DIALECT_MODULES
    names = {path.name for path in modules.glob("*") if path.is_dir()} - SHARED_DIALECTS
    if not names:
        return {}
    pattern = re.compile(rf"\b\w*(?:{'|'.join(sorted(names))})\w*", re.IGNORECASE)
    found = {}
    for path in files:
        if not path.is_relative_to(root / "cjsh-core/src") or path.is_relative_to(modules):
            continue
        code = NON_CODE.sub(" ", path.read_text(encoding="utf-8", errors="replace"))
        matches = [name for name in pattern.findall(code) if name not in HYPHEN_NAMES]
        if matches:
            found[path.relative_to(root).as_posix()] = matches
    return found


def check_dialect_names(files: list[Path]) -> bool:
    failures = []
    for path, names in dialect_names(ROOT, files).items():
        limit = DIALECT_NAME_EXCEPTIONS.get(path, 0)
        if len(names) > limit:
            failures.append(f"{path} has {len(names)} dialect names. The limit is {limit}. "
                            f"Names: {', '.join(sorted(set(names)))}")
    if failures:
        print("\nFAIL dialect names in shared code\n" + "\n".join(failures) +
              f"\nPut code for one dialect in its module under {DIALECT_MODULES}."
              "\nName a shared setting for its behavior.", flush=True)
    return not failures


def check_deferrals(files: list[Path]) -> bool:
    found = [
        f"{path.relative_to(ROOT)}:{number}: {line.strip()}"
        for path in files
        for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1)
        if DEFERRAL.search(line)
    ]
    if found:
        print("\nFAIL deferral markers:\n" + "\n".join(found) +
              "\nDo not defer work in a comment. Implement the complete behavior. Then delete the marker.",
              flush=True)
    return not found


def check_name_headers(root: Path) -> bool:
    found = []
    for directory in SOURCE_ROOTS:
        for path in sorted((root / directory).rglob("*")):
            if not path.is_file() or path.suffix not in NAME_HEADER_SUFFIXES:
                continue
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()[:5]
            names = [match.group(1) for match in map(NAME_HEADER.match, lines) if match]
            if names and names[0] != path.name:
                found.append(f"{path.relative_to(root)}: header names {names[0]}")
    if found:
        print("\nFAIL file-name headers:\n" + "\n".join(found) +
              "\nMake the header comment name its own file.", flush=True)
    return not found


def check_one(command: list[str], timeout: int) -> tuple[bool, str]:
    try:
        result = subprocess.run(
            command, cwd=ROOT, capture_output=True, text=True, errors="replace", timeout=timeout,
        )
        return result.returncode == 0, result.stdout + result.stderr
    except (OSError, subprocess.TimeoutExpired) as error:
        return False, str(error)


def run_checks(label: str, tasks: list[tuple[Path, list[str]]], jobs: int, timeout: int,
               cache_dir: Path | None = None, keys: dict[Path, str | None] | None = None) -> bool:
    """Run each task. Skip a task if the cache holds a pass for its key.

    The cache stores only passes. A failed or uncached task always runs again.
    """
    keys = keys or {}
    passed_paths = {
        path for path, _ in tasks
        if cache_dir is not None
        and (key := keys.get(path)) is not None
        and has_cached_pass(cache_dir, label, key)
    }
    pending_tasks = [(path, command) for path, command in tasks if path not in passed_paths]
    failures = 0
    cached = f", {len(passed_paths)} passed before with the same inputs" if passed_paths else ""
    print(f"{label}: checking {len(pending_tasks)} files with {jobs} workers{cached}", flush=True)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        pending = {pool.submit(check_one, command, timeout): path for path, command in pending_tasks}
        for index, future in enumerate(as_completed(pending), 1):
            path = pending[future]
            ok, output = future.result()
            if not ok:
                failures += 1
                print(f"\nFAIL {label}: {path.relative_to(ROOT)}\n{output}", flush=True)
            elif cache_dir is not None and (key := keys.get(path)) is not None:
                store_cached_pass(cache_dir, label, key)
            if index % 50 == 0:
                print(f"{label}: {index}/{len(pending_tasks)} complete", flush=True)
    print(f"{label}: {len(tasks)} checked, {failures} failed", flush=True)
    return failures == 0


def positive_int(value: str) -> int:
    number = int(value)
    if number < 1:
        raise argparse.ArgumentTypeError("must be a positive integer")
    return number


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/release")
    parser.add_argument("--jobs", type=positive_int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("--timeout", type=positive_int, default=300, help="seconds per file")
    parser.add_argument("--clang-format", default="clang-format")
    parser.add_argument("--clang-tidy", default="clang-tidy")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--format-only", action="store_true")
    mode.add_argument("--tidy-only", action="store_true")
    parser.add_argument("--cache-dir", type=Path,
                        help="store cached passes in this directory")
    parser.add_argument("--no-cache", action="store_true",
                        help="check every file again and do not store passes")
    args = parser.parse_args(argv)
    use_cache = not args.no_cache and not os.environ.get("CJSH_LINT_NO_CACHE")
    build_dir = args.build_dir.resolve()
    cache_dir = (
        args.cache_dir.expanduser().resolve()
        if args.cache_dir is not None
        else default_cache_dir(ROOT, build_dir)
    )
    replacements = path_replacements(ROOT, build_dir)
    try:
        files = discover_files(ROOT)
        if not files:
            raise ValueError("No C/C++ files found")
        tools = {}
        for name, executable, enabled in (
            ("format", args.clang_format, not args.tidy_only),
            ("tidy", args.clang_tidy, not args.format_only),
        ):
            if enabled:
                tools[name] = shutil.which(executable)
                if tools[name] is None:
                    raise ValueError(f"Cannot find {executable}; install LLVM or use --clang-{name}.")
        commands = {}
        if "tidy" in tools:
            selected = analysis_files(build_dir, files)
            commands = load_database(build_dir, selected)
            verify_source_coverage(ROOT, selected, commands)
            headers = {
                header: header_command(header, commands, ROOT)
                for header in selected if header.suffix in HEADER_SUFFIXES
            }
            commands.update(headers)
            add_macos_sdk(commands)
        passed = (check_deferrals(files) & check_name_headers(ROOT) & check_core_line_limits(files)
                  & check_dialect_names(files))
        if "format" in tools:
            tasks = [
                (path, [tools["format"], "--dry-run", "--Werror", "--style=file", str(path)])
                for path in files
            ]
            cache = {}
            version = tool_version(tools["format"]) if use_cache else None
            if version is not None:
                cache = {
                    "cache_dir": cache_dir,
                    "keys": {
                        path: cache_key(
                            "clang-format",
                            normalize_command(command, replacements),
                            normalize_path_map({str(path): digest(path.read_bytes())}, replacements),
                            normalize_path_map(config_files(path, CONFIG_NAMES), replacements),
                            version,
                        )
                        for path, command in tasks
                    },
                }
            passed = run_checks("clang-format", tasks, args.jobs, args.timeout, **cache) and passed
        if "tidy" in tools:
            # Do not modify the real compilation database. Headers need their own
            # language/flags; included .c fragments are checked through owners.
            with tempfile.TemporaryDirectory(prefix="cjsh-lint-") as temporary:
                database = Path(temporary) / "compile_commands.json"
                database.write_text(json.dumps(list(commands.values())), encoding="utf-8")
                tasks = [
                    (path, [tools["tidy"], "-p", temporary, "--warnings-as-errors=*",
                            f"--config-file={ROOT / '.clang-tidy'}", str(path)])
                    for path in sorted(commands)
                ]
                cache = {}
                version = tool_version(tools["tidy"]) if use_cache else None
                if version is not None:
                    dependencies = Dependencies([ROOT, build_dir])
                    tidy_config = {str(ROOT / ".clang-tidy"): digest(
                        (ROOT / ".clang-tidy").read_bytes()) if (ROOT / ".clang-tidy").is_file() else "missing"}
                    cache = {
                        "cache_dir": cache_dir,
                        "keys": {
                            path: cache_key(
                                "clang-tidy",
                                normalize_command(command, replacements, temporary=temporary),
                                normalize_path_map(dependencies.files(commands[path]), replacements),
                                normalize_path_map(tidy_config | config_files(path, CONFIG_NAMES), replacements),
                                [
                                    version,
                                    normalize_entry(commands[path], replacements),
                                    sdk_versions(commands[path]["arguments"]),
                                ],
                            )
                            for path, command in tasks
                        },
                    }
                passed = run_checks("clang-tidy", tasks, args.jobs, args.timeout, **cache) and passed
        return 0 if passed else 1
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        print(f"lint: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
