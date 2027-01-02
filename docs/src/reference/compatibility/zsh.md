<!--
  zsh.md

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

# Zsh compatibility

Use `cjsh --dialect zsh` (or the invocation name `zsh`) for the subset of Zsh 5.9 that this reference describes.
cjsh runs scripts and interactive commands with its own interpreter.
It uses its own startup files and does not read `.zshrc` automatically.
Only live comparisons require a separate Zsh installation.

By default, `ZSH_VERSION` reports `5.9` for compatibility.
That value does not guarantee support for every Zsh option, module, or plugin.
`zmodload` selects features that cjsh implements internally. It cannot load external module libraries.
See the [compatibility overview](../language-compatibility.md) for dialect selection and scoped blocks.
Compare with [Native (cjsh)](cjsh.md), [POSIX](posix.md), and [Bash](bash.md).

## Tested plugins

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

## Aliases

In Zsh mode, the shell checks the original spelling of a word before it expands parameters.
A quoted word can match an alias whose name includes the same quotes.
Use `setopt POSIX_ALIASES` to limit expansion to plain words and exclude reserved words.

Zsh mode supports these alias forms:

- `alias -g G='| grep'` defines a global alias. The shell can expand `G` after a command name. Global aliases can also replace operators.
- `alias -s txt=less` lets you use `notes.txt` as a command. The shell inserts `less` before the file name.
- `alias -r` lists regular aliases. `alias -L` prints reusable definitions. Use `+g` or `+s` to list only names.
- `alias -m 'prefix*'` lists matching names. The shell checks each pattern in order. Use `unalias -m 'prefix*'` to remove matches.
- `unalias -a` clears regular and global aliases. Use `unalias -as` to clear suffix aliases.
- Zsh rejects `name () { ... }` if an alias supplies the name. Use `setopt ALIAS_FUNC_DEF` to permit this form.
  The `function` keyword prevents regular aliases from replacing the names. Global aliases still apply.

## Scripts and interactive commands

A script can assign to `PIPESTATUS`. Use `pipestatus` to read pipeline results.
`SHELLOPTS` and `BASHOPTS` are ordinary variables in Zsh mode.
In Zsh mode, `eval` skips one leading `--` and evaluates other operands that start with `-`, including aliases and `--help`.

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
  The editor preserves keys that you type while a widget or file descriptor handler runs.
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
Zsh mode can also read a copy of a completed job's status inside a subshell or command substitution.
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
- `SHORT_LOOPS` enables short bodies for loops and conditions such as `if [[ -n $x ]] print "$x"`
  or `for ((i = 0; i < 3; i++)) print $i`.
  `SHORT_REPEAT` permits a short `repeat` body when `SHORT_LOOPS` is off.
- Use `case $x { a) print 1 ;; b) print 2 ;; }` to write a case without `in` and `esac`.
- In `case`, end a clause with `;|` to test the patterns of the next clauses after the clause runs.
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
  An error inside `eval` or a sourced file ends there, so the next command of the first group runs and `TRY_BLOCK_ERROR` stays zero.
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
  The replacement in `${name//pattern/text}` can read these parameters. Zsh mode expands it again for each match.
- Zsh mode expands the pattern before the replacement. The first unescaped slash ends the pattern, even in a nested expansion.
  Use `\/` for a slash in the pattern. For example, `${text/${pattern:-a\/b}/new}` replaces `a/b` when `pattern` is empty or unset.
- Zsh mode reads the replacement in `"${name/pattern/text}"` and the default in `"${name:-text}"` as double-quoted text.
  A single quote, `$'...'`, and a tilde there are ordinary characters.
- In a double-quoted expansion, a double quote inside single quotes still opens or closes quotes, as in Zsh.
  Use `"${text//\"/new}"` to replace double quotes. Zsh mode rejects `"${text//'"'/new}"`.
- The output of a command substitution is plain text in a pattern. Use `setopt GLOB_SUBST` or `${~$(command)}` to read it as a pattern.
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

## Options and emulation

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
An `EXIT` trap that a function sets runs when the function returns or executes `exit`. The trap of the caller runs later.

Define a function named `TRAP` and a condition to handle that condition, such as `TRAPUSR1`, `TRAPEXIT`, `TRAPZERR`, or `TRAPDEBUG`.

- The function gets the signal number in `$1`. The number is 0 for `EXIT`, 32 for `ZERR`, and 33 for `DEBUG`.
- `return` with a nonzero status stops the current evaluation with that status. Otherwise the shell continues and keeps its previous status.
- An empty function ignores the signal.
- A condition has one trap. `trap` replaces a trap function, and a trap function replaces a `trap` action.
- `unfunction TRAPUSR1` removes the trap. `trap - USR1` removes the function.
- A subshell keeps the trap functions for signals. It resets the actions that `trap` set.
- `TRAPEXIT`, `TRAPZERR`, and `TRAPDEBUG` do not run inside another trap.

Other dialects treat these names as ordinary functions.

Options for scripts include `ALIASES`, `ALL_EXPORT`, `AUTO_CD`, `ERR_EXIT`, `FUNCTION_ARGZERO`, `KSH_ARRAYS`, `KSH_ZERO_SUBSCRIPT`, `PIPE_FAIL`, `SH_WORD_SPLIT`, `UNSET`, `VERBOSE`, and `XTRACE`.
For filename generation, use `BAD_PATTERN`, `CASE_GLOB`, `EXTENDED_GLOB`, `GLOB`, `GLOB_DOTS`, `GLOB_SUBST`, `KSH_GLOB`, `NOMATCH`, or `NULL_GLOB`.

## Known boundaries

- Zsh mode provides built-in modules. It does not load external module libraries.
- Passing an array directly between a 0-based (`cjsh` or `bash`) function and a 1-based (`zsh`) function shifts element indexes by one.
- `ZSH_VERSION` defaults to `5.9` for compatibility and does not guarantee support for every Zsh option, module, or plugin.
