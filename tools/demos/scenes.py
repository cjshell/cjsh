#!/usr/bin/env python3

# scenes.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2026 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

"""Demo scenes for record.py.

Each scene is a dict:
- output: SVG path relative to the repository root.
- rc: lines added to ~/.cjshrc after the shared setup in record.py.
- history: (command, exit code) pairs written to the history file before start.
- env, flags: extra environment variables and cjsh arguments.
- real_login: commands that run with the recording user's HOME and USER, for example an AI
  CLI that needs your login. The screen shows only the command name.
- run: a function that types the demo with typ(), key(), wait(), wait_for(), and part().

The tour shows one use of each main feature in about one minute. The README and the home page
start with it. Every other scene covers one feature in depth. part() starts each section of a
scene with a comment that says what to look for. The startup lines stay above the first section.
Every later section starts on a clear screen.
"""


def tour(typ, key, wait, wait_for, part):
    wait(1.8)
    typ("git ch")
    key("Tab")
    wait(1.3)
    key("Down", "Up", gap=0.45)
    key("Enter")
    typ("-b feature/search")
    wait(0.4)
    key("Enter")
    wait(1.0)

    typ("gs")
    wait(0.6)
    typ(" ")
    wait(1.0)
    key("Enter")
    wait(1.2)

    typ("gti")
    wait(1.4)
    key("Tab")
    wait(0.6)
    typ(" log --oneline")
    wait(0.3)
    key("Enter")
    wait(1.4)

    typ("cat REA")
    wait(1.2)
    key("Right")
    wait(0.5)
    key("Enter")
    wait(1.4)

    key("C-l")
    wait(0.4)
    typ("for f in src/*.c; do")
    key("Enter")
    typ('echo "$f has $(grep -c . "$f") lines"')
    key("Enter")
    key("BSpace", "BSpace", gap=0.15)
    typ("done")
    wait(1.0)
    key("Enter")
    wait(1.6)

    key("C-r")
    wait(0.8)
    typ("log", speed=0.12)
    wait(1.4)
    key("Escape")
    wait(0.4)

    key("M-p")
    wait(1.2)
    typ("clear", speed=0.12)
    wait(1.0)
    key("Enter")
    wait(0.8)

    typ("PS1='[b color=hotpink]\\u[/] [color=#87ceeb]\\w[/color] \\g \\S '")
    wait(0.6)
    key("Enter")
    wait(1.6)

    typ("cjshopt dialect zsh")
    key("Enter")
    wait(0.4)
    typ('a=(red green blue); print "$a[1] ${(j:, :)a}"')
    wait(0.6)
    key("Enter")
    wait(3.5)


def completions(typ, key, wait, wait_for, part):
    part("Press Tab for a menu, then type to filter it")
    typ("git c")
    key("Tab")
    wait(1.8)
    typ("om", speed=0.2)
    wait(1.4)
    key("Enter")
    typ("--")
    key("Tab")
    wait(1.8)
    key("PgDn", "PgDn", gap=0.8)
    typ("am", speed=0.2)
    wait(1.6)
    key("Enter")
    wait(1.0)

    part("Complete files, directories, programs, and variables")
    typ("cat docs/")
    key("Tab")
    wait(1.4)
    key("Down", gap=0.6)
    key("Enter")
    wait(0.8)
    key("C-u")
    typ("cd ")
    key("Tab")
    wait(1.6)
    key("Escape", "C-u")
    typ("./")
    key("Tab")
    wait(1.6)
    key("Escape", "C-u")
    typ("echo $US")
    key("Tab")
    wait(1.4)
    key("Enter")
    wait(0.4)
    key("Enter")
    wait(1.2)

    part("Accept a hint with the Right arrow")
    typ("cat REA")
    wait(1.4)
    key("Right")
    wait(0.8)
    key("Enter")
    wait(1.4)

    part("Fix a spelling mistake with Tab")
    typ("gti")
    wait(1.6)
    key("Tab")
    wait(0.8)
    typ(" comit")
    wait(0.8)
    key("Tab")
    wait(1.6)

    part("Press Tab at an empty prompt to repeat a command")
    key("Tab")
    wait(1.8)
    key("Down", "Down", gap=0.5)
    wait(0.8)
    key("Escape")

    part("Show suggestions while you type")
    typ("cjshopt completion-auto-menu on")
    key("Enter")
    wait(1.0)
    typ("git st", speed=0.2)
    wait(1.4)
    typ("a", speed=0.2)
    wait(1.2)
    key("Down", "Down", gap=0.7)
    key("Enter")
    wait(0.8)
    key("Enter")
    wait(1.6)

    part("Complete the settings of cjsh itself")
    typ("cjshopt line-numbers ")
    wait(1.0)
    key("Tab")
    wait(1.8)
    typ("rel")
    wait(1.2)
    key("Enter")
    wait(0.8)
    key("Enter")
    wait(3)


