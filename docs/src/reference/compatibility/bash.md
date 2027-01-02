<!--
  bash.md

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

# Bash compatibility

Use `cjsh --dialect bash script` (or the invocation name `bash`) for experimental support for GNU Bash 5.3 scripts.
cjsh keeps its own startup files. It ignores Bash shebangs for dialect selection and does not read `.bashrc`, `.bash_profile`, or `BASH_ENV`.
See the [compatibility overview](../language-compatibility.md) for conformance results and [Native (cjsh)](cjsh.md) for shared extensions such as arrays, `[[ … ]]`, namerefs, coprocesses, and parameter extensions.
Compare with [POSIX](posix.md) and [Zsh](zsh.md).

## Behavior differences

The `bash` dialect disables automatic and smart `cd`, `huponexit`, and `extglob` by default.
It also disables alias expansion by default in scripts. Only POSIX mode sets `POSIXLY_CORRECT`.

`PIPESTATUS` holds an indexed array in `bash` and a space-separated string in `cjsh`.
Command substitutions clear `errexit` unless you run `shopt -s inherit_errexit` in `bash`.
The `bash` dialect rejects cjsh's errexit severity options and the `&^` and `&^!` operators.

In `bash` mode, cjsh populates `BASH_VERSINFO` for version checks such as `fzf --bash`, while leaving `BASH_VERSION` and `BASH` unset so scripts can distinguish cjsh from GNU Bash when required.
The `bash` dialect enables `patsub_replacement` by default, and bridges `bind -x`, `complete`, and `compgen` to the cjsh editor and completion engine.

### Additional `shopt` options

In addition to the native `shopt` options (`autocd`, `dotglob`, `expand_aliases`, `extdebug`, `extglob`, `failglob`, `globskipdots`, `globstar`, `huponexit`, `nocaseglob`, `nocasematch`, and `nullglob`), Bash mode supports:

- `assoc_expand_once`, `cdable_vars`, `checkhash`, `checkwinsize`, `cmdhist`, `execfail`, `globasciiranges`, `histappend`, `hostcomplete`, `inherit_errexit`, `interactive_comments`, `lastpipe`, `localvar_inherit`, `localvar_unset`, `login_shell`, `patsub_replacement`, `progcomp`, `promptvars`, `shift_verbose`, `sourcepath`, `varredir_close`, and `xpg_echo`.

Use `compgen -A shopt` to list the option names accepted in the active dialect. `BASHOPTS` lists the enabled options from that set.

### Dynamic and compatibility variables

In `bash` mode, `PPID` is read-only and cjsh provides these dynamic and compatibility variables:

- `RANDOM` supplies values from 0 through 32767 until assigned. An assignment seeds the generator.
- `SECONDS`, `EPOCHSECONDS`, and `EPOCHREALTIME` track elapsed and epoch time.
- `BASHPID`, `UID`, `EUID`, `OSTYPE`, `HOSTTYPE`, `MACHTYPE`, `SHELLOPTS`, `BASHOPTS`, `HISTCMD`, `DIRSTACK`, and `BASH_VERSINFO` report runtime state.
- `FUNCNAME`, `BASH_SOURCE`, and `BASH_LINENO` track the active call stack.

### Builtin, alias, and formatting differences

- `--help` prints the cjsh help text on standard output and returns status 2. Most builtins also accept it after other options, such as `cd -P --help`.
  `:`, `[`, `echo`, `false`, `test`, and `true` do not treat `--help` as an option. `cjshopt NAME --help` returns status 0.
- For a command name with a slash, `command -v` prints the name as given.
- For `type`, the last of `-t`, `-p`, and `-P` selects the output format. `-P` still forces a `PATH` search when `-t` comes last.
- `printf %q` escapes with backslashes (native `cjsh` uses single quotes).
- `history -d` accepts a negative offset and a range, such as `-d -1` and `-d 2-4`.
- Pipeline children leave the parent shell's `hash` table and hit counts unchanged.
  With `lastpipe`, the final stage can update the table when it runs in the parent shell.
- `set -v` also writes the text that `eval` reads and the text of a trap action, as Bash does.
- `jobs` and job notices include the text of a here-document.
  An interactive shell prints `[1] 1234` for a new background job and uses the `jobs` line format for completed or stopped notices.
- `alias` rejects `/` in alias names, as Bash does. `unalias -a` ignores its operands.
- Like POSIX mode, the `bash` dialect expands aliases in each complete command before parsing, re-reads command substitution bodies when they run, and stops self-nesting through a command substitution after 128 levels (`alias: maximum nesting depth exceeded`).
- For `command`, the name of the utility must be the first word, as in Bash.
- `cd -- -/sub` names the directory `-/sub`.
- In `"${name:-$'text'}"`, Bash reads the decoded text again as shell syntax. It expands a `$` there and reports an error for an unmatched quote. cjsh keeps the decoded text as data.
- `~\/x` keeps `~/x` rather than ending the tilde prefix at the escaped slash.
- `umask -S MODE` prints the new mask, as Bash does.

