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

# Dash dialect

Use this experimental module for scripts that target Dash 0.5.12.
The module selects rules in the cjsh parser, expansion engine, and executor.
It has no runtime dependency on Dash or another dialect module.

## Select the dialect

Run these examples from a shell that has `cjsh` on its search path.

```sh
cjsh --dialect dash -c 'echo "$((2 + 3))"'
cjsh -c 'cjshopt dialect dash; cjshopt dialect status'
cjsh -c 'cjshopt dialect eval dash "echo ready"; cjshopt dialect status'
cjsh -c 'cjshopt dialect dash { echo ready; }; cjshopt dialect status'
```

The first command prints `5`. The second changes the session and prints `dash`.
The last two print `ready` and the original dialect name.
An executable named `dash` also selects this module.
In the default build, `cjsh` selects the native dialect. The `sh` alias belongs to POSIX.
Release presets omit Dash unless you configure them with `-DCJSH_DIALECTS=all`.

## Behavior under test

| Area | Examples |
| --- | --- |
| Syntax | Reserved words, separators, function bodies, subshells, pipelines, here-documents, and rejection of unsupported operators |
| Variables | Assignment prefixes, dynamic scope, export and readonly attributes, local values, unset variables, and option restoration with `local -` |
| Expansions | Parameter operators, arithmetic, quotes, escapes, `IFS`, positional parameters, tilde expansion, byte patterns, and command substitution |
| Builtins | Argument and option parsing, aliases, command lookup, hash entries, directories, declarations, `printf`, `read`, `getopts`, `umask`, and `ulimit` |
| Execution | File descriptors, ordered redirections, error statuses, `errexit`, function returns, sourced files, and text files without a shebang |
| Jobs and signals | Traps, ignored signals, signal reports, job numbers, background pipelines, repeated waits, and subshell job lists |
| Startup and terminals | Input selection, flags, environment import, `ENV`, prompts, EOF, interrupt handling, and stop and resume operations |

A Dash function inherits the visible value when it declares a local variable.
The shell restores the previous value after the function returns.

```sh
v=outer
f() {
    local v
    printf '<%s>\n' "$v"
    v=inner
}
f
printf '<%s>\n' "$v"
```

The reference and this module print `<outer>` twice. The POSIX module prints `<>` on the first line.
If a Bash integer supplies the initial value, the Dash local can still hold literal text such as `1+2`.

The reference version rejects here-strings, process substitution, and `set -o pipefail`.
It treats `[[` as a command name and `$'text'` as a dollar sign followed by quoted text.
The [grammar cases](grammar.py) distinguish a parse error from a failed command.

## Repeat the checks

The reference host runs Ubuntu 24.04 on amd64.
The executable is `/usr/bin/dash` from package `dash 0.5.12-6ubuntu5`.
Its SHA-256 digest is `86d31f6fb799e91fa21bad341484564510ca287703a16e9e46c53338776f4f42`.

Run the following commands from the repository root.

```sh
cmake --preset release -DCJSH_DIALECTS=all
cmake --build --preset release --target cjsh cjsh_test_runner cjsh_test_dash_profile --parallel 2
ctest --preset release -j 2 --output-on-failure -R '^(dash\.|scoped_dialect\.core$)'
```

The [live test](test_differential.py) checks the installed package version.
The runner rejects two paths to the same executable, including symbolic links.
Set `CJSH_DASH_REFERENCE` to select an explicit reference executable.
CTest reports a skip if it cannot identify a reference and the variable is unset.
The recorded cases and the portable, profile, isolation, and terminal tests work without a reference executable.
The [portable suite](test_portable.py) checks exact output and file metadata for scripts from the live suite.
It uses the host definitions for the stop signal description and the `EMFILE` error text.

CTest marks instrumented runs with `CJSH_TEST_SANITIZERS=1`.
UBSan needs two free descriptors for its pipe. LeakSanitizer needs one to inspect the process at exit.
The test reports each affected group as skipped. Syntax checks still run for these scripts.
Use a release build to check the complete set.

Use the standalone runner to reproduce a difference.

```sh
module=cjsh-core/src/dialect/modules/dash
shell=build/release/cjsh
python3 -B "$module/differential.py" "$shell" --list
python3 -B "$module/differential.py" "$shell" --case 'Inherit the visible value and restore it after a call'
python3 -B "$module/differential.py" "$shell" --mode source --case 'utility executable absent'
python3 -B "$module/test_portable.py" --reference /usr/bin/dash
python3 -B "$module/test_portable.py" "$shell"
python3 -B "$module/startup.py" "$shell"
python3 -B "$module/arithmetic.py" "$shell"
python3 -B "$module/field_matrix.py" "$shell"
python3 -B "$module/read_fields.py" "$shell"
python3 -B "$module/stream_input.py" "$shell"
python3 -B "$module/test_interactive.py" /usr/bin/dash --reference
python3 -B "$module/test_interactive.py" "$shell"
python3 -B "$module/test_isolation.py" "$shell"
```

The [runner](differential.py) compares every script through six input modes.

1. A command string
2. A script file
3. Standard input
4. An `eval` operand
5. A file that the dot command reads
6. A syntax check with `-n`

