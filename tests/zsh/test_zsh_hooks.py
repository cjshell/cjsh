#!/usr/bin/env python3

# test_zsh_hooks.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2027 Caden Finley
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

"""Check the order, status, and arguments of Zsh hooks."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "core"))
from test_agent_mode_interactive import PROMPT_INPUT_START, Session


HOOKS = r"""setopt interactivecomments
precmd() { print -r -- "prompt:$?:$#" >> "$HOME/events"; }
preexec() { print -r -- "command:$?:$#:$1|$2|$3" >> "$HOME/events"; }
chpwd() { print -r -- "cd:$?:$#:$PWD:t" >> "$HOME/events"; }
zshexit() { print -r -- "exit:$?:$#" >> "$HOME/events"; }
log_prompt() { print -r -- "prompt-array:$?:$#" >> "$HOME/events"; }
log_command() { print -r -- "command-array:$?:$#:$1" >> "$HOME/events"; }
log_cd() { print -r -- "cd-array:$?:$#" >> "$HOME/events"; }
log_history() { print -r -- "history:$?:$#:${1%$'\n'}" >> "$HOME/events"; }
log_exit() { print -r -- "exit-array:$?:$#" >> "$HOME/events"; }
autoload -Uz add-zsh-hook
add-zsh-hook precmd log_prompt
add-zsh-hook preexec log_command
add-zsh-hook chpwd log_cd
add-zsh-hook zshaddhistory log_history
add-zsh-hook zshexit log_exit
"""
COMMANDS = ["source ./hooks", "false", "print   hello", "# comment", "cd nested", "cd -q ..", "exit 0"]
EXPECTED = """prompt:0:0
prompt-array:0:0
history:0:1:false
command:0:3:false|false|false
command-array:0:3:false
prompt:1:0
prompt-array:1:0
history:1:1:print   hello
command:1:3:print   hello|print hello|print hello
command-array:1:3:print   hello
prompt:0:0
prompt-array:0:0
history:0:1:# comment
prompt:0:0
prompt-array:0:0
history:0:1:cd nested
command:0:3:cd nested|cd nested|cd nested
command-array:0:3:cd nested
cd:0:0:nested
cd-array:0:0
prompt:0:0
prompt-array:0:0
history:0:1:cd -q ..
command:0:3:cd -q ..|cd -q ..|cd -q ..
command-array:0:3:cd -q ..
prompt:0:0
prompt-array:0:0
history:0:1:exit 0
command:0:3:exit 0|exit 0|exit 0
command-array:0:3:exit 0
exit:0:0
exit-array:0:0
"""



def history_filter(binary, home):
    """Exercise both history filters and recall a session-only command."""
    config = """zshaddhistory() {
    case $1 in
        (*omit-now*) return 1 ;;
        (*only-now*) return 2 ;;
    esac
    return 0
}
"""
    (home / "filter").write_text(config)
    path = home / "history"
    env = {"HOME": str(home), "PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb",
           "HISTFILE": str(path), "HISTSIZE": "99", "SAVEHIST": "99"}
    commands = ["source ./filter", "print keep-now", "print omit-now",
                "print only-now >> recalled", "print another"]
    report = 'print -rl -- "${(ov)history}" > listed'
    checks = 0
    if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
        # The reference shell needs RCS to save the history on exit.
        data = ["setopt rcs", *commands, report, "exit 0"]
        subprocess.run([reference, "-f", "-i"], input="\n".join(data) + "\n", cwd=home, env=env,
                       text=True, capture_output=True, timeout=12, check=True)
        check_history(home, path)
        for name in ("history", "recalled", "listed"):
            (home / name).unlink()
        checks += 1
    with patch.dict(os.environ, env, clear=True):
        session = Session(binary, str(home), cwd=str(home), shell_args=("--dialect=zsh",))
    try:
        session.wait_for(PROMPT_INPUT_START, timeout=10)
        for command in commands:
            session.run_command(command.encode())
        start = len(session.output)
        session.write(b"\x1b[A\x1b[A\r")
        session.wait_for_next_prompt(start)
        session.run_command(report.encode())
        session.enter_text(b"exit 0")
        session.process.wait(timeout=8)
        if (home / "recalled").read_text() != "only-now\nonly-now\n":
            raise AssertionError("The Up key did not recall the session-only command.")
        check_history(home, path)
    finally:
        session.close()
    return checks + 2


def check_history(home, path):
    listed = (home / "listed").read_text()
    if "only-now" not in listed or "keep-now" not in listed or "omit-now" in listed:
        raise AssertionError(f"Unexpected session history\n{listed}")
    saved = path.read_text()
    if "only-now" in saved or "keep-now" not in saved or "omit-now" in saved:
        raise AssertionError(f"Unexpected saved history\n{saved}")


def exercise(binary, home):
    env = {"HOME": str(home), "PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb"}
    (home / "nested").mkdir()
    (home / "hooks").write_text(HOOKS)
    events = home / "events"
    checks = 0
    if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
        # The caller selects the local reference shell.
        subprocess.run([reference, "-f", "-i"], input="\n".join(COMMANDS) + "\n",
                       env=env, cwd=home, text=True, capture_output=True, timeout=12, check=True)
        if events.read_text() != EXPECTED:
            raise AssertionError(f"Zsh wrote these events\n{events.read_text()}")
        events.unlink()
        checks += 1

    with patch.dict(os.environ, env, clear=True):
        session = Session(binary, str(home), cwd=str(home), shell_args=("--dialect=zsh",))
    try:
        session.wait_for(PROMPT_INPUT_START, timeout=10)
        for command in COMMANDS[:-1]:
            session.run_command(command.encode())
        session.enter_text(COMMANDS[-1].encode())
        if session.process.wait(timeout=8) != 0:
            raise AssertionError("The interactive shell did not exit successfully.")
        actual = events.read_text() if events.exists() else ""
        if actual != EXPECTED:
            raise AssertionError(f"CJsShell wrote these events\n{actual}\n{bytes(session.output[-1000:])!r}")
    finally:
        session.close()
    with tempfile.TemporaryDirectory(prefix="cjsh-filter-") as tmp:
        checks += history_filter(binary, Path(tmp).resolve())
    print(f"CJSH_TEST_COUNTS passed={checks + 1} failed=0 skipped=0")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="cjsh-hooks-") as tmp:
        exercise(str(Path(sys.argv[1]).resolve()), Path(tmp).resolve())
