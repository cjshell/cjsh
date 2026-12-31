<!--
  language-compatibility.md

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

# Language Compatibility Inventory

Release builds include cjsh, POSIX, Bash, and Zsh by default. The Debug and coverage presets also include Dash.
Set `CJSH_DIALECTS=all` when you configure a release build to include Dash.
Use `CJSH_DIALECTS` to select a different subset.
Run `cjsh --help` to see the available dialects. The shell rejects a name that the build omits.

| Dialect | Run a script | When to use it |
| --- | --- | --- |
| Native (default) | `cjsh script.sh` | Use cjsh extensions such as arrays and `[[ … ]]`. |
| POSIX | `cjsh --posix script.sh` | Check portable `sh` scripts with native extensions such as `[[ … ]]` disabled. |
| [Bash (experimental)](#experimental-bash-dialect) | `cjsh --dialect bash script.sh` | Test scripts that use GNU Bash 5.3 features. |
| [Dash (experimental)](#experimental-dash-dialect) | `cjsh --dialect dash script.sh` | Run scripts that use Dash 0.5.12 behavior, including inherited local values. |
| [Zsh (experimental)](#zsh) | `cjsh --dialect zsh script.zsh` | Run scripts with Zsh word splitting, array indexes, and glob qualifiers. |

Each experimental dialect supports the features that this page describes. cjsh does not claim POSIX certification or full compatibility with another shell.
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

## Current support

`+i` cancels an earlier `-i` at startup. The shell then detects interactive mode from its input and error streams.
All dialects enable `hashall` by default. Use `set +h` to disable automatic command caching.

| Area | Status | CJSH behavior |
| --- | --- | --- |
| Portable shell syntax | Broad support | Functions, pipelines, redirections, substitutions, control flow, traps, job control, and the standard parameter operators are covered by the shell test suite. `--posix` disables or rejects CJSH extensions where practical. |
| Indexed arrays | Supported extension | `declare -a`, indexed assignment, `${array[index]}`, `${array[@]}`, `${!array[@]}`, and `${#array[@]}` are supported. |
| Associative arrays | Supported extension | `declare -A map=([key]=value)`, element assignment/unset, key/value expansion, length expansion, local scope, and reusable `declare -p` output are supported. |
| Namerefs | Supported extension | `declare -n`/`typeset -n`/`local -n` can reference scalars or array elements. Reads, assignments, `${!ref}`, normal `unset`, and `unset -n` follow Bash-style reference behavior. |
| Coprocesses | Supported extension | Simple commands, pipelines, unnamed compound commands, and the recommended `coproc NAME { command; }` form run asynchronously. Descriptors are published in `NAME[0]`/`NAME[1]`, the PID in `NAME_PID`, dynamic descriptor redirection is supported, and `read -u` can consume the output. |
| Extended globs | Supported, opt-in | Run `shopt -s extglob` to enable `?()`, `*()`, `+()`, `@()`, and `!()` in pathname expansion, `case`, and parameter patterns. Pattern matching in `[[ … ]]` enables extended globs automatically. POSIX mode disables extended globs. |
| Extended test `[[ … ]]` | Supported extension | Supports `==`, `!=`, `=~` (`BASH_REMATCH`), `-v`, `-o`, tilde expansion, `&&`/`||`, and grouping without word splitting or pathname expansion. Disabled in POSIX mode. |
| Parameter extensions | Supported extension | Supports substrings `${var:off:len}`, case modification `${var^}`/`${var^^}`/`${var,}`/`${var,,}`/`${var~}`/`${var~~}`, transformations `${var@Q}`, `${var@P}`, `${var@a}`, `${var@u}`, `${var@U}`, `${var@L}`, `${var@E}`, `${var@A}`, `${var@K}`, and `${var@k}`, indirect expansion `${!var}` and `${!prefix@}`/`${!prefix*}`, and array-wide forms. Disabled in POSIX mode. |
| Named file descriptors | Supported extension | Supports `{fd}>file`, `{fd}<file`, and `{fd}>&-` to allocate and close descriptors `>= 10` dynamically. Disabled in POSIX mode. |
| No-fork command substitution | Supported extension | Supports `$(< file)`, `${ cmd; }`, and `${| cmd; }` without forking a subshell. As in Bash, the `}` closes the substitution where a reserved word can be, also before other text. Disabled in POSIX mode. |
| `shopt` options | Supported extension | Native and Bash modes support `autocd`, `dotglob`, `expand_aliases`, `extdebug`, `extglob`, `failglob`, `globskipdots`, `globstar`, `huponexit`, `nocaseglob`, `nocasematch`, and `nullglob`. Bash mode also supports `assoc_expand_once`, `cdable_vars`, `checkhash`, `checkwinsize`, `cmdhist`, `execfail`, `globasciiranges`, `histappend`, `hostcomplete`, `inherit_errexit`, `interactive_comments`, `lastpipe`, `localvar_inherit`, `localvar_unset`, `login_shell`, `patsub_replacement`, `progcomp`, `promptvars`, `shift_verbose`, `sourcepath`, `varredir_close`, and `xpg_echo`. Use `shopt -o` for `set -o` options. Disabled in POSIX mode. |
| `DEBUG` and `RETURN` traps | Supported extension | `trap COMMAND DEBUG` runs before commands and `trap COMMAND RETURN` runs after functions or sourced files in native and `bash` modes. Functions inherit `DEBUG` and `RETURN` traps only when `set -T` (`functrace`) is active. `shopt -s extdebug` also enables `functrace` and `errtrace`. A nonzero `DEBUG` trap then skips the next command. Rejected in POSIX mode. |
| Case continuation | POSIX.1-2024 and extension | `;&` executes the next clause body without testing its pattern and is available in POSIX mode. `;;&` continues testing subsequent patterns and is rejected in POSIX mode. |
| ANSI-C and locale quoting | POSIX.1-2024 and extension | `$'…'` decodes escapes such as `\n`, `\t`, `\e`, `\x41`, `\101`, `\u00e9`, `\U0001F600`, `\'`, and `\cA` in all dialects. The `$` that ends `$$` does not start one, so `$$'x'` is the process ID followed by `x`. `$"…"` performs double-quoted expansion in non-POSIX modes. |
| Brace range strides | Supported extension | Numeric and character ranges accept `{start..end..stride}`. Direction is inferred, and numeric zero padding is preserved. |
| Pattern replacement | Supported extension | `${parameter/pattern/replacement}` uses the leftmost-longest wildcard match. `//` replaces all matches, and `/#` or `/%` anchors one replacement. When `patsub_replacement` is enabled, unquoted `&` expands to the matched text and `\&` emits a literal `&`. Respects `nocasematch`. |
| Programmable completion and bindings | Supported extension | Supports `bind` (including keymap-aware `-x` commands with `READLINE_LINE`, `READLINE_POINT`, and `READLINE_MARK`, Readline functions, multi-key chords, macros, and Readline variables), `complete`, `compgen`, and `compopt` with `COMPREPLY`, `COMP_WORDS`, `COMP_CWORD`, `COMP_LINE`, `COMP_POINT`, `COMP_WORDBREAKS`, `COMP_TYPE`, and `COMP_KEY`. A `-W` word list expands as in Bash, without pathname expansion. `bind -p` and `bind -q` show only the keys that `bind` set. Disabled in POSIX mode. |
| Symbolic `umask` permission copies | Supported in both modes | A source class of `u`, `g`, or `o` supplies the permissions for `=`, `+`, or `-`. For example, `umask g=u` copies the owner's allowed permissions to the group. Later operations use the results of earlier operations in the same operand. |

`for` and `select` require a literal variable name and an unquoted `in` keyword before
an explicit list. Malformed headers such as `for i n 1 2; do ...; done` report a syntax
error with status 2. Omitting the list (`for i; do ...; done`) uses positional parameters;
an explicit empty `for` list runs no iterations. Loop lists use normal word expansion,
including quoted literals and brace ranges with surrounding or following words.

One-line function bodies are recognized by interactive validation, including CJSH's
compact `function sayhello {echo hello}` form. For conventional shell syntax, use
`function sayhello { echo hello; }`; for POSIX scripts, use
`sayhello() { echo hello; }`.

Function headers may put the opening brace on the next line. Function bodies and
command groups support mixed inline and multiline layouts, with quoted and escaped
delimiters preserved as literal text. Syntax-only mode (`-n`) rejects unfinished
function bodies and control-flow blocks.

Interactive validation treats `then`, `do`, `fi`, `done`, and `esac` as control
keywords only where a command can begin. Using those words as arguments, in
quotes, or in comments does not complete an unfinished block.

A scalar parameter such as `${name:-word}` expands its operand only when the operator selects it.
Both dialects allow a line continuation in a scalar assignment name or before its equals sign.
Quoted parts of a default word stay together during field splitting.
In UTF-8 locales, both dialects split fields on whole `IFS` characters.
Quoted `"$*"` joins positional parameters with the first `IFS` character.
In prefix and suffix removal, ANSI-C quotes preserve literal pattern characters.
For example, `"${value%$'b'*}"` removes the shortest suffix that starts with `b`.
With `set -u`, both dialects report an error when prefix or suffix removal reads an unset variable.
Arithmetic expansion follows the same rule. A plain assignment such as `$((x = 3))` skips the previous value and can initialize an unset variable.
In a native string comparison, `[[ $name == "a*" ]]` compares against the two literal characters.
An unquoted `a*` matches a shell pattern.
A pattern with more than 64 nested groups does not match.
In non-POSIX modes, brace expansion keeps a word literal if it exceeds 128 levels of brace nesting, 10,000,000 results for a single group or range product, or 20,000,000 combined results.
The arithmetic parser reports an error if an expression requires more than 128 levels of recursion.

Both dialects expand substitutions inside arithmetic expressions before calculating the result.
For example, `value=$(( $(printf 6; exit 7) + 1 ))` sets `value` to `7` and returns status 7.
Arithmetic follows the operators, precedence, and integer forms of bash, in both dialects:

- Integers can be decimal, octal with a leading `0`, hexadecimal with `0x`, or `base#digits`
  for bases 2 to 64.
- A variable's value is evaluated as an expression, so `x=1+2; echo $((x*2))` prints `6`.
- `&&`, `||`, and `?:` do not evaluate, or assign in, the operand that they do not use.
- After a number or a group in parentheses, `--` and `++` are a binary sign and a unary sign, so `$((7--3))` is `10`.
  Next to a variable, each is one operator.
- An invalid digit, operator, or operand is an error with status 1, or 2 in POSIX mode.

In a native array literal, `values=(")" "" "two words")` preserves all three elements.

In native and `bash` modes, `${!name}` uses the value of `name` as the name of another parameter.

- The value can be a name, an array element such as `values[i+1]`, a positional parameter, or a special parameter.
- Each parameter operator works on the result, as in `${!name^^}`, `${!name:1:2}`, and `${!name-default}`.
- If `name` does not exist, or its value is not a valid parameter, the expansion is an error.

An indexed array subscript is an arithmetic expression. An associative array subscript is a key.
A key can contain spaces, a tilde prefix, quoted text, and the value of a parameter.
`read`, `printf -v`, `unset`, `test -v`, `${!name}`, and namerefs accept a subscript that comes from a value.
Such a subscript can use parameters and arithmetic. For safety, it cannot run a command, although Bash allows it.

The integer, lowercase, and uppercase attributes apply to each assignment.
Examples are `read`, `printf -v`, `getopts`, and the variable of a `for` or `select` loop.

Both dialects set `PPID` to the parent process ID at shell startup. A subshell retains that value. In `bash` mode, `PPID` is read-only.
`$_` holds the last argument of the previous foreground simple command.
In native and `bash` modes, `~+` expands to `PWD` and `~-` expands to `OLDPWD` when those variables exist.
In `cjsh` and `posix` modes, `RANDOM` and `SECONDS` are ordinary variables.
In `bash` mode, cjsh provides dynamic and compatibility variables:

- `RANDOM` supplies values from 0 through 32767 until assigned.
- `SECONDS`, `EPOCHSECONDS`, and `EPOCHREALTIME` track elapsed and epoch time.
- `BASHPID`, `UID`, `EUID`, `OSTYPE`, `HOSTTYPE`, `MACHTYPE`, `SHELLOPTS`, `BASHOPTS`, `HISTCMD`, `DIRSTACK`, and `BASH_VERSINFO` report runtime state.
- `FUNCNAME`, `BASH_SOURCE`, and `BASH_LINENO` track the active call stack.

In non-POSIX modes, `declare`, `typeset`, and `local` support `-i` (integer), `-l` (lowercase), `-u` (uppercase), `-a`, `-A`, `-n`, `-r`, `-x`, `-g`, and `-p`.
Non-POSIX modes also provide `let`, `mapfile`, `readarray`, `caller`, `logout`, `enable`, `bind`, `complete`, `compgen`, and `compopt`.
`export` supports `-n`, `NAME+=value`, and `NAME=(...)`.
`readonly` supports `-a`, `-A`, `NAME+=value`, and `NAME=(...)`.
`dirs` supports `-c`, `-l`, `-p`, `-v`, `+N`, and `-N`. `pushd` and `popd` support `-n`, `+N`, and `-N`, and print the stack after each change.
`type` supports `-a`, `-f`, `-p`, `-P`, and `-t`.
For a command name with a slash, `command -v` prints an absolute path. In the `bash` dialect, it prints the name as given.
In non-POSIX modes, `declare -p`, `set`, the `@Q`, `@A`, and `@K` transforms, and the `set -x` trace print values in the Bash 5.3 formats.
In the `bash` dialect, `printf %q` escapes with backslashes. The `cjsh` dialect uses single quotes.
`history` supports `-c`, `-d OFFSET`, `-a`, `-w`, `-r`, `-n`, `-s`, and `-p`.
In `bash` mode, `history -d` also accepts a negative offset and a range, such as `-d -1` and `-d 2-4`.
An interactive shell saves each line at once. There, `-a` and `-n` do not accept a file.
`hash` supports `-r`, `-d`, `-l`, `-p PATHNAME`, and `-t`.
`hash -l` and `hash -lt NAME` quote paths and names as needed so the commands restore the same entries.
`hash -t NAME` prints the path without quoting it.
In the Bash dialect, pipeline children leave the parent shell's command table and hit counts unchanged.
With `lastpipe`, the final stage can update the table when it runs in the parent shell.
`printf` supports `%(fmt)T` date formatting in non-POSIX modes.
`read` supports `-N` and `-s` in non-POSIX modes.
`read` accepts `-e`, but the terminal supplies the line editing.
`read` ignores `-i` as Bash does without `-e` or without a terminal. With both, `read` reports an error.
`kill -L` prints a numbered signal table.
`help [BUILTIN ...]` displays usage for named builtins.
`set -o vi` and `set -o emacs` toggle Vi and Emacs line-editing modes.
`set -P` enables physical directory tracking for `cd` and `pwd`.
`set -T` enables `DEBUG` and `RETURN` trap inheritance in functions.
`set +o` prints reusable commands to restore shell options.
`GLOBIGNORE` filters pathname expansion matches in non-POSIX modes.
While `GLOBIGNORE` has a value, a pattern also matches hidden files. The removal of `GLOBIGNORE` turns `dotglob` off.
The `time` keyword measures a pipeline or a compound command, and `TIMEFORMAT` sets the format of its report.
In native and Bash modes, cjsh reads `SHELLOPTS` from the environment at startup unless secure mode is active.
In native and Bash modes, `compgen -A shopt` lists the option names that `shopt` accepts in the active dialect.
`BASHOPTS` lists the enabled options from that set.
The POSIX and Zsh dialects treat `SHELLOPTS` and `BASHOPTS` as ordinary variables.
When a signal ends a foreground command, cjsh prints the name of the signal on standard error.
`SIGINT` and `SIGPIPE` give no message.
cjsh ignores NUL bytes in a script, in standard input, and in a sourced file.
When the environment has no `PATH`, cjsh sets the shell variable `PATH` to the default path of the system.
cjsh does not export this value. An empty `PATH` from the environment stays empty.
`PROMPT_DIRTRIM` trims leading path segments in `\w` prompt escapes.
`shopt -s lastpipe` runs the last stage of a non-job-control pipeline in the current shell.

In both dialects, `eval` and `unset` succeed with no operands. They accept `--` before their operands.
The `shift`, `return`, and `exit` builtins accept `--` before an optional numeric operand.
Both dialects accept `. -- FILE [ARG ...]`. Native mode also accepts `source -- FILE [ARG ...]`.
Omitting the filename gives status 2.
Use `printf -- FORMAT` to end option parsing. The `%c` conversion writes the first byte of its operand, as POSIX requires. For a multibyte character, `%c` writes only the first byte. An empty or absent operand gives a null byte.
In a `printf` format, `\c` is text. Only a `%b` operand stops the output with `\c`. A `%b` operand keeps `\"` as two characters.
`printf %b` accepts flags, field width, and precision. Width and precision apply to the decoded bytes, including embedded NUL bytes, and `\c` stops output after the padded field.
`printf` accepts one to four hex digits for `\u`, one to eight hex digits for `\U`, and `\E` as ESC.
`alias -p` prints all aliases in reusable form, ignores operands, and returns status 0.
In a deleted directory, `pwd -P` writes an error to standard error and returns status 1. Without `--posix`, `pwd` and `pwd -L` print the last known path and return status 0. In POSIX mode, `pwd`, `pwd -L`, and `pwd -P` all fail with status 1.
`mapfile -C` runs its callback before it assigns the array element.
If `-u` names a closed file descriptor, `mapfile` and `readarray` report an error, return status 1 and leave the array unchanged.
An open descriptor at end of file still clears the array unless you specify `-O`.
`declare -fx` exports functions and returns status 0.
`type` without a name prints nothing and gives status 0.
For `%s`, `printf` ignores the `0` flag and pads the field with spaces.
For numeric conversions, `printf` treats a lone single or double quote as zero.
Numbered arguments can supply both width and precision. For example, `printf '[%3$*1$.*2$s]' 6 2 abcdef` prints `[    ab]`.

In both dialects, `read -d` accepts a single-byte delimiter. An empty delimiter argument selects the NUL byte.
For example, `IFS= read -r -d '' path` reads one NUL-terminated pathname, including any embedded newlines.
When you omit the variable name and the `-a` option, `read` assigns the record to `REPLY` without field splitting.
Native and Bash modes accept array elements as targets, as in `read 'values[1]'`.
In native and Bash modes, `read -n` and `read -N` count characters in the current locale.
`read -r -n 1` reads all of `é` in a UTF-8 locale and just its first byte in the C locale.
`read -N` ignores the delimiter. `read -n` stops at the delimiter or the input limit.
Without `-r`, `read -n` counts escaped input once and excludes backslash-newline pairs.
In native mode, `read -t 0` checks whether input or EOF is ready.
It leaves the input and destination variables untouched.
At end of input, `read` assigns the partial record and returns status 1.
It discards an unpaired trailing backslash unless `-r` is active.

`set -` disables tracing and verbose mode. Operands after `set -` replace the positional parameters.
`set -v` writes each line of shell input to standard error when the shell reads the line.
The lines include comments, blank lines, and the lines of a here-document.
The shell writes the text of a function or of a compound command one time.
In the `bash` dialect, the shell also writes the text that `eval` reads and the text of a trap action, as Bash does.
`set -x` writes one trace line for a command that `command` runs.
In non-POSIX modes, `set -x` also traces each evaluated term of `[[ ]]`, each arithmetic command, and the head of `for`, `select`, and `case`.
The format is that of Bash 5.3. In POSIX mode, these heads have no trace line.
`$-` contains `s` when the shell reads its commands from standard input.
When standard input has the `O_NONBLOCK` flag, the shell removes the flag and waits for data.
`read` and `mapfile` do the same for their input descriptor.
`wait 0` returns status 127, because no process has the ID 0.
In POSIX mode, `test` and `[` apply the collation order of the locale to the `<` and `>` operators. The other dialects apply the byte order, as Bash does outside POSIX mode.
`unset -f` accepts each function name. A name that no function has is not an error.
With `-f` and `-v` together, `unset` applies the last option in POSIX mode. The other dialects report an error with status 1, as Bash does.
`unset LINENO` removes the special meaning of `LINENO`. A later assignment makes an ordinary variable.
`kill -l 130` prints `INT`. Use `--` to end option parsing in `kill`.
`jobs` prints nothing when no jobs exist. `export NAME` can export a readonly variable.
`jobs` and each job notice show a simple command as the user gave it, such as `sleep $x > /dev/null`. The text does not show the expanded words. Only the `bash` dialect also shows the text of a here-document.
In POSIX mode and the `bash` dialect, an interactive shell prints `[1] 1234` for a new background job, as POSIX requires. The number after the job number is the value of `$!`.
In these two modes, the notice for a job that ended or stopped has the format of the `jobs` line, such as `[1] + Done sleep 1` in POSIX mode.
The `cjsh` dialect adds the command name to the first notice and keeps its own format for the other notices.

## Script error rules

A runtime diagnostic identifies the input and the command's line. Lines start at one.
For sourced files, the location uses the source path. For `eval`, lines count from the start of its argument.

A non-interactive shell stops a script after the errors that stop it in bash 5.3.
The table compares native mode with `--posix`. Both modes apply these rules to `-c` strings, script files, and scripts on standard input.

An interactive shell continues after these errors, with one exception.
In `--posix` mode and in the `bash` dialect, `set -e` also ends an interactive shell after a command fails.

| Error | Native exit status | `--posix` exit status |
| --- | --- | --- |
| A command fails while `set -e` (`errexit`) is on | The status of the command | The status of the command |
| An unset parameter while `set -u` (`nounset`) is on | 127 for `-c`, 1 for files and stdin | 2 |
| `${name?word}` with an unset `name` | 127 for `-c`, 1 for files and stdin | 2 |
| A syntax error | 2 | 2 |
| An error in `$((expression))`, such as a division by zero | The shell skips the rest of the line with status 1. The script continues. | 2 |
| An invalid `${...}` expression | The shell skips the rest of the line with status 1. The script continues. | 2 |
| An invalid parameter name in `${!name}` | The shell skips the rest of the line with status 1. The script continues. | Not available |
| An unknown transformation, such as `${name@Z}` | 1 | Not available |
| `break` or `continue` with a count that is not a number | 2 | 1 |
| `break` or `continue` with a count less than 1 | The loops end with status 1. The script continues. | 2 |

In the `bash` dialect, an error that skips the rest of the line gives status 1.
An arithmetic error in an array subscript, or in a value for an integer variable, also skips the rest of the line.
Such an error does not run the `ERR` trap. After an arithmetic error, the script continues even with `set -e`.
An error in `((expression))`, `let`, or `[[ ... ]]` only gives that command status 1.
In the `bash` dialect, a command runs without a prefix assignment to a readonly variable. In the other dialects, the command does not run.

If `x` is unset, `${x?boom:137}` reports `x: boom:137` in both dialects.
The colon and digits belong to the error message.

If a redirection on a foreground brace group fails, the shell skips the group and returns status 1.
During interactive startup, Ctrl-C in a command substitution also cancels the enclosing command and its redirections.
When SIGINT interrupts a command under `cjsh -i` with redirected standard input,
the shell resumes at the next complete command.
An interactive POSIX shell ignores untrapped TERM. An interactive native shell exits on untrapped TERM.
When untrapped TERM or HUP terminates the shell, it also cancels active command and process substitutions.
Without a controlling terminal, the shell also signals the substitution's process group, including background jobs and external grandchildren.
With a controlling terminal, foreground commands share terminal input and Ctrl-C with the surrounding pipeline.
A foreground command substitution can read from the terminal even when `set -m` enables job control.
With job control, the terminal sends Ctrl-C to the foreground job only.
A script with `set -m` that does not trap or ignore `SIGINT` then ends too.
For a pipeline, the last command counts. Bash also ends the script when `SIGINT` ends a different command of the pipeline.
The same rule applies to a job that `fg` waits for.
The `SIGINT` trap action does not run in that case, because the shell did not receive the signal.
After a trapped or ignored `SIGINT`, the commands that follow continue.
An interactive shell that traps or ignores `SIGINT` runs the rest of the line after Ctrl-C ends the foreground job, as in Bash.
Ctrl-C at the prompt sets `$?` to 130.
The `INT` trap action runs then.
A trapped signal interrupts `wait`. The status is 128 plus the signal number.
A signal that arrives while a trap action runs starts its action in that action.
As in Bash, `WINCH` and `CHLD` do not start their action again in that action.
cjsh stops the script with an error when trap actions nest without end.
Pending trap actions run in signal number order.
A `CHLD` trap action runs one time after one or more child processes end.
A builtin in a command substitution can run without a child process and then starts no `CHLD` action.
The shell keeps its `SIGCHLD` handler when a script ignores or resets `CHLD`, so the shell can still wait for child processes.
In POSIX mode, a pending `CHLD` action stops `wait` with status 128 plus the signal number when `wait` must wait longer.
In the other dialects, the `CHLD` action runs and `wait` continues, as in Bash.
A directory of `PATH` with the name of a command is not a command. The status is 127.
A command that the system finds but cannot start gives status 126. An example is an argument list that is too long.
A path that the system cannot resolve gives status 127. Examples are a path through a file, a loop of symbolic links, and a name that is too long. Bash gives status 126 for these paths.
`exec` gives the same status as a simple command for each of these errors.
`wait` handles its operands in order, and the last operand sets the status.
Without operands, `wait` in a subshell ignores the jobs of the parent shell and returns status 0.
In native, POSIX and Bash modes, `(wait "$pid")` returns 127 for a job of the parent.
The same rule applies to a job ID.
The parent keeps the exit status, even if the child finished before the subshell started.
Zsh mode and Bash command substitutions can read a copy of a completed job's status.
`fg` and `bg` in a subshell fail for a job of the parent shell.
A command substitution reports the `monitor` option of the shell in `$-`, `set -o`, and `set +o`.
A bad operand gives status 2, or 1 in the `bash` dialect, and `wait` continues with the next operand.
In POSIX mode, `wait` stops at an operand that is not a number or a job ID.

In both dialects, a non-interactive shell keeps the inherited action for untrapped `SIGTSTP`.
With the default action, `SIGTSTP` suspends the shell unless its process group is orphaned.
Use `SIGSTOP` to suspend a shell in an orphaned process group.

The shell reads and runs one complete command at a time. A
complete command ends at a newline that is not inside a quote, a substitution, or a
compound command. The complete commands before a syntax error run. No part of the
complete command that has the error runs, and the error then stops the script.

A command substitution or a subshell stops only itself. An interactive shell does not
exit after these errors. It stops the current command line and shows a new prompt.
For the two parameter errors above, the child exits with status 1 in native mode and 2
in `--posix` mode.

A subshell of an interactive shell follows the rules for a non-interactive shell, as POSIX requires.
An error that ends a non-interactive shell ends that subshell, and the interactive shell continues.
In `--posix` mode, an interactive shell also stops the command line after an assignment to a readonly variable or an error in `$((expression))`.
The status is 2.
After an error in a special builtin, an interactive `--posix` shell continues the line, as Bash does.
An error that stops the line keeps its status. A leading `!` does not change it.

`exit` asks for confirmation only in an interactive top-level shell.
A native or `bash` shell asks when it has a running job or a stopped job.
A POSIX shell asks only when it has a stopped job.
A second `exit` directly after the warning ends the shell.
Scripts and subshells exit immediately.

In `--posix` mode, an error in a special builtin ends a non-interactive shell.
A syntax error in `eval`, or in a file that `.` reads, ends the shell with status 2.
The `command` prefix removes this exit. After `command eval 'if'`, the status is 2 and the script continues.
When the operand of `.` is a directory, the status is 1 and the script continues, as in `bash --posix`.
After `command break` or `command continue` with an invalid count, the script and the loop continue.
In POSIX mode, `set` with an invalid option and `exit` with more than one operand give status 2.
An invalid `trap` option also ends a non-interactive POSIX shell with status 2. The shell continues after an action without a condition (status 2), and after an invalid condition name (status 1).
In POSIX mode, a pattern removal such as `${@%pattern}` applies to each positional parameter.
A test such as `"${@:-word}"` gives one field for each positional parameter.
In POSIX mode, a command with a name does its redirections before the shell expands its prefix assignments. A command substitution in an assignment sees the files and the descriptors of those redirections. The error for a readonly name goes to the error stream that those redirections set. Bash and the other dialects expand the assignments first.
An assignment to a readonly variable also ends a non-interactive POSIX shell with status 2.
In POSIX mode, `hash` without operands prints one path name on each line. An empty table prints nothing.
In POSIX mode, `read` gives status 1 only for the end of input. An invalid name or a readonly variable gives status 2.

The `.cjsh` extension has no special meaning. To run `./setup.cjsh`, you need execute permission.
The system uses the interpreter and argument from the shebang.
For executable text without a shebang, cjsh uses `/bin/sh`.
For a bare name such as `setup.cjsh`, cjsh searches `PATH`.

Use `cjsh setup.cjsh` to run a readable script in a new cjsh process without execute permission.
Use `source ./setup.cjsh` to run it in the current shell.

Outside Zsh mode, `fc` reads, edits, and replays history only in an interactive shell.
In non-POSIX modes, its explicit `-c` and `--command` forms remain available in non-interactive shells.
POSIX mode rejects `-c` and `--command`.
A negative history number counts back from the current entry. Use `fc -e -` to replay without an editor.
`command -v` reports functions, aliases, builtins, keywords, and executable paths.
In POSIX mode, `command -V` identifies a special builtin as a `special shell builtin`.
POSIX mode does not have the extension builtins, such as `history`, `shopt`, and `pushd`.
There, such a name runs an external command. Without one, the status is 127.
In POSIX mode, special builtins such as `eval` take precedence over functions with the same name.
In native mode, the function takes precedence. Both modes prefer functions over regular builtins.
`cjsh --posix -n` rejects function definitions that use a special builtin name.
`getopts` sets the result to `?` for an invalid option and allows the option loop to continue.
At the end of options, `getopts` returns status 1, sets the result to `?`, and unsets `OPTARG`.

`test` and `[` compare file modification times in both dialects. Native `[[` uses the same rules.
If only one path resolves to a file, `-nt` and `-ot` treat that file as newer.
If neither path resolves, both comparisons return false.

In both dialects, `cd` uses the current value of `HOME` when you omit the directory. `cd -` uses the current value of `OLDPWD`.
`cd ""` rejects the empty directory operand and normally returns status 1.
With `cd -Pe`, status 1 means the directory changed but cjsh could not determine its physical pathname.
Other errors under `cd -Pe` return status 2. The last `-L` or `-P` option selects the directory mode.
`pwd` prints the directory that `cd` set. An assignment to `PWD` does not change the output.
At startup, the shell takes `PWD` from the environment only when the value is an absolute path of the current directory without a `.` or `..` component. For each other value, the shell sets `PWD` to the physical path, as POSIX requires.
In both dialects, `command exec >file` redirects subsequent commands in the same shell.

In non-POSIX modes, cjsh expands a redirection target as Bash does, with word splitting and globs.
The result must be one word. Another count gives `WORD: ambiguous redirect` and status 1.
In the `cjsh` dialect, a glob that matches more than one path stays as text, and the pattern is the file name.
A descriptor that a redirection duplicates onto itself, such as `3>&3`, stays as it is. This is not an error for a closed descriptor.
A here-string does not split its text or expand globs in it.
POSIX mode does not split a redirection target or expand globs in it.

In POSIX mode, `cmd &> file` means `cmd &` and then `> file`.
The command runs in the background with the standard output of the shell, and the file is empty.
`cmd &>> file` means `cmd &` and then `>> file`. The shell gives no message for either form.
Bash with `--posix` still writes the output and the errors of the command to the file.
In a portable script, use `cmd > file 2>&1`. `cjsh --posix -n` reports `&>` and `&>>`.

Pathname expansion keeps the slashes of the pattern. The pattern `d//e*` gives `d//e1`.
The last component of a pattern needs only read permission for its directory.
A last component without a pattern character, or a slash after the last component, needs the file to exist.
A symbolic link whose target does not exist is a match. With a slash after the link, it is not a match.
With `globstar`, `**` does not go below a symbolic link to a directory.
After a directory prefix, the link itself is a match, as in bash.

In POSIX mode and the `bash` dialect, cjsh expands aliases in the text of each complete command before it parses the command.
An alias value can supply a reserved word such as `do` or `in`, the end of a `case` item, or the start of a here-document.
A value that ends in a blank makes cjsh check the next word for an alias.
cjsh does not replace a `case` pattern or a number before a redirection operator, and it keeps the lines of a here-document.
That expansion does not include the body of a command substitution.
cjsh reads the body again when the body runs, and the aliases of that time apply.
Bash in POSIX mode expands the aliases of a body with its command.
A function body thus keeps the aliases of the function definition, but its command substitutions do not.
POSIX finds the end of a command substitution in double quotes without alias replacement. cjsh does this for each command substitution.
The native dialect expands the aliases of a pipeline, with its command substitutions, when the pipeline runs. An alias value cannot start a here-document there.

An alias value can start with another alias in each dialect.
A reserved word in its position is not an alias in any dialect. Bash in default mode replaces it.
An alias does not apply in its own value. In the native dialect, this rule includes the command substitutions of the value.
In POSIX mode and the `bash` dialect, an alias can run again in a command substitution of its own value. Bash and yash start processes without end there.
cjsh stops after 128 levels and reports `alias: maximum nesting depth exceeded`.

In Zsh mode, the shell checks the original spelling of a word before it expands parameters.
A quoted word can match an alias whose name includes the same quotes.
Use `setopt POSIX_ALIASES` to limit expansion to plain words and exclude reserved words.

Zsh mode supports these alias forms.

- `alias -g G='| grep'` defines a global alias. The shell can expand `G` after a command name. Global aliases can also replace operators.
- `alias -s txt=less` lets you use `notes.txt` as a command. The shell inserts `less` before the file name.
- `alias -r` lists regular aliases. `alias -L` prints reusable definitions. Use `+g` or `+s` to list only names.
- `alias -m 'prefix*'` lists matching names. The shell checks each pattern in order. Use `unalias -m 'prefix*'` to remove matches.
- `unalias -a` clears regular and global aliases. Use `unalias -as` to clear suffix aliases.
- Zsh rejects `name () { ... }` if an alias supplies the name. Use `setopt ALIAS_FUNC_DEF` to permit this form.
  The `function` keyword prevents regular aliases from replacing the names. Global aliases still apply.

Outside Zsh mode, `alias` rejects a name that has a blank, a quote character, `$`, a backquote, a backslash, or an operator character.
The `bash` dialect also rejects `/`, as Bash does.
In POSIX mode and the `bash` dialect, `unalias -a` ignores its operands. The native dialect reports them.

A command substitution in a downstream pipeline stage can read the output of the preceding stage.
For example, `printf hello | printf '%s' "$(cat)"` prints `hello`.
A command substitution removes only the final newlines of the output. A final carriage return stays.
A backslash at the end of the input is a literal backslash.

In both dialects, a pipeline stage that runs `exit N` supplies status N to the pipeline.
For example, `true | exit 7` returns 7 and the surrounding shell can continue.
In native mode, `enable -n` also disables a builtin in the first stage of a pipeline.
When `echo` reads a name reference in that stage, subscript assignments stay in the child.

In POSIX mode, `case` expands a leading unquoted tilde in the subject and each tested pattern.
Pattern characters from the home directory match literally.
In non-POSIX modes, `~+` and `~-` give `PWD` and `OLDPWD`. `~N`, `~+N`, and `~-N` give an entry of the directory stack.
In an assignment value, a tilde starts a tilde prefix only at the start of the value or after an unquoted colon.
A tilde that follows an expansion stays a tilde, also when the expansion gives no text: `a=${empty}~` assigns `~`.
The native dialect ends a tilde prefix at an escaped slash, so `~\/x` is a path below the home directory. POSIX mode and the `bash` dialect keep `~/x`.

`export`, `readonly`, `local`, `declare`, and `typeset` expand each `NAME=value` operand as an assignment.
The value gets no field splitting and no pathname expansion, and a tilde expands after the `=` and after each colon.
`alias` expands its `NAME=value` operands in the same way.
`command` keeps these rules for the utility that it runs. In the `bash` dialect, the name of the utility must be the first word, as in Bash.
An operand of an ordinary utility gets field splitting: `command printf '%s\n' a=$v` prints one line for each field.

`cd` keeps exactly two leading slashes of a logical path, as POSIX requires. `cd //usr` sets `PWD` to `//usr`, and `cd ///usr` sets it to `/usr`.
A quoted `~` operand of `cd` names a directory with that name. In POSIX mode and the `bash` dialect, `cd -- -/sub` names the directory `-/sub`. In the native dialect, `-/sub` is a path below the previous directory.
`umask` accepts an octal mode of one to four digits. The `bash` dialect prints the new mask for `umask -S MODE`, as Bash does.

History expansion uses the shell grammar inside backquotes.
In `` echo `ls # it's` !! ``, the apostrophe belongs to the comment, and cjsh expands the final `!!`.
An unmatched apostrophe inside backquotes also leaves later history events active.
For example, cjsh expands both events in `` echo `echo it's !!` z !! ``.
Bash 5.3 leaves both example lines unchanged during interactive history expansion.

### ERR trap

The native dialect supports `trap COMMAND ERR` with bash semantics. The ERR trap runs
after a command returns a nonzero status, in the cases where `set -e` would stop the
script. It does not run for these commands:

- the condition of `if`, `while`, or `until`
- a command in a `&&` or `||` list, except the last command
- a command after `!`

The trap sees the failed status in `$?`. Functions, command substitutions, and subshells
inherit the ERR trap only when `set -E` (`set -o errtrace`) is on.

`--posix` mode rejects `trap COMMAND ERR` with the message `ERR: bad trap` and status 1. The script continues. `--posix` mode also rejects `set -E` and
`set -o errtrace`. When `set` rejects an option, it changes no options.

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

### Zsh

Use `cjsh --dialect zsh` for the subset of Zsh 5.9 that this reference describes.
cjsh runs scripts and interactive commands with its own interpreter.
It uses its own startup files and does not read `.zshrc` automatically.
Only live comparisons require a separate Zsh installation.

By default, `ZSH_VERSION` reports `5.9` for compatibility.
That value does not guarantee support for every Zsh option, module, or plugin.
`zmodload` selects features that cjsh implements internally. It cannot load external module libraries.

The [plugin tests](https://github.com/cjshell/cjsh/blob/master/tests/zsh/test_zsh_plugins.py) run the Zsh initialization script from each installed tool.

| Tool | Tested behavior |
| --- | --- |
| Atuin | Record commands and search history with Ctrl+R or the Up key. |
| Starship | Render a prompt and preserve the previous command's exit status. |
| zoxide | Change directories with `zi` and complete directory names with `z`. |
| fzf | Select files, search history, and change directories with editor widgets. |
| Oh My Posh | Render a prompt and preserve the previous command's exit status. |
| direnv | Restore environment variables before a prompt and after a directory change. |

Plugins share prompt variables and key bindings.
For example, load fzf before Atuin to use Ctrl+R for Atuin and Ctrl+T for fzf.
Starship enables `PROMPT_SUBST`. Oh My Posh disables it.
To use both, save the Starship prompt before you initialize Oh My Posh.
Let Oh My Posh set `PROMPT`.
In a `precmd` hook, expand the saved prompt in a subshell with `PROMPT_SUBST` enabled.
Assign the result to `RPROMPT`.

#### Scripts and interactive commands

A script can assign to `PIPESTATUS`. Use `pipestatus` to read pipeline results.

- In a noninteractive shell, `set -u` ends the script with status 1 when a variable expansion needs an unset value.
- A standalone assignment to a readonly variable ends a noninteractive script with status 1.
- A failed readonly assignment before an external command prevents that command from starting. The shell returns status 1.
- `print -r -- text` writes literal text. Use `-n` to omit the final newline.
- Use `IFS=: read -rA parts` to read colon-separated fields into an array.
- A brace list such as `{left,right}` repeats the result of a command substitution in the same word. It runs the command only once.
- `whence` resolves command names. Use `-v` for descriptions or `-p` to search only `PATH`.
- Arithmetic accepts decimal and scientific notation. A leading zero keeps the decimal base. Two integer operands use integer arithmetic.
- Use `integer n=7` or `float price=1.25` to specify the numeric type.
- Use `typeset -F 2 amount=1.234` to display `1.23`. Arithmetic still uses `1.234`. The default is ten decimal places.
- The final command of a foreground script pipeline runs in the current shell when job control is off. For example, `echo result | read x` sets `x`.
- Zsh expands command arguments before it connects the pipeline.
  In `print pipe | cat <(cat) -`, the inner `cat` reads the caller's input.
  The outer `cat` then reads the pipe through `-`.
  Redirections expand after the shell connects the pipe.
- Zsh checks the source of a descriptor copy, even when the two numbers match.
  After `exec 3>&-`, the command `true 3>&3` fails.
- With `MULTIOS`, a command cannot use one descriptor for both input and output.
  Close that descriptor before you change its direction.
  For example, `true 3<input 3<&- 3>output` closes descriptor 3 before it opens the output file.
- With job control off, a background job keeps file or pipe input.
  Zsh replaces terminal input with `/dev/null` before it applies redirections.
  In a background list with `&&` or `||`, this rule applies to the final pipeline.
- Use `zmodload zsh/parameter` to inspect shell state.
  Reading a special parameter also loads that feature.
  For example, `${+functions[compdef]}` tests whether the function exists.
  Assign a function body to `functions[name]` or remove it with `unset 'functions[name]'`.
- Use `options[extendedglob]=on` to enable an option.
  Read or update aliases and command paths through `aliases`, `galiases`, `saliases`, and `commands`.
  A local declaration can hide a special parameter inside a function.
- Use a job number to read `jobstates`, `jobtexts`, and `jobdirs`.
  Use an event number to read `history`.
  The `historywords` array holds words from earlier commands.
- Use `print -s` to add the arguments as one history event.
  Use `print -S` to split a command into history words.
  Use `print -z` to supply the initial text for the next prompt.
  Use `read -z name` to remove the most recent saved line and assign its fields.
  Use `getln name` or `read -rz name` to keep backslashes.
  An empty stack gives status 1. Array reads assign the fields and return 1 unless they reach a delimiter.
  Use `print -N` to separate and terminate output records with a null byte.
- Use `history` or `fc -l` to list events.
  For example, `fc -rl 1` lists the events in reverse order.
  Add `-n` to omit numbers or `-m pattern` to select events.
  Use `fc -s old=new 4` to run event 4 with the replacement.
  Use `fc -e - 2 4` to run events 2 through 4 without an editor.
  Use `-D` to display durations or `-t format` to select a time format.
  Use `-i`, `-f`, `-E` or `-d` to select a standard time format.
- Use `fc -p` to start a separate history list. Use `fc -P` to restore the previous list.
  In a function, `fc -pa` restores the list when the function returns.
  The Up key recalls entries from the active list, including commands from `print -s` and `print -S`.
  Commands in a temporary list stay separate from the primary history file.
  Use `fc -R file` to read events from a file.
  In interactive shells, use `fc -W file` to write events or `fc -A file` to append them.
  Add `-I` to write only new events from this session.
  `HISTSIZE` limits the number of events in memory.
- Set `HISTFILE` and a positive `SAVEHIST` to save an interactive Zsh history file.
  By default, `APPEND_HISTORY` preserves entries from other sessions within the `SAVEHIST` limit.
  Use `unsetopt APPEND_HISTORY` to replace the file with the active list.
  Use `INC_APPEND_HISTORY` to append each command before execution.
  Use `INC_APPEND_HISTORY_TIME` to save its duration after execution in the primary list.
  Use `EXTENDED_HISTORY` to include timestamps and durations in the file.
- Use `zmodload zsh/zleparameter` to inspect `keymaps` and `widgets`.
  For example, `${widgets[accept-line]}` reports `builtin`.
- Use `zle -N widget function` to register a function as a widget.
  Use `zle -C widget builtin function` to register a completion widget.
  Use `zle -A widget alias` to copy a widget or `zle -D widget` to remove one.
  List user widgets with `zle -l`. Add `-a` to include built-in widgets.
- Load `compinit` with `autoload -Uz compinit`. Run `compinit -D` to enable completion functions.
  Register a function with `compdef function command`. Use `compdef -d command` to remove the registration.
  The function can read `words`, `CURRENT`, `PREFIX`, `SUFFIX`, and `compstate` during completion.
  Use `compadd -- word ...` to supply matches. Add `-S` to select the suffix or `-Q` to suppress quoting.
  Use `compadd -a` for array values. Use `compadd -k` for keys.
  Use `compadd -F patterns` to exclude words that match a pattern in the array.
  Use `compadd -O result` to collect matching words without inserting them.
  Use `compadd -A result` to collect the quoted matches.
  Use `compadd -D labels` to keep the labels for matching words.
  These three array operations return 1 because they add no matches to the editor.
- Use `compdef -n` to preserve an existing registration.
  Use `compdef -p` for patterns that run before the command function.
  Use `compdef -P` for fallback patterns. A command function normally skips them.
  Set `_compskip=all` in a pattern function to stop further completion functions.
  Use `compdef -N` to resume command registration.
  Use `compdef -k function complete-word key` to bind a completion function to a key.
- Set `COMPLETE_IN_WORD` to match both the prefix and the suffix at the cursor.
  Set `MENU_COMPLETE` to select a match on the first Tab.
  Use `AUTO_MENU` to cycle through matches after an ambiguous completion.
- Use `bindkey -M emacs '^R' search` to bind Ctrl+R to the `search` widget.
  Use `bindkey -M emacs` to list the bindings or `bindkey -M emacs -r '^R'` to remove one.
  Use `bindkey -p '^X'` to list longer sequences that start with Ctrl+X.
  Use `bindkey -rp '^X'` to remove those sequences and keep the exact Ctrl+X binding.
  Use `bindkey -m` to add Meta bindings to unbound keys and keys that insert themselves.
  Use `bindkey -lL` or `zle -lL` to print reusable commands for keymaps or widgets.
  The `main` keymap selects `emacs` after `bindkey -e` and `viins` after `bindkey -v`.
  The `vicmd` keymap holds Vi command bindings.
  Use `zle -f vichange` in a Vi command widget to record its keys and numeric argument.
  The `vi-repeat-change` widget replays the keys with their current bindings.
- The Zsh editor inserts only the characters you type for quotes, parentheses, brackets and braces.
- A Zsh widget can edit `BUFFER` and the text on either side of the cursor.
  Assign `LBUFFER` to move the cursor to the end of the replacement text.
  Assign `RBUFFER` to keep the cursor in place.
  The `CURSOR` parameter counts characters from zero.
  Read `WIDGET`, `WIDGETFUNC`, `KEYS`, `KEYMAP`, and `LASTWIDGET` to identify the event.
- Use `MARK` and `REGION_ACTIVE` to select text.
  The `kill-region` widget moves that text to `CUTBUFFER`. The `yank` widget inserts it at the cursor.
  Read `YANK_START` and `YANK_END` when `YANK_ACTIVE` is nonzero.
  Use `zle -f kill` in a wrapper to combine successive cuts.
  Use `zle -f yank` or `zle -f yankbefore` to mark the text that the widget inserted.
- Set `NUMERIC` to supply a repeat count to the next widget.
  Use `zle widget -n count` to override it for one call. Use `-N` to omit the count.
  The `-K keymap` option selects a temporary keymap. The `-f nolast` option preserves `LASTWIDGET`.
- Use `zle -U text` to queue input. The editor reads the most recent sequence first.
  Read `KEYS_QUEUED_COUNT` to count the remaining bytes. The count excludes terminal input.
  Read `PENDING` to count unread terminal bytes.
- Set `PREDISPLAY` and `POSTDISPLAY` to show text around the buffer without editing it.
  Read `BUFFERLINES` to get the input height at the last redraw.
- Use `zle accept-line` to submit the line after the widget returns.
  Use `zle push-line` to save the current line for the next prompt or `zle get-line` to retrieve it now.
  Use `zle up-line` to move the cursor to the previous row.
- Use `zle -F fd handler` to call a function when a file descriptor has input.
  Add `-w` to call a widget that can edit the line.
  Use `zle -FL` to list handlers or `zle -F fd` to remove a handler.
- Use `zle recursive-edit` to read more input in the same buffer.
  `ZLE_RECURSIVE` gives the number of nested edits.
  Use `zle accept-line` to return to the calling widget.
  Use `zle send-break` to cancel the current edit.
- Use `zle -I` to invalidate the display and `zle -R` or `zle redisplay` to refresh it.
  Use `zle -M text` to display a message.
  Use `zle reset-prompt` to expand the prompts again.
  The `zle_bracketed_paste` array contains the terminal sequences that enable and disable bracketed paste.
- Register `zle-line-init` or `zle-line-finish` to run a widget at the start or end of editing.
  Register `zle-keymap-select` to receive the previous keymap name when the keymap changes.
  Use `zle -K keymap` to change the active keymap.
- Load `zsh/mathfunc` with `zmodload` to call math functions in arithmetic expressions.
  Use `int` to truncate a value or `rint` to round it to the nearest integer.
  Each nested call counts toward the CJsShell limit of 128 arithmetic levels.
  For example, `(( ms = int(rint(EPOCHREALTIME * 1000)) ))` reads milliseconds when both modules are active.
- Use `zmodload -F zsh/mathfunc f:sqrt f:floor` to select individual functions.
  Use `zmodload -lF zsh/mathfunc` to see which functions the shell enabled.
- Zsh `print` treats an argument that starts with a minus sign and a digit as text.
  Use `-` or `--` to end the options.
- Use `zmodload zsh/datetime` to enable `EPOCHSECONDS`, `EPOCHREALTIME`, `epochtime`, and `strftime`.
- The array `epochtime` contains whole seconds and the nanoseconds in the current second.
  Use `now=("${epochtime[@]}")` to read both parts at the same time.
- Use `strftime '%Y-%m-%d' 0` to format a time in the local time zone.
  Use `strftime -r '%Y-%m-%d' 2025-01-01` to convert text to seconds.
- Use `zmodload -F zsh/datetime p:EPOCHSECONDS` to load only the integer clock.
  Use `zmodload -lF zsh/datetime` to list the available features and their states.
- If a parameter already exists, `zmodload` keeps it, loads the other features, and returns status 2.
  A function can use a local variable to hide a clock parameter.
- Test a module with `zmodload -e zsh/datetime`. Unload it with `zmodload -u zsh/datetime`.

Use `&|` or `&!` to start a background pipeline and disown it immediately.
The parameter `$!` gives the last process ID. Before the first background job, it gives zero.
The `jobs` builtin omits disowned jobs. The `wait` builtin returns 127 for a disowned process ID.
Use `disown` to detach the current job or `disown %1` to detach job 1.
The shell warns you if the job remains suspended.
Use `setopt AUTO_CONTINUE` to resume a suspended job when you disown it.
Use `%name` to select a job by command prefix. Use `%?text` to match part of a command.
Zsh uses the lowest available job number. An enclosing command can reserve a number until it returns.
Use `jobs -d` for working directories, `jobs -l` for process IDs or `jobs -p` for process group IDs.
A suspended job stays current when you start a background job.
Use `fg` to resume the current job with terminal access.
Use `bg` to resume it in the background.
You can give `fg` or `bg` several job names. The shell processes them in order.
The command `fg %1 %2` waits for each job and returns the status of the last one.
If the shell cannot find a specified job, it stops at that operand and returns 127.
Without job control, `fg` and `bg` return 1.
The command `wait %1` resumes a suspended job 1 in the background and returns its exit status.
Use `unsetopt NOTIFY` to defer notices until the next prompt or a call to `jobs`.
The shell checks for suspended and running jobs before you exit with job control active.
Use `unsetopt CHECK_RUNNING_JOBS` to check only suspended jobs.
Use `unsetopt CHECK_JOBS` to disable both checks.
The shell sends `SIGHUP` to running jobs when it exits. Use `unsetopt HUP` to prevent this signal.
The command `jobs -s` lists suspended jobs. The command `jobs -r` lists running jobs.
Use `jobs -Z title` to change the process title. The command preserves `$0` and the positional parameters.
The integer parameters `LINES` and `COLUMNS` report the terminal size.
You can assign a positive value to override either dimension.
Assign zero or a negative value to restore that dimension from the terminal.
Without a terminal, these parameters keep the values that you assign.

A child exit does not interrupt a redirection that waits for the other end of a FIFO.
For a list with `&&` or `||`, only the last pipeline can run in the background.
If the shell skips that pipeline, it keeps the previous value of `$!`.

By default, a scalar such as `s="one two"` gives one argument in `print -r -- $s`.
Unquoted parameter values do not generate filenames unless you enable `GLOB_SUBST`.
When a filename pattern starts with `%?`, Zsh treats the first question mark as a literal. Later wildcards still match filenames.
By default, an unmatched pattern or an invalid parameter modifier ends the script with status 1.
Use `setopt NULL_GLOB` to remove unmatched patterns. Use `unsetopt NOMATCH` to keep them as literal arguments.

- Use `PROMPT` or `PS1` for the primary prompt and `PROMPT2` or `PS2` for continuation lines.
  Use `RPROMPT` or `RPS1` for the right prompt.
  A local prompt name changes the shared text until the function returns.
- Use `print -P` to expand prompt text. The `PROMPT_PERCENT` option enables percent escapes.
  The `PROMPT_SUBST` option expands parameters, commands, and arithmetic before percent escapes.
  The `PROMPT_BANG` option expands `!` to the history number. Use `!!` for a literal exclamation mark.
- Use `%~` for the current directory, `%n` for the user, and `%m` for the host.
  Use `%#` for the privilege marker. Use `%?` for the last status.
  For example, `%(?.ok.error)` prints `ok` after success and `error` after failure.
- Use `%F{red}` and `%f` for text color. Use `%K{blue}` and `%k` for background color.
  Use `%B` and `%b` for bold text. Enclose nonprinting sequences in `%{` and `%}`.
- Use `${(%)text}` for percent escapes alone. Use `${(%%)text}` to apply the prompt options.
- Prefix a command with `-` to add a leading dash to the name that an external program receives.
  After this prefix, `command` and `exec` treat an option such as `-v` as the name of a program.
  Set `ARGV0` in the command environment to supply the entire name.
  The shell removes `ARGV0` from the program environment.
- Use `source file` to search the current directory first and then `PATH`.
  Use `. file` to search only `PATH`. Both commands accept `--` before the filename.
  Arguments after the filename replace the positional parameters until the file returns.
  Without arguments, changes to the positional parameters persist.
- Use `setopt PATH_DIRS` or `setopt -Q` to search `PATH` for names such as `subdir/name`.
  The shell tries the specified path first.
  For external commands, a leading `/`, `./`, or `../` prevents the search.
  For `source` and `.`, only a leading `../` prevents this search.
- If neither command can read the file, it returns 127.
  With `POSIX_BUILTINS`, this error ends a noninteractive script with status 1.
- Use `repeat 3 print hello` to run a command three times. Zsh evaluates the arithmetic count once.
- Use `for x (a b) print "$x"` to iterate over a parenthesized list.
- Use `for x y (a b c d) print "$x:$y"` to assign each pair of values. The last group gets empty values for missing items.
- Use `foreach x (a b)` with a list of commands and `end`.
- `SHORT_LOOPS` enables short bodies for loops and conditions such as `if [[ -n $x ]] print "$x"`.
  `SHORT_REPEAT` permits a short `repeat` body when `SHORT_LOOPS` is off.
- Use `f() print "$1"` to define a function with a single command.
- `typeset -f name` and `declare -f name` return status 1 silently for a missing function.
- Use `noglob` before a command to suppress filename expansion for that command.
- Use `() { print -r -- "$1"; } text` to call an anonymous function with one argument.
  Zsh mode also accepts `function { ... }` and `function () { ... }`.
- Use `function first second { print -r -- "$0"; }` to give two functions the same body.
  You can also write `first second () { print -r -- "$0"; }`. Each function retains its own name.
  You can quote names or supply them with an array expansion. Redirections on the body apply to all the names.
- Use `local -a` to declare a local array. Use `typeset -ga` to declare a global array from a function.
- Use `{ ... } always { ... }` to run cleanup after a group, including after `return` or `break`.
  The first group sets the status. In the cleanup group, assign zero to `TRY_BLOCK_ERROR` to handle an expansion error.
  In Zsh mode, `TRY_BLOCK_ERROR` and `TRY_BLOCK_INTERRUPT` default to `-1` outside cleanup, including in scoped scripts.
  Each cleanup group temporarily sets its own flags. An explicit `unset` removes the selected flag.
  A command can return status 130 without interrupting the shell. In that case, `TRY_BLOCK_INTERRUPT` stays zero during cleanup.
- A successful `cd` calls the `chpwd` function if it exists. Use `cd -q` to skip directory hooks.
- Use `autoload -Uz name` to load a function from `fpath` on its first call.
  The `-U` option suppresses aliases while the shell reads the file.
  Use `autoload +X name` to load the definition without calling it.
  Use `functions name` to display the definition or `unfunction name` to remove it.
- Use `autoload -Uz add-zsh-hook` to load the bundled hook helper.
  The default `fpath` includes `/usr/share/cjsh/functions` for built-in functions.
  Prepend a directory to `fpath` to search it first.
  Use `add-zsh-hook chpwd update` to register `update`.
  Use `add-zsh-hook -d chpwd update` to remove it.
  The `-D` option removes all matching names. The `-L` option lists the arrays.
- Zsh mode calls each named hook before it reads the corresponding array.
  It then calls each function in the array with the original status and arguments.
  Each event has a separate array.
    - `precmd_functions` runs before each primary prompt.
    - `preexec_functions` receives the command line, a short form, and the full command.
    - `chpwd_functions` runs after a directory change.
    - `zshaddhistory_functions` receives the line with a final newline.
      Return 1 to omit the entry or 2 to keep it only in the session.
    - `zshexit_functions` runs after the exit trap.
      A child shell calls `zshexit` and the array functions only when the child or its exit trap executes `exit`.
      A child that completes normally still runs its own `EXIT` trap.
- Array indexes start at one. Use `$a[1]` for the first element, `$a[-1]` for the last, and `$#a` for the element count.
- Use `$a[2,4]` to select elements two through four. For a scalar, an index selects a character.
- `${+name}` gives 1 for a set parameter, including an empty value. It gives 0 for an unset parameter.
- Test an array element with `${+a[2]}`. Test a function with `${+functions[compdef]}`.
- `${a[(i)pat]}` finds the first matching index. `${a[(I)pat]}` finds the last. Add `e` for a literal search, as in `[(Ie)text]`.
- With one-based indexes, a failed forward search gives the array length plus one. A failed reverse search gives zero.
- Use `${a[(r)pat]}` for the first matching value or `${a[(R)pat]}` for the last.
- `"${(@)a:#pat}"` removes matching elements and keeps each remaining element as a separate argument.
- Use `${(q)v}` for backslash quoting, `${(q-)v}` for minimal quoting, `${(qq)v}` for single quotes, or `${(qqq)v}` for double quotes.
- Use `${(V)v}` to display nonprinting characters.
  For example, `print -r -- "${(V)key}"` shows a carriage return as `^M` and a tab as `\t`.
  Set `PRINT_EIGHT_BIT` to keep bytes with the high bit set.
- Use `${(b)v}` to quote pattern characters. Use `${(qqqq)v}` for ANSI C quoting.
  With `MULTIBYTE`, `(q)` and `(qqqq)` keep printable multibyte characters intact.
  Without it, the shell quotes each byte separately.
- Use `${(q+)v}` to quote nonprinting characters with escapes such as `\C-M` for a carriage return.
  This flag respects `PRINT_EIGHT_BIT`. It uses single quotes for text that contains shell metacharacters.
- `"${(@M)a:#pat}"` keeps only matching elements.
- Use `${(on)a}` to sort by number or `${(oi)a}` to ignore case. Use `${(Oa)a}` to reverse the index order.
- `${(z)line}` separates shell tokens and keeps quotes. `${(Z+n+)line}` treats newlines as spaces.
  Use `${(Q)word}` to remove one level of quoting. These flags do not evaluate commands in the text.
- Use `${(pj:\n:)a}` to join elements with newlines. Use `${(ps:\n:)text}` to split at newlines.
- Use `$text[(w)2]` for the second word. Use `$text[(s: :w)2]` to separate words with spaces.
- Use `"${(@)files%.txt}"` to remove a suffix from each element.
  Use `"${(j:,:)${(@)files%.txt}}"` to join the results with commas.
- `${(f)v}` splits a value at newlines. `"${(@f)v}"` keeps empty lines. `${(kv)map[@]}` gives each key followed by its value.
- Use `a[2,4]=(x y)` to replace three elements with two. Use `a[2,4]=()` to remove the three elements.
- Use `text[2,4]=x` to replace three characters with one.
- Use `"${(@)a}"` to keep separate arguments. Use `"${(j:,:)a}"` to join the elements with commas.
- Use `${#text##*.}` to count the characters after prefix removal. Use `${#items:#pat}` to count the remaining array elements.
- Use `${(w)#text}` to count words. Use `${(W)#text}` to count empty fields as well.
  The `s` flag sets a separator. For example, `${(s.:.W)#text}` counts fields that a colon separates.
- Use `${(M)text##pat}` to return the matched prefix. Add `S` to search inside the value.
  For example, `${(MS)text##[[:graph:]]*}` skips leading spaces and returns the rest of the line.
- Use `R` for the remaining text, `B` for the first position, `E` for the position after the match, and `N` for its length.
- Use `${(I:2:)text/old/new}` to replace the second occurrence. Add `S` to select the shortest match.
- Use `${^a}.txt` to append `.txt` to each array element. `${^a}-${^b}` gives each pair of elements.
  Use `setopt RC_EXPAND_PARAM` to enable this behavior by default. Use `${^^a}` to disable it for one expansion.
- Use `${~pattern}` to treat the expanded value as a pattern. Use `${~~pattern}` to keep pattern characters literal.
- Use `${=text}` to split a scalar on `IFS` for one expansion.
  Use `${=text-one two}` to split the default value too. Use `${==text}` to suppress shell word splitting.
- Use `${(s.:.)text}` to split on colons. Use `${(s::)text}` to split into characters.
- Use `${(P)name}` to expand the parameter that `name` identifies.
  Use `"${(@P)name}"` to keep its array elements separate.
  Use `${(P)+name}` to test whether it exists or `${(P)#name}` to read its length.
  In `${(P)names[2]}`, Zsh reads the second name first.
  In `${${(P)name}[2]}`, Zsh reads the second element from the array that `name` identifies.
- Apply successive subscripts to select part of an element.
  For example, `${items[2][1]}` gives the first character of the second element.
  Use `"${@[2,-1]}"` to keep each argument after the first as a separate word.
  Use `"${*[2,-1]}"` to join those arguments.
  `$10` reads the tenth argument. Use `${10[2]}` for its second character.
- Use `${items:1:-1}` to omit the first and last elements.
  A negative length sets the end relative to the end of the value.
  Zsh reports an error if that end precedes the start.
  Use `"${items[@]:1:2:u}"` to convert the two selected elements to uppercase.
- Use `set -s` to sort new arguments in ascending order. Use `set +s` for descending order.
- Use `set -A name` to replace an array. Use `set +A name` to keep trailing elements when you supply fewer values.
- Use `set +` to list parameter names and clear positional parameters.
  `typeset` lists attributes and values. `typeset +` omits values.
- Use `argv` to read or assign positional parameters.
  `ARGC` gives the number of parameters. `status` gives the last exit status.
  `1=red` replaces the first argument. `2+=(x y)` inserts two arguments after the second one.
  `0=name` changes the invocation name. A function restores the caller's name when `FUNCTION_ARGZERO` is active.
- The shell expands command arguments before prefix assignments.
  In `1=red print -r -- "$1"`, `print` receives the previous first argument.
  A prefix assignment to a numbered argument persists after a builtin or function runs.
  An external command leaves the caller's arguments unchanged.
  `command -v` and `command -V` run in the shell. With `POSIX_BUILTINS`, `command` can also select a builtin.
  If `command` has no program name, it ignores its prefix assignments. With a redirection, it applies them to the shell.
  If the option list contains an invalid flag, Zsh treats the first option word as the program name.
  A bare `builtin` keeps prefix assignments. If the builtin does not exist, Zsh skips the assignments and redirections.
- Use `funcstack` for the call stack, with the current function first.
  `functrace` shows the caller and line for each frame. `funcfiletrace` gives the corresponding file and line.
  `funcsourcetrace` shows where each function starts.
  `zsh_eval_context` lists evaluation contexts from the outermost to the innermost. `ZSH_EVAL_CONTEXT` joins them with colons.
- With `set -x`, Zsh traces a declaration and its assignments on one line.
  For `typeset x=3`, the trace shows `x=3`. For `typeset "x=3"`, it shows `'x=3'`.
  Zsh traces a simple command after its redirections succeed. The trace goes to the caller's standard error.
  Inside a function, the trace follows the function's standard error.
- Use `${(t)name}` to read the parameter type and attributes. For example, a local indexed array gives `array-local`.
- A scalar assignment replaces an array. An arithmetic assignment creates an integer if the parameter has no previous scalar value.
- Zsh expands all operands before it applies a declaration. It then applies them in order.
  For `x=old; typeset x=(a b) y=$x`, the array contains `a` and `b`. The value of `y` is `old`.
- If you replace an exported scalar with `x=(a b)`, the new array loses the export attribute.
  Use `typeset -a x=(a b)` to keep that attribute. External commands receive no array value.
- A local declaration can hide a read-only parameter until the function returns.
  Use `typeset -g` to change a visible parameter in an enclosing scope.
- Use `typeset -T joined items` to tie a scalar to an indexed array.
  Assigning `joined=a:b` sets `items=(a b)`. Assigning `items=(x y)` sets `joined=x:y`.
  Supply a third argument to change the separator. Unset either name to remove the tie.
  A caller in another dialect can update the pair. A local declaration can hide either name without changing the other scope.
  When a Zsh command prefix names only one side, a builtin or function restores that side and removes its partner.
  An external command leaves both names intact.
- Use `path` to read and change the directories in `PATH`. Use `cdpath` for `CDPATH` and `fpath` for `FPATH`.
- Use `${(U)text}`, `${(L)text}`, and `${(C)text}` to change case.
- Use `${(u)a}` to omit duplicate elements in one expansion. Use `typeset -U a` to keep the array unique after assignments.
- Use `typeset -u` or `typeset -l` to change the case of a scalar on expansion and export.
  `typeset -p` shows the stored spelling. Remove the attribute to read that spelling again.
- Use `typeset -L5 name` to align a value to the left. Use `-R5` to align it to the right.
  Use `-Z5` to pad a value that starts with a digit with zeros. These flags affect expansion. Exports omit the padding.
  If you omit the width, the first nonempty assignment sets it.
- Use `typeset -i16 n=31` to display `16#1F`. The base can range from 2 to 36.
  Arithmetic uses the numeric value. `typeset -p` shows the decimal value and the base.
- A Zsh local variable hides an exported variable of the same name. Use `local -x` to export the local value.
  With `GLOBAL_EXPORT`, `typeset -x` uses the nearest variable or creates a global one.
  Use `typeset -g` to select this scope explicitly.
- Use `export` or `readonly` with scalar or array declarations. Use `typeset +g` to cancel the global scope option.
- Use `local -h path` to declare an ordinary local variable without the special link to `PATH`.
  The variable stays ordinary if you clear the attribute with `typeset +h path`.
- Use `typeset -t name` to tag a parameter. The type string includes `tag` until you clear it with `typeset +t name`.
- Use `typeset -f name` to print a function definition. Use `typeset +f name` to print only its name.
  Use `typeset -ft name` to trace calls to the function. Use `typeset -f +t name` to stop the trace.
- Use `typeset -H name` to omit a value from `typeset -p` output.
  The `set` and `typeset` listings omit that value too. `typeset name` still prints it.
  Use `typeset +H name` to show the value again. This attribute does not restrict access to the value.
- Use `${(o)a}` for ascending order or `${(O)a}` for descending order.
- Use `typeset -E 3 amount=12.345` to display `1.23e+01` in scientific notation.
- Read `$pipestatus` for the exit status of each pipeline command.
- With `NO_CLOBBER`, use `>|` to replace a file or `>>|` to append to a new file.
- `APPEND_CREATE` lets `>>` create a file with `NO_CLOBBER`. `CLOBBER_EMPTY` lets `>` replace an empty regular file.
- After a successful `[[ text =~ pattern ]]` test, `$MATCH` contains the match and `$match` contains the captures.
- Use `**/*.txt` to search the current directory and its subdirectories. This pattern does not follow directory symlinks.
- Use `<->` to match one or more digits. Use `<4-9>` to match a number from 4 through 9.
- With `EXTENDED_GLOB`, `a#` matches zero or more copies of `a`. Use `a##` for one or more copies.
- With `EXTENDED_GLOB`, use `^pat` to exclude a pattern or `left~right` to remove matches for `right`.
  Use `*~a~b` to exclude both `a` and `b`. The first tilde in `a~~b` is literal.
  In filename generation, a top-level exclusion tests the entire path.
- Use `(#i)` to ignore case in literal letters. Use `(#l)` to match lowercase letters in either case. Use `(#I)` to restore case sensitivity.
- Use `(#s)` and `(#e)` to match the start and end of a value.
- Use `(#b)` and `(#B)` with `EXTENDED_GLOB` to start and stop capture of parenthesized patterns.
  Read `match`, `mbegin`, and `mend` for each capture and its character positions.
  Use `(#m)` to record the whole match in `MATCH`, `MBEGIN`, and `MEND`.
- Use `setopt KSH_ZERO_SUBSCRIPT` to make subscript zero select the first element in a one-based array.
  `KSH_ARRAYS` starts array indices at zero and makes an unsubscripted array reference select one element.
  Both options keep `$1` as the first positional parameter.
- Use `a[(r)pattern]=value` to replace the first matching element.
  Use `(R)` to search from the end.
  `unset 'argv[2]'` keeps the argument in place and clears its value.
  `unset 'text[2]'` removes the second character from a scalar.
- Use `setopt KSH_GLOB` to enable extended pattern groups such as `@(one|two)`.
- Use `print -u3 -- text` to write to file descriptor 3.
- With `MULTIOS`, `print hello >a >b` writes to both files. `cat <a <b` reads them in order.
  A pipeline supplies the first input or output. A filename pattern can select more than one destination.
  Use `unsetopt MULTIOS` to keep only the last redirection for each descriptor.
  A copy that `exec` starts can continue after you close the descriptor. A plain `wait` does not wait for this copy.
- A command with only one input redirection uses `READNULLCMD`, which defaults to `more`.
  Other commands with only redirections use `NULLCMD`, which defaults to `cat`.
  `SH_NULLCMD` applies the redirections without a command. `CSH_NULLCMD` rejects them.
- Use `print -l -- "$@"` to print one argument per line.
- Apply `:h`, `:t`, `:r`, `:e`, `:l`, and `:u` to parameters. For example, `${path:t:r}` removes the directory and final extension.
- You can omit braces in a modifier chain such as `$file:t:r`. Use braces for component counts.
  `${path:h2}` selects the first two components. `${path:t2}` selects the last two.
- `${path:a}` gives an absolute path. `:A` also resolves symbolic links. `:P` resolves links before it processes `..`.
- `${name:c}` searches for an executable. `:q` quotes special characters and `:Q` removes quotes without executing the text.
- Use `:w` to apply a modifier to each word. Use `:W` with a separator, as in `${paths:W/:/t}`.
- Use `:f` to repeat a modifier until the value stops changing. Use `:F:2:r` to remove two extensions.
- Use `${name::=word}` to assign a value even when the parameter already has one.
- Use `${:-word}` as the operand of a nested expansion, as in `${${:-/a/b}:t}`.
- Use `${text:s/old/new/}` to replace the first occurrence of `old` with `new`.
- Use `*(.)` for regular files, `*(/)` for directories, `*(@)` for symbolic links, and `*(*)` for executable files.
- Use `x` for owner execute permission, `D` to include hidden files, and `N` to accept an empty match.
- Apply a qualifier to a name or a pattern. For example, `src(/N)` selects `src` only if it is a directory.

`setopt` and `unsetopt` ignore case and underscores in option names. The prefix `NO` reverses the option.
Use `[[ -o NAME ]]` to test an option.
Use `-o NAME` or `+o NAME` with `setopt` to enable or disable individual options.
You can combine short options. In Zsh emulation, `setopt -Fy` disables filename expansion and enables shell word splitting.
`emulate` interprets short options with the caller's current emulation.
Use `setopt vi` or `setopt emacs` to select the editing mode. Each option disables the other.
Use `[[ -o interactive ]]` to test the invocation mode. Use `[[ -o zle ]]` to detect the line editor.
`INTERACTIVE_COMMENTS` lets a comment start at a word boundary in interactive input.
`SH_GLOB` disables bare pattern groups such as `(red|blue)`.
With `POSIX_BUILTINS`, `command` can run builtins. Assignments before special builtins persist.

Use `emulate` to print the current emulation name. Emulation changes Zsh options within the Zsh dialect.

- `emulate sh` enables shell word splitting and zero-based array indexes. `emulate zsh` restores Zsh language defaults.
- `emulate -R zsh` also resets options such as `PROMPT_SUBST` and `INTERACTIVE_COMMENTS`.
- `emulate -L zsh` enables `LOCAL_OPTIONS`, `LOCAL_PATTERNS`, and `LOCAL_TRAPS` for a function.
- `emulate sh -c 'code'` restores the caller's options after the code runs. Functions that the code defines retain the emulation.

Scoped Zsh scripts keep their own emulation and option changes. A local trap restores the caller's trap and its dialect when the function returns.

If `LOCAL_OPTIONS` is active when a function returns, Zsh restores the options from function entry.
If `LOCAL_TRAPS` is active at the first change to a signal, the function restores that trap on return.
An `EXIT` trap that a function sets runs when the function returns.

Options for scripts include `ALIASES`, `ALL_EXPORT`, `AUTO_CD`, `ERR_EXIT`, `FUNCTION_ARGZERO`, `KSH_ARRAYS`, `KSH_ZERO_SUBSCRIPT`, `PIPE_FAIL`, `SH_WORD_SPLIT`, `UNSET`, `VERBOSE`, and `XTRACE`.
For filename generation, use `BAD_PATTERN`, `CASE_GLOB`, `EXTENDED_GLOB`, `GLOB`, `GLOB_DOTS`, `GLOB_SUBST`, `KSH_GLOB`, `NOMATCH`, or `NULL_GLOB`.

## Experimental Dash dialect

Release builds omit Dash by default. Configure with `cmake --preset release -DCJSH_DIALECTS=all` to include it.
Use `cjsh --dialect dash script` for scripts that target Dash 0.5.12.
The default build starts in native `cjsh` mode. Both `--posix` and the name `sh` still select the POSIX dialect.
The Dash module uses the cjsh parser and execution engine. You can use the module without a separate Dash installation.

```sh
cjsh --dialect dash -c 'echo "$((2 + 3))"'
cjsh -c 'cjshopt dialect dash; cjshopt dialect status'
cjsh -c 'cjshopt dialect eval dash "echo ready"; cjshopt dialect status'
cjsh -c 'cjshopt dialect dash { echo ready; }; cjshopt dialect status'
```

In Dash, `local NAME` inherits the visible value. An assignment changes the local value until the function returns.
The following script prints `<outer>` twice. The POSIX dialect prints `<>` on the first line.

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

- Use `local -` to restore shell options on return. The dot command uses the caller's positional parameters.
- Use `echo -n` to omit the newline. Dash interprets backslash escapes without `-e`.
- Use `$(...)` for command substitution and `$((...))` for arithmetic.
  The reference version treats `$'text'` as a literal dollar sign followed by quoted text.
- Dash parses a command list inside backquotes. It counts lines from the start of that list for syntax errors.
- Use `set -o` to list options. Dash rejects `pipefail` and uses the last pipeline command's status.
- The interactive shell reads the file that `ENV` names. A session switch reads no startup files.

The [Dash module guide](https://github.com/cjshell/cjsh/blob/master/cjsh-core/src/dialect/modules/dash/README.md) lists the reference tests and their limits.
The module targets the tested version. Other versions can accept different syntax and options.

## Experimental Bash dialect

Use `cjsh --dialect bash script` for experimental support for GNU Bash 5.3 scripts.

The `bash` dialect disables automatic and smart `cd`, `huponexit`, and `extglob` by default.
It also disables alias expansion by default in scripts. Only POSIX mode sets `POSIXLY_CORRECT`.

`PIPESTATUS` holds an indexed array in `bash` and a space-separated string in `cjsh`.
Command substitutions clear `errexit` unless you run `shopt -s inherit_errexit` in `bash`.
The `bash` dialect rejects cjsh's errexit severity options and the `&^` and `&^!` operators.

cjsh keeps its own startup files. It ignores Bash shebangs for dialect selection and does not read `.bashrc`, `.bash_profile`, or `BASH_ENV`.
In `bash` mode, cjsh populates `BASH_VERSINFO` for version checks such as `fzf --bash`, while leaving `BASH_VERSION` and `BASH` unset so scripts can distinguish cjsh from GNU Bash when required.
The `bash` dialect disables builtin `--help` interception, enables `patsub_replacement` by default, and bridges `bind -x`, `complete`, and `compgen` to the cjsh editor and completion engine.

### Bash prompt and directory tools

You can load Bash prompt and directory tools with [scoped and sticky dialects](#scoped-and-sticky-dialects) or in a Bash session.
Use one prompt renderer per session.

In a native `cjsh` session, load them with scoped dialects in `~/.cjshrc` to keep native `cjsh` features at the prompt.

```sh
eval --dialect bash "$(starship init bash)"
eval --dialect bash "$(zoxide init bash)"
```

You can also start a full Bash-dialect session with `cjsh --dialect bash` and add this block to `~/.cjshrc`.

```bash
if [[ $(cjshopt dialect status) == bash ]]; then
    eval "$(starship init bash)"
    eval "$(zoxide init bash)"
fi
```

For Oh My Posh, replace the Starship line with `eval --dialect bash "$(oh-my-posh init bash)"` (or `eval "$(oh-my-posh init bash)"` in a Bash session).
Use `--config` to select a local theme. Keep zoxide last.
Only use initialization commands from tools you trust.

- `PROMPT_COMMAND` accepts a command string or an indexed array. Each array entry sees the last command status.
- `PS0` supports shell substitutions before each command. cjsh ignores the initial value from the parent environment.
- `PS1` and `PS2` accept a single function call such as `PS1='$(render)'`. cjsh treats the function output as data.
- `shopt -u promptvars` disables these prompt substitutions. `${value@P}` decodes prompt escapes.
- `shopt -u checkwinsize` disables the size check before each prompt. Resize signals still update the terminal size.
- `RANDOM` supplies values from 0 through 32767 by default. An assignment seeds the generator.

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

## Variable scope

In the native dialect, `local` uses dynamic scope, as in Bash. A function can read
and change a caller's local variables. A new local declaration hides a variable of
the same name until the declaring function returns.

In the native and Bash dialects, `declare -gx NAME=value` sets and exports a global
scalar. Use `declare -gx NAME` to export the global without changing its value or
`declare -g +x NAME` to remove its export. Both leave local variables unchanged.
A bare `local NAME` hides the global from the function, but child processes still
see the nearest exported value. An exported local with an assigned value, even
an empty string, takes precedence over the global in child processes. When the
last local scope ends, the shell sees the updated global.

POSIX does not define `local`, but `bash --posix` and many `sh` scripts use it.
In POSIX mode, `local NAME` and `local NAME=VALUE` work in a function as in the native dialect:

- `local NAME` without a value makes the variable unset, as in Bash.
- Outside a function, `local` gives an error and status 1, and the script continues, as in Bash.
- POSIX mode rejects the options of `local`, `NAME+=VALUE`, and array operands. `cjsh --posix -n` reports an option.
  `declare` and `typeset` stay disabled.

In Bash mode, `local -` restores the `set` options when the function returns. It leaves changes to `shopt` options intact.
In Bash mode, `shopt -s localvar_inherit` makes new locals inherit outer values and attributes.
For a name reference, `local -I` and `localvar_inherit` copy the target name as text. The new local has no reference attribute.
With `shopt -s localvar_unset`, an outer local that a nested function unsets continues to hide the global variable.

`readonly` in a function marks the local variable if one with that name is visible. The mark ends with the function
that declared the variable. Without a local variable, `readonly` marks the global variable.

## Known boundaries

- [`--posix`](../how-to/scripting.md#strict-posix-mode) targets POSIX.1-2024, with explicit extension restrictions and dedicated mode tests. It is not a standards certification.
- Only one coprocess connection is retained by the parent shell at a time. Starting another
  coprocess closes the parent's previous coprocess descriptors.
- Associative-array enumeration is deterministic and key-sorted in CJSH. Scripts should not depend
  on Bash or Zsh producing the same enumeration order.
- Assigning `"${map[*]}"` to a variable preserves separators for empty associative-array values.
- `PIPESTATUS` is a space-separated string in native `cjsh` mode and an indexed array in `bash` mode.
- Native `cjsh` enables `expand_aliases` in non-interactive scripts. The `bash` dialect disables it in scripts by default.
- The `shopt` registry supports a broad subset of Bash options. Unknown options fail.
- CJSH bridges `bind -x`, `complete`, and `compgen` to the cjsh editor and completion engine alongside native `cjshopt` and `cjsh-widget`.
- Native `printf -v NAME` assigns formatted text to a scalar or array element. Native `read -a NAME` assigns fields to an indexed array.
- Zsh mode provides built-in modules. It does not load external module libraries.
- Scoped dialects share one variable table and one set of global hooks (`PS1`, `DEBUG` trap).
  Two tools that overwrite the same hook still conflict unless composed.
  Passing an array directly between a 0-based (`cjsh` or `bash`) function and a 1-based (`zsh`) function shifts element indexes by one.
- Exported functions (`declare -fx`) keep standard environment serialization and run in the child shell's dialect.

For maximally portable scripts, continue to target POSIX `sh` syntax and test with `cjsh --posix`.
