<!--
  README.md

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2026 Caden Finley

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
| Argument fields, braces, and glob patterns | [`tree_word_expansion.cpp`](src/interpreter/tree_word_expansion.cpp) |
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
- Use `DialectFeature` to select command groups. Use `ShellOption` to set defaults. Explicit script options take precedence.
- Register a sorted [`BuiltinTable`](src/dialect/dialect_builtins.h) to add or replace commands. An override applies only to that profile.
- Mark handlers with `kFlagDeclaration` to expand assignment operands as declarations. Replacement commands select their own flags.
- Use [prefix handlers](src/dialect/dialect_prefixes.h) to parse command options and select the assignment scope.
- Use [syntax providers](src/dialect/dialect_syntax.h) for parameter syntax, glob patterns, and validation. The lexer uses the grammar of the current block.
- A parameter provider can supply an [array writer](src/dialect/dialect_array_writer.h). Omit individual operations to keep ordinary array behavior.
- Set `profile.subscript` to resolve scalar and array ranges. Return zero-based bounds that include both endpoints.
- Set `profile.encode_function` to choose the [environment representation](src/dialect/function_export.h) of an exported function.
- Put provider implementations in `.cpp` files in the same module. Assign callbacks or service factories in the profile.
- Include a header in another module subdirectory by its path from `src/`. CMake keeps those directories off the shared include path.
- Use [`ScopedDialect`](src/dialect/shell_dialect.h) for temporary selection. The shell restores the caller’s options and preserves the dialect of sticky definitions.

Keep command handlers and examples in the module’s `builtin/` directory.
The [documentation generator](../docs/hooks/reference.py) reads the sorted `kBuiltins` array and `builtin-examples.yml`.
Use `builtin-help.yml` for commands that construct their help at runtime.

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

## Selecting or removing dialects

The default `CJSH_DIALECTS=all` includes every module.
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
