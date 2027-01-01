<!--
  README.md

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2027 Caden Finley

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
-->

# Shell core

This directory implements cjsh's language, execution runtime, and shell-facing
interactive behavior in C++17. CMake builds the internal `cjsh_core` static library
and the `cjsh` executable. The library is an implementation detail, not a stable
embedding API. The line editor and terminal primitives live in
[`cjsh-isocline`](../cjsh-isocline/README.md).

See [CONTRIBUTING.md](../CONTRIBUTING.md) for build, lint, and review instructions,
and the [test guide](../tests/README.md) for regression-test placement.

## Source map

| Path under `src/` | Responsibility |
| --- | --- |
| `cjsh.cpp` | Process entry point, startup orchestration, and invocation dispatch |
| `dialect/` | Profile registry, policy settings, shell services, and scope restoration |
| `dialect/builtin/` | Shared extensions such as `bind`, `mapfile`, and `shopt` |
| `dialect/execution/` | Job numbers that a dialect reserves, and the checks for active jobs at exit |
| `dialect/interactive/` | Readline key bindings and programmable completion |
| `dialect/interpreter/` | Dynamic parameters, tied variables, and shared parameter attributes |
| `shell/` | Shell lifecycle, invocation flags, environment, startup files, hooks, and error reporting |
| `filesystem/` | File descriptors, file snapshots, persistent storage, and executable searches in `PATH` |
| `parsing/` | Converts shell source into a syntax tree. Contains the lexer, dialect grammar rules, and helpers for quotes and redirections. |
| `expansion/` | Prepared commands, alias and word expansion, history expansion, and pattern matching |
| `interpreter/` | Syntax tree execution, control flow, functions, variable scopes, arithmetic, and substitutions |
| `execution/` | Process launch, pipelines, redirections, job control, signals, and exit status |
| `builtin/` | Builtin dispatch, implementations, option parsing, and help |
| `builtin/cjshopt/` | The `cjshopt` command, its subcommands, and their registry |
| `dialect/modules/cjsh/` | Native grammar, behavior, and defaults |
| `dialect/modules/posix/` | POSIX profile, the `sh` alias, and syntax checks |
| `dialect/modules/bash/` | Bash profile, prompt evaluation, and host completion |
| [`dialect/modules/dash/`](src/dialect/modules/dash/) | Dash profile, command handlers, diagnostics, and reference comparisons |
| `dialect/modules/zsh/` | Zsh profile, builtins, job control, and multiple redirections |
| `dialect/modules/zsh/interactive/` | Prompts, line editing, widgets, and completion |
| `dialect/modules/zsh/interpreter/` | Function autoloading, math functions, variables, and parameter expansion |
| `dialect/modules/zsh/parsing/` | Parameter flags, modifiers, and glob patterns |
| `dialect/modules/zsh/shell/` | History, module state, diagnostics, and text utilities |
| `validation/` | Syntax and semantic diagnostics, including interactive incomplete-input checks |
| `interactive/` | Input loop, prompt, status line, browser integration, and agent mode |
| `interactive/completion/` | Completion context, providers, ranking, history, and suggestions |
| `interactive/highlighting/` | Token classification and interactive syntax highlighting |
| `utils/` | Shared command lookup, history files, and generic C++ helpers |

### Command processing

