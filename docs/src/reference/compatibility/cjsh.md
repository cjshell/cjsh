<!--
  cjsh.md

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

# Native (cjsh) compatibility

Native `cjsh` is the default dialect (`cjsh script.sh`).
It combines broad POSIX behavior with extensions such as arrays, `[[ … ]]`, coprocesses, and `shopt`.
See the [compatibility overview](../language-compatibility.md) for benchmarks, conformance scores, and dialect selection.
Compare with [POSIX](posix.md), [Bash](bash.md), and [Zsh](zsh.md).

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
| `shopt` options | Supported extension | Native mode supports `autocd`, `dotglob`, `expand_aliases`, `extdebug`, `extglob`, `failglob`, `globskipdots`, `globstar`, `huponexit`, `nocaseglob`, `nocasematch`, and `nullglob`. Use `shopt -o` for `set -o` options. See [Bash](bash.md) for additional Bash-mode options. |
| `EXIT` trap in functions | Supported extension | In native and `bash` modes, the trap sees the positional parameters, local variables and `FUNCNAME` of the function that runs `exit`, that fails with `set -e`, or that a signal ends. If the function runs `exit` with a valid status, the trap also sees its prefix variables, as in `NAME=value function`. An `unset` in the trap removes the prefix variable and shows the previous one. After an invalid status, as in `exit abc`, the function ends first and the trap sees the parameters and variables of the script. After an expansion error such as an unset variable with `set -u`, it sees the parameters of the script. POSIX mode always uses the parameters of the script. |
| `DEBUG` and `RETURN` traps | Supported extension | `trap COMMAND DEBUG` runs before commands and `trap COMMAND RETURN` runs after functions or sourced files in native and `bash` modes. Functions inherit `DEBUG` and `RETURN` traps only when `set -T` (`functrace`) is active. An inherited `DEBUG` trap also runs once when the function starts, before its first command. `BASH_COMMAND` then contains the call. `shopt -s extdebug` also enables `functrace` and `errtrace`. A nonzero `DEBUG` trap then skips the next command, or the function that starts. The skipped function call gets the status of the trap. If the action of a `DEBUG`, `ERR`, or `RETURN` trap runs `exit`, that trap does not run again for the commands of the `EXIT` trap. Rejected in POSIX mode. |
| Case continuation | POSIX.1-2024 and extension | `;&` executes the next clause body without testing its pattern and is available in POSIX mode. `;;&` continues testing subsequent patterns and is rejected in POSIX mode. |
| ANSI-C and locale quoting | POSIX.1-2024 and extension | `$'…'` decodes escapes such as `\n`, `\t`, `\e`, `\x41`, `\101`, `\u00e9`, `\U0001F600`, `\'`, and `\cA` in all dialects. The `$` that ends `$$` does not start one, so `$$'x'` is the process ID followed by `x`. `$"…"` performs double-quoted expansion in non-POSIX modes. |
| Brace range strides | Supported extension | Numeric and character ranges accept `{start..end..stride}`. Direction is inferred, and numeric zero padding is preserved. |
| Pattern replacement | Supported extension | `${parameter/pattern/replacement}` uses the leftmost-longest wildcard match. `//` replaces all matches, and `/#` or `/%` anchors one replacement. When `patsub_replacement` is enabled, unquoted `&` expands to the matched text and `\&` emits a literal `&`. Respects `nocasematch`. |
| Programmable completion and bindings | Supported extension | Supports `bind` (including keymap-aware `-x` commands with `READLINE_LINE`, `READLINE_POINT`, and `READLINE_MARK`, Readline functions, multi-key chords, macros, and Readline variables), `complete`, `compgen`, and `compopt` with `COMPREPLY`, `COMP_WORDS`, `COMP_CWORD`, `COMP_LINE`, `COMP_POINT`, `COMP_WORDBREAKS`, `COMP_TYPE`, and `COMP_KEY`. A `-W` word list expands as in Bash, without pathname expansion. `bind -p` and `bind -q` show only the keys that `bind` set. Disabled in POSIX mode. |
| Symbolic `umask` permission copies | Supported in native and POSIX modes | A source class of `u`, `g`, or `o` supplies the permissions for `=`, `+`, or `-`. For example, `umask g=u` copies the owner's allowed permissions to the group. Later operations use the results of earlier operations in the same operand. |