def highlighting(typ, key, wait, wait_for, part):
    part("Commands, strings, variables, and operators have their own colors")
    typ('for f in src/*.c; do echo "$f: $(grep -c . "$f")"; done | sort # lines')
    wait(2.2)
    key("Enter")
    wait(1.4)
    typ('export LIMIT=$((6 * 7)) && printf "%s\\n" "limit is ${LIMIT}"')
    wait(1.6)
    key("Enter")
    wait(1.4)

    part("The status line explains an error before you press Enter")
    typ("ls src | | wc -l")
    wait(2.6)
    key("C-u")
    typ("ls src | wc -l")
    wait(0.8)
    key("Enter")
    wait(1.0)
    typ("if [ -f Makefile ]; then echo ready")
    wait(2.6)
    typ("; fi")
    wait(1.2)
    key("Enter")
    wait(1.2)

    part("Unknown commands and missing directories stand out")
    typ("maek")
    wait(1.8)
    key("BSpace", "BSpace", gap=0.2)
    typ("ke -n")
    wait(1.4)
    key("Enter")
    wait(1.0)
    typ("cd sorce")
    wait(1.8)
    key("BSpace", "BSpace", "BSpace", "BSpace", gap=0.15)
    typ("rc")
    wait(1.4)
    key("Enter")
    wait(0.8)
    typ("cd ..")
    key("Enter")
    wait(0.8)

    part("The status line describes the command at the cursor")
    typ("tar")
    wait(1.8)
    key("C-u")
    typ("export")
    wait(1.8)

    part("The text of a heredoc has its own color")
    typ("cat <<EOF")
    key("Enter")
    typ("Hello $USER, today is $(date +%A).")
    key("Enter")
    typ("EOF")
    wait(1.4)
    key("Enter")
    wait(1.4)

    part("Change the style of any token")
    typ("cjshopt style_def string 'bold color=#ffb86c'")
    key("Enter")
    wait(0.8)
    typ('echo "a new color for strings"')
    wait(1.8)
    key("Enter")
    wait(3)


def multiline(typ, key, wait, wait_for, part):
    part("Unfinished input continues on the next line")
    typ("deploy() {")
    wait(0.8)
    key("Enter")
    wait(0.6)
    typ('for host in "$@"; do')
    key("Enter")
    typ('echo "deploy to $host"')
    key("Enter")
    key("BSpace", "BSpace", gap=0.15)
    typ("done")
    wait(1.2)
    key("Down")
    key("Enter")
    wait(0.8)
    typ("deploy web db")
    key("Enter")
    wait(1.4)

    part("Recall a function and edit any line")
    key("Up", "Up", gap=0.7)
    wait(0.8)
    # Up at the end of the input recalls an older command, so move left first.
    key("Left", "Up", "Up", "C-e", "Left", gap=0.4)
    typ(" as $USER")
    wait(1.2)
    key("Down", "Down", "C-e", gap=0.3)
    key("Enter")
    wait(0.6)
    typ("deploy web")
    key("Enter")
    wait(1.4)

    part("Continue a pipeline after the operator")
    typ("cat src/*.c |")
    key("Enter")
    typ("grep return |")
    key("Enter")
    typ("wc -l")
    wait(1.0)
    key("Enter")
    wait(1.2)

    part("Undo with Ctrl+Z and redo with Ctrl+Y")
    typ("case $1 in")
    key("Enter")
    typ("start) echo starting ;;")
    key("Enter")
    typ("stop) echo stopping ;;")
    wait(0.8)
    key("C-z", "C-z", "C-z", gap=0.5)
    wait(0.6)
    key("C-y", "C-y", "C-y", gap=0.5)
    wait(0.8)
    key("C-c")

    part("Use relative line numbers")
    typ("cjshopt line-numbers relative")
    key("Enter")
    wait(0.6)
    typ("if true; then")
    key("Enter")
    for number in range(1, 6):
        typ(f"echo step {number}", speed=0.03)
        key("Enter", gap=0.15)
    key("Left", "Up", "Up", "Up", gap=0.45)
    wait(0.8)
    key("C-c")

    part("Long input scrolls inside a fixed height")
    typ("cjshopt multiline-max-lines 5")
    key("Enter")
    wait(0.6)
    typ("while true; do")
    key("Enter")
    for number in range(1, 9):
        typ(f"echo step {number}", speed=0.03)
        key("Enter", gap=0.15)
    wait(0.6)
    key("Left", "Up", "Up", "Up", "Up", "Up", "Up", gap=0.25)
    wait(1.2)
    key("C-c")
    wait(2)


