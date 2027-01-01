<!--
  language-compatibility.md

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

# Language Compatibility Inventory

Release builds include cjsh, POSIX, Bash, and Zsh by default. The Debug and coverage presets also include Dash.
Set `CJSH_DIALECTS=all` when you configure a release build to include Dash.
Use `CJSH_DIALECTS` to select a different subset.
Run `cjsh --help` to see the available dialects. The shell rejects a name that the build omits.

| Dialect | Run a script | When to use it |
| --- | --- | --- |
| [Native (cjsh)](compatibility/cjsh.md) | `cjsh script.sh` | Use cjsh extensions such as arrays and `[[ … ]]`. |
| [POSIX](compatibility/posix.md) | `cjsh --posix script.sh` | Check portable `sh` scripts with native extensions such as `[[ … ]]` disabled. |
| [Bash (experimental)](compatibility/bash.md) | `cjsh --dialect bash script.sh` | Test scripts that use GNU Bash 5.3 features. |
| [Dash (experimental)](compatibility/dash.md) | `cjsh --dialect dash script.sh` | Run scripts that use Dash 0.5.12 behavior, including inherited local values. |
| [Zsh (experimental)](compatibility/zsh.md) | `cjsh --dialect zsh script.zsh` | Run scripts with Zsh word splitting, array indexes, and glob qualifiers. |