## Syntax, expansion, and builtins

`for` and `select` require a literal variable name and an unquoted `in` keyword before
an explicit list. Malformed headers such as `for i n 1 2; do ...; done` report a syntax
error with status 2. Omitting the list (`for i; do ...; done`) uses positional parameters.
An explicit empty `for` list runs no iterations. Loop lists use normal word expansion,
including quoted literals and brace ranges with surrounding or following words.

One-line function bodies are recognized by interactive validation, including CJSH's
compact `function sayhello {echo hello}` form. For conventional shell syntax, use
`function sayhello { echo hello; }`. For POSIX scripts, use
`sayhello() { echo hello; }`.

Function headers may put the opening brace on the next line. Function bodies and
command groups support mixed inline and multiline layouts, with quoted and escaped
delimiters preserved as literal text. Syntax-only mode (`-n`) rejects unfinished
function bodies and control-flow blocks.

Interactive validation treats `then`, `do`, `fi`, `done`, and `esac` as control
keywords only where a command can begin. Using those words as arguments, in
quotes, or in comments does not complete an unfinished block.

A scalar parameter such as `${name:-word}` expands its operand only when the operator selects it.
Native and POSIX modes allow a line continuation in a scalar assignment name or before its equals sign.
Native and Bash modes also allow it in an array assignment, and between the equals sign and the opening parenthesis.
Quoted parts of a default word stay together during field splitting.
Native and Bash modes decode `$'…'` in a quoted default such as `"${name:-$'\t'}"`. POSIX mode and here-documents keep the literal text.
In UTF-8 locales, native and POSIX modes split fields on whole `IFS` characters.
Quoted `"$*"` joins positional parameters with the first `IFS` character.
In prefix and suffix removal, ANSI-C quotes preserve literal pattern characters.
For example, `"${value%$'b'*}"` removes the shortest suffix that starts with `b`.
With `set -u`, native and POSIX modes report an error when prefix or suffix removal reads an unset variable.
Arithmetic expansion follows the same rule. A plain assignment such as `$((x = 3))` skips the previous value and can initialize an unset variable.
In a native string comparison, `[[ $name == "a*" ]]` compares against the two literal characters.
An unquoted `a*` matches a shell pattern.
A pattern with more than 64 nested groups does not match.
In non-POSIX modes, brace expansion keeps a word literal if it exceeds 128 levels of brace nesting, 10,000,000 results for a single group or range product, or 20,000,000 combined results.
The arithmetic parser reports an error if an expression requires more than 128 levels of recursion.

Native and POSIX modes expand substitutions inside arithmetic expressions before calculating the result.
For example, `value=$(( $(printf 6; exit 7) + 1 ))` sets `value` to `7` and returns status 7.
Arithmetic follows the operators, precedence, and integer forms of Bash:

- Integers can be decimal, octal with a leading `0`, hexadecimal with `0x`, or `base#digits`
  for bases 2 to 64.
- A variable's value is evaluated as an expression, so `x=1+2; echo $((x*2))` prints `6`.
- `&&`, `||`, and `?:` do not evaluate, or assign in, the operand that they do not use.
- After a number or a group in parentheses, `--` and `++` are a binary sign and a unary sign, so `$((7--3))` is `10`.
  Next to a variable, each is one operator.
- An invalid digit, operator, or operand is an error with status 1, or 2 in POSIX mode.

In a native array literal, `values=(")" "" "two words")` preserves all three elements.

In native and `bash` modes, `${!name}` uses the value of `name` as the name of another parameter:

