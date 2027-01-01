#!/usr/bin/env python3

# test_zsh_history.py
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

"""Check the Zsh buffer stack, event numbering and file limits in a PTY."""

from __future__ import annotations

import os
from pathlib import Path
import re
import sys
import time
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "core"))
from test_agent_mode_interactive import PROMPT_INPUT_START, Session

CONFIG = r"""bindkey -e
PS1="EDIT> "
observe() {
 print -r -- "line:$HISTCMD:$#history:$CURSOR:$BUFFER" >>log
 print -r -- "event:$history[2]" >>log
 zle accept-line
}
zle -N show-buffer observe
bindkey '^T' show-buffer
print -z 'print -r -- second >>log'
print -z 'print -r -- first >>log'
"""
EXPECTED = """line:2:1:23:print -r -- first >>log
event:
first
line:3:2:24:print -r -- second >>log
event:print -r -- first >>log
second
    3  print -r -- second >>log
    2  print -r -- first >>log
    1  source ./config
events:5:4:print -r -- first >>log
"""


RECALL = r"""bindkey -e
show(){ print -r -- "line:$HISTCMD:$#history:$BUFFER" >>log; BUFFER=':'; zle accept-line; }
zle -N show
bindkey '^T' show
PS1="CHECK> "
"""
RECALL_KEYS = (
    b"print -s -- first saved\r",
    b"\x1b[A\x14",
    b"print -S -- 'second saved'\r",
    b"\x1b[A\x14",
    b"fc -p\r",
    b"\x1b[A\x14",
    b"print -s -- inner one\r",
    b"\x1b[A\x14",
    b"fc -p \"$HOME/sub\" 30 10\r",
    b"print inner-two\r",
    b"\x1b[A\x14",
    b"fc -P\r",
    b"\x1b[A\x14",
    b"fc -P\r",
    b"\x1b[A\x14",
    b"fc -rl 1 >>log\r",
    b"cat \"$HOME/sub\" >>log\r",
)
RECALL_TRACE = r"""line:4:3:first saved
line:7:6:second saved
line:1:0:
line:4:3:inner one
line:2:1:print inner-two
line:6:5:fc -p "$HOME/sub" 30 10
line:9:8:fc -p
    9  :
    8  fc -p
    7  :
    6  second saved
    5  print -S -- 'second saved'
    4  :
    3  first saved
    2  print -s -- first saved
    1  source ./config
print inner-two
\:
fc -P
"""


READY = """count=0
precmd() { (( ++count )); print -r -- "READY-$count."; }
"""


def run_session(binary, home, reference, config, keys, extra):
    (home / "config").write_text(config + "\n" + READY)
    env = {"PATH": "/usr/bin:/bin", "HOME": str(home), "LC_ALL": "C", "PS1": "INIT> ", **extra}
    with patch.dict(os.environ, env, clear=True):
        session = Session(binary, str(home), cwd=str(home), shell_args=("--dialect=zsh",),
                          prompt_vars=True, reference_args=("-f", "-i") if reference else None)
    try:
        session.wait_for(b"INIT> " if reference else PROMPT_INPUT_START, timeout=12)
        for number, command in enumerate((b"source ./config\r", *keys), 1):
            if isinstance(command, str):
                command = command.encode() + b"\r"
            start = len(session.output)
            session.write(command)
            session.wait_for(f"READY-{number}.".encode(), start=start, timeout=8)
        start = len(session.output)
        session.write(b"exit 0\r")
        session.wait_for(b"exit", start=start)
        if session.process.wait(timeout=8) != 0:
            raise AssertionError("The shell did not exit successfully.")
    finally:
        session.close()


def exercise(binary, home, reference=False, recall=False):
    shared = home / "primary"
    extra = {"CJSH_HISTORY_FILE": str(shared)} if recall and not reference else {}
    keys = RECALL_KEYS if recall else (
        b"\x14", b"\x14", "fc -rl 1 >>log",
        'print -r -- "events:$HISTCMD:$#history:$history[2]" >>log',
    )
    run_session(binary, home, reference, RECALL if recall else CONFIG, keys, extra)
    trace = (home / "log").read_text()
    expected = RECALL_TRACE if recall else EXPECTED
    if trace != expected:
        raise AssertionError(f"{binary} wrote this history trace\n{trace!r}")
    if recall and not reference:
        lines = shared.read_text().splitlines()
        if "fc -p" not in lines or "print inner-two" in lines or "print -s -- inner one" in lines:
            raise AssertionError("Temporary history affected the primary file.")
    return len(expected.splitlines())