| Responsibility | Files |
| --- | --- |
| Dialect defaults and option overrides | [`dialect_registry.h`](src/dialect/dialect_registry.h), [`shell_dialect.cpp`](src/dialect/shell_dialect.cpp), [`shell.cpp`](src/shell/shell.cpp) |
| Tokens and command grammar | [`syntax_lexer.cpp`](src/parsing/syntax_lexer.cpp), [`syntax_parser.cpp`](src/parsing/syntax_parser.cpp) |
| Command lists, pipelines, and POSIX checks | [`tree_executor.cpp`](src/interpreter/tree_executor.cpp), `dialect/modules/posix/interpreter/tree_posix_validation.cpp` |
| Assignments and compound commands | [`tree_assignments.cpp`](src/interpreter/tree_assignments.cpp), [`tree_compound_executor.cpp`](src/interpreter/tree_compound_executor.cpp) |
| Command, process, and arithmetic substitution | [`tree_substitution.cpp`](src/interpreter/tree_substitution.cpp) |
| Parameter and array expansion | [`tree_parameter_expansion.cpp`](src/interpreter/tree_parameter_expansion.cpp), `dialect/modules/zsh/interpreter/tree_zsh_expansion.cpp` |
| Argument fields, braces, and glob patterns | [`tree_word_expansion.cpp`](src/interpreter/tree_word_expansion.cpp), [`word_fields.h`](src/interpreter/word_fields.h) |
| Single values, prompts, here-documents, and redirection targets | [`tree_word_values.cpp`](src/interpreter/tree_word_values.cpp) |
| Scalar storage, scopes, and attributes | [`variable_manager.cpp`](src/interpreter/variable_manager.cpp), [`variable_attributes.cpp`](src/interpreter/variable_attributes.cpp) |
| Array storage, name references, and dynamic variables | [`variable_arrays.cpp`](src/interpreter/variable_arrays.cpp), [`variable_references.cpp`](src/interpreter/variable_references.cpp), [`dynamic_parameters.cpp`](src/dialect/interpreter/dynamic_parameters.cpp) |
| Pipeline execution, redirections, and external commands | [`exec.cpp`](src/execution/exec.cpp), [`exec_redirections.cpp`](src/execution/exec_redirections.cpp), [`exec_spawn.cpp`](src/execution/exec_spawn.cpp) |
| Shared implementation details | [`syntax_parser_internal.h`](src/parsing/syntax_parser_internal.h), [`tree_executor_internal.h`](src/interpreter/tree_executor_internal.h), [`variable_manager_internal.h`](src/interpreter/variable_manager_internal.h), [`exec_internal.h`](src/execution/exec_internal.h) |

## Adding a dialect

Keep each dialect in one directory under [`src/dialect/modules/`](src/dialect/modules/).
[CMake](../cmake/CJSHDialects.cmake) discovers the directories and generates the IDs, includes, and [registry](src/dialect/dialect_registry.h).
Startup, `cjshopt`, help, and completion read that registry.
The parser and interpreter use the same [profile](src/dialect/dialect_profile.h).

1. Choose a directory name that starts with a lowercase letter. Use lowercase letters, digits, and underscores.
2. Create `src/dialect/modules/example/example_dialect.h` for a dialect named `example`.
3. Define `config::example_dialect` in that header. Capitalize the first letter of the name for `ShellDialect::Example`.

```cpp
#pragma once

#include "dialect_profile.h"

namespace config {

constexpr DialectProfile example_profile(DialectProfile profile) {
    profile.enable_extensions();
    profile.enable({DialectFeature::ExtensionBuiltins});
    profile.enable({ShellOption::Autocd});
    profile.grammar.here_string = false;
    return profile;
}

inline constexpr auto example_dialect =
    example_profile({ShellDialect::Example, "example", "Example", "Use Example semantics", "example-sh"});

}  // namespace config
```

Use the directory name as the primary selector. The compiler checks that these names match.
The optional fifth argument adds an alias and sets the executable name.
The example accepts both `--dialect example` and `--dialect example-sh`.
An executable named `example-sh` selects the profile without a flag.

- Select syntax with `profile.grammar`. Use [`profile.policy`](src/dialect/dialect_policy.h) for execution and expansion rules.
- Use `DialectFeature` to select command groups. Use `ShellOption` to set defaults. Explicit script options override adjustable defaults.
- Register a sorted [`BuiltinTable`](src/dialect/dialect_builtins.h) to add or replace commands. An override applies only to that profile.
  A null handler hides a shared builtin. For example, `{"fc", nullptr}` leaves an external `fc` available through `PATH`.