- The value can be a name, an array element such as `values[i+1]`, a positional parameter, or a special parameter.
- Each parameter operator works on the result, as in `${!name^^}`, `${!name:1:2}`, and `${!name-default}`.
- If `name` does not exist, or its value is not a valid parameter, the expansion is an error.

An indexed array subscript is an arithmetic expression. An associative array subscript is a key.
In native and `bash` modes, `OPTIND` is an integer variable, so `OPTIND+=1` adds 1.
If `map` is an associative array, `declare map=(key $words)` splits `$words`. `declare -A map=(key $words)` and `map=(key $words)` do not.
A key can contain spaces, a tilde prefix, quoted text, and the value of a parameter.
`read`, `printf -v`, `unset`, `test -v`, `${!name}`, and namerefs accept a subscript that comes from a value.
Such a subscript can use parameters and arithmetic. For safety, it cannot run a command, although Bash allows it.
If a subscript expands itself until the shell approaches its stack limit, the shell reports a recursion error.
The next line can read status 1. The recursion check uses the new stack limit after a successful `ulimit -s` change.

The integer, lowercase, and uppercase attributes apply to each assignment.
Examples are `read`, `printf -v`, `getopts`, and the variable of a `for` or `select` loop.

Native and POSIX modes set `PPID` to the parent process ID at shell startup. A subshell retains that value.
`$_` holds the last argument of the previous foreground simple command.
In native and `bash` modes, `~+` expands to `PWD` and `~-` expands to `OLDPWD` when those variables exist.
In `cjsh` and `posix` modes, `RANDOM` and `SECONDS` are ordinary variables.

In non-POSIX modes, `declare`, `typeset`, and `local` support `-i` (integer), `-l` (lowercase), `-u` (uppercase), `-a`, `-A`, `-n`, `-r`, `-x`, `-g`, and `-p`.
Non-POSIX modes also provide `let`, `mapfile`, `readarray`, `caller`, `logout`, `enable`, `bind`, `complete`, `compgen`, and `compopt`.
`export` supports `-n`, `NAME+=value`, and `NAME=(...)`.
`readonly` supports `-a`, `-A`, `NAME+=value`, and `NAME=(...)`.
`dirs` supports `-c`, `-l`, `-p`, `-v`, `+N`, and `-N`. `pushd` and `popd` support `-n`, `+N`, and `-N`, and print the stack after each change.
`type` supports `-a`, `-f`, `-p`, `-P`, and `-t`.
For a command name with a slash, `command -v` prints an absolute path.
In non-POSIX modes, `declare -p`, `set`, the `@Q`, `@A`, and `@K` transforms, and the `set -x` trace print values in the Bash 5.3 formats.
In the `cjsh` dialect, `printf %q` uses single quotes.
`history` supports `-c`, `-d OFFSET`, `-a`, `-w`, `-r`, `-n`, `-s`, and `-p`.
An interactive shell saves each line at once. There, `-a` and `-n` do not accept a file.
`hash` supports `-r`, `-d`, `-l`, `-p PATHNAME`, and `-t`.
`hash -l` and `hash -lt NAME` quote paths and names as needed so the commands restore the same entries.
`hash -t NAME` prints the path without quoting it.
`printf` supports `%(fmt)T` date formatting in non-POSIX modes.
`read` supports `-N` and `-s` in non-POSIX modes.
`read` accepts `-e` and `-E`, but the terminal supplies the line editing.
`read` ignores `-i` as Bash does without `-e` or `-E`, or without a terminal. With both, `read` reports an error.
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
When a signal ends a foreground command, cjsh prints the name of the signal on standard error.
`SIGINT` and `SIGPIPE` give no message.
cjsh ignores NUL bytes in a script, in standard input, and in a sourced file.
When the environment has no `PATH`, cjsh sets the shell variable `PATH` to the default path of the system.
cjsh does not export this value. An empty `PATH` from the environment stays empty.
`PROMPT_DIRTRIM` trims leading path segments in `\w` prompt escapes.
`shopt -s lastpipe` runs the last stage of a non-job-control pipeline in the current shell.