PUSH = 'fc -p "$HOME/events" 50 20'
SAVE = 'HISTFILE=$HOME/events; HISTSIZE=50; SAVEHIST=20'
ADD = 'print -s item'
SHOW = 'cat events >>log'
SEED = 'one\ntwo\n'
SAVED = SEED + 'source ./config\n' + SAVE + '\n'
POP = 'fc -P'
STACK_WIDGET = r"""bindkey -e
take() {
  zle .push-line
  read -z
  print -r -- "read:$?:$REPLY:$CURSOR" >>log
}
observe() {
  print -r -- "buffer:$BUFFER:$CURSOR" >>log
  BUFFER=:
  zle .accept-line
}
zle -N take
zle -N observe
bindkey '^B' take
bindkey '^T' observe
bindkey '^P' push-line
"""
FILE_CASES = (
    ("", (b"abcde\x01\x06\x06\x02\x14", b"abcde\x01\x06\x06\x10\x14", b"\x14"),
     {"log": "read:0:abcde:0\nbuffer::0\nbuffer::0\nbuffer:abcde:2\n"}, SEED, STACK_WIDGET),
    ("", ("print A >>log", "print B >>log", "fc -sr B=C 3 2", "fc -ln 1 >>log"),
     {"log": "A\nB\nA\nC\nsource ./config\nprint A >>log\nprint B >>log\n"
             "fc -sr B=C 3 2\nprint A >>log\\nprint C >>log\n"}),
    ("APPEND_HISTORY", (PUSH, "print other >events", ADD, POP),
     {"events": "other\nprint other >events\nprint -s item\nitem\nfc -P\n"}),
    ("NO_APPEND_HISTORY", (PUSH, "print other >events", ADD, POP),
     {"events": SEED + "print other >events\nprint -s item\nitem\nfc -P\n"}),
    ("APPEND_HISTORY", ('fc -p "$HOME/events" 50 2', "print fresh", POP),
     {"events": "print fresh\nfc -P\n"}),
    ("APPEND_HISTORY", (PUSH, ADD, "fc -AI one", "fc -WI two", POP),
     {"one": "print -s item\nitem\nfc -AI one\n", "two": "fc -WI two\n",
      "events": SEED + "fc -P\n"}),
    ("APPEND_HISTORY", (PUSH, r"print -s $'first\nsecond'", "print -sr -- ': special'",
                        "print -sr -- 'trail\\'", POP),
     {"events": SEED + "print -s $'first\\nsecond'\nfirst\\\nsecond\n"
                "print -sr -- ': special'\n\\: special\nprint -sr -- 'trail\\'\ntrail\\ \nfc -P\n"}),
    ("APPEND_HISTORY", (SAVE, "print keep", "print memory", "print skip", "fc -ln 1 >>log"),
     {"events": SAVED + "print keep\nfc -ln 1 >>log\nexit 0\n",
      "log": SAVED[len(SEED):] + "print keep\nprint memory\n"}, SEED,
     'zshaddhistory() { case $1 in *memory*) return 2;; *skip*) return 1;; esac; return 0; }\n'
     'zshexit() { print -s at-exit; }'),
    ("APPEND_HISTORY", (SAVE, ADD, "unsetopt RCS"), {"events": SEED}),
    ("INC_APPEND_HISTORY", ('fc -p "$HOME/events" 50 2', SHOW, SHOW, POP),
     {"log": SEED + (SHOW + "\n") * 3, "events": SHOW + "\nfc -P\n"}),
    ("EXTENDED_HISTORY INC_APPEND_HISTORY", (SAVE, SHOW),
     {"log": SEED + ": now;source ./config\n: now;" + SAVE + "\n: now;" + SHOW + "\n"}),
    ("INC_APPEND_HISTORY", (SAVE, SHOW), {"log": SAVED + SHOW + "\n"}),
    ("INC_APPEND_HISTORY_TIME", (SAVE, SHOW), {"log": SAVED}),
    ("INC_APPEND_HISTORY_TIME", (PUSH, SHOW, POP), {"log": SEED + SHOW + "\n"}),
    ("EXTENDED_HISTORY", (PUSH, "print -sr -- ':colon'", "fc -W one", POP),
     {"one": ": 1700200000:71;print timed\n: now;print -sr -- ':colon'\n: now;:colon\n: now;fc -W one\n"},
     ": 1700200000:71;print timed\n"),
)