- Mark handlers with `kFlagDeclaration` to expand assignment operands as declarations. Replacement commands select their own flags.
- Use [prefix handlers](src/dialect/dialect_prefixes.h) to parse command options and select the assignment scope.
- Use [syntax providers](src/dialect/dialect_syntax.h) for parameter syntax, glob patterns, and validation. The lexer uses the grammar of the current block.
- A parameter provider can supply an [array writer](src/dialect/dialect_array_writer.h). Omit individual operations to keep ordinary array behavior.
- Set `profile.subscript` to resolve scalar and array ranges. Return zero-based bounds that include both endpoints.
- Set `profile.encode_function` to choose the [environment representation](src/dialect/function_export.h) of an exported function.
- Set `profile.source` to replace operand parsing and the file search of `source` and `.`.
  The [Zsh handler](src/dialect/modules/zsh/builtin/zsh_control.cpp) reuses the shared `PATH` search.
- Do not test one policy to find the active shell. Name a shared setting for its behavior.
  The [lint script](../CONTRIBUTING.md#code-style) rejects new dialect names in shared code.
- Put provider implementations in `.cpp` files in the same module. Assign callbacks or service factories in the profile.
- Use paths relative to `src/` for headers in another subdirectory of the same module. Keep other modules independent.
- Use [`ScopedDialect`](src/dialect/shell_dialect.h) for temporary selection. The shell restores the caller’s options and preserves the dialect of sticky definitions.

Keep command handlers and examples in the module’s `builtin/` directory.
The [documentation generator](../docs/hooks/reference.py) reads the sorted `kBuiltins` array and `builtin-examples.yml`.
Use `builtin-help.yml` for commands that construct their help at runtime.

### Reuse shared behavior

The [Dash profile](src/dialect/modules/dash/dash_dialect.h) uses the POSIX grammar without linking the POSIX module.
Use `profile.use_posix_grammar()` to select the common grammar, option restrictions, and signal rules.
The POSIX module selects its own validation callbacks. Keep strict validation separate from the grammar that executes a script.

- Use `profile.enable()` to set a default. Use `profile.fix_options()` to keep a script option at its profile default.
  The shell retains the caller's explicit setting. Dash uses this mechanism for `pipefail` and alias expansion.
  Check `Shell::get_shell_option()` before you fix an option.
  The session controls `Noexec`, `Monitor`, `Ignoreeof`, `Interactive`, `HistExpand`, and `LoginShell` directly.
  The active grammar can also control `Extglob`.
- Use `DialectOptions` to map names and short flags onto shared options.
  An entry with `ShellOption::Count` stores a private flag for this profile. Use the entry's `set` and `enabled` methods.
  An invocation query can precede the automatic selection of interactive mode and standard input.
  Read `flags::ParseResult` to distinguish an explicit choice from an unspecified option.
- Check the service that owns the behavior before adding a policy.
  `VariableManager::declare_local` can inherit a full binding. It can also copy arrays and formatting attributes.
  Use `declare_local_value` to copy only the visible scalar and preserve the export rules.
  Dash needs this distinction when a Bash integer variable supplies a local value.
  Use `restore_at_scope_exit` to restore state at the declaration site in reverse order.
  Test a local declaration before and after `local -` with `set -a` active.
- Test a temporary assignment on the command that changes the session dialect.
  For example, run `SHELLOPTS=temp cjshopt dialect bash` from a dialect that treats `SHELLOPTS` as a scalar.
  Check the first child process's environment before using a substitution. A substitution can refresh a computed export.
  Return to the caller's dialect and check the original variable and export attribute.
  Test the same assignment with `cjshopt dialect eval` or a function that contains a block.
  The parser recognizes a dialect block only if no assignment or redirection precedes `cjshopt`.
- Keep operand parsing in the module when only the command syntax differs.
  The Dash handlers use shared status, directory, mask, and job operations after they check the operands.
  Each dialect keeps its own set of disabled builtins.
- Use `policy.expansion.split_after_expansion` when an assignment to `IFS` affects earlier fragments of the same word.
  Test changes to `IFS` between two quoted `$*` expansions. Check that a command substitution runs only once.
  Use `split_positional_separately` with this policy to preserve list boundaries through the final split.
  Test an unset variable and an empty variable after `"$@"`.
- Use `skip_unset_patterns` to omit pattern evaluation for an absent parameter.
  Test a pattern that assigns a variable. Repeat the test with an empty parameter.
- Use `trim_positional` when a prefix or suffix can span several list elements.
  The interpreter expands the pattern once and supplies the parsed parameter and the shared matcher.
  With `split_positional_separately`, scalar contexts, quoted `$*`, and unquoted lists with unset `IFS` use a single value.
  [Dash](src/dialect/modules/dash/dash_expansion.cpp) measures reverse matches from the end of the list.
- Choose when the parser expands aliases with `AliasExpansion`.
  Dash uses `CompleteCommand`. A definition on one line affects the next complete command.
  Check a definition and its use on the same line, on successive lines, and in a substitution.
- Test substitutions with valid input, unfinished input, and an unused branch.
  Disable `grammar.arithmetic_fallback` if `$((` always starts arithmetic. The scanner then waits for `))`.
  Set `grammar.backquote_command_list` if a list terminator can end the command inside backquotes.
  Keep `$(...)` tests separate. Its closing parenthesis still belongs to the surrounding grammar.
- Use `diagnostics.syntax` to format a syntax error. The callback receives the source, byte offset, and line number.
  Use `error.token_size()` to locate the end of an unexpected token. A quoted word can span multiple lines.
  Read `error.token().symbol` for a keyword or operator. It stays empty for an ordinary word.
  Check `error.token().redirection` for a redirection with or without a descriptor.
  With `policy.expansion.backquote_line_reset`, the formatter receives the inner source after the parser processes escapes.
  The inner error retains the expected token. Test a missing keyword on a later line of a substitution.
- Use `diagnostics.command_offset` when execution errors refer to a different part of the command.
  Return a byte offset in the parsed source. The interpreter keeps the original offset for nested substitutions.
  Test a multiline assignment with an error inside its substitution and another in the outer command.
- Use `diagnostics.ignored_newlines` when the lexer consumes a newline without advancing the line number.
  Count only those newlines in the supplied source. Test an unused branch followed by another command.
  Use both `-c` and a file. The script reader can deliver the commands in separate buffers.
- Use [`DialectSearch`](src/dialect/dialect_profile.h) for special `PATH` entries.
  `directory` can skip a component or return an empty view for the current directory.
  `candidate` builds the path for execution. Use it when an empty component or a trailing slash affects the result.
  Test a relative component before and after another profile changes the working directory.
  `prepare_pipeline_name` receives literal names before the shell creates children.
  `prepare_command` receives the expanded command. Dash uses both stages to load functions from `%func` entries.
- Preserve the search path when you report a failed command.
  The `command_failure` callback receives the explicit path for `command -p` or a temporary `PATH` assignment.
- Use `policy.execution.interpret_executable_text` to run executable text files without a shebang in the selected dialect.
  Verify the child interpreter directly. Two different interpreters can print the same output for a portable script.
- Use [`LocalScope::Kind::Command`](src/interpreter/interpreter.h) for a builtin that owns local declarations without accepting `return`.
  Distinguish a script error from an explicit `exit`. The Dash [command handlers](src/dialect/modules/dash/builtin/dash_builtins.cpp) show when to call `recover_script_error`.
- Use [`DialectJobs`](src/dialect/dialect_jobs.h) to select job numbering, notices, and signal reports.
  Test job selection after a job exits. Verify it again after the shell reuses the number.
  If the profile retains a completed job, repeat `wait` after an empty block in another profile.
  Repeat the test with a command that reuses that job number.
  In a subshell, check the first job number before and after a switch.
  A profile can reserve a slot for the subshell itself. Other profiles can use that number for a real job.
  Use `matches` to compare a job with a name such as `%sleep`. Test a pipeline, two matching jobs, and a job from before `set -m`.
- Use `expand_env_path` to expand the interactive startup path.
  Check a shell that has a controlling terminal and receives commands through a pipe.
- Choose `policy.startup.buffer_script_input` if the parser owns the bytes that it reads beyond a command.
  Test a builtin and a child that read standard input after a dialect switch.
  Test a pipe with an active writer and a regular file. Check the unread suffix after a partial read.
  Let a child inherit a duplicate of standard input. Use a FIFO to delay its read until the parent executes another line.
  Try both a builtin and an external reader. Test a foreground reader at the exact buffer boundary and at EOF.
  Redirect the next read to a file. Verify that the parser still receives the next script line.
  Include a line longer than the input buffer. Verify that the child reads each byte once.
  Keep the pipe writer open after an external command. Verify that the next command runs before input reaches EOF.
  Run two external commands before a read. Verify that one relay owns the unread input.
- Use `policy.execution.private_redirection_backups` to hide saved descriptors from nested commands.
  An outer redirection owns its backup even when a nested command selects a different dialect.
- Check both fast and ordinary execution paths. A controlling terminal can change the path for command substitutions.
- Include every rule that changes a cached result in the cache key.
  Reuse one expression before, inside, and after a block to test cache isolation.
- Add a failing case before you extend a shared interface. Use the old behavior as the default.
  Verify every existing dialect that reaches the changed path.

### Test a module

Use `cjshopt dialect --list` to check the primary names in a build. Use `cjshopt dialect help` to check aliases.
Run these commands from the repository root.

```sh
cmake --preset release -DCJSH_DIALECTS=all
cmake --build --preset release --target cjsh cjsh_test_runner --parallel 2
build/release/cjsh --dialect example -c 'cjshopt dialect status'
build/release/cjsh -c 'cjshopt dialect eval example "cjshopt dialect status"; cjshopt dialect status'
ctest --preset release -j 2 -R '^scoped_dialect\.core$' --output-on-failure
```

Add a regression for each new behavior. Check syntax with `-n` and execute the same script.
The [scope tests](../tests/core/test_scoped_dialects.py) check selection for each installed module.
Put regression cases in `cases.txt` beside the profile. The runner reads each enabled module’s cases.
Each case specifies a name, a script, its exit status, and its exact standard output.
The runner expects no diagnostic output.

```text
=== Select the example dialect
cjshopt dialect status
--- 0
example
```

Use distinct suite names for [module tests](../tests/CMakeLists.txt). CTest registers `example.NAME` with the label `example`.

- Put `test_NAME.py` beside the profile. CMake supplies the shell path as the first argument.
  Return 77 if the test requires an unavailable reference shell.
  When CI sets `CJSH_REQUIRE_DIALECT_REFERENCES=1`, fail the live comparison if its reference is missing.
  CTest sets `CJSH_TEST_SANITIZERS=1` for instrumented builds. Report the count and reason for each skipped group.
- Split a long Python suite into independent groups with `test_NAME.groups`. Write one group name per line.
  Use letters, digits, hyphens, or underscores. Give each group a unique name.
  CTest registers `example.NAME.GROUP` and passes the group as the second argument.
  Keep a direct run without that argument available. Check that the groups cover each input exactly once.
- Put `test_NAME.cpp` beside the profile to test a C++ interface.
  CMake builds `cjsh_test_example_NAME` separately from the shell. Build that target before you run the test.
  The [Dash profile test](src/dialect/modules/dash/test_profile.cpp) builds a derivative and checks that the original grammar stays intact.
- Keep deterministic checks independent of the reference.
  [Portable cases](src/dialect/modules/dash/test_portable.py) use the same inputs as live comparisons.
  Verify their expected bytes with the reference shell before you commit them.

The [Dash comparison runner](src/dialect/modules/dash/differential.py) tests the same script through six input modes.
It compares status, stdout, stderr, file types, modes, bytes, and symbolic link targets.
Use separate temporary directories with the same absolute path. Supply the same environment, argument zero, and file creation mask.
Print variable values and append events to a file when a case depends on state or execution order.
Verify that the two executable paths refer to different files. A symbolic link can select the module on both sides.
Repeat an unexpected result with the reference alone. Keep inputs with variable output available for separate comparisons.
Give each interactive case a fresh controlling terminal. A previous test can change its foreground process group.
Check terminal echo and interrupted reads on each host. The terminal driver can echo a control key before the shell handles it.

Test at least one build with this module alone. Then remove it from a disposable source copy and rebuild with `CJSH_DIALECTS=all`.
A module test that switches dialects must select a compiled target from `cjshopt dialect --list`.
Check the compile commands, help, selectors, completions, and `ctest -N`. Restore the directory and repeat those checks.
A module must work without headers, source files, or tests from any other module.

## Selecting or removing dialects

The default `CJSH_DIALECTS=AUTO` discovers modules from their directories.
Release builds include cjsh, POSIX, Bash, and Zsh. A plain CMake configuration defaults to Release.
Put a `release-opt-in` file beside the profile to exclude a module from automatic Release builds.
Generators that offer several configurations share one registry. They use Release defaults if they offer Release.
Debug and coverage builds with one configuration include every module.
Use `cmake --preset release -DCJSH_DIALECTS=all` to include Dash in a release build.
To build only native cjsh and POSIX, configure a separate directory.

```sh
cmake --preset release -B build/portable '-DCJSH_DIALECTS=cjsh;posix'
cmake --build build/portable --target cjsh cjsh_test_runner --parallel 2
ctest --test-dir build/portable -j 2 -R '^scoped_dialect\.core$' --output-on-failure
```

CMake excludes the other modules from the build and the registry.
The default dialect is `cjsh` when available, then `posix`, then the first remaining name in alphabetical order.
Keep at least one module.
To remove a dialect from the source, remove its directory and rebuild.
If you use an explicit list, remove the same name from `CJSH_DIALECTS`.
Shared commands and services remain available to profiles that select them.

## Following a command

Start with these entry points when tracing behavior:

1. `src/cjsh.cpp` starts the shell. `src/interactive/main_loop.cpp` handles interactive input.
2. `Shell::execute()` and `Shell::execute_script_content()` in `src/shell/shell.cpp` send input to `ShellScriptInterpreter::execute_source()`.
3. `execute_source()` parses the input. `execute_tree_list()` runs the commands in each list.
   `expand_arguments()` prepares argument fields for simple commands.
4. Simple prepared commands reach `Shell::execute_prepared_command()`, which dispatches
   builtins or the execution layer. Pipeline execution also enters `Exec` from the interpreter.
5. The execution and job-control layers manage children, descriptors, wait statuses, and
   terminal ownership. The interactive loop then recovers terminal state and presents the next prompt.

For a language change, inspect the relevant evaluator and parser together. For an editor
issue, also inspect the isocline implementation and PTY tests. The
[language compatibility inventory](../docs/src/reference/language-compatibility.md) is the
user-facing contract; do not assume every Bash behavior is intended cjsh behavior.

## Constraints to preserve

- **Quoting and expansion context:** preserve quote provenance and the distinctions between
  assignment, argument, pattern, and redirection contexts. Lexical caches must not cache
  results that depend on changing variables, aliases, IFS, filesystem contents, or dialect.
- **Process state:** builtins/functions can run in the parent shell or a child context.
  Check environment, variable scope, working-directory, and option restoration on all exits.
- **Descriptors:** preserve redirection order, close unused pipe ends and temporary descriptors,
  and restore parent descriptors after scoped redirections, including errors and early returns.
- **Signals and jobs:** keep signal-handler work async-signal-safe; do not add allocation,
  ordinary logging, or script evaluation to handlers. Preserve child signal dispositions,
  process groups, child reaping, and foreground terminal handoff/recovery.
- **Shared state:** `shell` and other process-wide state mean the runtime is not a generally
  reentrant or thread-safe library. New background work must not assume independent shell instances.
- **Interactive versus scripting behavior:** validation/highlighting must not accidentally
  execute user commands. Keep startup, native/POSIX dialect, noninteractive, and syntax-only
  paths covered when changing dispatch or expansion.

Prefer small changes with focused regressions over broad rewrites. Parser, interpreter,
execution, and terminal-sensitive changes should also be tested with the Debug/ASan preset
as described in the contributor guide.