`eval` and `unset` succeed with no operands. They accept `--` before their operands.
The `shift`, `return`, and `exit` builtins accept `--` before an optional numeric operand.

In native and `bash` modes, `exit`, `return`, `shift`, `break`, and `continue` with more than one operand are errors and stop the commands that run.
With `-c`, the shell then exits with status 1. A command substitution also ends with status 1.
A script file, standard input, and an interactive shell continue at the next line with status 2. A subshell in such input ends with status 2. A pipeline stage or background job that is only one builtin ends with status 1.
If this error ends a subshell that an `EXIT` trap started, the subshell ends with the exit status of the shell. If the action of another trap, such as `ERR` or `USR1`, started after the `EXIT` trap started, the subshell ends with the value that `$?` had when the last such action started. An error in the `EXIT` trap of that subshell keeps the status of the subshell.
If the action of another trap makes this error while the `EXIT` trap runs, only that action ends. In Bash, the `EXIT` trap also ends.
A startup file ends there, and the shell then runs its command, script, or prompt.
Bash 5.3 continues after `exit` with an invalid status, such as `exit abc`. cjsh exits with status 2, as Bash 5.2 does.
Native mode accepts `. -- FILE [ARG ...]` and `source -- FILE [ARG ...]`.
Omitting the filename gives status 2.
Use `printf -- FORMAT` to end option parsing. The `%c` conversion writes the first byte of its operand, as POSIX requires. For a multibyte character, `%c` writes only the first byte. An empty or absent operand gives a null byte.
In a `printf` format, `\c` is text. Only a `%b` operand stops the output with `\c`. A `%b` operand keeps `\"` as two characters.
`printf %b` accepts flags, field width, and precision. Width and precision apply to the decoded bytes, including embedded NUL bytes, and `\c` stops output after the padded field.
`printf` accepts one to four hex digits for `\u`, one to eight hex digits for `\U`, and `\E` as ESC.
`alias -p` prints all aliases in reusable form, ignores operands, and returns status 0.
In a deleted directory, `pwd -P` writes an error to standard error and returns status 1. Without `--posix`, `pwd` and `pwd -L` print the last known path and return status 0.
`mapfile -C` runs its callback before it assigns the array element.
If `-u` names a closed file descriptor, `mapfile` and `readarray` report an error, return status 1 and leave the array unchanged.
An open descriptor at end of file still clears the array unless you specify `-O`.
`declare -fx` exports functions and returns status 0.
`type` without a name prints nothing and gives status 0.
For `%s`, `printf` ignores the `0` flag and pads the field with spaces.
For numeric conversions, `printf` treats a lone single or double quote as zero.
Numbered arguments can supply both width and precision. For example, `printf '[%3$*1$.*2$s]' 6 2 abcdef` prints `[    ab]`.

`read -d` accepts a single-byte delimiter. An empty delimiter argument selects the NUL byte.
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
`set -x` writes one trace line for a command that `command` runs.
In non-POSIX modes, `set -x` also traces each evaluated term of `[[ ]]`, each arithmetic command, and the head of `for`, `select`, and `case`.
The format is that of Bash 5.3.
`$-` contains `s` when the shell reads its commands from standard input.
When standard input has the `O_NONBLOCK` flag, the shell removes the flag and waits for data.
`read` and `mapfile` do the same for their input descriptor.
`wait 0` returns status 127, because no process has the ID 0.
Outside POSIX mode, `test` and `[` apply byte order to the `<` and `>` operators, as Bash does outside POSIX mode.
`unset -f` accepts each function name. A name that no function has is not an error.
With `-f` and `-v` together, native mode reports an error with status 1, as Bash does.
`unset LINENO` removes the special meaning of `LINENO`. A later assignment makes an ordinary variable.
`kill -l 130` prints `INT`. Use `--` to end option parsing in `kill`.
`jobs` prints nothing when no jobs exist. `export NAME` can export a readonly variable.
`jobs` and each job notice show a simple command as the user gave it, such as `sleep $x > /dev/null`. The text does not show the expanded words.
The `cjsh` dialect adds the command name to the first interactive background job notice and keeps its own format for the other notices.