def history_files(binary, reference, flags, keys, files, seed=SEED, setup=""):
    def check_time(match):
        stamp, duration = map(int, match.groups())
        if stamp == 1700200000:
            return match[0]
        if not any(low <= stamp <= stamp + duration <= high for low, high in intervals):
            raise AssertionError(f"Invalid history time {match[0]!r}")
        return ": now;"

    with tempfile.TemporaryDirectory(prefix="cjsh-zsh-files-") as tmp:
        home = Path(tmp).resolve()
        (home / "events").write_text(seed)
        sample_start = time.monotonic()
        start = time.time()
        before = time.monotonic()
        run_session(binary, home, reference, f"setopt RCS {flags}\n{setup}", keys, {})
        after = time.monotonic()
        end = time.time()
        sample_end = time.monotonic()
        intervals = [(int(start), end)]
        if end - start < after - before:
            # A backward clock adjustment can put valid events outside the wall clock bounds.
            # Include any pause between clock reads when projecting from each end of the session.
            intervals = [(int(start), start + (after - sample_start)),
                         (int(end - (sample_end - before)), end)]
        for name, expected in files.items():
            actual = (home / name).read_text()
            if "EXTENDED_HISTORY" in flags:
                actual = re.sub(r"^: (\d+):(\d+);", check_time, actual, flags=re.MULTILINE)
            if actual != expected:
                raise AssertionError(f"{binary} wrote {actual!r} to {name} for {keys!r}, expected {expected!r}")
    return len(files)


def shared_file(binary, reference):
    with tempfile.TemporaryDirectory(prefix="cjsh-zsh-shared-") as tmp:
        home = Path(tmp).resolve()
        history = home / "events"
        history.write_text(SEED)
        link = home / "link"
        link.symlink_to(history)
        extra = {"HISTFILE": str(history), "SAVEHIST": "20", "CJSH_HISTORY_FILE": str(link)}
        run_session(binary, home, reference, "setopt RCS APPEND_HISTORY", ("print saved",), extra)
        if not link.is_symlink() or history.read_text() != SEED + "source ./config\nprint saved\nexit 0\n":
            raise AssertionError("The two paths to the same file must share one history writer.")
    return 1


def preserve_file(binary, home):
    history = home / "shared"
    records = [f"print old-{number}" for number in range(65)]
    history.write_text("\n".join(records) + "\n")
    env = {"PATH": "/usr/bin:/bin", "HOME": str(home), "HISTFILE": str(history), "LC_ALL": "C"}
    with patch.dict(os.environ, env, clear=True):
        session = Session(binary, str(home), cwd=str(home), shell_args=("--dialect=zsh",))
    try:
        session.wait_for(PROMPT_INPUT_START, timeout=12)
        session.run_command(b"HISTSIZE=2")
        session.run_command(b"print new")
        start = len(session.output)
        session.enter_text(b"exit 0")
        session.wait_for(b"exit", start=start)
        session.process.wait(timeout=8)
    finally:
        session.close()
    lines = history.read_text().splitlines()
    if lines[:len(records)] != records or "print new" not in lines:
        raise AssertionError("Changing HISTSIZE affected the shared history file.")
    return 1


def main(binary):
    checks = 0
    for recall in (False, True):
        if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
            with tempfile.TemporaryDirectory(prefix="cjsh-zsh-reference-") as tmp:
                checks += exercise(reference, Path(tmp).resolve(), True, recall)
        with tempfile.TemporaryDirectory(prefix="cjsh-zsh-history-") as tmp:
            checks += exercise(binary, Path(tmp).resolve(), recall=recall)
    if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
        checks += shared_file(reference, True)
    checks += shared_file(binary, False)
    for case in FILE_CASES:
        if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
            checks += history_files(reference, True, *case)
        checks += history_files(binary, False, *case)
    with tempfile.TemporaryDirectory(prefix="cjsh-zsh-shared-") as tmp:
        checks += preserve_file(binary, Path(tmp).resolve())
    print(f"CJSH_TEST_COUNTS passed={checks} failed=0 skipped=0")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
