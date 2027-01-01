<!--
  posix.md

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

# POSIX compatibility

Use `cjsh --posix script.sh` or the invocation name `sh` to run portable scripts with native extensions disabled.
In POSIX mode, cjsh sets `POSIXLY_CORRECT` to `1`.
See [strict POSIX mode](../../how-to/scripting.md#strict-posix-mode) for scripting guidance and the [compatibility overview](../language-compatibility.md) for conformance results.
Compare with [Native (cjsh)](cjsh.md), [Bash](bash.md), and [Zsh](zsh.md).

## Disabled extensions

`--posix` disables or rejects native extensions where practical:

- Extended test `[[ … ]]`, extended globs, and `shopt` are disabled.
- Parameter extensions such as substrings, case modification, transformations (`${var@Q}`), and `${!name}` indirect expansion are disabled.
- Named file descriptors (`{fd}>file`) and no-fork command substitutions (`$(< file)`, `${ cmd; }`, `${| cmd; }`) are disabled.
- `DEBUG` and `RETURN` traps are rejected.
- `trap COMMAND ERR` is rejected with the message `ERR: bad trap` and status 1. The script continues.
  `--posix` also rejects `set -E` and `set -o errtrace`. When `set` rejects an option, it changes no options.
- `;;&` case continuation is rejected. `;&` remains available per POSIX.1-2024.
- `$"…"` locale quoting, programmable completion (`complete`, `compgen`, `compopt`), and `bind` are disabled.
- Extension builtins such as `history`, `shopt`, `pushd`, `declare`, and `typeset` are disabled.
  In POSIX mode, those names run an external command. Without one, the status is 127.
- `fc` rejects `-c` and `--command`.
- `SHELLOPTS`, `BASHOPTS`, `RANDOM`, and `SECONDS` are ordinary variables.

## POSIX syntax, expansion, and builtins

- `$'…'` ANSI-C quoting and `;&` case continuation follow POSIX.1-2024.
- Symbolic `umask` permission copies (`umask g=u`) work in POSIX mode.
- POSIX mode allows a line continuation in a scalar assignment name or before its equals sign.
  In UTF-8 locales, it splits fields on whole `IFS` characters.
  With `set -u`, prefix/suffix removal and arithmetic report an error on unset variables.
  An invalid arithmetic digit, operator, or operand gives status 2.
- Pattern removal such as `${@%pattern}` applies to each positional parameter.
  A test such as `"${@:-word}"` gives one field for each positional parameter.
- A command with a name applies its redirections before the shell expands its prefix assignments.
  A command substitution in an assignment sees the files and the descriptors of those redirections.
  The error for a readonly name goes to the error stream that those redirections set.
- POSIX mode does not split a redirection target or expand globs in it.
- `cmd &> file` means `cmd &` and then `> file`. The command runs in the background with the standard output of the shell, and the file is empty.
  `cmd &>> file` means `cmd &` and then `>> file`. The shell gives no message for either form.
  Bash with `--posix` still writes the output and the errors of the command to the file.
  In a portable script, use `cmd > file 2>&1`. `cjsh --posix -n` reports `&>` and `&>>`.
- In a deleted directory, `pwd`, `pwd -L`, and `pwd -P` all fail with status 1.
- `command -V` identifies a special builtin as a `special shell builtin`.
  Special builtins such as `eval` take precedence over functions with the same name.
  `cjsh --posix -n` rejects function definitions that use a special builtin name.
- `test` and `[` apply the collation order of the locale to the `<` and `>` operators.
- With `-f` and `-v` together, `unset` applies the last option.
- `hash` without operands prints one path name on each line. An empty table prints nothing.
- `read` gives status 1 only for the end of input. An invalid name or a readonly variable gives status 2.
- `set -x` writes no trace line for `for`, `select`, or `case` heads.
- `case` expands a leading unquoted tilde in the subject and each tested pattern.
  Pattern characters from the home directory match literally.
- POSIX mode keeps `~\/x` as `~/x` rather than ending the tilde prefix at the escaped slash.
- `cd -- -/sub` names the directory `-/sub`.
- An interactive shell prints `[1] 1234` for a new background job, where the number after the job number is `$!`.
  The notice for a job that ended or stopped uses the `jobs` line format, such as `[1] + Done sleep 1`.

### Alias expansion

In POSIX mode, cjsh expands aliases in the text of each complete command before it parses the command.
An alias value can supply a reserved word such as `do` or `in`, the end of a `case` item, or the start of a here-document.
A value that ends in a blank makes cjsh check the next word for an alias.
cjsh does not replace a `case` pattern or a number before a redirection operator, and it keeps the lines of a here-document.
That expansion does not include the body of a command substitution.
cjsh reads the body again when the body runs, and the aliases of that time apply.
Bash in POSIX mode expands the aliases of a body with its command.
A function body thus keeps the aliases of the function definition, but its command substitutions do not.
POSIX finds the end of a command substitution in double quotes without alias replacement. cjsh does this for each command substitution.

An alias can run again in a command substitution of its own value. Bash and yash start processes without end there.
cjsh stops after 128 levels and reports `alias: maximum nesting depth exceeded`.
In POSIX mode, `unalias -a` ignores its operands.

## Script error rules

POSIX mode applies these exit rules to `-c` strings, script files, and scripts on standard input.
In `--posix` mode, `set -e` also ends an interactive shell after a command fails.

| Error | `--posix` exit status |
| --- | --- |
| A command fails while `set -e` (`errexit`) is on | The status of the command |
| An unset parameter while `set -u` (`nounset`) is on | 2 |
| `${name?word}` with an unset `name` | 2 |
| A syntax error | 2 |
| An error in `$((expression))`, such as a division by zero | 2 |
| An invalid `${...}` expression | 2 |
| `break` or `continue` with a count that is not a number | 1 |
| `break` or `continue` with a count less than 1 | 2 |

- In `--posix` mode, an error in a special builtin ends a non-interactive shell.
  A syntax error in `eval`, or in a file that `.` reads, ends the shell with status 2.
  The `command` prefix removes this exit. After `command eval 'if'`, the status is 2 and the script continues.
- When the operand of `.` is a directory, the status is 1 and the script continues, as in `bash --posix`.
- After `command break` or `command continue` with an invalid count, the script and the loop continue.
- `set` with an invalid option and `exit` with more than one operand give status 2.
- An invalid `trap` option also ends a non-interactive POSIX shell with status 2.
  The shell continues after an action without a condition (status 2), and after an invalid condition name (status 1).
- An assignment to a readonly variable ends a non-interactive POSIX shell with status 2.
- For `set -u` and `${name?word}` errors in a subshell or command substitution, the child exits with status 2.
- In `--posix` mode, an interactive shell stops the command line with status 2 after an assignment to a readonly variable or an error in `$((expression))`.
  After an error in a special builtin, an interactive `--posix` shell continues the line, as Bash does.
- An interactive POSIX shell ignores untrapped `TERM`.
- A pending `CHLD` action stops `wait` with status 128 plus the signal number when `wait` must wait longer.
- `wait` stops at an operand that is not a number or a job ID.
- `wait` discards the status of each process that it reports. A second `wait "$pid"` returns 127, as in `bash --posix`.
- In an interactive top-level POSIX shell, `exit` asks for confirmation only when it has a stopped job.

## Variable scope

POSIX does not define `local`, but `bash --posix` and many `sh` scripts use it.
In POSIX mode, `local NAME` and `local NAME=VALUE` work in a function as in the native dialect:

- `local NAME` without a value makes the variable unset, as in Bash.
- Outside a function, `local` gives an error and status 1, and the script continues, as in Bash.
- `local NAME+=VALUE` appends, as in Bash.
- POSIX mode rejects the options of `local` and array operands. `cjsh --posix -n` reports an option.
  `declare` and `typeset` stay disabled.
- `readonly` in a function marks the visible local variable if one exists, or the global variable otherwise.

## Append assignments

`NAME+=VALUE` appends to a variable in POSIX mode, as in `bash --posix`.
This also applies before a command, with `set -o posix`, and to the operands of `export`, `readonly`, and `local`.
POSIX gives `+=` no meaning, and Dash mode reads `NAME+=VALUE` as a command name. Use `NAME=$NAME$VALUE` in a portable script.

## Known boundaries

- `--posix` targets POSIX.1-2024, with explicit extension restrictions and dedicated mode tests. It is not a standards certification.
- For shared syntax, signal, and builtin details that apply identically to native and POSIX modes, see [Native (cjsh)](cjsh.md).
- For maximally portable scripts, target POSIX `sh` syntax and test with `cjsh --posix`.