def history(typ, key, wait, wait_for, part):
    part("Press Ctrl+R and type any part of a command")
    key("C-r")
    wait(1.6)
    typ("git", speed=0.16)
    wait(1.4)
    typ(" fix", speed=0.16)
    wait(1.6)
    key("C-u")
    wait(0.6)
    typ("make", speed=0.12)
    wait(1.0)
    key("Tab")
    wait(1.0)

    part("Change the order, the directory, and the case rules")
    key("C-r")
    wait(1.0)
    key("M-s", gap=1.6)
    key("M-d", gap=1.6)
    key("M-c", gap=1.6)
    key("Escape")
    wait(0.4)

    part("Preview a long command before you run it")
    typ("cjshopt history-preview 3")
    key("Enter")
    wait(0.6)
    key("C-r")
    wait(0.5)
    typ("find", speed=0.14)
    wait(2.2)
    key("Escape")
    wait(0.4)

    part("Reuse words from an earlier command")
    typ("echo alpha beta gamma")
    key("Enter")
    wait(0.8)
    typ("^beta^BETA")
    wait(0.8)
    key("Enter")
    wait(0.8)
    typ("echo !$ !^")
    wait(0.8)
    key("Enter")
    wait(1.0)
    typ("cat ")
    key("M-.", "M-.", "M-.", gap=0.8)
    wait(0.6)
    key("C-u")
    typ("!?short?")
    wait(1.0)
    key("Enter")
    wait(1.2)

    part("List commands and run one again with a change")
    typ("history 5")
    key("Enter")
    wait(1.4)
    typ("fc -s alpha=omega echo")
    wait(0.6)
    key("Enter")
    wait(3)


def abbreviations(typ, key, wait, wait_for, part):
    part("An abbreviation expands when you press Space")
    typ("abbr")
    key("Enter")
    wait(1.6)
    typ("gs", speed=0.15)
    wait(0.8)
    typ(" ")
    wait(1.2)
    key("Enter")
    wait(1.4)
    typ("gl", speed=0.15)
    wait(0.8)
    typ(" ")
    wait(0.8)
    typ("-2")
    key("Enter")
    wait(1.4)

    part("Define one, then edit the command before you run it")
    typ("abbr gcm='git commit -m'")
    key("Enter")
    wait(0.8)
    typ("touch notes.md && git add -A")
    key("Enter")
    wait(0.6)
    typ("gcm", speed=0.15)
    wait(0.6)
    typ(" ")
    wait(0.8)
    typ("'Add notes'")
    wait(0.8)
    key("Enter")
    wait(1.4)

    part("Expand a whole pipeline or a word after an operator")
    typ("abbr big='du -k src docs | sort -rn'")
    key("Enter")
    wait(0.6)
    typ("big", speed=0.15)
    wait(0.6)
    typ(" ")
    wait(1.2)
    key("Enter")
    wait(1.2)
    typ("true && gs", speed=0.1)
    wait(0.6)
    key("Enter")
    wait(1.4)

    part("Keep it for every session")
    typ("echo \"abbr gcm='git commit -m'\" >> ~/.cjshrc")
    wait(0.8)
    key("Enter")
    wait(0.8)
    typ("tail -n 1 ~/.cjshrc")
    key("Enter")
    wait(3)


