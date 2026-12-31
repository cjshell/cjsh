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

Release builds omit Dash by default. Configure with `cmake --preset release -DCJSH_DIALECTS=all` to include it.
You can also select a list that includes `dash`. Check the result with `cjsh -c 'cjshopt dialect --list'`.
Run these examples with the resulting `cjsh` on your search path.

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

Dash stores the command text of a job only when job control is on. In a script, use `%1` or `$!` to select a job.
With job control on, `%sleep` selects a job whose first pipeline stage starts with `sleep`. `%?text` searches that stage.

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
CTest schedules each [comparison group](test_differential.groups) separately so the sanitizer jobs can finish each group.
Use `ctest --preset release -R '^dash\.differential\.stdin$'` to repeat only the standard input comparisons.
The runner rejects two paths to the same executable, including symbolic links.
Set `CJSH_DASH_REFERENCE` to select an explicit reference executable.
CTest reports a skip if it cannot identify a reference and the variable is unset.
The Ubuntu comparison job sets `CJSH_REQUIRE_DIALECT_REFERENCES=1` so a missing reference fails the job.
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

### Inputs with variable results

Use the following command to compare all bytes and statuses for these inputs.

```sh
python3 -B "$module/differential.py" "$shell" --reference-variations
```

- In the [trace case](flow_cases.py), Dash prints an extra byte before the second `echo` after `unset PS4`.
  Across 100 runs in each of five execution modes, the byte varied between `0x05` and `0x06`.
  Cjsh uses an empty trace prefix. The syntax checks agree.
- The [pipeline case](builtin/path_markers.py) loads a function through `%func` while the first stage writes to a pipe.
  The reference produced three output sequences and two pipeline statuses in 1,000 runs.
  The deterministic suite uses a file to synchronize the two stages.

The runner reports each difference. These cases do not enter the deterministic compatibility rate.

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
The foreground reader checks its process group before and after the shell resumes it.
The input tests place a comment at the end of the host's standard I/O buffer.
Ubuntu Dash uses 8,192 bytes. The macOS system Dash uses 1,024 bytes.
The pipe tests queue the first buffer before the shell starts.
Separate cases queue half a buffer and wait for output before they send the rest.
With a full buffer, `read` sees the payload. With half a buffer, it sees the remaining comment bytes.
The two cases check different read boundaries with the same script length.

### Verified comparisons

On 2026-12-31, the local suites compared cjsh with the recorded `/usr/bin/dash` version.
Each rate describes only its named test set.

| Test set | Matching cases | Rate |
| --- | ---: | ---: |
| 3,571 scripts in six input modes | 21,426 / 21,426 | 100.00% |
| Startup invocations | 1,500 / 1,500 | 100.00% |
| Streaming input | 12 / 12 | 100.00% |
| Arithmetic expressions | 1,039 / 1,039 | 100.00% |
| Field splitting combinations | 261,207 / 261,207 | 100.00% |
| Read inputs and destinations | 11,715 / 11,715 | 100.00% |
| **Combined deterministic set** | **296,899 / 296,899** | **100.00%** |

The separate crash set matched 3 of 18 comparisons. Dash terminated with `SIGSEGV` in the other 15.
One run of the variable inputs matched 7 of 12 comparisons. The five trace executions differed.
The 421 portable fixtures matched the reference. They overlap the live comparisons and add no cases to the table.
All 544 Linux isolation checks and 543 macOS isolation checks passed.
The Linux suite also inspects input relays through `/proc`.
These checks test dialect transitions and resource lifetimes, so they do not enter the compatibility rate.
These results do not measure untested Dash behavior.

### Independent checks

The terminal suite passed all 14 tests with each shell on Ubuntu. Each test starts a fresh terminal session.

The pinned Oils suite at `60bc056a` compared 2,469 scripts with both shells in the `C.UTF-8` locale.
In one run, stdout and exit status matched for 2,466 scripts. Two scripts printed background output in a different order.
One script printed file timestamps in a `diff` header. A separate comparison found identical stderr for 2,410 scripts.
Of the 59 differences, 51 contained different executable paths, four reported resource usage, three interleaved diagnostics, and one traced `unset PS4`.
All three fields matched for 2,407 scripts. The Oils expectations for other shells do not define Dash behavior.