The `.cjsh` extension has no special meaning. To run `./setup.cjsh`, you need execute permission.
The system uses the interpreter and argument from the shebang.
For executable text without a shebang, cjsh uses `/bin/sh`.
For a bare name such as `setup.cjsh`, cjsh searches `PATH`.

Use `cjsh setup.cjsh` to run a readable script in a new cjsh process without execute permission.
Use `source ./setup.cjsh` to run it in the current shell.

Outside Zsh mode, `fc` reads, edits, and replays history only in an interactive shell.
In non-POSIX modes, its explicit `-c` and `--command` forms remain available in non-interactive shells.
A negative history number counts back from the current entry. Use `fc -e -` to replay without an editor.
`command -v` reports functions, aliases, builtins, keywords, and executable paths.
In native mode, functions take precedence over special builtins and regular builtins.
`getopts` sets the result to `?` for an invalid option and allows the option loop to continue.
At the end of options, `getopts` returns status 1, sets the result to `?`, and unsets `OPTARG`.

`test`, `[`, and native `[[` compare file modification times with the same rules.
If only one path resolves to a file, `-nt` and `-ot` treat that file as newer.
If neither path resolves, both comparisons return false.

`cd` uses the current value of `HOME` when you omit the directory. `cd -` uses the current value of `OLDPWD`.
`cd ""` rejects the empty directory operand and normally returns status 1.
With `cd -Pe`, status 1 means the directory changed but cjsh could not determine its physical pathname.
Other errors under `cd -Pe` return status 2. The last `-L` or `-P` option selects the directory mode.
`pwd` prints the directory that `cd` set. An assignment to `PWD` does not change the output.
At startup, the shell takes `PWD` from the environment only when the value is an absolute path of the current directory without a `.` or `..` component. For each other value, the shell sets `PWD` to the physical path, as POSIX requires.
`command exec >file` redirects subsequent commands in the same shell.

In non-POSIX modes, cjsh expands a redirection target as Bash does, with word splitting and globs.
The result must be one word. Another count gives `WORD: ambiguous redirect` and status 1.
In the `cjsh` dialect, a glob that matches more than one path stays as text, and the pattern is the file name.
A descriptor that a redirection duplicates onto itself, such as `3>&3`, stays as it is. This is not an error for a closed descriptor.
A here-string does not split its text or expand globs in it.

Pathname expansion keeps the slashes of the pattern. The pattern `d//e*` gives `d//e1`.
The last component of a pattern needs only read permission for its directory.
A last component without a pattern character, or a slash after the last component, needs the file to exist.
A symbolic link whose target does not exist is a match. With a slash after the link, it is not a match.
With `globstar`, `**` does not go below a symbolic link to a directory.
After a directory prefix, the link itself is a match, as in Bash.

The native dialect expands the aliases of a pipeline, with its command substitutions, when the pipeline runs. An alias value cannot start a here-document there.
An alias value can start with another alias in each dialect.
A reserved word in its position is not an alias in any dialect. Bash in default mode replaces it.
An alias does not apply in its own value. In the native dialect, this rule includes the command substitutions of the value.
Outside Zsh mode, `alias` rejects a name that has a blank, a quote character, `$`, a backquote, a backslash, or an operator character.
The native dialect reports operands given to `unalias -a`.

A command substitution in a downstream pipeline stage can read the output of the preceding stage.
For example, `printf hello | printf '%s' "$(cat)"` prints `hello`.
A command substitution removes only the final newlines of the output. A final carriage return stays.
A backslash at the end of the input is a literal backslash.

A pipeline stage that runs `exit N` supplies status N to the pipeline.
For example, `true | exit 7` returns 7 and the surrounding shell can continue.
In native mode, `enable -n` also disables a builtin in the first stage of a pipeline.
When `echo` reads a name reference in that stage, subscript assignments stay in the child.

