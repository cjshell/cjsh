#!/usr/bin/env python3

# test_lint.py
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

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("cjsh_lint", ROOT / "tests/lint.py")
lint = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(lint)


class LintTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="cjsh lint tests ")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name).resolve()
        self.build = self.root / "build/release"
        self.build.mkdir(parents=True)
        self.cpp = self.make_file("cjsh-core/src/example.cpp", "int main() { return 0; }\n")
        self.header = self.make_file("cjsh-core/src/example.h", "#pragma once\n")
        self.c = self.make_file("cjsh-isocline/src/example.c", "int example(void) { return 0; }\n")
        self.c_header = self.make_file("cjsh-isocline/src/example.h", "#pragma once\n")
        self.entries = [self.entry(self.cpp), self.entry(self.c)]
        self.save_database()

    def make_file(self, name, content):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        return path

    def entry(self, source):
        return {
            "directory": str(self.build),
            "file": str(source),
            "arguments": ["clang" if source.suffix == ".c" else "clang++",
                          "-DTEST=1", "-I", str(source.parent), "-o", "example.o", "-c", str(source)],
        }

    def save_database(self):
        (self.build / "compile_commands.json").write_text(json.dumps(self.entries), encoding="utf-8")

    def load(self):
        return lint.load_database(self.build, lint.discover_files(self.root))

    def run_main(self, *args):
        with patch.object(lint, "ROOT", self.root), patch.object(lint, "add_macos_sdk"), \
                redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            return lint.main(["--build-dir", str(self.build), *args])

    def test_discovers_headers_sources_tests_but_not_build_files(self):
        test = self.make_file("tests/example.cpp", "")
        self.make_file("build/generated.cpp", "")
        self.make_file("cjsh-core/README.md", "")
        self.assertEqual(set(lint.discover_files(self.root)),
                         {self.cpp, self.header, self.c, self.c_header, test})

    def test_loads_quoted_commands_and_relative_files(self):
        self.entries[0]["command"] = shlex.join(self.entries[0].pop("arguments"))
        self.entries[0]["file"] = "../../cjsh-core/src/example.cpp"
        self.save_database()
        self.assertEqual(self.load()[self.cpp]["arguments"], self.entry(self.cpp)["arguments"])

    def test_missing_and_empty_database_fail_closed(self):
        (self.build / "compile_commands.json").unlink()
        with self.assertRaisesRegex(ValueError, "cmake --preset release"):
            self.load()
        self.entries = []
        self.save_database()
        with self.assertRaisesRegex(ValueError, "Empty or invalid"):
            self.load()

    def test_conflicting_commands_fail_closed(self):
        duplicate = self.entry(self.cpp)
        duplicate["arguments"].append("-DOTHER=1")
        self.entries.append(duplicate)
        self.save_database()
        with self.assertRaisesRegex(ValueError, "Multiple compile commands"):
            self.load()

    def test_unknown_uncompiled_source_fails_closed(self):
        self.make_file("tests/forgotten.cpp", "")
        with self.assertRaisesRegex(ValueError, "tests/forgotten.cpp"):
            lint.verify_source_coverage(self.root, lint.discover_files(self.root), self.load())

    def test_dialect_selection_excludes_only_declared_analysis_inputs(self):
        module = "cjsh-core/src/dialect/modules/example/"
        disabled = {self.make_file(module + "example.cpp", ""),
                    self.make_file(module + "example.h", ""),
                    self.make_file("tests/core/test_mixed.cpp", "")}
        files = lint.discover_files(self.root)
        self.assertEqual(lint.analysis_files(self.build, files), files)
        manifest = self.build / "dialect_exclusions.txt"
        manifest.write_text("\n".join(map(str, disabled)), encoding="utf-8")
        selected = lint.analysis_files(self.build, files)
        self.assertEqual(set(files) - set(selected), disabled)
        lint.verify_source_coverage(self.root, selected, self.load())
        forgotten = self.make_file("cjsh-core/src/dialect/modules/other/forgotten.cpp", "")
        with self.assertRaisesRegex(ValueError, forgotten.name):
            lint.verify_source_coverage(
                self.root, lint.analysis_files(self.build, lint.discover_files(self.root)), self.load()
            )
        manifest.write_text("", encoding="utf-8")
        self.assertEqual(lint.analysis_files(self.build, files), files)

    def test_included_fragment_requires_compiled_owner_and_include(self):
        fragment = self.make_file("cjsh-isocline/src/edit/editline_menu.c", "")
        owner = self.make_file("cjsh-isocline/src/edit/editline.c", '#include "editline_menu.c"\n')
        self.entries.append(self.entry(owner))
        self.save_database()
        files = lint.discover_files(self.root)
        lint.verify_source_coverage(self.root, files, self.load())
        owner.write_text("", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, fragment.name):
            lint.verify_source_coverage(self.root, files, self.load())
        owner.write_text('#include "editline_menu.c"\n', encoding="utf-8")
        self.entries.pop()
        self.save_database()
        with self.assertRaises(ValueError):
            lint.verify_source_coverage(self.root, files, self.load())

    def test_header_commands_preserve_flags_and_select_language(self):
        commands = self.load()
        original = json.dumps(list(commands.values()))
        for header, language in ((self.header, "c++-header"), (self.c_header, "c-header")):
            entry = lint.header_command(header, commands, self.root)
            self.assertEqual(entry["arguments"][-3:], ["-x", language, str(header)])
            self.assertIn("-DTEST=1", entry["arguments"])
            self.assertIn(str(header.parent), entry["arguments"])
            self.assertNotIn("-o", entry["arguments"])
            self.assertNotIn("-c", entry["arguments"])
        self.assertNotIn(str(self.cpp), lint.header_command(self.header, commands, self.root)["arguments"])
        self.assertEqual(original, json.dumps(list(commands.values())))

    def test_macos_uses_configured_sdk_and_adds_libcxx(self):
        sdk = self.root / "configured sdk"
        (sdk / "usr/include/c++/v1").mkdir(parents=True)
        commands = self.load()
        for entry in commands.values():
            entry["arguments"].extend(["-isysroot", str(sdk)])
        with patch.object(lint.platform, "system", return_value="Darwin"), \
                patch.object(lint.subprocess, "run", return_value=subprocess.CompletedProcess(
                    [], 0, stdout="/different/default/sdk\n")):
            lint.add_macos_sdk(commands)
        self.assertIn(str(sdk / "usr/include/c++/v1"), commands[self.cpp]["arguments"])
        self.assertNotIn("-isystem", commands[self.c]["arguments"])
        self.assertEqual(commands[self.cpp]["arguments"].count("-isysroot"), 1)

    def test_nonzero_tool_status_and_timeout_are_failures(self):
        success, output = lint.check_one([sys.executable, "-c", "print('problem'); raise SystemExit(1)"], 10)
        self.assertFalse(success)
        self.assertIn("problem", output)
        with patch.object(lint.subprocess, "run", side_effect=subprocess.TimeoutExpired("tool", 1)):
            self.assertFalse(lint.check_one(["tool"], 1)[0])

    def test_format_only_does_not_need_database_or_tidy(self):
        (self.build / "compile_commands.json").unlink()
        with patch.object(lint.shutil, "which", return_value="/fake/clang-format") as which, \
                patch.object(lint, "run_checks", return_value=True) as checks:
            self.assertEqual(self.run_main("--format-only"), 0)
        which.assert_called_once_with("clang-format")
        tasks = checks.call_args.args[1]
        self.assertEqual(len(tasks), 4)
        self.assertIn("--Werror", tasks[0][1])
        self.assertIn("--dry-run", tasks[0][1])

    def test_core_line_limit_in_each_lint_mode(self):
        with patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", return_value=True):
            self.cpp.write_bytes(b"\r\n" * 2000)
            self.assertEqual(self.run_main(), 0)
            self.cpp.write_bytes(b"\r\n" * 2000 + b"int last;")
            for args in ((), ("--format-only",), ("--tidy-only",)):
                with self.subTest(args=args):
                    self.assertEqual(self.run_main(*args), 1)

    def test_core_line_limit_covers_only_core_sources_and_headers(self):
        long_file = "\n" * 2001
        for name in ("cjsh-core/src/notes.py", "cjsh-core/src-other/sample.cpp",
                     "cjsh-isocline/src/example.c", "tests/example.h"):
            self.make_file(name, long_file)
        with patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", return_value=True):
            self.assertEqual(self.run_main("--format-only"), 0)
            for suffix in sorted(lint.SOURCE_SUFFIXES | lint.HEADER_SUFFIXES):
                with self.subTest(suffix=suffix):
                    source = self.make_file("cjsh-core/src/nested/sample" + suffix, long_file)
                    self.assertEqual(self.run_main("--format-only"), 1)
                    source.unlink()

    def test_core_line_exceptions_do_not_allow_growth_or_other_paths(self):
        name = "cjsh-core/src/nested/large.cpp"
        with patch.dict(lint.CORE_LINE_EXCEPTIONS, {name: 2002}, clear=True), \
                patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", return_value=True):
            self.make_file(name, "\n" * 2002)
            self.assertEqual(self.run_main("--format-only"), 0)
            self.make_file(name, "\n" * 2003)
            self.assertEqual(self.run_main("--format-only"), 1)
            self.make_file(name, "\n" * 2002)
            self.make_file("cjsh-core/src/large.cpp", "\n" * 2001)
            self.assertEqual(self.run_main("--format-only"), 1)

    def test_core_line_exceptions_match_the_remaining_large_files(self):
        for name, limit in lint.CORE_LINE_EXCEPTIONS.items():
            with self.subTest(name=name):
                self.assertTrue((ROOT / name).is_file(), "Remove the exception for the missing file.")
                self.assertGreater(limit, 2000)
                self.assertEqual(len((ROOT / name).read_bytes().splitlines()), limit,
                                 "Update the cap when the file shrinks. Remove it at 2,000 lines.")

    def test_dialect_names_stay_in_their_modules(self):
        name = "cjsh-core/src/shared.cpp"
        modules = lint.DIALECT_MODULES
        for dialect in ("cjsh", "posix", "bash", "dash", "zsh"):
            self.make_file(f"{modules}/{dialect}/{dialect}_dialect.h", "extern int zsh_dialect, bash;\n")
        allowed = (
            "// A Zsh loop \\\n const bool zsh = true;\n/* bool bash = true; */\n",
            'const char* text = "zsh \\" bash";\nconst char quote = \'"\';\n',
            'const char* raw = R"x(" bool zsh; )x";\n',
            "bool posix_mode = true;\nint cjsh_version = 1;\nbool has_dash = false;\n",
            "const auto quote = u8'\"'; const char* text = \"zsh\";\n",
        )
        rejected = ("const bool zsh = true;\n", "struct ZshTrace {};\n", "bool is_bash_mode();\n",
                    "const bool dash = true;\n", 'const char* text = "zsh"; bool bash;\n',
                    "const int n = 1'000; const bool zsh = f('x');\n")
        with patch.dict(lint.DIALECT_NAME_EXCEPTIONS, {}, clear=True), \
                patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", return_value=True):
            for expected, samples in ((0, allowed), (1, rejected)):
                for code in samples:
                    for args in ((), ("--format-only",), ("--tidy-only",)):
                        with self.subTest(code=code, args=args):
                            self.make_file(name, code)
                            self.entries = [self.entry(self.cpp), self.entry(self.c),
                                            self.entry(self.root / name)]
                            self.save_database()
                            self.assertEqual(self.run_main(*args), expected)

    def test_dialect_name_exceptions_do_not_allow_growth(self):
        name = "cjsh-core/src/shared.cpp"
        self.make_file(f"{lint.DIALECT_MODULES}/zsh/zsh_dialect.h", "#pragma once\n")
        with patch.dict(lint.DIALECT_NAME_EXCEPTIONS, {name: 2}, clear=True), \
                patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", return_value=True):
            self.make_file(name, "bool zsh;\nbool use = zsh;\n")
            self.assertEqual(self.run_main("--format-only"), 0)
            self.make_file(name, "bool zsh;\nbool use = zsh || zsh;\n")
            self.assertEqual(self.run_main("--format-only"), 1)

    def test_dialect_name_exceptions_match_the_remaining_names(self):
        found = lint.dialect_names(ROOT, lint.discover_files(ROOT))
        self.assertEqual({path: len(names) for path, names in found.items()},
                         lint.DIALECT_NAME_EXCEPTIONS,
                         "Move the new names into a module. Lower a count when names leave shared code.")

    def test_deferral_marker_fails_when_tools_pass(self):
        with patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", return_value=True):
            self.assertEqual(self.run_main(), 0)
            for marker in ("// todo: later", "/* TODO later */", "// shortcut: one level"):
                self.make_file("tests/deferred.cpp", f"int deferred;  {marker}\n")
                self.assertEqual(self.run_main("--format-only"), 1, marker)

    def test_wrong_file_name_header_fails_when_tools_pass(self):
        with patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", return_value=True):
            self.make_file("tests/core/test_named.py", "#!/usr/bin/env python3\n\n# test_named.py\n")
            self.assertEqual(self.run_main(), 0)
            self.make_file("tests/core/test_named.py", "#!/usr/bin/env python3\n\n# test_other.py\n")
            self.assertEqual(self.run_main("--format-only"), 1)
            self.make_file("tests/core/test_named.py", "#!/usr/bin/env python3\n\n# test_named.py\n")
            # Tidy needs a compile command for a new source, so check format only.
            self.make_file("tests/named.cpp", "/*\n  named.cpp\n*/\nint named;\n")
            self.assertEqual(self.run_main("--format-only"), 0)
            self.make_file("tests/named.cpp", "/*\n  other.cpp\n*/\nint named;\n")
            self.assertEqual(self.run_main("--format-only"), 1)

    def test_both_checks_run_and_any_failure_fails(self):
        with patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", side_effect=[False, True]) as checks:
            self.assertEqual(self.run_main(), 1)
        self.assertEqual(checks.call_count, 2)

    def test_tidy_uses_temporary_database_and_warnings_as_errors(self):
        original = (self.build / "compile_commands.json").read_bytes()

        def inspect_tasks(label, tasks, jobs, timeout):
            self.assertEqual(label, "clang-tidy")
            self.assertEqual({path for path, _ in tasks}, {self.c, self.cpp, self.header, self.c_header})
            for _, command in tasks:
                self.assertIn("--warnings-as-errors=*", command)
                temporary_db = Path(command[command.index("-p") + 1]) / "compile_commands.json"
                self.assertTrue(temporary_db.is_file())
                self.assertNotEqual(temporary_db.parent, self.build)
                self.assertEqual(len(json.loads(temporary_db.read_text())), 4)
            return False

        with patch.object(lint.shutil, "which", return_value="/fake/tool"), \
                patch.object(lint, "run_checks", side_effect=inspect_tasks):
            self.assertEqual(self.run_main("--tidy-only"), 1)
        self.assertEqual((self.build / "compile_commands.json").read_bytes(), original)

    def fake_tool(self):
        """Make a tool that logs each file it checks and fails on files that contain BAD."""
        log = self.root / "checked.log"
        tool = self.make_file("fake-tool", f"""#!{sys.executable} -S
import sys
if sys.argv[1:] == ["--version"]:
    print("fake 1")
    raise SystemExit(0)
with open({str(log)!r}, "a", encoding="utf-8") as log:
    log.write(sys.argv[-1] + "\\n")
with open(sys.argv[-1], encoding="utf-8") as source:
    raise SystemExit("BAD" in source.read())
""")
        tool.chmod(0o755)
        return tool, log

    def checked_by_lint(self, tool, log, *args):
        log.unlink(missing_ok=True)
        status = self.run_main("--clang-format", str(tool), "--clang-tidy", str(tool), *args)
        checked = log.read_text(encoding="utf-8").splitlines() if log.exists() else []
        return status, sorted(checked)

    def test_cache_skips_unchanged_files_and_rechecks_changed_inputs(self):
        tool, log = self.fake_tool()
        self.cpp.write_text('#include "example.h"\nint main() { return 0; }\n', encoding="utf-8")
        everything = sorted(str(path) for path in (self.cpp, self.header, self.c, self.c_header) * 2)
        self.assertEqual(self.checked_by_lint(tool, log), (0, everything))
        self.assertEqual(self.checked_by_lint(tool, log), (0, []))

        self.c.write_text("int example(void) { return 1; }\n", encoding="utf-8")
        self.assertEqual(self.checked_by_lint(tool, log), (0, [str(self.c)] * 2))

        # A header change rechecks the header and each source that includes it.
        self.header.write_text("#pragma once\nint value;\n", encoding="utf-8")
        self.assertEqual(self.checked_by_lint(tool, log),
                         (0, sorted([str(self.header)] * 2 + [str(self.cpp)])))

        self.make_file(".clang-tidy", "Checks: '-*'\n")
        self.assertEqual(self.checked_by_lint(tool, log, "--tidy-only")[1], everything[::2])
        self.make_file(".clang-format", "BasedOnStyle: LLVM\n")
        self.assertEqual(self.checked_by_lint(tool, log)[1], everything)

        self.assertEqual(self.checked_by_lint(tool, log, "--no-cache"), (0, everything))
        with patch.dict(lint.os.environ, {"CJSH_LINT_NO_CACHE": "1"}):
            self.assertEqual(self.checked_by_lint(tool, log), (0, everything))
        self.assertEqual(self.checked_by_lint(tool, log), (0, []))

    def test_cache_never_stores_failures(self):
        tool, log = self.fake_tool()
        self.c.write_text("int example(void) { return 0; } /* BAD */\n", encoding="utf-8")
        self.assertEqual(self.checked_by_lint(tool, log)[0], 1)
        self.assertEqual(self.checked_by_lint(tool, log), (1, [str(self.c)] * 2))

    def test_macro_include_disables_cache_for_dependents(self):
        tool, log = self.fake_tool()
        self.cpp.write_text("#define HEADER <stdio.h>\n#include HEADER\n", encoding="utf-8")
        self.checked_by_lint(tool, log, "--tidy-only")
        self.assertEqual(self.checked_by_lint(tool, log, "--tidy-only")[1], [str(self.cpp)])

    def test_missing_tool_is_configuration_error(self):
        with patch.object(lint.shutil, "which", return_value=None):
            self.assertEqual(self.run_main(), 2)

    def test_bad_database_is_configuration_error(self):
        (self.build / "compile_commands.json").write_text("not json", encoding="utf-8")
        with patch.object(lint.shutil, "which", return_value="/fake/tool"):
            self.assertEqual(self.run_main(), 2)

    def test_nonpositive_jobs_are_rejected(self):
        with self.assertRaises(SystemExit) as result:
            self.run_main("--jobs", "0")
        self.assertEqual(result.exception.code, 2)

    def make_shared_tool(self, directory: Path):
        log = directory / "checked.log"
        tool = directory / "fake-tool"
        tool.write_text(f"""#!{sys.executable} -S
import sys
if sys.argv[1:] == ["--version"]:
    print("fake 1")
    raise SystemExit(0)
with open({str(log)!r}, "a", encoding="utf-8") as log:
    log.write(sys.argv[-1] + "\\n")
with open(sys.argv[-1], encoding="utf-8") as source:
    raise SystemExit("BAD" in source.read())
""", encoding="utf-8")
        tool.chmod(0o755)
        return tool, log

    def populate_worktree_build(self, worktree: Path) -> Path:
        build = worktree / "build/release"
        gen_dir = build / "generated/include"
        gen_dir.mkdir(parents=True, exist_ok=True)
        (gen_dir / "gen.h").write_text("#pragma once\n", encoding="utf-8")
        cpp = worktree / "cjsh-core/src/example.cpp"
        c_file = worktree / "cjsh-isocline/src/example.c"
        entries = [
            {
                "directory": str(build),
                "file": str(cpp),
                "arguments": [
                    "clang++", "-DTEST=1",
                    f"-I{cpp.parent}", f"-I{gen_dir}",
                    "-o", "example.cpp.o", "-c", str(cpp),
                ],
            },
            {
                "directory": str(build),
                "file": str(c_file),
                "arguments": [
                    "clang", "-DTEST=1",
                    f"-I{c_file.parent}", f"-I{gen_dir}",
                    "-o", "example.c.o", "-c", str(c_file),
                ],
            },
        ]
        (build / "compile_commands.json").write_text(json.dumps(entries), encoding="utf-8")
        return build

    def run_lint_in(self, worktree: Path, build: Path, tool: Path, log: Path, *args):
        log.unlink(missing_ok=True)
        with patch.object(lint, "ROOT", worktree), patch.object(lint, "add_macos_sdk"), \
                redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            status = lint.main([
                "--build-dir", str(build),
                "--clang-format", str(tool),
                "--clang-tidy", str(tool),
                *args,
            ])
        checked = log.read_text(encoding="utf-8").splitlines() if log.exists() else []
        return status, sorted(checked)

    @unittest.skipUnless(shutil.which("git"), "Git worktree cache test requires git.")
    def test_shared_cache_reuses_passes_across_worktrees_without_clobbering(self):
        with tempfile.TemporaryDirectory(prefix="cjsh lint worktrees ") as directory:
            base = Path(directory).resolve()
            main_wt = base / "main"
            linked_wt = base / "linked-worktree"
            main_wt.mkdir()
            subprocess.run(["git", "init", "-q"], cwd=main_wt, check=True)
            for rel, content in (
                (".clang-format", "BasedOnStyle: LLVM\n"),
                (".clang-tidy", "Checks: '-*'\n"),
                ("cjsh-core/src/example.cpp", '#include "example.h"\n#include "gen.h"\nint main() { return 0; }\n'),
                ("cjsh-core/src/example.h", "#pragma once\n"),
                ("cjsh-isocline/src/example.c", '#include "example.h"\nint example(void) { return 0; }\n'),
                ("cjsh-isocline/src/example.h", "#pragma once\n"),
            ):
                target = main_wt / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(content, encoding="utf-8")
            subprocess.run(["git", "add", "."], cwd=main_wt, check=True)
            subprocess.run(
                ["git", "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
                 "commit", "-qm", "initial", "--no-gpg-sign"],
                cwd=main_wt, check=True,
            )
            subprocess.run(
                ["git", "worktree", "add", "-q", "--detach", str(linked_wt), "HEAD"],
                cwd=main_wt, check=True,
            )

            main_build = self.populate_worktree_build(main_wt)
            linked_build = self.populate_worktree_build(linked_wt)
            tool, log = self.make_shared_tool(base)

            with patch.dict(os.environ, {"CJSH_LINT_CACHE_DIR": ""}):
                status, checked = self.run_lint_in(main_wt, main_build, tool, log)
                self.assertEqual(status, 0)
                self.assertEqual(len(checked), 8)
                self.assertTrue((main_wt / "build/lint-cache").is_dir())

                # Linked worktree reuses every cached pass from the common repository cache.
                self.assertEqual(self.run_lint_in(linked_wt, linked_build, tool, log), (0, []))

                # Divergent edits in the linked worktree recheck only the touched file
                # and keep the main worktree's cached passes intact.
                linked_c = linked_wt / "cjsh-isocline/src/example.c"
                linked_c.write_text('#include "example.h"\nint example(void) { return 1; }\n', encoding="utf-8")
                self.assertEqual(
                    self.run_lint_in(linked_wt, linked_build, tool, log),
                    (0, [str(linked_c), str(linked_c)]),
                )
                self.assertEqual(self.run_lint_in(main_wt, main_build, tool, log), (0, []))
                self.assertEqual(self.run_lint_in(linked_wt, linked_build, tool, log), (0, []))

    def test_cache_dir_option_and_env_override_location(self):
        with tempfile.TemporaryDirectory(prefix="cjsh lint cache dir ") as directory:
            base = Path(directory).resolve()
            wt_a = base / "checkout-a"
            wt_b = base / "checkout-b"
            shared_cache = base / "custom-cache"
            for wt in (wt_a, wt_b):
                for rel, content in (
                    ("cjsh-core/src/example.cpp", "int main() { return 0; }\n"),
                    ("cjsh-core/src/example.h", "#pragma once\n"),
                    ("cjsh-isocline/src/example.c", "int example(void) { return 0; }\n"),
                    ("cjsh-isocline/src/example.h", "#pragma once\n"),
                ):
                    target = wt / rel
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_text(content, encoding="utf-8")
            build_a = self.populate_worktree_build(wt_a)
            build_b = self.populate_worktree_build(wt_b)
            tool, log = self.make_shared_tool(base)

            status, checked = self.run_lint_in(
                wt_a, build_a, tool, log, "--cache-dir", str(shared_cache)
            )
            self.assertEqual(status, 0)
            self.assertEqual(len(checked), 8)
            with patch.dict(os.environ, {"CJSH_LINT_CACHE_DIR": str(shared_cache)}):
                self.assertEqual(self.run_lint_in(wt_b, build_b, tool, log), (0, []))


if __name__ == "__main__":
    unittest.main()