def palette(typ, key, wait, wait_for, part):
    part("Press Alt+P to find an editor action by name")
    typ("echo one two three")
    wait(0.6)
    key("M-p")
    wait(2.0)
    key("PgDn", gap=1.0)
    typ("word", speed=0.15)
    wait(1.4)
    key("Down", "Down", "Down", gap=0.5)
    wait(0.8)
    key("Enter")
    wait(1.4)

    part("Add your own action to the palette")
    typ("cjshopt keybind ext set palette:today --title 'Insert date' "
        "'cjsh-widget insert $(date +%F)'", speed=0.03)
    wait(0.6)
    key("Enter")
    wait(1.4)
    typ("touch notes-")
    wait(0.4)
    key("M-p")
    wait(0.8)
    typ("date", speed=0.15)
    wait(1.4)
    key("Enter")
    wait(1.6)

    part("Assign a key to a command")
    typ("cjshopt keybind ext set ctrl-g --title 'Git log' 'echo; git log --oneline'",
        speed=0.03)
    key("Enter")
    wait(1.4)
    typ("echo your input stays here")
    wait(0.6)
    key("C-g")
    wait(1.8)

    part("Switch to Vi keys")
    typ("cjshopt keybind profile set vi")
    key("Enter")
    wait(1.0)
    typ("echo one two three")
    wait(0.6)
    key("Escape")
    wait(1.0)
    typ("bb", speed=0.5)
    typ("dw", speed=0.4)
    wait(1.2)
    typ("u", speed=0.4)
    wait(1.0)
    key("C-c")
    wait(0.4)
    typ("cjshopt keybind profile set emacs")
    key("Enter")
    wait(0.8)

    part("Press F1 for every key")
    key("F1")
    wait(4)


def prompt(typ, key, wait, wait_for, part):
    part("Set the prompt with tags for color and style")
    typ("PS1='[b color=hotpink]\\u[/] in [color=#87ceeb]\\w[/color] \\g\\n\\S '")
    wait(0.8)
    key("Enter")
    wait(1.8)

    part("The arrow and the Git status follow your work")
    typ("false")
    key("Enter")
    wait(1.4)
    typ("touch new.c")
    key("Enter")
    wait(1.8)
    typ("rm new.c")
    key("Enter")
    wait(1.6)

    part("Add a clock on the right")
    typ("RPS1='[color=gray]\\A[/color]'")
    key("Enter")
    wait(1.8)

    part("Show how long the last command ran")
    typ('took() { RPS1="[color=gray]${CJSH_COMMAND_DURATION_MS} ms[/color]"; }')
    key("Enter")
    wait(0.5)
    typ("hook add precmd took")
    key("Enter")
    wait(0.6)
    typ("sleep 0.7")
    key("Enter")
    wait(2.4)

    part("Shorten the prompt after you press Enter")
    typ("PS1_FINAL='[color=gray]$[/color] '")
    key("Enter")
    wait(0.8)
    typ("echo the full prompt stays below")
    wait(0.8)
    key("Enter")
    wait(1.4)
    typ("ls src")
    wait(0.6)
    key("Enter")
    wait(1.8)

    part("Style the prompt for continued lines")
    typ("PS2='[color=hotpink]…[/color] '")
    key("Enter")
    wait(0.5)
    typ("for i in 1 2; do")
    key("Enter")
    typ("echo $i")
    key("Enter")
    key("BSpace", "BSpace", gap=0.15)
    typ("done")
    wait(0.8)
    key("Enter")
    wait(3)


def agent(typ, key, wait, wait_for, part):
    part("Agent mode has no agent until you add one")
    typ("cjshopt agent-mode status")
    wait(0.6)
    key("Enter")
    wait(2.4)

    part("Choose a prefix and the command that gets your request")
    typ("cjshopt agent-mode set --trigger-prefix '@@ ' --command 'claude -p --model haiku'",
        speed=0.03)
    wait(1.0)
    key("Enter")
    wait(2.4)

    part("Add a second prefix that continues the conversation")
    typ("cjshopt agent-mode set --trigger-prefix '@+ ' "
        "--command 'claude -p --continue --model haiku'", speed=0.03)
    wait(1.0)
    key("Enter")
    wait(1.6)
    typ("cjshopt agent-mode status")
    wait(0.4)
    key("Enter")
    wait(2.6)

    part("Describe a task after your prefix")
    typ("@@ count the lines in every .c file, largest first")
    wait(1.0)
    key("Enter")
    wait_for("agent command:")
    wait(2.4)
    key("Down", "Up", gap=0.8)
    key("Enter")
    wait(1.6)
    key("Enter")
    wait(2.0)

    part("Press Alt+A to ask about the text you already typed")
    typ("pack the src directory into src.tar.gz")
    wait(0.8)
    key("M-a")
    wait_for("agent command:")
    wait(2.0)
    key("Enter")
    wait(1.4)
    key("Enter")
    wait(1.4)

    part("Ask a question and continue the conversation")
    typ("@@ what does git stash do? answer in one sentence")
    wait(0.6)
    key("Enter")
    wait_for("Running")
    wait_for("Running", gone=True)
    wait(2.6)
    typ("@+ how do I get the changes back? answer in one sentence")
    wait(0.6)
    key("Enter")
    wait_for("Running")
    wait_for("Running", gone=True)
    wait(2.6)

    part("Press Ctrl+C to stop the agent and keep your request")
    typ("@@ explain every file in this project")
    wait(0.4)
    key("Enter")
    wait_for("Running")
    wait(1.0)
    key("C-c")
    wait(3)