In non-POSIX modes, `~+` and `~-` give `PWD` and `OLDPWD`. `~N`, `~+N`, and `~-N` give an entry of the directory stack.
In an assignment value, a tilde starts a tilde prefix only at the start of the value or after an unquoted colon.
A tilde that follows an expansion stays a tilde, also when the expansion gives no text: `a=${empty}~` assigns `~`.
The native dialect ends a tilde prefix at an escaped slash, so `~\/x` is a path below the home directory.

`export`, `readonly`, `local`, `declare`, and `typeset` expand each `NAME=value` operand as an assignment.
In non-POSIX modes, `export NAME=value` applies the attributes of the variable. If `NAME` is a nameref, `export` assigns and exports its target.
The value gets no field splitting and no pathname expansion, and a tilde expands after the `=` and after each colon.
`alias` expands its `NAME=value` operands in the same way.
`command` keeps these rules for the utility that it runs.
An operand of an ordinary utility gets field splitting: `command printf '%s\n' a=$v` prints one line for each field.

`cd` keeps exactly two leading slashes of a logical path, as POSIX requires. `cd //usr` sets `PWD` to `//usr`, and `cd ///usr` sets it to `/usr`.
A quoted `~` operand of `cd` names a directory with that name. In the native dialect, `cd -- -/sub` names a path below the previous directory.
`umask` accepts an octal mode of one to four digits.

History expansion uses the shell grammar inside backquotes.
In `` echo `ls # it's` !! ``, the apostrophe belongs to the comment, and cjsh expands the final `!!`.
An unmatched apostrophe inside backquotes also leaves later history events active.
For example, cjsh expands both events in `` echo `echo it's !!` z !! ``.
Bash 5.3 leaves both example lines unchanged during interactive history expansion.

## Script error rules

A runtime diagnostic identifies the input and the command's line. Lines start at one.
For sourced files, the location uses the source path. For `eval`, lines count from the start of its argument.

A non-interactive shell stops a script after the errors that stop it in Bash 5.3.
Native mode applies these rules to `-c` strings, script files, and scripts on standard input.
An interactive native shell continues after these errors.

| Error | Native exit status |
| --- | --- |
| A command fails while `set -e` (`errexit`) is on | The status of the command |
| An unset parameter while `set -u` (`nounset`) is on | 127 for `-c`, 1 for files and stdin |
| `${name?word}` with an unset `name` | 127 for `-c`, 1 for files and stdin |
| A syntax error | 2 |
| An error in `$((expression))`, such as a division by zero | The shell skips the rest of the line with status 1. The script continues. |
| An invalid `${...}` expression | The shell skips the rest of the line with status 1. The script continues. |
| An invalid parameter name in `${!name}` | The shell skips the rest of the line with status 1. The script continues. |
| An unknown transformation, such as `${name@Z}` | 1 |
| `break` or `continue` with a count that is not a number | 2 |
| `break` or `continue` with a count less than 1 | The loops end with status 1. The script continues. |

If `x` is unset, `${x?boom:137}` reports `x: boom:137`.
The colon and digits belong to the error message.
A prefix assignment to a readonly variable prevents the command from running.

