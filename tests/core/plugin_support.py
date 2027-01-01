#!/usr/bin/env python3

# plugin_support.py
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

"""Run plugin commands in temporary directories with deterministic picker results."""

from __future__ import annotations

import base64
import json
import os
from pathlib import Path
import shutil
import sys
import zlib


PICKER = r"""
import os
from pathlib import Path
import sys

args = sys.argv[1:]
home = Path.home()
if tool == "atuin" and "search" in args and ("-i" in args or "--interactive" in args):
    (home / "query").write_text(os.environ.get("ATUIN_QUERY", ""))
    print("__atuin_accept__:echo SELECTED >>$HOME/trace", file=sys.stderr)
elif tool == "zoxide" and "query" in args and ("-i" in args or "--interactive" in args):
    print(home / "chosen dir")
elif tool == "fzf" and args != ["--zsh"]:
    options = os.environ.get("FZF_DEFAULT_OPTS", "")
    if "--scheme=history" in options:
        data = sys.stdin.buffer.read()
        for line in data.split(b"\0" if "--read0" in options else b"\n"):
            if b"FROM_HISTORY" in line:
                sys.stdout.buffer.write(line + b"\n")
                break
    elif "--walker=dir," in options:
        print(home / "chosen dir")
    else:
        print("chosen file")
else:
    os.execv(real, [real, *args])
"""


def plugin_environment(home: Path, tool: str, binary: str, *,
                       real_picker: bool = False) -> dict[str, str]:
    env = {"PATH": os.environ["PATH"], "HOME": str(home), "TERM": "xterm-256color",
           "USER": "cjsh", "LOGNAME": "cjsh", "LC_ALL": "C", "PS1": "BEGIN> ",
           "ZDOTDIR": str(home), "SHELL": binary}
    for var, path in {
        "TMPDIR": "tmp", "XDG_CACHE_HOME": ".cache", "XDG_CONFIG_HOME": ".config",
        "XDG_DATA_HOME": ".data", "XDG_STATE_HOME": ".state",
        "ATUIN_CONFIG_DIR": ".config/atuin", "ATUIN_DATA_DIR": ".data/atuin",
        "ATUIN_CACHE_DIR": ".cache/atuin", "STARSHIP_CACHE": ".cache/starship",
        "_ZO_DATA_DIR": ".zoxide", "POSH_CACHE_DIR": ".cache/oh-my-posh",
        "DIRENV_CONFIG": ".config/direnv",
    }.items():
        (home / path).mkdir(parents=True, exist_ok=True)
        env[var] = str(home / path)
    (home / "chosen dir").mkdir()
    (home / "chosen file").touch()
    if tool == "atuin":
        (home / ".config/atuin/config.toml").write_text("auto_sync=false\nupdate_check=false\nenter_accept=true\n")
    if real_picker:
        env.update(FZF_TMUX_HEIGHT="100%", FZF_DEFAULT_OPTS="--height=100% --color=bw --no-mouse",
                   FZF_CTRL_T_OPTS="--query=file", _ZO_FZF_OPTS="--height=100% --color=bw --no-select-1")
    elif tool in {"atuin", "fzf", "zoxide"}:
        # Forward initialization and all noninteractive requests to the installed tool.
        real = shutil.which(tool)
        directory = home / "bin"
        directory.mkdir()
        wrapper = directory / tool
        wrapper.write_text(f"#!{sys.executable}\ntool = {tool!r}\nreal = {real!r}\n" + PICKER)
        wrapper.chmod(0o755)
        env["PATH"] = str(directory) + os.pathsep + env["PATH"]
    if tool == "starship":
        config = home / "starship.toml"
        config.write_text('format="STAR_MARK> "\nadd_newline=false\n')
        env["STARSHIP_CONFIG"] = str(config)
    if tool == "oh-my-posh":
        config = home / "test.omp.json"
        config.write_text('{"version":3,"blocks":[{"type":"prompt","alignment":"left",'
                          '"segments":[{"type":"text","style":"plain","template":"POSH_MARK"}]}]}')
        env["POSH_CONFIG"] = str(config)
    if tool == "direnv":
        def encode(value):
            return base64.urlsafe_b64encode(zlib.compress(json.dumps(value).encode())).decode()

        # Ask direnv to undo a previous environment. The fixture needs no .envrc.
        diff = {"p": {"PLUGIN_VALUE": "earlier"}, "n": {"PLUGIN_VALUE": "current"}}
        # direnv 2.32 also checks the previous file and its watch list.
        encoded, watches = encode(diff), encode([])
        env.update(DIRENV_DIFF=encoded, DIRENV_DIR="-" + str(home / "previous"),
                   DIRENV_FILE=str(home / "previous/.envrc"), DIRENV_WATCHES=watches,
                   PLUGIN_VALUE="current", TEST_DIFF=encoded, TEST_WATCHES=watches)
    return env
