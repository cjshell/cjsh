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

cjsh runs six dialects with its own parser, executor, and builtins. It does not start another shell to implement a dialect.

| Dialect | Run a script | When to use it |
| --- | --- | --- |
| Native (default) | `cjsh script.sh` | Use cjsh extensions such as arrays and `[[ … ]]`. |
| POSIX | `cjsh --posix script.sh` | Check portable `sh` scripts with native extensions such as `[[ … ]]` disabled. |
| [Bash (experimental)](#experimental-bash-dialect) | `cjsh --dialect bash script.sh` | Test scripts that use GNU Bash 5.3 features. |
| [dash (experimental)](#dash) | `cjsh --dialect dash script.sh` | Run scripts that rely on dash local variables and echo behavior. |
| [KornShell (experimental)](#ksh93) | `cjsh --dialect ksh93 script.ksh` | Run scripts with KornShell function scopes and arrays. |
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
Fish uses its own syntax for the same tasks. The comparison excludes `vampire_numbers` because dash and fish lack that workload.

To reproduce the report on macOS, use the commit above.
Follow the [test guide](https://github.com/cjshell/cjsh/blob/master/tests/README.md#readme-measurements).

## Conformance tests

The table below records an earlier comparison with reference shells.
The [test runner](https://github.com/cjshell/cjsh/blob/a3d85dd7e19c9de068c95537d83c8b7d7a07d772/tests/conformance/oils-spec/run_spec.py) applies the same expectations to both shells in each row.

| Dialect | cjsh on Oils | Reference shell on Oils | cjsh on yash POSIX tests |
| --- | ---: | ---: | ---: |
| Native | 2,284 / 2,469 (92.5%) | Bash · 2,302 / 2,469 (93.2%) | 10,446 / 11,071 (94.4%) |
| POSIX | 1,484 / 2,469 (60.1%) | dash · 1,475 / 2,469 (59.7%) | 11,054 / 11,071 (99.8%) |
| Bash (experimental) | 2,323 / 2,469 (94.1%) | Bash · 2,305 / 2,469 (93.4%) | No yash suite |

Oils includes extensions beyond POSIX. These percentages describe the test cases that passed. They do not measure how much of a language cjsh implements.
The runner accepts the default result or an annotated result for the reference shell, with [documented exceptions](https://github.com/cjshell/cjsh/blob/master/tests/README.md#conformance-corpus-and-crash-matrix-tests).
Bash mode and native mode expect different results for three cases. Bash passes those three cases under the Bash mode rules.

The Oils comparison used cjsh at [`a3d85dd7`](https://github.com/cjshell/cjsh/commit/a3d85dd7e19c9de068c95537d83c8b7d7a07d772), Bash 5.3.20, and dash 0.5.13.6 on macOS.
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
| `shopt` options | Supported extension | Supports `assoc_expand_once`, `autocd`, `cdspell`, `checkwinsize`, `cmdhist`, `dotglob`, `expand_aliases`, `extdebug`, `extglob`, `failglob`, `globasciiranges`, `globskipdots`, `globstar`, `histappend`, `huponexit`, `inherit_errexit`, `interactive_comments`, `lastpipe`, `nocaseglob`, `nocasematch`, `nullglob`, `patsub_replacement`, `progcomp`, `promptvars`, and `sourcepath`, plus `shopt -o` for `set -o` options. Disabled in POSIX mode. |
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
The POSIX, dash, ksh93, and Zsh dialects treat `SHELLOPTS` and `BASHOPTS` as ordinary variables.
When a signal ends a foreground command, cjsh prints the name of the signal on standard error, as Bash and dash do.
`SIGINT` and `SIGPIPE` give no message.
cjsh ignores NUL bytes in a script, in standard input, and in a sourced file.
When the environment has no `PATH`, cjsh sets the shell variable `PATH` to the default path of the system, as bash and dash do.
cjsh does not export this value. An empty `PATH` from the environment stays empty.
`PROMPT_DIRTRIM` trims leading path segments in `\w` prompt escapes.
`shopt -s lastpipe` runs the last stage of a non-job-control pipeline in the current shell.

In both dialects, `eval` and `unset` succeed with no operands. They accept `--` before their operands.
The `shift`, `return`, and `exit` builtins accept `--` before an optional numeric operand.
Both dialects accept `. -- FILE [ARG ...]`. Native mode also accepts `source -- FILE [ARG ...]`.
Omitting the filename gives status 2.
Use `printf -- FORMAT` to end option parsing. The `%c` conversion writes the first byte of its operand, as POSIX requires. For a multibyte character, `%c` writes only the first byte, as dash, Bash, and zsh do. An empty or absent operand gives a null byte, as in dash, Bash, ksh, and zsh.
In a `printf` format, `\c` is text, as in Bash and dash. Only a `%b` operand stops the output with `\c`. A `%b` operand keeps `\"` as two characters.
`printf %b` accepts flags, field width, and precision. Width and precision apply to the decoded bytes, including embedded NUL bytes, and `\c` stops output after the padded field.
`printf` accepts one to four hex digits for `\u`, one to eight hex digits for `\U`, and `\E` as ESC.
`alias -p` prints all aliases in reusable form, ignores operands, and returns status 0.
In a deleted directory, `pwd -P` writes an error to standard error and returns status 1. Without `--posix`, `pwd` and `pwd -L` print the last known path and return status 0. In POSIX mode, `pwd`, `pwd -L`, and `pwd -P` all fail with status 1.
`mapfile -C` runs its callback before it assigns the array element.
`declare -fx` exports functions and returns status 0.
`type` without a name prints nothing and gives status 0, as in Bash and dash.
For `%s`, `printf` ignores the `0` flag and pads the field with spaces.
For numeric conversions, `printf` treats a lone single or double quote as zero.
Numbered arguments can supply both width and precision. For example, `printf '[%3$*1$.*2$s]' 6 2 abcdef` prints `[    ab]`.

In both dialects, `read -d` accepts a single-byte delimiter. An empty delimiter argument selects the NUL byte.
For example, `IFS= read -r -d '' path` reads one NUL-terminated pathname, including any embedded newlines.
When you omit the variable name and the `-a` option, `read` assigns the record to `REPLY` without field splitting.
Native and Bash modes accept array elements as targets, as in `read 'values[1]'`.
In native mode, `read -n` stops at the delimiter or the input limit.
It counts escaped input once and excludes backslash-newline pairs, unless you use `-r`.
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
The format is that of Bash 5.3. In POSIX mode, these heads have no trace line, as in dash.
`$-` contains `s` when the shell reads its commands from standard input.
When standard input has the `O_NONBLOCK` flag, the shell removes the flag and waits for data, as dash, Bash, ksh, yash, and zsh do.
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
In `--posix` mode, it stops after the errors that stop it in dash. These rules apply
to `-c` strings, script files, and scripts on standard input.

An interactive shell continues after these errors, with one exception.
In `--posix` mode and in the `bash` dialect, `set -e` also ends an interactive shell after a command fails.
dash and Bash do the same.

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
With job control, the terminal sends Ctrl-C to the foreground job only.
A script with `set -m` that does not trap or ignore `SIGINT` then ends too, as in dash, Bash, and ksh.
For a pipeline, the last command counts, as in dash. Bash also ends the script when `SIGINT` ends a different command of the pipeline.
The same rule applies to a job that `fg` waits for.
The `SIGINT` trap action does not run in that case, because the shell did not receive the signal.
After a trapped or ignored `SIGINT`, the commands that follow continue.
An interactive shell that traps or ignores `SIGINT` runs the rest of the line after Ctrl-C ends the foreground job, as in Bash.
Ctrl-C at the prompt sets `$?` to 130, as in dash, Bash, and zsh.
The `INT` trap action runs then, as in dash, Bash, ksh, and zsh.
A trapped signal interrupts `wait`. The status is 128 plus the signal number.
A signal that arrives while a trap action runs starts its action in that action, as in dash and Bash.
As in Bash, `WINCH` and `CHLD` do not start their action again in that action.
dash and Bash crash when trap actions nest without end. cjsh stops the script with an error.
Pending trap actions run in signal number order, as in dash and Bash.
A `CHLD` trap action runs one time after one or more child processes end.
A builtin in a command substitution can run without a child process and then starts no `CHLD` action.
The shell keeps its `SIGCHLD` handler when a script ignores or resets `CHLD`, so the shell can still wait for child processes.
In POSIX mode, a pending `CHLD` action stops `wait` with status 128 plus the signal number when `wait` must wait longer, as in dash.
In the other dialects, the `CHLD` action runs and `wait` continues, as in Bash.
A directory of `PATH` with the name of a command is not a command. The status is 127, as in dash and Bash.
A command that the system finds but cannot start gives status 126, as in dash and Bash. An example is an argument list that is too long.
A path that the system cannot resolve gives status 127, as in dash and zsh. Examples are a path through a file, a loop of symbolic links, and a name that is too long. Bash gives status 126 for these paths.
`exec` gives the same status as a simple command for each of these errors.
`wait` handles its operands in order, and the last operand sets the status.
Without operands, `wait` in a subshell ignores the jobs of the parent shell and returns status 0.
`fg` and `bg` in a subshell fail for a job of the parent shell.
A command substitution reports the `monitor` option of the shell in `$-`, `set -o`, and `set +o`.
A bad operand gives status 2, or 1 in the `bash` dialect, and `wait` continues with the next operand.
In POSIX mode, `wait` stops at an operand that is not a number or a job ID.

In both dialects, a non-interactive shell keeps the inherited action for untrapped `SIGTSTP`.
With the default action, `SIGTSTP` suspends the shell unless its process group is orphaned.
Use `SIGSTOP` to suspend a shell in an orphaned process group.

The shell reads and runs one complete command at a time, as bash and dash do. A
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
The status is 2. dash, Bash, ksh, yash, and zsh stop the line too.
After an error in a special builtin, an interactive `--posix` shell continues the line, as Bash does. dash stops the line.
An error that stops the line keeps its status. A leading `!` does not change it.

`exit` asks for confirmation only in an interactive top-level shell.
A native or `bash` shell asks when it has a running job or a stopped job.
A POSIX shell asks only when it has a stopped job, as dash, Bash, ksh, and yash do.
A second `exit` directly after the warning ends the shell.
Scripts and subshells exit immediately.

In `--posix` mode, an error in a special builtin ends a non-interactive shell, as in dash.
A syntax error in `eval`, or in a file that `.` reads, ends the shell with status 2.
The `command` prefix removes this exit. After `command eval 'if'`, the status is 2 and the script continues.
When the operand of `.` is a directory, the status is 1 and the script continues, as in `bash --posix`.
After `command break` or `command continue` with an invalid count, the script and the loop continue, as in dash.
In POSIX mode, `set` with an invalid option and `exit` with more than one operand give status 2.
An invalid `trap` option also ends a non-interactive POSIX shell with status 2. The shell continues after an action without a condition (status 2), as dash does, and after an invalid condition name (status 1).
In POSIX mode, a pattern removal such as `${@%pattern}` applies to each positional parameter, as in Bash, ksh, and yash.
A test such as `"${@:-word}"` gives one field for each positional parameter, as in dash and Bash.
In POSIX mode, a command with a name does its redirections before the shell expands its prefix assignments, as in dash, ksh, yash, and zsh. A command substitution in an assignment sees the files and the descriptors of those redirections. The error for a readonly name goes to the error stream that those redirections set. Bash and the other dialects expand the assignments first.
An assignment to a readonly variable also ends a non-interactive POSIX shell with status 2, as in dash and yash.
In POSIX mode, `hash` without operands prints one path name on each line, as dash and yash do. An empty table prints nothing.
In POSIX mode, `read` gives status 1 only for the end of input. An invalid name or a readonly variable gives status 2.

When you invoke a `.cjsh` script as a command, CJSH passes the command arguments
to a new shell. The script can exit without ending the caller. The command name must
contain a `/`, such as `./setup.cjsh`. Like other shells, CJSH does not run a file
from the current directory for a bare name such as `setup.cjsh`. A script without
the `.cjsh` extension runs in CJSH only when its `#!` line names `cjsh` as the
interpreter, directly or through `env`.

`fc` reads, edits, and replays history only in an interactive shell.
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

In POSIX mode, `cmd &> file` means `cmd &` and then `> file`, as in dash and yash.
The command runs in the background with the standard output of the shell, and the file is empty.
`cmd &>> file` means `cmd &` and then `>> file`. The shell gives no message for either form.
Bash with `--posix` still writes the output and the errors of the command to the file.
In a portable script, use `cmd > file 2>&1`. `cjsh --posix -n` reports `&>` and `&>>`.

Pathname expansion keeps the slashes of the pattern, as dash and zsh do. The pattern `d//e*` gives `d//e1`.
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
Bash in default mode, ksh, and yash in POSIX mode do the same. dash and Bash in POSIX mode expand the aliases of a body with its command.
A function body thus keeps the aliases of the function definition, but its command substitutions do not.
POSIX finds the end of a command substitution in double quotes without alias replacement. cjsh does this for each command substitution.
The native dialect expands the aliases of a pipeline, with its command substitutions, when the pipeline runs. An alias value cannot start a here-document there.

An alias value can start with another alias in each dialect.
A reserved word in its position is not an alias in any dialect. Bash in default mode replaces it.
An alias does not apply in its own value. In the native dialect, this rule includes the command substitutions of the value.
In POSIX mode and the `bash` dialect, an alias can run again in a command substitution of its own value. Bash, ksh, and yash start processes without end there.
cjsh stops after 128 levels and reports `alias: maximum nesting depth exceeded`.

`alias` rejects a name that has a blank, a quote character, `$`, a backquote, a backslash, or an operator character.
The `bash` dialect also rejects `/`, as Bash does.
In POSIX mode and the `bash` dialect, `unalias -a` ignores its operands, as in dash and Bash. The native dialect reports them.

A command substitution in a downstream pipeline stage can read the output of the preceding stage.
For example, `printf hello | printf '%s' "$(cat)"` prints `hello`.
A command substitution removes only the final newlines of the output. A final carriage return stays.
A backslash at the end of the input is a literal backslash, as in Bash and dash.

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
`alias` expands its `NAME=value` operands in the same way, as dash and Bash do.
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

`--posix` mode rejects `trap COMMAND ERR` with the message `ERR: bad trap` and status 1,
as dash does. The script continues. `--posix` mode also rejects `set -E` and
`set -o errtrace`. When `set` rejects an option, it changes no options.

## Script dialects

The [script tests](https://github.com/cjshell/cjsh/blob/master/tests/core/test_shell_dialect.py) check results from dash 0.5.13.6, ksh 93u+m/1.0.10, and Zsh 5.9.
The shared script cases cover command strings, files, standard input, `eval` operands, and sourced files.

The invocation name `sh` selects `posix`. The names `bash`, `dash`, `ksh93`, and `zsh` select the corresponding script dialect.
An explicit `--dialect NAME` or `--posix` overrides the invocation name. The last selector wins.
Use `cjshopt dialect status` to print the active dialect name.
Use `cjshopt dialect NAME` to change the session dialect for subsequent commands. The switch preserves explicit options and reads no startup files.
Subshells and command substitutions inherit the mode. Their changes stay local.

All dialects initialize shell defaults such as `PWD`, `SHLVL`, and `IFS` even when the user ID has no account entry.
In POSIX mode, cjsh also sets `POSIXLY_CORRECT` to `1`.

### Scoped and sticky dialects

You can evaluate or source a script in another dialect without changing the session dialect.
Each command below pushes a scoped dialect frame and restores the outer dialect when it finishes.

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

Other dialects reject `--dialect` on `eval` and `source` to preserve strict option parsing.

Functions, traps, `bind -x` commands, `complete` specifications, and string hooks created inside a scoped dialect keep that sticky dialect.
Prompt variables (`PS0`, `PS1`, `PS2`, `RPROMPT`, `RPS1`, `PROMPT`, `PROMPT2`, and `PROMPT_COMMAND`) assigned there also keep that sticky dialect.
The last assignment sets the dialect for the whole prompt variable, even when it changes only one array element.
When the outer session invokes one later, cjsh enters its sticky dialect and restores the outer session on return.

- Explicit script-behavior option changes (such as `shopt -s extglob`) made at top level of a scoped `eval` or `source` apply only to that script's functions and callbacks. They do not change the outer session or other scripts.
- Session interactive options (`vi`, `emacs`, `monitor`, `history`, `hashall`, `noexec`, and `ignoreeof`) stay shared across dialects.
- Inside a sticky `bash` function called from native `cjsh`, `PIPESTATUS` exposes the last pipeline statuses as an indexed array, and `RANDOM`, `COMP_WORDBREAKS`, and `BASH_VERSINFO` follow Bash rules.
- After a scope enters or leaves POSIX mode, cjsh restores the caller's `POSIXLY_CORRECT` on return.
- In `dash`, `ksh93`, and `zsh`, a script can use `PIPESTATUS` as an ordinary variable. A scoped call that uses it for pipeline results restores the caller's variable.
- When cjsh restores either variable, it preserves array keys, name references, numeric attributes, export settings, and readonly declarations.
- Unstamped native hooks such as `chpwd` run in the session dialect even when a sticky `posix` or `bash` function calls `cd`.
- A sticky Zsh function calls `chpwd` after a successful `cd` in any session. Use `cd -q` to skip it.
- Assign a prompt variable outside a scoped dialect (for example, `PS1='\S \p \g'`) to clear its sticky dialect tag.
- Use `cjshopt dialect functions` to list functions that carry a sticky dialect.

The three script dialects use the cjsh interpreter. You need the corresponding shells only for live comparisons.
The table shows how the same input changes with the dialect.

| Script | dash | ksh93 | Zsh |
| --- | --- | --- | --- |
| `s="a b"; set -- $s; echo "$#"` | `2` | `2` | `1` |
| `a=(red blue); echo "${a[1]}"` | Syntax error | `blue` | `red` |
| `echo word \| read x; echo "${x-unset}"` | `unset` | `word` | `word` |
| `exit 3+4` | Status 2 | Status 3 | Status 7 |

In all three modes, a script can assign to `PIPESTATUS`. The shell does not write pipeline results to this variable.

### dash

The dash dialect uses the POSIX grammar. It leaves `POSIXLY_CORRECT` under the control of the script.

- Inside a function, `local x` inherits the outer value and its readonly setting. A change to a writable local stays in the function.
- The `.` command keeps the caller’s positional parameters. Use `./name` to read a file from the current directory.
- `eval` treats `--` as command text.
- Outside a function, `local` ends a noninteractive script with status 2.
- `local -` saves the current `set` options. The shell restores them when the function returns.
- `unset` hides a local name until its function returns. It does not expose a variable from an outer scope.
- `chdir` has the same effect as `cd`. Both commands use the first directory operand.
- `read` requires a variable name. Use `read -p 'Name: ' name` for a prompt on a terminal.
- Use `saved=$(trap)` to save the current handlers. A separate subshell such as `(trap)` resets caught signals.
- Arithmetic rejects `**`, the comma operator, and `base#number`. In `++n`, both plus signs act as unary operators.
- A variable in arithmetic must contain a number or an empty value. The shell does not evaluate its text as another expression.
- `echo` interprets escapes. Only the first `-n` suppresses the newline. The command prints `-e` and `-E` as data.

### ksh93

A function that starts with `function name` has a separate variable scope. A function that starts with `name()` shares the caller's scope.
Use `typeset` to declare a variable. Use `set -A name value ...` to replace an indexed array. The first index is zero.

- Use `${.sh.match[0]}` for the full match after `[[ text =~ pattern ]]`. Index 1 selects the first capture.
- Quotes in an `=~` pattern do not change `.`, `^`, `$`, or `+`. Quotes make the other operators literal text.
- A numeric redirection prefix has one digit. For example, `echo ok 12>out` writes `ok 12` to `out`.
- Use `nameref ref=name` to read or change `name` through `ref`. The expansion `${!ref}` gives the target name.
- A function that starts with `function` gets its own `OPTIND` for `getopts`.
- If a signal ends a command, `$?` gives 256 plus the signal number. An explicit `return` can also supply a value above 255.
- Use `trap -p INT` to print the action for `INT`. Use `trap - INT` to reset it.

KornShell and Zsh modes share these features.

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

### Zsh

By default, a scalar such as `s="one two"` gives one argument in `print -r -- $s`.
Unquoted parameter values do not generate filenames unless you enable `GLOB_SUBST`.
By default, an unmatched pattern or an invalid parameter modifier ends the script with status 1.
Use `setopt NULL_GLOB` to remove unmatched patterns. Use `unsetopt NOMATCH` to keep them as literal arguments.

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
- Use `local -a` to declare a local array. Use `typeset -ga` to declare a global array from a function.
- Use `{ ... } always { ... }` to run cleanup after a group, including after `return` or `break`.
  The first group sets the status. In the cleanup group, assign zero to `TRY_BLOCK_ERROR` to handle an expansion error.
  In Zsh mode, `TRY_BLOCK_ERROR` and `TRY_BLOCK_INTERRUPT` default to `-1` outside cleanup, including in scoped scripts.
  Each cleanup group temporarily sets its own flags. An explicit `unset` removes the selected flag.
  A command can return status 130 without interrupting the shell. In that case, `TRY_BLOCK_INTERRUPT` stays zero during cleanup.
- A successful `cd` calls the `chpwd` function if it exists. Use `cd -q` to skip directory hooks.
- Array indexes start at one. Use `$a[1]` for the first element, `$a[-1]` for the last, and `$#a` for the element count.
- Use `$a[2,4]` to select elements two through four. For a scalar, an index selects a character.
- `${+name}` gives 1 for a set parameter, including an empty value. It gives 0 for an unset parameter.
- Test an array element with `${+a[2]}`. Test a function with `${+functions[compdef]}`.
- `${a[(i)pat]}` finds the first matching index. `${a[(I)pat]}` finds the last. Add `e` for a literal search, as in `[(Ie)text]`.
- With one-based indexes, a failed forward search gives the array length plus one. A failed reverse search gives zero.
- Use `${a[(r)pat]}` for the first matching value or `${a[(R)pat]}` for the last.
- `"${(@)a:#pat}"` removes matching elements and keeps each remaining element as a separate argument.
- Use `${(q)v}` for backslash quoting, `${(q-)v}` for minimal quoting, `${(qq)v}` for single quotes, or `${(qqq)v}` for double quotes.
- Use `${(b)v}` to quote pattern characters. Use `${(qqqq)v}` for ANSI C quoting or `${(q+)v}` to display control characters.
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
- Use `${=text}` to split a scalar on `IFS` for one expansion.
  Use `${=text-one two}` to split the default value too. Use `${==text}` to suppress shell word splitting.
- Use `${(s.:.)text}` to split on colons. Use `${(s::)text}` to split into characters.
- Use `${(P)name}` to expand the parameter that `name` identifies.
- Use `${(U)text}`, `${(L)text}`, and `${(C)text}` to change case.
- Use `${(u)a}` to omit duplicate elements in one expansion. Use `typeset -U a` to keep the array unique after assignments.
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
- Use `setopt KSH_GLOB` to enable KornShell pattern groups such as `@(one|two)`.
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

Options for scripts include `ALIASES`, `ALL_EXPORT`, `AUTO_CD`, `ERR_EXIT`, `FUNCTION_ARGZERO`, `KSH_ARRAYS`, `PIPE_FAIL`, `SH_WORD_SPLIT`, `UNSET`, `VERBOSE`, and `XTRACE`.
For filename generation, use `BAD_PATTERN`, `CASE_GLOB`, `EXTENDED_GLOB`, `GLOB`, `GLOB_DOTS`, `GLOB_SUBST`, `KSH_GLOB`, `NOMATCH`, or `NULL_GLOB`.

## Experimental Bash dialect

Use `cjsh --dialect bash script` for experimental support for GNU Bash 5.3 scripts.

The `bash` dialect disables automatic and smart `cd`, extension dispatch, `huponexit`, and `extglob` by default.
It also disables alias expansion by default in scripts. Only POSIX mode sets `POSIXLY_CORRECT`.

`PIPESTATUS` holds an indexed array in `bash` and a space-separated string in `cjsh`.
Command substitutions clear `errexit` unless you run `shopt -s inherit_errexit` in `bash`.
The `bash` dialect rejects cjsh's errexit severity options and the `&^` and `&^!` operators.

cjsh keeps its own startup files. It ignores Bash shebangs for dialect selection and does not read `.bashrc`, `.bash_profile`, or `BASH_ENV`.
In `bash` mode, cjsh populates `BASH_VERSINFO` for version checks such as `fzf --bash`, while leaving `BASH_VERSION` and `BASH` unset so scripts can distinguish cjsh from GNU Bash when required.
The `bash` dialect disables builtin `--help` interception, enables `patsub_replacement` by default, and bridges `bind -x`, `complete`, and `compgen` to the cjsh editor and completion engine.

### Bash prompt and directory tools

You can load Bash prompt and directory tools in two ways.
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

POSIX does not define `local`, but dash, `bash --posix`, and many `sh` scripts use it.
In POSIX mode, `local NAME` and `local NAME=VALUE` work in a function as in the native dialect:

- `local NAME` without a value makes the variable unset, as in Bash. In dash, the variable keeps the value of the caller.
- Outside a function, `local` gives an error and status 1, and the script continues, as in Bash. dash ends the script.
- POSIX mode rejects the options of `local`, `NAME+=VALUE`, and array operands. `cjsh --posix -n` reports an option.
  `declare` and `typeset` stay disabled.

In dash and Bash modes, `local -` restores the `set` options when the function returns. It leaves changes to `shopt` options intact.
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
- The Zsh script dialect does not load Zsh modules or implement the Zsh completion language.
- Scoped dialects share one variable table and one set of global hooks (`PS1`, `DEBUG` trap).
  Two tools that overwrite the same hook still conflict unless composed.
  Passing an array directly between a 0-based (`cjsh` or `bash`) function and a 1-based (`zsh`) function shifts element indexes by one.
- Exported functions (`declare -fx`) keep standard environment serialization and run in the child shell's dialect.

For maximally portable scripts, continue to target POSIX `sh` syntax and test with `cjsh --posix`.