If a redirection on a foreground brace group fails, the shell skips the group and returns status 1.
During interactive startup, Ctrl-C in a command substitution also cancels the enclosing command and its redirections.
When SIGINT interrupts a command under `cjsh -i` with redirected standard input,
the shell resumes at the next complete command.
An interactive native shell exits on untrapped TERM.
The command of a `<(command)` substitution can continue after its reader ends, as in Bash. The shell does not wait for it.
If the command then writes to the substitution, `SIGPIPE` ends it.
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
Outside POSIX mode, a pending `CHLD` action runs and `wait` continues, as in Bash.
A directory of `PATH` with the name of a command is not a command. The status is 127.
A command that the system finds but cannot start gives status 126. An example is an argument list that is too long.
A path that the system cannot resolve gives status 127. Examples are a path through a file, a loop of symbolic links, and a name that is too long. Bash gives status 126 for these paths.
`exec` gives the same status as a simple command for each of these errors.
`wait` handles its operands in order, and the last operand sets the status.
Without operands, `wait` in a subshell ignores the jobs of the parent shell and returns status 0.
In native, POSIX, and Bash modes, `(wait "$pid")` returns 127 for a job of the parent.
The same rule applies to a job ID.
The parent keeps the exit status, even if the child finished before the subshell started.
In native and Bash modes, each `wait "$pid"` for the same process returns its saved status. The shell saves the 256 most recent statuses that a `wait` reported, and the 256 most recent others.
`wait -n` first reports a process that no `wait` reported before. If no operand can still end, it repeats the saved status of the first process ID that an earlier `wait -n` reported. Bash 5.3 can repeat a status before it reports the other processes. Remove each reported process ID from the list before you call `wait -n` in a loop. `wait -n` always prints a message for an invalid operand. Bash 5.3 prints none if it repeats a status.
In POSIX mode, `wait "$pid"` returns a saved status one time. After `wait %job`, the shell keeps the status for one `wait "$pid"`.
`wait` without operands discards the saved statuses. It keeps the status of `$!` if that job ended before this `wait` and no earlier `wait` reported it.
`fg` and `bg` in a subshell fail for a job of the parent shell.
A command substitution reports the `monitor` option of the shell in `$-`, `set -o`, and `set +o`.
A bad operand gives status 2, and `wait` continues with the next operand.

A non-interactive shell keeps the inherited action for untrapped `SIGTSTP`.
With the default action, `SIGTSTP` suspends the shell unless its process group is orphaned.
Use `SIGSTOP` to suspend a shell in an orphaned process group.

The shell reads and runs one complete command at a time. A
complete command ends at a newline that is not inside a quote, a substitution, or a
compound command. The complete commands before a syntax error run. No part of the
complete command that has the error runs, and the error then stops the script.

A command substitution or a subshell stops only itself. An interactive shell does not
exit after these errors. It stops the current command line and shows a new prompt.
For `set -u` and `${name?word}` errors, the child exits with status 1 in native mode.

A subshell of an interactive shell follows the rules for a non-interactive shell, as POSIX requires.
An error that ends a non-interactive shell ends that subshell, and the interactive shell continues.
An error that stops the line keeps its status. A leading `!` does not change it.

`exit` asks for confirmation only in an interactive top-level shell.
A native shell asks when it has a running job or a stopped job.
A second `exit` directly after the warning ends the shell.
Scripts and subshells exit immediately.

### ERR trap

The native dialect supports `trap COMMAND ERR` with Bash semantics. The ERR trap runs
after a command returns a nonzero status, in the cases where `set -e` would stop the
script. It does not run for these commands:

- the condition of `if`, `while`, or `until`
- a command in a `&&` or `||` list, except the last command
- a command after `!`

The trap sees the failed status in `$?`. Functions, command substitutions, and subshells
inherit the ERR trap only when `set -E` (`set -o errtrace`) is on.

An ERR trap that a function sets runs for the later commands of that function, and it stays set after
the function returns. The function call itself does not run a trap that did not exist before the call.
If the function sets no ERR trap, or removes its own, the trap of the caller is active again after the call.

## Variable scope

In the native dialect, `local` uses dynamic scope, as in Bash. A function can read
and change a caller's local variables. A new local declaration hides a variable of
the same name until the declaring function returns.
The initializer of a new local reads the outer variable, as in `local -a args=("${args[@]}" extra)`.