## Script error rules

- In the `bash` dialect, `set -e` also ends an interactive shell after a command fails.
- An error that skips the rest of the line gives status 1.
- An arithmetic error in an array subscript, or in a value for an integer variable, skips the rest of the line.
  Such an error does not run the `ERR` trap. After an arithmetic error, the script continues even with `set -e`.
- An error in `((expression))`, `let`, or `[[ ... ]]` only gives that command status 1.
- A command runs without a prefix assignment to a readonly variable.
- A bad operand to `wait` gives status 1, and `wait` continues with the next operand.
- A second `wait "$pid"` returns the saved status again. See [native `wait`](cjsh.md) for the limit and for `wait` without operands.
- Bash command substitutions can read a copy of a completed job's status.
- In an interactive top-level `bash` shell, `exit` asks for confirmation when it has a running job or a stopped job.

## Variable scope

In the native and Bash dialects, `declare -gx NAME=value` sets and exports a global scalar.
Use `declare -gx NAME` to export the global without changing its value or `declare -g +x NAME` to remove its export. Both leave local variables unchanged.

- In Bash mode, `local -` restores the `set` options when the function returns. It leaves changes to `shopt` options intact.
- `shopt -s localvar_inherit` makes new locals inherit outer values and attributes.
- For a name reference, `local -I` and `localvar_inherit` copy the target name as text. The new local has no reference attribute.
- With `shopt -s localvar_unset`, an outer local that a nested function unsets continues to hide the global variable.
- `readonly` in a function marks the visible local variable if one exists, or the global variable otherwise.
- `export NAME=value` for a readonly variable fails, but it still exports the variable with its old value.
- If `NAME` is a name reference without a target, `declare NAME=value` fails for an invalid target and removes a global `NAME`.

Native and `bash` modes keep a written value in some cases where GNU Bash 5.3 loses it. These differences are intended.

- If `REF` is a name reference to `NAME`, `REF=2 command export REF=3` exports `NAME` with the value `3`. Bash does not change `NAME`.
- If `NAME` is a global array, `declare -g NAME=7` in `NAME=5 function` changes the array. `declare -gi NAME=3+4` and `declare -g NAME+=7` do the same. Bash changes the prefix variable, which ends with the function.
- If `NAME` is a local array, `NAME=1 local NAME=3` changes only the element `0`. `NAME=1 declare NAME` does not change the array. `local -r`, `declare -x` and local associative arrays follow the same rule. Bash replaces the array with the value.
- If `NAME` is a global associative array, `NAME=1 declare 'NAME[key]=3'` outside a function adds the key and keeps the others. Bash loses the old keys.
- If `NAME` already has a value, `NAME=1 declare -ax NAME=3` and `NAME=1 declare -ar NAME=3` outside a function store `3`. Bash stores the value of the prefix.
- If `NAME` already has a value, `NAME=1 declare -ai NAME=1+1` outside a function stores `2` and sets the integer attribute. Bash stores the text `1+1`.
- If `REF` is a name reference to `NAME`, `REF=2 declare -a REF=3` stores `3` in `NAME`. Bash does not change `NAME`.
- If `REF` is a global name reference without a target, `REF=1 declare 'REF[2]=3'` and `REF=1 declare -a REF=3` outside a function make `REF` an array with the value `3`. `declare -g 'REF[2]=3'` and `declare -ga REF=3` in `REF=1 function` do the same. Bash loses the value.
- `declare -r 'NAME[2]=3'` stores `3` in the element and makes the array readonly. Bash makes the array readonly first and loses the value.
- In `map=([key]=a [key]+=b)` for an associative array, `+=` adds to the value from the same list. The result is `ab`. Bash does not read the value from the same list.
  If the list has no earlier value for the key, `+=` adds to the value that `map` had before, as in Bash.
  A second `+=` for the same key adds to the result of the first, as in `map=([key]+=a [key]+=b)`. Bash loses the first addition.

After two processes end, `wait -n PID1 PID2` reports each process before it repeats a status. Bash can repeat a status before it reports the other process.

## Bash prompt and directory tools

You can load Bash prompt and directory tools with [scoped and sticky dialects](../language-compatibility.md#scoped-and-sticky-dialects) or in a Bash session.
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

## Known boundaries

- `BASH_VERSION` and `BASH` remain unset intentionally. `BASH_VERSINFO` is populated for version checks.
- Subscripts supplied from a value (`read`, `printf -v`, `unset`, `test -v`, `${!name}`, namerefs) can use parameters and arithmetic, but for safety cannot run commands.
- `shopt` reports unknown option names and returns 1. Like Bash, `shopt -so` and `shopt -uo` report unknown names but return 0.
- For shared extensions and runtime behavior inherited from native mode, see [Native (cjsh)](cjsh.md).