Each dialect page documents its supported features, error rules, variable scope, and limits. cjsh does not claim POSIX certification or full compatibility with another shell.
See [known boundaries](#known-boundaries) before you migrate a script.

## Measured results

The README badges use the results below. Each percentage excludes skipped cases.
The Bash comparison checks standard output and exit status for each script in five contexts.
It runs each script as a command, a file, standard input, an argument to `eval`, and a sourced file.
The full test also checks diagnostics and file contents.

<!-- README measurements -->

A speedup of 2× means the other shell took twice as long as native cjsh on average across these tasks.
A value below 1× favors the other shell.
For each task, divide the other shell's median time by the cjsh median.
Take the geometric mean of those ratios. Each task has equal weight.

The runner checks output before timing. It discards five warmups and measures 50 runs per shell and task.
It rotates the shell order and runs one process at a time.
Each time includes noninteractive startup. These measurements do not predict how quickly the first interactive prompt appears.
Fish uses its own syntax for the same tasks. The comparison excludes `vampire_numbers` because fish lacks that workload.

To reproduce the report on macOS, use the commit above.
Follow the [test guide](https://github.com/cjshell/cjsh/blob/master/tests/README.md#readme-measurements).

### Compare a dialect with its reference shell

To compare the cjsh Dash dialect with Dash, install `dash` on `PATH`.
Run these commands from the repository root on an idle machine.

```sh
cmake --preset release -DCJSH_DIALECTS=all
cmake --build --preset release --target cjsh
python3 tests/time_test_binaries.py --shell dash --warmup 5 --runs 50
```

The runner includes every compiled cjsh dialect.
For each shared task, compare the `Median` values for `./cjsh --dialect dash` and `dash` in milliseconds.
The `Ratio` column uses native cjsh as its baseline.
Use `--shell bash` or `--shell zsh` for the corresponding comparison.

## Conformance tests

The table below records an earlier comparison with reference shells.
The [test runner](https://github.com/cjshell/cjsh/blob/a3d85dd7e19c9de068c95537d83c8b7d7a07d772/tests/conformance/oils-spec/run_spec.py) applies the same expectations to cjsh and Bash in each comparison.

| Dialect | cjsh on Oils | Reference shell on Oils | cjsh on yash POSIX tests |
| --- | ---: | ---: | ---: |
| Native | 2,284 / 2,469 (92.5%) | Bash · 2,302 / 2,469 (93.2%) | 10,446 / 11,071 (94.4%) |
| POSIX | 1,484 / 2,469 (60.1%) | No comparison | 11,054 / 11,071 (99.8%) |
| Bash (experimental) | 2,323 / 2,469 (94.1%) | Bash · 2,305 / 2,469 (93.4%) | No yash suite |

Oils includes extensions beyond POSIX. These percentages describe the test cases that passed. They do not measure how much of a language cjsh implements.
The runner accepts the default result or an annotated result for the reference shell, with [documented exceptions](https://github.com/cjshell/cjsh/blob/master/tests/README.md#conformance-corpus-and-crash-matrix-tests).
Bash mode and native mode expect different results for three cases. Bash passes those three cases under the Bash mode rules.

The Oils comparison used cjsh at [`a3d85dd7`](https://github.com/cjshell/cjsh/commit/a3d85dd7e19c9de068c95537d83c8b7d7a07d772) and Bash 5.3.20 on macOS.
The [macOS test run for PR #105](https://github.com/cjshell/cjsh/actions/runs/51997529346/job/160769856912) supplies the yash results. Each yash rate excludes 14 skipped cases.

The release tests require native, POSIX, and Bash modes to keep passing the cases on their [pass lists](https://github.com/cjshell/cjsh/tree/master/tests/conformance/baseline).
The Oils report separates default results, reference annotations, and project exceptions.
The check also fails if a listed case changes from one accepted rule to another.
If a listed case fails, the test runner repeats its file once in isolation.
The suite fails if the same case fails again. A new pass can extend the list.
The [test guide](https://github.com/cjshell/cjsh/blob/master/tests/README.md#conformance-corpus-and-crash-matrix-tests) explains how to reproduce the checks.

## Performance checks

The [completion tests](https://github.com/cjshell/cjsh/blob/master/tests/core/test_completion_latency.py) measure how long the editor takes to respond to input.

- **Completion menu.** The test blocks the manual page reader. The menu must appear within 250 ms of a Tab press.
- **Typing.** The test measures the time from each keystroke to the last screen update after a warmup.
  For 50,000 entries, the limit is 1.2 times the median for an empty directory plus 0.5 ms.

These limits help detect regressions. Sanitizer builds skip the timing checks. Actual times depend on your system.

In native mode, `text=$(<file)` reads a file without a subshell or an external `cat` process.
Like `text=$(cat file)`, it removes trailing newlines. Use the latter form for portable scripts.

To measure startup on your machine, [build cjsh from source](../how-to/install.md#build-from-source).
Run this command from the repository root.

```sh
python3 tests/time_startup_binaries.py --external --warmup 5 --runs 30
```

The script measures the time from process start to the first prompt and verifies that the shell accepts a command.
It reports the average, standard deviation, and range for each cjsh binary it finds on `PATH` or in `build/release`.

## Script dialects

The [script tests](https://github.com/cjshell/cjsh/blob/master/tests/core/test_shell_dialect.py) check results from Zsh 5.9.
The shared script cases cover command strings, files, standard input, `eval` operands, and sourced files.

The invocation name `sh` selects `posix`. The names `bash`, `dash`, and `zsh` select their corresponding dialects when the build includes them.
An explicit `--dialect NAME` or `--posix` overrides the invocation name. The last selector wins.
Use `cjshopt dialect --list` to print each compiled dialect name on a separate line.
The list starts with the default dialect. Use `cjshopt dialect help` to see aliases such as `sh`.
Use `cjshopt dialect status` to print the active dialect name.
Use `cjshopt dialect NAME` to change the session dialect for subsequent commands. The switch preserves explicit options and reads no startup files.
Subshells and command substitutions inherit the mode. Their changes stay local.

All dialects initialize `PWD` and `IFS` even when the user ID has no account entry. Dash preserves an inherited `SHLVL` and leaves an absent one unset.
In POSIX mode, cjsh also sets `POSIXLY_CORRECT` to `1`.

Read the dedicated reference for each dialect:

- [Native (cjsh)](compatibility/cjsh.md) — feature support table, syntax, builtins, error rules, `ERR` trap, and dynamic `local` scope.
- [POSIX](compatibility/posix.md) — disabled extensions, POSIX.1-2024 rules, pre-parse aliases, and strict error handling.
- [Bash](compatibility/bash.md) — GNU Bash 5.3 differences, `shopt` options, dynamic variables, and prompt tools.
- [Dash](compatibility/dash.md) — inherited local values, options, syntax, and the tested version.
- [Zsh](compatibility/zsh.md) — tested plugins, Zsh aliases, ZLE and completion, parameter flags, glob qualifiers, and `emulate`.

### Scoped and sticky dialects

Ordinary functions use the dialect active when you call them.
Use `cjshopt dialect NAME --sticky` to switch the session and keep that dialect for new definitions.
For example, load several Bash tools with their usual initialization commands.

```sh
cjshopt dialect bash --sticky
eval "$(starship init bash)"
eval "$(zoxide init bash)"
cjshopt dialect cjsh
```

The last command returns the session to native mode. Starship and zoxide keep Bash for later calls.
A switch without `--sticky` stops tagging new definitions, even if you select the same dialect again.
The session keeps its explicit options. The definitions share the script options in effect at the end of the sticky selection.

To restore the caller's dialect and script options automatically, use this block in place of the previous example.
You can start in any session dialect.

```sh
cjshopt dialect bash {
    eval "$(starship init bash)"
    eval "$(zoxide init bash)"
}
```

Start the block with the literal words `cjshopt dialect`.
Write a literal dialect name so the parser can use its grammar for the body.
Place redirections after the closing brace. A leading assignment or redirection prevents the parser from recognizing the block.
For a temporary assignment, use `tag=temporary cjshopt dialect eval posix 'echo "$tag"'`.
The block runs in the current shell. Its variables and definitions remain available.
The block returns the status of the last command, or zero for an empty block.
Each nested block restores the enclosing dialect and sticky selection, including on `return`, `break`, or `continue`.

You can also limit a dialect to one command, string, or file.
Use `cjshopt dialect functions` to see which functions keep their own dialect.

```sh
cjshopt dialect eval bash "$(starship init bash)"
cjshopt dialect source posix ./helpers.sh
cjshopt dialect run zsh -- print -l one two
cjshopt dialect functions
```

In native `cjsh` mode, `eval --dialect NAME` and `source --dialect NAME` provide shorthand forms.

```sh
eval --dialect bash "$(starship init bash)"
source --dialect posix ./helpers.sh
```

Only native mode uses `--dialect` to change the dialect of `eval` or `source`.
In Zsh mode, `eval` skips one leading `--`. It evaluates other operands that start with `-`, including aliases and `--help`.

Functions, traps, `bind -x` commands, `complete` specifications, and string hooks keep the dialect of their scope or sticky switch.
Prompt variables (`PS0`, `PS1`, `PS2`, `RPROMPT`, `RPS1`, `PROMPT`, `PROMPT2`, and `PROMPT_COMMAND`) assigned there also keep that sticky dialect.
The last assignment sets the dialect for the whole prompt variable, even when it changes only one array element.
When the outer session invokes one later, cjsh enters its sticky dialect and restores the outer session on return.

- A successful block, scoped `eval`, or scoped `source` saves explicit script options such as `shopt -s extglob` for its functions and callbacks.
  A nonzero status discards those option changes. The caller keeps its own script options in both cases.
- A fresh Zsh block that switches to Bash uses the Bash default for `extglob`.
  A sticky Zsh selection keeps the session's Bash `extglob` setting separately from Zsh `extendedglob`.
- Session interactive options (`vi`, `emacs`, `monitor`, `history`, `hashall`, `noexec`, and `ignoreeof`) stay shared across dialects.
- Inside a sticky `bash` function called from native `cjsh`, `PIPESTATUS` exposes the last pipeline statuses as an indexed array, and `RANDOM`, `COMP_WORDBREAKS`, and `BASH_VERSINFO` follow Bash rules.
- After a scope enters or leaves POSIX mode, cjsh restores the caller's `POSIXLY_CORRECT` on return.
- In `zsh`, a script can use `PIPESTATUS` as an ordinary variable. A scoped call that uses it for pipeline results restores the caller's variable.
- When cjsh restores either variable, it preserves array keys, name references, numeric attributes, export settings, and readonly declarations.
- Unstamped native hooks such as `chpwd` run in the session dialect even when a sticky `posix`, `dash`, or `bash` function calls `cd`.
- A sticky Zsh function calls `chpwd` after a successful `cd` in any session. Use `cd -q` to skip it.
- Assign a prompt variable outside a scope with sticky mode off (for example, `PS1='\S \p \g'`) to clear its dialect tag.

## Configuration

Use `shopt` for Bash options. Use `cjshopt` to configure the editor and select a dialect.

```bash
shopt -s extglob
shopt -u extglob
shopt -p extglob
cjshopt dialect posix
cjshopt dialect status
cjshopt dialect cjsh
```

Add the desired command to `~/.cjshrc` to apply it to future interactive sessions.

## Known boundaries

- [`--posix`](../how-to/scripting.md#strict-posix-mode) targets POSIX.1-2024, with explicit extension restrictions and dedicated mode tests. It is not a standards certification.
- Scoped dialects share one variable table and one set of global hooks (`PS1`, `DEBUG` trap).
  Two tools that overwrite the same hook still conflict unless composed.
  Passing an array directly between a 0-based (`cjsh` or `bash`) function and a 1-based (`zsh`) function shifts element indexes by one.
- Exported functions (`declare -fx`) keep standard environment serialization and run in the child shell's dialect.
- See [Native (cjsh)](compatibility/cjsh.md#known-boundaries), [POSIX](compatibility/posix.md#known-boundaries), [Bash](compatibility/bash.md#known-boundaries), and [Zsh](compatibility/zsh.md#known-boundaries) for dialect-specific limits.

For maximally portable scripts, continue to target POSIX `sh` syntax and test with `cjsh --posix`.