In the native and Bash dialects, `declare -gx NAME=value` sets and exports a global
scalar. Use `declare -gx NAME` to export the global without changing its value or
`declare -g +x NAME` to remove its export. Both leave local variables unchanged.
`declare -g` also ignores a local nameref with the same name, and follows a global nameref.
A declaration without `-n` or `+n` changes the target of a nameref, including its attributes, unless it creates a new local
variable. For example, after `declare -n REF=NAME`, `declare -gix REF` makes the global `NAME` an exported integer.
If local namerefs lead back to each other, as in `local -n a=b b=a`, cjsh prints a warning. `a` then selects the global variable `a`, as in Bash.
If the namerefs are global, an array assignment replaces the nameref, and a scalar assignment fails.
A new `local -n a` has no target, also if an outer `a` has a value. `declare -n a+=text` appends to the target of `a`.
`declare -g` uses only the readonly attribute of the global. `declare -gr` does not make a local variable of the same name readonly.
A prefix assignment such as `NAME=value function` is also local to the function.
`declare -g` changes the global behind it, and the function keeps the prefix value.
`export -n` or `declare +x` in the function removes only the export of the prefix value. A child process then sees the exported value from before the prefix.
When the function returns, the old variable returns with its own type, export and readonly attributes.
The prefix variable does not have the attributes of the variable that it hides, such as the integer attribute.
`local NAME` takes the place of the prefix variable. The new local gets the value of a prefix of the function or of a caller, and `unset` removes both variables.
In native and `bash` modes, a local can hide a readonly local of a caller, but not a readonly global. `local -I` also inherits the readonly attribute.
`export` and `readonly` keep the value of their own prefix. In `NAME=value command eval "export NAME"`, the variable ends with `eval`. A local that `eval` declares behind such a prefix also ends.
`declare -x` or `declare -r` outside a function keeps the variable after `eval`, as in Bash 5.3.
`A=value declare -a A=(...)` and `A=value declare 'A[1]=x'` change the variable behind the prefix. A listing such as `A=value declare -x` does not show the prefix variable.
A prefix gives a computed variable such as `SECONDS` or `EPOCHSECONDS` a plain value for the command.
In native mode, a prefix that stays after the command, such as `V=2+3 export V`, uses the attributes of `V`.
If an array is local, `NAME=value declare NAME` does not change it, and `NAME=value declare NAME=new` changes its first element. Bash replaces the array with the value.
If `A` is a local array, `A=5 B=$A true` leaves the array intact.
In the native and Bash dialects, `$A` still reads element zero after the command.
If `printf -v`, `let`, `getopts` or `wait -p` writes to a variable of its own prefix, the old variable also gets the result.
An element such as `declare -g 'NAME[1]=value'` follows the same rule. Bash 5.2 changes the visible variable instead.
A bare `local NAME` hides the global from the function, but child processes still
see the nearest exported value. An exported local with an assigned value, even
an empty string, takes precedence over the global in child processes. When the
last local scope ends, the shell sees the updated global.

`readonly` in a function marks the local variable if one with that name is visible. The mark ends with the function
that declared the variable. Without a local variable, `readonly` marks the global variable.

## Known boundaries

- Only one coprocess connection is retained by the parent shell at a time. Starting another
  coprocess closes the parent's previous coprocess descriptors.
- After a coprocess ends, the shell closes its descriptors and unsets `NAME` and `NAME_PID`. Native mode first lets the
  script read the output to its end. A child of the coprocess that keeps the output open also keeps the variables set.
  Bash mode discards the output, as Bash does. Save the process ID in another variable if the script waits for the
  coprocess later.
- Associative-array enumeration is deterministic and key-sorted in CJSH. Scripts should not depend
  on Bash or Zsh producing the same enumeration order.
- Assigning `"${map[*]}"` to a variable preserves separators for empty associative-array values.
- `PIPESTATUS` is a space-separated string in native `cjsh` mode and an indexed array in `bash` mode.
- Native `cjsh` enables `expand_aliases` in non-interactive scripts. The `bash` dialect disables it in scripts by default.
- The `shopt` registry supports a broad subset of Bash options. Unknown options fail.
- CJSH bridges `bind -x`, `complete`, and `compgen` to the cjsh editor and completion engine alongside native `cjshopt` and `cjsh-widget`.
- Native `printf -v NAME` assigns formatted text to a scalar or array element. Native `read -a NAME` assigns fields to an indexed array.
