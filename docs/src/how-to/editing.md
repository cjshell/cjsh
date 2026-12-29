<!--
  editing.md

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

# Editing

cjsh embeds [Isocline](https://github.com/cjshell/isocline) for multiline input, syntax highlighting,
completions, hints, menus, and key bindings. You do not need to install it separately.
See [Using cjsh](using-cjsh.md) for completions and history.

## Multiline editing

cjsh enters multiline mode automatically when a line is obviously unfinished:

- a trailing backslash;
- an unclosed quote or backtick;
- an incomplete `if`, `while`, `for`, `case`, or similar block;
- a heredoc (`<<` or `<<-`);
- an unclosed `(`, `[`, or `{`.

Continuation lines are indented automatically and use `PS2` (default `[ic-hint]> [/ic-hint]`).

Useful controls:

```bash
cjshopt multiline on|off|status                 # multiline input (default on)
cjshopt multiline-indent on|off|status          # automatic indentation (default on)
cjshopt multiline-start-lines <count|status>    # prompt rows preallocated before typing
cjshopt multiline-max-lines <count|status>      # visible input rows (default 15)
cjshopt multiline-bottom-lines <count|status>   # scroll margin (default 3)
cjshopt multiline-expand-on-submit on|off|status
cjshopt scrollbars on|off|status
```

When input is taller than the viewport, the visible rows scroll with the cursor and a scrollbar
appears beside the text. Pressing `Enter` shows the full command before running it;
`multiline-expand-on-submit off` keeps the clipped view instead. `Ctrl+J` inside any menu toggles
between its configured height and all available terminal space.

## Line numbers

Line numbers appear in multiline input and can be absolute or relative:

```bash
cjshopt line-numbers absolute|relative|off|status   # default absolute
cjshopt current-line-number-highlight on|off|status
cjshopt line-numbers-continuation on|off|status
cjshopt line-numbers-replace-prompt on|off|status
```

A custom continuation prompt normally suppresses line numbers. Turn them back on with
`line-numbers-continuation on`. `line-numbers-replace-prompt on` puts the number gutter on the final
prompt row instead of above it, which is handy when your prompt renders a banner.

## Whitespace, wrapping, and braces

By default, cjsh wraps input at the last available column. Use `cjshopt word-wrap on` to keep words together as you type or resize the terminal.
Add that command to `~/.cjshrc` to keep the setting for future sessions.
If a word is too wide for the next row, cjsh splits it across rows.
Wrapping changes only the display. Your command keeps its original spaces and newlines.

```bash
cjshopt visible-whitespace on|off|status              # show spaces as middle dots (default off)
cjshopt word-wrap on|off|status                       # keep words together (default off)
cjshopt line-wrap-marker '↪'                          # custom wrap glyph
cjshopt line-wrap-marker ''                           # hide the wrap glyph
cjshopt style_def ic-whitespace-char "<style>"        # style the whitespace marker
```

Matching parentheses, brackets, and braces are highlighted while you edit. Typing an opening
delimiter inserts the closing one automatically (`()`, `[]`, `{}`, `""`, `''`). Press `Enter`
between `()`, `[]`, or `{}` to start an indented line with the closing delimiter on the line after
it. Inside that block, `Enter` adds a line until the whole command is complete, and then runs it.
These behaviors come from the editor defaults and do not have `cjshopt` toggles.

## Syntax highlighting

Highlighting runs as you type and distinguishes commands, keywords, strings, variables, operators,
comments, paths, heredoc delimiters, and syntax errors.
Bracket highlighting treats brackets inside single quotes and `$'…'` strings as literal text.
History references such as `!?status?` use the `history-expansion` style in command arguments.
An argument that names an existing file or directory uses the `file-argument` or `path-exists` style.
A missing path uses the `path-not-exists` style only where the command needs an existing path:

- the argument of `cd`, `pushd`, `source`, and `.`
- the target of a `<` redirection

Other words that contain `/`, such as branch names, URLs, and output files, keep the default style.

```bash
cjsh --no-syntax-highlighting          # disable at startup
cjshopt style_def <token> <style>      # change a style
```

Styles are shared between the highlighter and prompt markup, so redefining one changes both. The
available token names include:

```text
keyword  builtin  system  unknown-command
string  comment  variable  number  operator
file-argument  option  glob-pattern  path-exists  path-not-exists
assignment-value  command-substitution  arithmetic  heredoc-delimiter
function-definition  history-expansion
agent-prefix  agent-request  agent-name  agent-heading  agent-strong
agent-emphasis  agent-code  agent-link  agent-quote  agent-marker
agent-dim  agent-success  agent-failure  agent-command
ic-prompt  ic-hint  ic-error  ic-info  ic-emphasis
ic-source  ic-diminish  ic-bracematch  ic-whitespace-char
ic-linenumbers  ic-linenumber-current
```

Example:

```bash
cjshopt style_def heredoc-delimiter "bold color=#8BE9FD"
cjshopt style_def unknown-command "bold color=#ff5f5f"
```

## The completion menu

`Tab` is the main entry point. With one match it completes immediately. With several matches it
opens a menu, selects the first entry, and lets you cycle from there.

The menu always opens as a single column. Use `PgUp`/`PgDn` or `Shift+Up`/`Shift+Down` to page.
Menus shrink to fit the terminal and default to 15 content rows; adjust each menu independently:

```bash
cjshopt completion-menu-max-lines <count|status>
cjshopt history-menu-max-lines <count|status>
cjshopt command-palette-max-lines <count|status>
cjshopt custom-menu-max-lines <count|status>
cjshopt menu-highlighting none|single|all|reverse|status
cjshopt menu-controls on|off|status
```

Menus show key controls by default. Press `F1` to show or hide them for the current session.
Use `cjshopt keybind set show-help <key>` to change the key for both menus and editor help.
Add `cjshopt menu-controls off` to `~/.cjshrc` to hide the controls when the shell starts.

### Passive suggestions

`cjshopt completion-auto-menu on` shows an unselected list while you type. The list does not extend
your input. `Tab` refreshes lookups and fetches missing documentation. Pressing `Down` at the end of
the buffer, scrolling, or clicking activates the menu. `Space` or moving to the next argument hides
it, and `Esc` dismisses it until you press `Tab` again.

### Completion behaviour

```bash
cjshopt completion-preview off|lines|status    # limit preview rows (default off)
cjshopt auto-tab on|off|status                  # insert unique matches automatically (default off)
cjshopt completion-case on|off|status           # case-sensitive matching (default off)
cjshopt completion-spell on|off|status          # spell correction (default on)
cjshopt completion-spell-enter on|off|status    # autocorrect on Enter when unique (default off)
cjshopt completion-click-accept on|off|status   # clicks accept entries (default off)
cjshopt set-completion-max <number|default|status>
```

Completion data comes from builtins, `PATH`, your history, and man pages. The first time you ask for
an external command's options, cjsh scrapes its manual page and caches the result under
`~/.cache/cjsh/generated_completions/`. Command summaries include wrapped lines from the manual page's `NAME` section.
When a command's spec gives the type of the value under the cursor, the type controls the file
candidates. A file slot shows files. A directory slot shows only directories. A branch, choice,
command, or process slot shows no files, even when the word contains `/`. A slot from a man page
can have the wrong type. When such a slot has no candidates, cjsh shows files.

Use these commands to prepare the cache.

```bash
generate-completions                 # fill missing or outdated caches for PATH
generate-completions --force git     # regenerate one entry
generate-completions --subcommands -j 8
cjshopt completion-learning off      # stop on-demand scraping
```

Use `--no-completion-learning` at startup to disable learning from the first prompt. If a cache file
is wrong, delete it to force a rescrape on the next `Tab`. When an update changes the cache format,
cjsh reads older cache files as missing. It rescrapes each command on its next `Tab` and replaces
the file. Run `generate-completions` to rebuild all outdated caches at once.

## Hints, help, and the status line

```bash
cjshopt hint on|off|status                       # inline ghost-text hints (default on)
cjshopt hint-delay <milliseconds|status>         # default 0
cjshopt inline-help on|off|status                # alias for menu-controls
cjshopt status-line on|off|status                # the whole status row (default on)
cjshopt status-line-under-menu on|off|status     # show status below menus (default off)
cjshopt status-reporting on|off|status           # validation and error text
cjshopt status-hints off|normal|transient|persistent|status
cjshopt status-line-callback <function|off|status>
```

Use `cjshopt status-line-under-menu on` to show the status below menus, including automatic completions.
The editor hides the prompt shortcuts for completion, history search, and help while a menu is open.
The editor shows fewer menu entries when it needs space for the status.

`status-line-callback` lets a shell function write the status row. The function receives the buffer
as `$1` and in `CJSH_STATUS_INPUT`, and sets `CJSH_STATUS_OUTPUT` to the text to display.

Press `F1` at the prompt to see the full cheat sheet.

## Mouse support

Mouse handling has four modes:

```bash
cjshopt mouse-clicking all-off|off|simple|smart|status
cjshopt mouse-clicking-status-line on|off|status
```

- `off` (default) leaves prompt editing to the terminal but lets menus capture clicks and wheel
  events.
- `all-off` prevents capture everywhere.
- `simple` and `smart` add click-to-position editing. `smart` also releases capture when you drag, so
  the terminal can select text.

`F2` toggles mouse clicking for the current prompt only. Completion, history, and palette menus
capture the mouse in every mode except `all-off`.
Menus ignore wheel events that would move the selection past either end of the list.

## Key bindings

Three profiles ship:

- `emacs` — the default Emacs-inspired bindings.
- `vim` — inherits `emacs` and adds `Alt+H/J/K/L/W` navigation. It is not a modal Vi mode.
- `vi` — opt-in modal Vi editing with insert and normal modes.

```bash
cjshopt keybind profile list
cjshopt keybind profile set emacs|vim|vi
cjshopt keybind list
```

### Modal Vi editing

Enable modal Vi editing with `cjshopt keybind profile set vi`.
Add the same command to `~/.cjshrc` to keep it across sessions.
Each prompt starts in insert mode and shows `[INSERT]` on the status line.
Press `Esc` in insert mode to enter normal mode and show `[NORMAL]` on the status line.
Bracketed paste in normal mode switches to insert mode and inserts literal text.

Supported normal-mode bindings:

| Group | Bindings |
| --- | --- |
| Enter insert mode | `i`, `I`, `a`, `A`, `o`, `O` |
| Motions | `h`, `l`, `0`, `^`, `$`, `w`, `W`, `b`, `B`, `e`, `E`, `f`, `F`, `t`, `T`, `;`, `,`, `%`, `gg`, `G`, arrow keys, `Home`, `End` |
| Counts | Numeric prefixes before motions, operators, paste, and undo (such as `3h`, `2dw`, `2x`, `3p`, `2u`) |
| Delete and change | `x`, `X`, `s`, `S`, `r<ch>`, `~`, `d<motion>`, `D`, `dd`, `c<motion>`, `C`, `cc` |
| Yank and paste | `y<motion>`, `Y`, `yy`, `p`, `P` (single internal yank buffer) |
| Undo and redo | `u`, `Ctrl+Y` |
| History and completion | `k`, `j`, `Up`, `Down`, `Ctrl+P`, `Ctrl+N`, `Ctrl+R`, `/`, `?`, `Tab` |
| Prompt control | `Enter`, `Ctrl+C`, `Ctrl+D`, `Ctrl+L`, `Ctrl+O` |

This profile implements a focused Vi subset and does not aim for full Vim compatibility.
The following Vim operations are not supported:

- Visual selection modes (`v`, `V`, `Ctrl+V`)
- Text objects (such as `iw`, `aw`, `i"`, `a(`)
- Dot repeat (`.`), macros (`q`, `@`), marks (`m`, `'`), and named registers (`"a`)
- Ex commands (`:w`, `:q`, `:s/...`)
- Custom normal-mode keymaps

Customize individual actions:

```bash
cjshopt keybind set cursor-left ctrl-h|left   # replace bindings
cjshopt keybind add delete-word-end alt-d     # add without removing
cjshopt keybind clear ctrl-h ctrl-b           # remove specific keys
cjshopt keybind clear-action delete-word-end  # remove all keys for an action
cjshopt keybind reset                         # restore defaults
```

Key specs are `ctrl-<key>`, `alt-<key>`, `shift-<key>`, `f<N>`, or a plain key name such as `tab`
or `enter`. Changes apply immediately; put the same commands in `~/.cjshrc` to persist them.

### Command-driven bindings

Bind a key to a shell command, or add a palette-only command:

```bash
cjshopt keybind ext list
cjshopt keybind ext set ctrl-g --title 'Accept line' 'cjsh-widget accept'
cjshopt keybind ext set palette:uuid --title 'Generate UUID' 'uuidgen'
cjshopt keybind ext clear ctrl-g
cjshopt keybind ext reset
```

`cjsh-widget` is the bridge to the editor. It can read or replace the buffer, move the cursor,
insert text, run an editor action, or accept the current line:

```bash
cjsh-widget get-buffer
cjsh-widget set-buffer 'git status'
cjsh-widget insert ' --short'
cjsh-widget action cursor-up
cjsh-widget accept
```

## Agent-assisted command writing

For a single request, cjsh sends the current buffer to an executor through standard input.
The executor returns JSON. cjsh shows suggestions in a menu or prints a text answer.
Your executor supplies the provider and manages its credentials.

```bash
cjshopt agent-mode set \
  --trigger-prefix 'ask:' \
  --system-prompt 'Prefer portable commands and flag destructive behavior.' \
  --command '/path/to/agent-executor'
```

Replace `/path/to/agent-executor` with a command that reads standard input and writes the JSON response.

Type a request with the configured prefix. cjsh adds a space after the prefix.

```text
ask: find the largest files under this directory
```

1. Press `Enter` to send the request.
2. Select a suggestion with `Up` or `Down`.
3. Press `Tab` or `Enter` to insert the suggestion for review. `Esc` keeps the original buffer.
4. Press `Enter` again to run the command.

You can also press `Alt+A` or choose **Ask agent** from the command palette.
Use these commands to inspect or change the configuration.

```bash
cjshopt agent-mode status
cjshopt agent-mode on|off
cjshopt agent-mode key <key|default|off|status>
cjshopt agent-mode clear --all
cjshopt agent-mode reset
```

Start cjsh with `--no-agent` to disable both modes during startup. Use `cjshopt agent-mode on` to enable them explicitly.
An executor must read the protocol, instructions and request from standard input.

## Persistent agent sessions

You can keep one conversation open while you work at the prompt.
cjsh has no preset servers, prefixes or keys for persistent sessions.
Install and authenticate the CLI you want to use. Choose a display name and supply all five settings.

| Setting | Purpose |
| --- | --- |
| `--protocol` | Use `codex` for Codex App Server or `acp` for Agent Client Protocol v1. |
| `--command` | Specify the server executable and its arguments. cjsh does not interpret shell operators in this string. |
| `--trigger-prefix` | Select the session when you type this prefix before a message. |
| `--key` | Send the current buffer. |
| `--review-key` | Review a request or recover a rejected message. |

cjsh uses the name to label requests and notices. The name selects no program, protocol or settings.
Use up to 64 bytes for the name. Avoid square brackets and an initial `-`. The word `off` removes the configuration.
Use one of these examples in your shell or adapt it for `~/.cjshrc`.

This Codex example enables steering and uses the label `[work]` for notices.

```bash
cjshopt agent-mode session work --protocol codex --command 'codex app-server' \
  --trigger-prefix '@@' --key alt-g --review-key alt-v --steer
```

For OpenCode, omit `--steer`. cjsh then keeps a second message in the editor until the current turn ends.

```bash
cjshopt agent-mode session build --protocol acp --command 'opencode acp' \
  --trigger-prefix 'build:' --key alt-g --review-key alt-v
```

For Antigravity, this example enables steering over ACP.

```bash
cjshopt agent-mode session pair --protocol acp --command 'agy acp' \
  --trigger-prefix 'talk:' --key alt-g --review-key alt-v --steer
```

You can configure all three. See [Use several sessions](#use-several-sessions).

The first message starts the server in the current directory. Startup and noninteractive commands do not start it.
With the Codex example, type `@@` before a message or press `Alt+G` to send the current buffer.
When you type the prefix, cjsh adds a space after it. If you also type the space, cjsh keeps one.
The following requests use one conversation.

```text
@@ identify the test for alias expansion
git status --short
@@ explain the first assertion in that test
```

cjsh sends the message as text. The intervening shell command and its output stay in the terminal.
Replies appear above the editor. Only the first line of each reply shows the local time.
The remaining lines align with the reply text. When a tool finishes, cjsh prints one short summary.
When a turn ends, cjsh prints the model, the usage figures and the duration of the turn.

```text
10:42:08  I found the alias test.
          I will check the assertion.
  • Read test_alias.sh
10:42:10  The assertion checks the expanded command.
          Model small · Effort low · Tokens 12345 · 14s
```

cjsh omits raw tool output and completed patches from the transcript.
A failed command shows its exit code when the server supplies one.
Review requests still show the action and scope.
During a foreground command, cjsh reads the server pipes and waits to display replies.
cjsh reports excess output that it omits.

!!! warning "History and tool access"
    Shell history includes submitted prompts from both modes, with their prefixes. Avoid secrets in prompts.
    The server inherits the environment and can read or change files under its own policy.
    It can run a tool without asking cjsh for approval. Check the server policy before you send a prompt.
    Avoid editing the same files as the agent.

### Use commands, skills and files

The server reads the same user and project configuration as its CLI.
Your rules, skills, MCP servers, permission policy and login apply to the messages that you send from cjsh.

Type these forms after the prefix. Press `Tab` to see the available names with their descriptions.

| Text | Effect |
| --- | --- |
| `/name` | Run a command or a skill of the server, or one of the commands below. |
| `$name` | Mention a Codex skill in a message. |
| `@path` | Complete the path of a file in a message. |

```text
@@ /model small
@@ /status
@@ $release Prepare the notes for @CHANGELOG.md
```

If no server runs, `Tab` after `/` starts it in the current directory and waits for its commands.
`Tab` starts no conversation with Codex. An ACP server supplies its commands only after cjsh opens a conversation.
A path such as `/usr/bin` at the start of a message stays text.

cjsh supplies these commands for every server. They replace server commands with the same name.

| Command | Effect |
| --- | --- |
| `/new`, `/clear` | Start a new conversation in the current directory. Keep the model and the other settings that you selected. |
| `/resume` | [Choose a saved session](#resume-a-saved-session) of this directory. |
| `/status` | Show the directory, the settings, the usage and the conversation ID. |
| `/quit`, `/exit` | Leave the session and keep the shell. The status line of the session clears. |

These commands change a setting. Without a value, each command opens a menu if the server supplies the choices.

| Command | Server | Effect |
| --- | --- | --- |
| `/model` | All | Select a model. |
| `/effort` | Codex, and ACP servers that offer it | Select the reasoning effort. |
| `/mode` and other names | ACP servers that offer them | Select a mode, such as `plan`, or another setting of the server. |

Codex applies a new setting with your next message. ACP servers apply it immediately.
To change the approval policy or the sandbox of Codex, edit its `config.toml` file.

All other commands come from the server. An ACP server lists its own commands.
Codex App Server lists its skills and models, but not the commands of the Codex CLI, such as `/compact` and `/review`.
Use the Codex CLI for those commands.

### Read formatted replies

If the terminal has colors, cjsh formats the Markdown in each reply:

- Headings, emphasis, inline code and links have styles.
- Lists and quotes keep their indentation when a line wraps.
- Tables have aligned columns that fit the terminal.
- Code blocks have syntax colors for the language that the reply names. A `diff` block shows added and removed lines in different colors.

A file change that awaits review also shows its diff in color.
cjsh prints each line when it is complete. A table appears when its last row arrives.

Use `cjshopt style_def` to change the [`agent-*` styles](configuring.md#named-styles).
Start cjsh with `--no-syntax-highlighting` to remove the syntax colors from code blocks.
Without colors, such as with `--no-colors`, cjsh prints the Markdown source.

### Read the status line

During a turn, the moving highlight shows the current activity and elapsed time.
For example, you can see a command, a plan step, a request for review or a partial reply.
The next line shows the model, reasoning effort and usage figures that the server supplies.

```text
Running [2s]: git status  Ctrl+C to interrupt
Model small · Effort low · Tokens 12345 · Quota 5h 75% left, 7d 92% left
```

- `Effort` shows the current reasoning level. If the server omits the level, cjsh omits this field.
- Codex can report the token total for the thread and the percentage of quota left for each window.
- ACP servers can report context use, context capacity and cost.
- cjsh omits unavailable figures.

When the turn ends, cjsh prints its figures and its duration below the reply.
The activity line clears. The other line stays until you leave the session, so you can see that the conversation is open.

```text
Model small · Effort low · Tokens 12345  @@ /quit to leave
```

- To continue the conversation, type the prefix and a message.
- To leave the session, use `/quit` or `/exit` after the prefix, or run `cjshopt agent-mode stop`. The server stops and keeps the conversation. Use `/resume` to continue it later.
- If several sessions are open, each one has a line with its name.

On narrow terminals, cjsh shortens the labels and marks clipped text with `...`.
Run `cjshopt agent-mode status` to see all available figures.
Use `--no-color` to keep the timer without the moving highlight.
Use `cjshopt status-line off` to hide both lines.

### Control a conversation

| Action | Effect |
| --- | --- |
| `cjshopt agent-mode status` | Show the name, program, protocol, steering setting and controls. An active session also shows its directory, state, ID, pending requests, model, reasoning effort and available usage figures. |
| `Ctrl+C` on an empty prompt | Interrupt the turn of the session that you used last. The conversation stays open. |
| `cjshopt agent-mode interrupt [NAME]` | Interrupt the turn from a command. Without a name, interrupt each active turn. |
| `cjshopt agent-mode stop [NAME]` | End the session. The next message starts a new conversation in the current directory. |
| `cjshopt agent-mode resume [NAME]` | Choose a saved session. See [Resume a saved session](#resume-a-saved-session). |
| `cjshopt agent-mode session NAME off` | End the session and remove its settings. Keep the other sessions. |
| `cjshopt agent-mode session off` | End all sessions and remove their settings. Keep the one-shot executors. |
| `cjshopt agent-mode off` | Stop the servers and disable both modes. `on` restores their settings. |
| `cjshopt agent-mode reset` | Stop the servers and clear both configurations. Restore the default one-shot key. |

If the prompt contains text, `Ctrl+C` clears that text and the turn continues.
During a foreground command, `Ctrl+C` interrupts that command and not the agent.
After an interrupt, cjsh waits until the server confirms it. If the server does not reply, use `stop`.
If you interrupt a session before the server accepts your first message, cjsh keeps the message.
Press your review key at an empty prompt to recover it.

By default, `exit` and `Ctrl+D` warn you if an agent is still working or waiting for review.
Repeat `exit` immediately to confirm. Use `exit --force` or `exit -f` to skip the warning.
An idle conversation does not trigger this warning. `cjshopt exit-confirmation never` disables it.

The session keeps its original directory after `cd`. cjsh shows that directory when it differs.
Use `/new` to start a conversation in the current directory.
Stop the session before you change its `cjshopt` settings.

### Resume a saved session

The server keeps the conversations. cjsh can list and load those of the current directory.

1. Change to the original directory of the conversation.
2. Run `cjshopt agent-mode resume`. Add the session name if you configured more than one.
3. Select a conversation with `Up` or `Down`. The newest is first.
4. Press `Enter` to load it. `Esc` closes the menu and changes nothing.

```bash
cjshopt agent-mode resume work
```

cjsh prints your last message and the last reply. The next message continues the conversation.
If you type while cjsh waits for the list, the menu does not open. Press your review key to open it.
Finish or interrupt the current turn before you resume another conversation.

The menu shows up to 200 conversations. To load any other conversation, supply its ID.
`cjshopt agent-mode status` shows the ID of the current conversation.

```bash
cjshopt agent-mode resume work --id THREAD_ID
```

You can also add `--resume THREAD_ID` to the `session` command. cjsh then loads the conversation with your first message.
It uses that ID once.

cjsh checks the saved directory before it sends a message.
If the session disconnects, check any file changes before you retry. cjsh never resends a request automatically.

### Use several sessions

Give each session its own name and prefix. The sessions can share the send key and the review key.

```bash
cjshopt agent-mode session work --protocol codex --command 'codex app-server' \
  --trigger-prefix '@@' --key alt-g --review-key alt-v --steer
cjshopt agent-mode session build --protocol acp --command 'opencode acp' \
  --trigger-prefix 'build:' --key alt-g --review-key alt-v
```

- A prefix selects its session.
- The send key uses the session that you used last if the text has no prefix. Before the first message, it uses the first session that you configured.
- The review key opens the oldest request of all sessions that use the key.
- `Ctrl+C` interrupts one turn. The status line shows which one.

While more than one server runs, a line such as `[build]` shows which session wrote the text below it.
The status line shows the name before each activity.

### Choose controls, steering and a model

Use a different prefix for each executor and session. The longest matching prefix wins.
The send key, the review key and the one-shot key must differ from each other.
Add `--steer` only if the server accepts messages during an active turn.
Without this option, cjsh keeps the second message in the editor. It never sends a draft automatically.

Add `--model MODEL_ID` to require a specific model. Check the requested model and resume ID with `cjshopt agent-mode status` before the first message.
If the server cannot select the model, cjsh withholds the prompt.
Without that option the server chooses its default, which can differ from its interactive CLI.

Both keys and typed prefixes create recallable history entries. A one-shot executor without an explicit prefix uses `@ ` for recall.
cjsh adds another `@` if a prefix already uses that name. Normal history filters and duplicate rules apply.
Use `Up` or `Ctrl+R` to recall a prompt with the same configuration.
If the server rejects a message, press your review key at an empty prompt to recover it.

### Review a request

1. Read the request ID, action and scope above the prompt.
2. Press your review key to inspect the oldest pending request. The Codex example uses `Alt+V`.
3. Choose a response. The default leaves the request pending.
4. To confirm a grant, press the review key again as your next key.

Ordinary typing and pasted text cannot approve requests. A command or patch grant applies once.
A Codex permission grant applies to the current turn. cjsh offers no permanent grant.
cjsh displays single-choice questions separately and declines unsupported forms, including secret input.

### Server differences

| Server | During an active turn | Recovery and controls |
| --- | --- | --- |
| [Codex App Server](https://learn.chatgpt.com/docs/app-server) 0.180.0 | Enable `--steer` to send a message to the current turn. | List and resume saved threads. Review commands, patches and permissions separately. |
| [OpenCode ACP](https://opencode.ai/docs/cli/acp/) 2.5.1 | Keep the draft until the turn ends. | List and resume saved sessions. In testing, a denied tool ended the turn as cancelled. |
| [Antigravity ACP](https://antigravity.google/docs/ide/extensions/acp/) 1.6.4 | Enable `--steer` to send a message to the current turn. | List and resume saved CLI sessions. The test server ran workspace commands without an approval request. |
| Other [ACP servers](https://agentclientprotocol.com/protocol/v1/prompt-turn) | Check the server before you enable `--steer`. | Require ACP v1 over standard input and output. Resume requires a directory listing and load or resume support. |

cjsh summarizes tools and file changes from the events that the server supplies. The native CLI retains its full-screen panels.
Use the native CLI for these features:

- Image attachments
- The plan mode of Codex, which its stable protocol does not offer
- Questions that need free text or more than one answer, and forms of MCP servers
- The slash commands of the Codex CLI that this page does not list

cjsh offers no ACP client file or terminal services.

## Open the buffer in a browser

Choose **Open buffer in browser** from the command palette to search the web for the current buffer.
Bind it to a key if you use it often:

```bash
cjshopt keybind ext set alt+o 'cjsh-widget open-browser'
```

Set `BROWSER` if you want a specific launcher. If the launcher fails, your buffer is preserved.

## Heredocs

Heredoc input is a normal part of the editor. While you type one you keep syntax highlighting,
multiline editing, history, and your key bindings:

```bash
cat <<EOF
hello
EOF
```

The opening marker and its matching closing line use the `heredoc-delimiter` style; the body uses
the `string` style.

## When input is not a terminal

When stdin is not a TTY — scripts, `cjsh -c`, piped input — the interactive editor and its features
switch off automatically. Prompts, completions, hints, and history expansion stay out of the way so
the same shell can run unattended.