On 2026-12-31, the pinned yash suite at `46389f6f` ran with both shells.
In four files, a case stops the harness before it reaches the later cases. The files are `kill4`, `sigint3`, `sigquit3`, and `sigterm3`.
Outside those files, the harness assigned the same verdict to all 10,526 cases.
A separate run gave each of the 545 cases in those files a new terminal.

- 543 cases produced the same status and output.
- One `kill4` case hangs in both shells. Both shells reject the `--` in `kill -1 -- -PGID`, so the test waits for a signal that never arrives.
- In another `kill4` case, the reference produced different results in repeated runs. Cjsh produced one of those results each time.

Some `wait` cases with several jobs depend on the order in which the jobs end. Each shell can produce several results.
The [startup suite](startup.py) checks interrupts in fresh sessions. It uses named pipes to control when the jobs in its synchronized test finish.
This comparison found that the module matched job names when Dash keeps no command text. The job name cases now cover that rule.
The harness verdicts do not enter the compatibility rate.

### Terminal differences

Cjsh keeps the following behavior because the reference leaves the terminal or the script in a less useful state.

- After a signal such as `SIGINT` ends `dash -m`, the terminal can stay assigned to a process group that no longer exists. Cjsh returns the terminal to its caller.
- When the terminal closes, `dash -m` ends with status 2 even if the script handles `HUP`. Cjsh runs the trap and continues the script.

## Framework findings

The module uses the common POSIX grammar and chooses its own validation rules.
The POSIX module retains its alias, checks, and startup behavior.
The [development guide](../../../../README.md) describes the shared interfaces.

- The existing local declaration code supplied inherited values. A scalar operation now avoids copying Bash arrays and formatting attributes.
- A builtin table can replace or hide a shared command. External lookup still works for a hidden name.
- The shared `printf` implementation accepts a numeric conversion policy.
  Dash selects `double`. A wider `long double` can change both decimal rounding and the leading digit of hexadecimal output.
- Profiles can fix an option or map a private flag. Scope snapshots preserve explicit settings and private flags.
- The variable manager saves hidden global exports separately from function locals.
  It restores local values and option snapshots in reverse declaration order.
  A temporary assignment on a session switch must restore the original variable even if the new profile hides it.
  When the caller supplies `PIPESTATUS`, its last pipeline result must expire before Dash uses the name.
  Check the first child process to detect stale exports.
- A function can retain a trace setting from its defining dialect.
  Only profiles that support the setting can apply it. The caller keeps its trace option after a return.
- A word can defer splitting until its final assignment to `IFS`.
  A quoted positional list can affect the next expansion even when a literal separates them.
- The pattern hook receives the parsed parameter and its expanded pattern.
  Dash can measure a suffix across argument boundaries without repeating a substitution.
- The executor can expand a here-document when it reaches the corresponding redirection.
- The lexer can read a single descriptor digit with its operator. Dash rejects `echo >2>err` before it creates a file.
  Quotes change the result. In `echo >'2'>err`, the shell creates both files and writes the newline to `err`.
- The parser retains the unexpected token and the source of each nested backquote error.
  Dash reports the line where the first token ends for a simple command. It counts nested substitutions from their own offsets.
  It consumes a newline in the operator position of a parameter expansion without advancing the line number.
  This changes later diagnostics even if the shell skips the expansion.
- The script reader can reserve unread bytes across refills. A delayed child can then read through a duplicate descriptor.
  A foreground reader can use the original descriptor when the shared buffer has no bytes.
  A redirection can change the input for one command without consuming the next script line.
- The input channel uses four private descriptors while buffered and unbuffered profiles share a stream.
  A relay reports ownership through a separate pipe. The parser can then recover its buffered prefix after a read.
- A profile can protect the descriptors that it saves for redirections. Bash still exposes its backups to descriptor duplication.
- Profiles can select the interpreter for executable text files and supply diagnostics for failed launches.
- Job rules separate number reuse, chronological order, and visibility of parent jobs.
  A repeated `wait` can recover a job status after a temporary profile change until another job reuses its number.
  Zsh can reserve a number for its subshell. A Dash job can use that number while its profile controls the subshell.
  Zsh can wait for the real job before it releases its own reservation.
- A profile can supply the comparison between a job and a name. The shared lookup still handles job numbers and reports an ambiguous name.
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

The reference version and host determine the available signals, resource limits, utility paths, and terminal behavior.
The checks do not establish compatibility with other Dash releases, every terminal editor, every locale, or privileged startup.
The cjsh host retains its dialect selectors and the `cjshopt` command.
