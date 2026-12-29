#!/usr/bin/env python3

# test_scoped_dialect_plugins.py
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

"""Exercise scoped and sticky dialects with interactive tools inside a native cjsh session."""

import os
from pathlib import Path
import shutil
import sys
import tempfile
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pty_support import normalize_terminal_output
from test_agent_mode_interactive import COMMAND_OUTPUT_END, PROMPT_INPUT_START, Session


def exercise(binary, group, home):
    tools = group.split("+")
    env = {
        "PATH": os.environ["PATH"],
        "XDG_CACHE_HOME": str(home / "cache"),
        "XDG_DATA_HOME": str(home / "data"),
        "STARSHIP_CONFIG": str(home / "starship.toml"),
        "_ZO_DATA_DIR": str(home / "zoxide"),
        "LC_ALL": "C",
        "TERM": "xterm-256color",
        "PS0": "$(touch inherited-code)",
    }
    (home / "zoxide").mkdir()
    (home / "dir with spaces").mkdir()
    (home / "auto_target").mkdir()
    (home / "starship.toml").write_text('add_newline = false\nformat = "STARMARK"\n')
    (home / "test.omp.json").write_text(
        '{"version":3,"blocks":[{"type":"prompt","alignment":"left","segments":'
        '[{"type":"text","style":"plain","template":"POSHMARK"}]}]}'
    )

    rc_lines = ["PS1='PLAINMARK'"]
    if group == "hooks":
        rc_lines.append(
            r"""render_bash_prompt() { printf 'BSHMARK_%s_%s' "$BASH_PROMPT_MARK" "$(cjshopt dialect status)"; }
NATIVE_PROMPT_MARK=NATIVEMARK
eval --dialect bash "$(cat <<'__BASH_INIT__'
BASH_PROMPT_MARK=expanded
PS1='$(render_bash_prompt)'
PROMPT_COMMAND=('printf "pc=%s:%s;" "$?" "${PIPESTATUS[*]}"')
PS0='$(printf "PS0_RAN:")'
bash_widget() { READLINE_LINE="w_${BASH_VERSINFO[0]}_${RANDOM:+ok}_$(cjshopt dialect status)"; READLINE_POINT=${#READLINE_LINE}; }
bind -x '"\C-t": bash_widget'
bash_comp() { COMPREPLY=("scoped_hit_$(cjshopt dialect status)"); }
complete -F bash_comp mycompcmd
mycompcmd() { printf 'comp:%s\n' "$*"; }
__BASH_INIT__
)"
cjshopt dialect eval posix '
posix_go() { cd "$1"; }
'
cjshopt dialect eval zsh '
zsh_probe() { local ps="${pipestatus[*]}"; local -a a; a=(first second); print -r -- "z=${a[1]}:${ps}"; }
'
chpwd_count=0
native_chpwd() { [[ -d "$PWD" ]] && chpwd_count=$((chpwd_count + 1)); }
hook add chpwd native_chpwd
"""
        )
    else:
        inits = {
            "starship": 'eval --dialect bash "$(starship init bash)"',
            "oh-my-posh": 'eval --dialect bash "$(oh-my-posh init bash --config "$HOME/test.omp.json")"',
            "zoxide_bash": 'eval --dialect bash "$(zoxide init bash)"',
            "zoxide_posix": 'eval --dialect posix "$(zoxide init posix --hook prompt)"',
            "fzf": 'eval --dialect bash "$(fzf --bash)"',
        }
        for name in tools:
            rc_lines.append(inits[name])

    (home / ".cjshrc").write_text("\n".join(rc_lines) + "\n")
    with patch.dict(os.environ, env, clear=True):
        # Launch native cjsh (no --dialect bash flag).
        session = Session(binary, str(home), cwd=str(home), prompt_vars=True)

    checks = 0
    try:
        session.wait_for(PROMPT_INPUT_START, timeout=10)
        if group == "hooks":
            marker = b"BSHMARK_expanded_bash"
        elif "starship" in tools:
            marker = b"STARMARK"
        elif "oh-my-posh" in tools:
            marker = b"POSHMARK"
        else:
            marker = b"PLAINMARK"

        def check(output, expected):
            nonlocal checks
            text = normalize_terminal_output(bytes(output))
            if expected not in text or b"cjsh:" in text or b"configuration issue" in text:
                raise AssertionError(f"{group} expected {expected!r} in {text[-1600:]!r}")
            checks += 1

        def run(command, expected, prompt=marker):
            start = len(session.output)
            session.run_command(command)
            end = session.output.index(COMMAND_OUTPUT_END, start)
            check(session.output[end:], prompt)
            check(session.output[start:], expected)

        def send_keys_and_wait(keys, expected, label):
            nonlocal checks
            start = len(session.output)
            session.write(keys)
            session.wait_for_next_prompt(start)
            text = normalize_terminal_output(bytes(session.output[start:]))
            if expected not in text:
                raise AssertionError(f"{label} expected {expected!r} in {text[-1200:]!r}")
            checks += 1

        check(session.output, marker)
        # Main session must remain native cjsh with RANDOM unset and autocd active.
        run(b'printf "mode=%s/%s" "$(cjshopt dialect status)" "${RANDOM-unset}"', b"mode=cjsh/unset")
        run(b"auto_target", b"")
        run(b'printf "auto=%s" "${PWD##*/}"', b"auto=auto_target")
        run(b"cd ..", b"")

        if group == "hooks":
            run(b"true | false", b"pc=1:0 1;")
            # Verify zsh_probe ran with 1-based indexing and pipestatus from true | false.
            run(b"zsh_probe", b"z=first:0 1")
            run(b'printf "ok"', b"PS0_RAN:")
            # Sticky posix function calling cd still triggers native cjsh chpwd hook.
            run(b'posix_go auto_target; printf "chpwd=%s" "$chpwd_count"', b"chpwd=3")
            run(b"cd ..", b"")
            # Scoped posix errexit aborts only the scoped call, not the interactive cjsh session.
            run(b"cjshopt dialect eval posix 'set -e; false; echo nope'; printf 'alive=%s' \"$?\"", b"alive=1")
            # Each callback must restore the session before the next command.
            for _ in range(2):
                send_keys_and_wait(b"echo \x14\r", b"w_5_ok_bash", "sticky bash bind -x")
                run(b'printf "after-bind=%s" "$(cjshopt dialect status)"', b"after-bind=cjsh")
                send_keys_and_wait(b"mycompcmd sc\t\r", b"comp:scoped_hit_bash",
                                   "sticky bash complete -F")
                run(b'printf "after-complete=%s" "$(cjshopt dialect status)"', b"after-complete=cjsh")
            # A scalar write replaces element zero of the Bash prompt array.
            prompt_command = b"""PROMPT_COMMAND='printf "prompt-mode=%s;" "$(cjshopt dialect status)"'"""
            run(b"cjshopt dialect bash --sticky; " + prompt_command + b"; cjshopt dialect cjsh",
                b"prompt-mode=bash;")
            run(b"cjshopt dialect zsh { " + prompt_command + b"; }", b"prompt-mode=zsh;")
            run(prompt_command, b"prompt-mode=cjsh;")
            run(b"""cjshopt dialect eval zsh 'PROMPT_COMMAND[1]="echo zprompt=\\$(cjshopt dialect status)"'""",
                b"zprompt=zsh")
            run(b'printf "session=%s" "$(cjshopt dialect status)"', b"session=cjsh")
            # Reassigning PS1 outside a scoped dialect clears its sticky Bash tag.
            run(b"PS1='${NATIVE_PROMPT_MARK}'", b"", prompt=b"NATIVEMARK")
            run(b'printf "still=%s" "$(cjshopt dialect status)"', b"still=cjsh", prompt=b"NATIVEMARK")

        if "zoxide_bash" in tools or "zoxide_posix" in tools:
            run(b"cd 'dir with spaces'", marker)
            run(b"cd ..", marker)
            run(b"z spaces", marker)
            run(b'printf "jump=%s" "${PWD##*/}"', b"jump=dir with spaces")
            run(b"z -", marker)
            run(b'printf "back=%s" "$PWD"', b"back=" + os.fsencode(home))

        if "starship" in tools:
            run(b"true | false", marker)
            run(b'printf "probe=%s:%s" "$STARSHIP_CMD_STATUS" "${STARSHIP_PIPE_STATUS[*]}"', b"probe=1:0 1")
            run(b'printf "key=%s" "${#STARSHIP_SESSION_KEY}"; [[ $STARSHIP_SESSION_KEY != 0000000000000000 ]] && echo valid', b"key=16valid")

        if "oh-my-posh" in tools:
            run(b"true | false", marker)
            run(b'printf "probe=%s:%s" "$_omp_status" "${_omp_pipestatus[*]}"', b"probe=1:0 1")
            run(b'printf "timed=%s" "$_omp_no_status"', b"timed=false")

        if "fzf" in tools:
            run(b'bind -X | grep -q "fzf-file-widget" && complete -p fzf | grep -q "_fzf_opts_completion" && echo FZF_OK', b"FZF_OK")
            session.run_command(b"__fzf_select__() { printf 'picked.txt '; }")
            send_keys_and_wait(b"echo \x14\r", b"picked.txt", "native cjsh fzf Ctrl-T")
            session.run_command(b"fzf() { printf 'FZF_OPT:%s\\n' \"$*\"; }")
            send_keys_and_wait(b"fzf --heig\t\r", b"FZF_OPT:--height", "native cjsh fzf Tab completion")

        if any(home.rglob("inherited-code")):
            raise AssertionError("The shell executed PS0 from the environment.")
    finally:
        session.close()
    print(f"CJSH_TEST_COUNTS passed={checks + 1} failed=0 skipped=0")


if __name__ == "__main__":
    binary, group = sys.argv[1:]
    required = {
        "starship": "starship",
        "oh-my-posh": "oh-my-posh",
        "zoxide_bash": "zoxide",
        "zoxide_posix": "zoxide",
        "fzf": "fzf",
    }
    for name in group.split("+"):
        if name in required and not shutil.which(required[name]):
            print(f"SKIP: Install {required[name]} to test scoped {group}.")
            sys.exit(77)
    with tempfile.TemporaryDirectory(prefix="cjsh-scoped-plugin-") as tmp:
        exercise(str(Path(binary).resolve()), group, Path(tmp).resolve())