def dialects(typ, key, wait, wait_for, part):
    part("Native cjsh accepts POSIX syntax and common Bash extensions")
    typ("cjshopt dialect status")
    key("Enter")
    wait(0.8)
    typ("[[ main.c == *.c ]] && echo match")
    key("Enter")
    wait(0.8)
    typ("files=(src/*.c); echo ${#files[@]} ${files[0]##*/}")
    key("Enter")
    wait(1.4)

    part("POSIX mode reports each extension as you type")
    typ("cjshopt dialect ")
    key("Tab")
    wait(1.6)
    key("Escape")
    typ("posix")
    key("Enter")
    wait(0.4)
    typ("files=(src/*.c)")
    wait(2.2)
    key("Enter")
    wait(1.0)
    typ("set -- src/*.c; echo $# ${1##*/}")
    key("Enter")
    wait(1.4)

    part("Bash mode follows Bash 5.3")
    typ("cjshopt dialect bash")
    key("Enter")
    wait(0.4)
    typ('false | true; echo "${PIPESTATUS[0]} ${PIPESTATUS[1]}"')
    key("Enter")
    wait(0.9)
    typ('upper() { local -n ref=$1; ref=${ref^^}; }; name=cjsh; upper name; echo "$name"')
    key("Enter")
    wait(0.9)
    typ("printf '%s ' {01..10..3} ${name@Q}; echo")
    key("Enter")
    wait(1.4)

    part("Zsh mode adds its arrays, flags, and glob qualifiers")
    typ("cjshopt dialect zsh")
    key("Enter")
    wait(0.4)
    typ("a=(pear apple); print -r first $a[1], sorted ${(o)a}, joined ${(j:+:)a}")
    key("Enter")
    wait(0.9)
    typ("print -r -- **/*.c(.) *(/)")
    key("Enter")
    wait(1.4)
    typ("cjshopt dialect cjsh")
    key("Enter")
    wait(0.6)

    part("Select a dialect for one script")
    typ("cjsh --posix -c '[[ a == a ]]'; echo status $?")
    key("Enter")
    wait(1.4)
    typ("cjsh --dialect zsh -c 'a=(x y); print $a[1]'")
    key("Enter")
    wait(3)


SCENES = {
    "tour": {"output": "docs/src/cjsh_recording.svg", "run": tour,
             "flags": ["--show-startup-time"]},
    "completions": {"output": "docs/src/demos/completions.svg", "run": completions,
                    "history": [("make", 0), ("git log --oneline -5", 0),
                                ("grep -rn return src", 0), ("./run.sh --help", 0)]},
    "highlighting": {"output": "docs/src/demos/highlighting.svg", "run": highlighting},
    "history": {"output": "docs/src/demos/history.svg", "run": history,
                "history": [("make", 0), ("git status --short", 0), ("git log --oneline -5", 0),
                            ("find . -name '*.c' -newer Makefile -not -path './build/*' -print0 "
                             "| xargs -0 wc -l | sort -rn | head -n 20 > longest-files.txt", 0),
                            ("cc -Wall -o demo main.c", 1), ("git diff --stat", 0),
                            ("make clean && make", 0), ("git commit -am 'fix build'", 0),
                            ("./demo --version", 0)]},
    "multiline": {"output": "docs/src/demos/multiline.svg", "run": multiline,
                  "rc": "cjshopt line-numbers-continuation on\ncjshopt hint off\n"},
    "abbreviations": {"output": "docs/src/demos/abbreviations.svg", "run": abbreviations},
    "palette": {"output": "docs/src/demos/palette.svg", "run": palette},
    "prompt": {"output": "docs/src/demos/prompt.svg", "run": prompt,
               "rc": "cjshopt completion-spell off\n"},
    "agent": {"output": "docs/src/demos/agent.svg", "run": agent, "real_login": ["claude"]},
    "dialects": {"output": "docs/src/demos/dialects.svg", "run": dialects},
}