For each pair, the runner creates fresh directories at the same absolute path.
It controls the environment, argument zero, locale, and file creation mask.
It compares output bytes, diagnostics, status, file contents, modes, directory entries, and symbolic link targets.
Scripts print state or write an event log to test assignments and execution order.
The startup tests vary the environment, arguments, input, and startup files explicitly.

### Inputs that terminate Dash

Three [function lookup cases](builtin/path_markers.py) call `hash` while Dash loads a function from a `%func` directory.
The reference process terminates with `SIGSEGV` when it executes these cases.
Run the strict comparison separately. It disables core dumps and reports each difference.

```sh
python3 -B "$module/differential.py" "$shell" --reference-crashes
```

The syntax checks agree. The execution comparisons fail because cjsh completes each command without a signal.
The [isolation suite](test_isolation.py) also checks the surviving hash entries and status.

### Generated comparisons

The [arithmetic tests](arithmetic.py) combine operators, assignments, conditional branches, and prefixes.
They compare each result and the values of both operands after evaluation.
The [field tests](field_matrix.py) use 16 values on each side of 22 word expressions.
They compare the argument count and every argument for five settings of `IFS`.
Additional batches cover list operands, assignments, adjacent expansions, and pattern removal.
They vary the position of quoted punctuation in the argument list.
The [read tests](read_fields.py) combine five input fragments at lengths one through five.
They check each of the 3,905 lines with one, two, and three destination variables.
The [terminal tests](test_interactive.py) use a separate controlling terminal for each session.
They check variable process IDs by role and preserve the surrounding output.

### Verified comparisons

On 2026-12-30, the local suites compared cjsh with the recorded `/usr/bin/dash` version.
Each rate describes only its named test set.

| Test set | Matching cases | Rate |
| --- | ---: | ---: |
| Scripts and input modes | 18,768 / 18,768 | 100.00% |
| Startup invocations | 1,468 / 1,468 | 100.00% |
| Streaming input | 12 / 12 | 100.00% |
| Arithmetic expressions | 1,039 / 1,039 | 100.00% |
| Field splitting combinations | 261,207 / 261,207 | 100.00% |
| Read inputs and destinations | 11,715 / 11,715 | 100.00% |
| **Combined non-crashing set** | **294,209 / 294,209** | **100.00%** |

The separate crash set matched 3 of 18 comparisons. Dash terminated with `SIGSEGV` in the other 15.
The 466 Linux isolation checks passed. They test dialect transitions and resource lifetimes, so they do not enter the compatibility rate.
These results do not measure untested Dash behavior.

## Framework findings

The module uses the common POSIX grammar and chooses its own validation rules.
The POSIX module retains its alias, checks, and startup behavior.
The [development guide](../../../../README.md) describes the shared interfaces.

- The existing local declaration code supplied inherited values. A scalar operation now avoids copying Bash arrays and formatting attributes.
- A builtin table can replace or hide a shared command. External lookup still works for a hidden name.
- Profiles can fix an option or map a private flag. Scope snapshots preserve explicit settings and private flags.
- The variable manager saves hidden global exports separately from function locals.
  It restores local values and option snapshots in reverse declaration order.
- A word can defer splitting until its final assignment to `IFS`.
  A quoted positional list can affect the next expansion even when a literal separates them.
- The pattern hook receives the parsed parameter and its expanded pattern.
  Dash can measure a suffix across argument boundaries without repeating a substitution.
- The executor can expand a here-document when it reaches the corresponding redirection.
- The script reader can reserve unread bytes across refills. A delayed child can then read through a duplicate descriptor.
- The input channel uses four private descriptors while buffered and unbuffered profiles share a stream.
  A relay reports ownership through a separate pipe. The parser can then recover its buffered prefix after a read.
- A profile can protect the descriptors that it saves for redirections. Bash still exposes its backups to descriptor duplication.
- Profiles can select the interpreter for executable text files and supply diagnostics for failed launches.
- Job rules separate number reuse, chronological order, and visibility of parent jobs.
  A repeated `wait` can recover a job status after a temporary profile change until another job reuses its number.
- CMake discovers module tests beside the profile. No central list needs the module name.

The shell selects separate provider tables for command lookup, options, diagnostics, and jobs.
The Dash handlers supply the rules for `%builtin` and `%func` components of `PATH`.
They preserve the spelling of the path that the command receives.
If another dialect changes the working directory, the next Dash lookup checks earlier relative entries again.

A future dialect can stay within its directory when these services cover its language rules.
A new parsing rule, resource lifetime, or execution order can still require a shared change.
Use a reproducer to identify that boundary before extending an interface.

## Scope of the results

The [recorded cases](cases.txt) form a subset of the live comparisons.
The isolation tests exercise cjsh extensions for dialect selection and sticky definitions.
Those tests measure restoration within cjsh and do not contribute to the Dash compatibility percentage.

An unsynchronized `%func` pipeline produced three output sequences and two pipeline statuses in 1,000 reference runs.
The [path cases](builtin/path_markers.py) use a file handshake to check function loading after both stages complete.
The compatibility rate does not measure that scheduling race.

The reference version and host determine the available signals, resource limits, utility paths, and terminal behavior.
The checks do not establish compatibility with other Dash releases, every terminal editor, every locale, or privileged startup.
The cjsh host retains its dialect selectors and the `cjshopt` command.
