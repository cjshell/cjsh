#!/usr/bin/env python3

# startup.py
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


"""Compare Dash startup arguments, input streams and environment variables."""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
from pathlib import Path
import shlex
import signal
import sys
import tempfile

from differential import check_reference, report, run_invocation, summary


@dataclass(frozen=True)
class Invocation:
    args: tuple[str, ...]
    stdin: bytes = b""
    argv0: str = "dash"
    env: dict[str, str | None] = field(default_factory=dict)
    files: dict[str, bytes] = field(default_factory=dict)
    ignore_signal: int | None = None
    terminal: bool = False
    regular_input: bool = False
    descriptor_limit: int | None = None


ARGS = r"""printf 'zero=<%s> argc=%s flags=<%s>\n' "$0" "$#" "$-"
for arg do printf 'arg=<%s>\n' "$arg"; done"""
INPUT = (ARGS + "\n").encode()
OPERANDS = ("one", "two words", "", "-x", "--", "tail")
FLAGS = 'echo "flags=<$->"'
BOTH = 'v=command; echo "$v:$0:$#:$-"; echo "$v" >order'
AFTER = b'echo "stdin:$v:$0:$#:$-"; echo stdin >>order\n'
ENVIRONMENT = r"""printf '<%s>\n' "${PATH-unset}" "${SHELL-unset}" "${SHLVL-unset}" \
    "${USER-unset}" "${LOGNAME-unset}" "${_-unset}" "${OLDPWD-unset}" \
    "${LINENO-unset}" "${CJSH_VERSION-unset}" "${POSIXLY_CORRECT-unset}" \
    "${OPTIND-unset}" "${OPTARG-unset}" "${IFS-unset}" "${PS1-unset}" \
    "${PS2-unset}" "${PS4-unset}" "${ENV-unset}"
export -p"""
PROFILE = b'echo "env:$0:$#:$-"\necho env >>order\nv=loaded\n'
PROFILES = {
    "startup": PROFILE,
    "rc file": PROFILE,
    ".profile": b"echo profile >>order\n",
    ".cjshrc": b"echo cjshrc >>order\n",
    ".bashrc": b"echo bashrc >>order\n",
    ".zshrc": b"echo zshrc >>order\n",
}
BOOT = 'echo "body:${v-unset}:$0:$#:$-"; echo body >>order'
BOOT_ENV = {"ENV": "$HOME/startup", "PS1": "prompt> ", "PS2": "more> "}


CASES = {
    "return before stdin": Invocation(("-sc", "return 4; echo tail"), b'echo first-$?; echo skip\necho after\n'),
    "return before empty stdin": Invocation(("-isc", "return 4; echo tail")),
    "return before empty line": Invocation(("-isc", "return 4; echo tail"), b'\necho after\n'),
    "return before comment": Invocation(("-sc", "return 4; echo tail"), b'# note\necho after\n'),
    "return before condition": Invocation(("-sc", "return 4; echo tail"), b'if :; then echo yes; fi\necho after\n'),
    "return after false": Invocation(("-isc", "false; return"), b'echo first-$?\necho after\n'),
    "return before unterminated line": Invocation(("-sc", "return 4"), b'echo first-$?; echo skip'),
    "read before a command on standard input": Invocation(
        ("-s",), b'read -r value\ninput line\nprintf "%s\\n" "$value"\n'),
    "buffered input read": Invocation((), b'read v\necho hi\necho "v=$v"\n'),
    "buffered input read explicit": Invocation(("-s",), b'read v\necho hi\necho "v=$v"\n'),
    "buffered input command": Invocation(("-c", 'read v; echo "v=$v"'), b"input\n"),
    "interactive file read": Invocation(("-i", "runfile"), b"one\ntwo\n",
                                        files={"runfile": b'read v\necho hi\necho "v=$v"\n'}),
    "interactive file continuation": Invocation(("-i", "runfile"),
                                               files={"runfile": b'if :; then\necho yes\nfi\n'}),
    "interactive file prompt": Invocation(("-i", "runfile"), env={"PS1": "<$x> "},
                                         files={"runfile": b'x=1\necho "$x"\nx=2\n'}),
    "interactive command nounset": Invocation(("-ic", 'set -u; echo before; echo "$missing"; echo after\necho next\n')),
    "interactive command bad expansion": Invocation(("-ic", 'echo before; echo "${m^^}"\necho next\n')),
    "interactive command syntax": Invocation(("-ic", 'echo before\necho (\necho next\n')),
    "interactive command arithmetic": Invocation(("-ic", 'echo before; echo "$((1/0))"\necho next\n')),
    "command": Invocation(("-c", ARGS)),
    "invocation name": Invocation(("-c", ARGS), argv0="custom-shell"),
    "invocation path": Invocation(("-c", ARGS), argv0="some/path/launcher"),
    "explicit command name": Invocation(("-c", ARGS, "with spaces", *OPERANDS)),
    "empty command name": Invocation(("-c", ARGS, "", *OPERANDS)),
    "empty command": Invocation(("-c", "", "name"), b"echo unexpected\n"),
    "command input": Invocation(("-c", 'read v; echo "$v"'), b"first\nsecond\n"),
    "command boundary": Invocation(("-c", "--", ARGS, "--", *OPERANDS)),
    "command short boundary": Invocation(("-c", "-", ARGS, "script")),
    "stdin": Invocation((), INPUT),
    "stdin name": Invocation(("-s", *OPERANDS), INPUT, argv0="launcher"),
    "stdin double dash": Invocation(("-s", "--", "-e", *OPERANDS), INPUT),
    "stdin single dash": Invocation(("-s", "-", "-e", *OPERANDS), INPUT),
    "stdin lone plus": Invocation(("+",), INPUT),
    "stdin with no newline": Invocation(("-s",), INPUT.rstrip(b"\n")),
    "command with stdin": Invocation(("-cs", BOTH, "mixed", *OPERANDS), AFTER),
    "stdin with command": Invocation(("-sc", BOTH, "mixed", *OPERANDS), AFTER),
    "empty stdin after false": Invocation(("-cs", "false")),
    "comment stdin after false": Invocation(("-cs", "false"), b"# nothing\n"),
    "blank stdin after false": Invocation(("-cs", "false"), b"\n"),
    "ignore eof mixed": Invocation(("-Ics", "false"), b"echo ok\n"),
    "ignore eof mixed empty": Invocation(("-Ics", "false")),
    "ignore eof on script failure": Invocation(("-I", "absent")),
    "ignore eof on script syntax": Invocation(("-I", "script"), files={"script": b"if then\n"}),
    "ignore eof on stdin syntax": Invocation(("-I",), b"if then\n"),
    "ignore eof on empty input": Invocation(("-I",)),
    "automatic stdin after plus": Invocation(("+s",), INPUT),
    "automatic stdin after named plus": Invocation(("+o", "stdin"), INPUT),
    "explicit modes before option query": Invocation(("+i", "+s", "-o"), INPUT),
    "explicit modes before reusable query": Invocation(("+i", "+s", "+o"), INPUT),
    "named modes before option query": Invocation(("+o", "interactive", "+o", "stdin", "-o"), INPUT),
    "repeated modes before option query": Invocation(("+i", "-i", "+s", "-s", "+i", "-o"), INPUT),
    "option query in bundle": Invocation(("-of",), INPUT),
    "option query after flag": Invocation(("-eo",), INPUT),
    "stdin after false": Invocation(("-s", "-c", "false"), b'echo "status=$?"\n'),
    "stdin after parameter change": Invocation(
        ("-cs", 'set -- a "b c"; f() { echo "function:$1"; }', "mixed"),
        INPUT + b'f "$2"\n',
    ),
    "stdin after errexit": Invocation(("-ecs", "false"), b"echo unexpected\n"),
    "stdin after exit": Invocation(("-cs", "exit 9"), b"echo unexpected\n"),
    "file operands": Invocation(("script", *OPERANDS), files={"script": INPUT}),
    "file dash name": Invocation(("--", "-file", *OPERANDS), files={"-file": INPUT}),
    "file path": Invocation(("./script", *OPERANDS), files={"script": INPUT}),
    "file after stdin cancellation": Invocation(("-s", "+s", "script"), INPUT, files={"script": INPUT}),
    "file after plus": Invocation(("+", "script"), files={"script": INPUT}),
    "file input": Invocation(("script",), b"input\n", files={"script": b'read x; echo "$x"\n'}),
    "monitor on and off": Invocation(("-m", "+m", "-c", FLAGS)),
    "monitor disabled": Invocation(("-i", "+m", "-c", FLAGS)),
    "monitor builtin": Invocation(("-c", 'set -m; echo "$-"; set +m; echo "$-"')),
    "script directory": Invocation((".",)),
    "interactive continuation": Invocation(("-is",), b"if true\nthen echo yes\nfi\n", env=BOOT_ENV),
    "missing file": Invocation(("absent",)),
    "missing command": Invocation(("-c",)),
    "missing command in bundle": Invocation(("-ec",)),
    "missing command after boundary": Invocation(("-c", "--")),
    "options after c": Invocation(("-c", "-e", ARGS, "command")),
    "bundled c": Invocation(("-ceuf", ARGS, "command")),
    "bundled flags": Invocation(("-abCefu", "-c", ARGS)),
    "plus bundle": Invocation(("-euf", "+ef", "-c", FLAGS)),
    "repeated c": Invocation(("-c", "-c", ARGS, *OPERANDS)),
    "plus c": Invocation(("+c", ARGS), INPUT),
    "disable stdin": Invocation(("+s", "-c", ARGS)),
    "noexec command": Invocation(("-nc", "echo unexpected >output")),
    "noexec stdin": Invocation(("-n",), b"echo unexpected >output\n"),
    "noexec file": Invocation(("-n", "script"), files={"script": b"echo unexpected >output\n"}),
    "noexec syntax": Invocation(("-nc", "if then\n")),
    "noexec disabled": Invocation(("-n", "+n", "-c", "echo executed >output")),
    "trace command": Invocation(("-xc", 'v=abc; echo "$v" >trace; cat trace')),
    "trace stdin": Invocation(("-x",), b'v=abc\necho "$v"\n'),
    "trace arguments": Invocation(("-xc", """x='a b'; echo "$x" '' 'a*b'""")),
    "trace prefix": Invocation(("-xc", 'echo "a b"'), env={"PS4": "trace> "}),
    "verbose command": Invocation(("-vc", "echo word\necho next\n")),
    "verbose stdin": Invocation(("-v",), b"# note\necho word\n"),
    "verbose file": Invocation(("-v", "script"), files={"script": b"# note\necho word\n"}),
    "monitor pipe": Invocation(("-mc", FLAGS)),
    "ignore eof": Invocation(("-Ic", FLAGS)),
    "emacs": Invocation(("-Ec", FLAGS)),
    "vi": Invocation(("-Vc", FLAGS)),
    "privileged": Invocation(("-pc", FLAGS)),
    "interactive disabled": Invocation(("-i", "+i", "-c", FLAGS)),
    "option name": Invocation(("-o", "errexit", "-c", FLAGS)),
    "option disabled": Invocation(("-eu", "+o", "errexit", "-c", FLAGS)),
    "attached option": Invocation(("-oerrexit", "-c", FLAGS)),
    "option abbreviation": Invocation(("-o", "errex", "-c", FLAGS)),
    "option listing": Invocation(("-o",), INPUT),
    "partial option listing": Invocation(("-e", "+f", "-o"), INPUT),
    "reusable option listing": Invocation(("+o",), INPUT),
    "option without name": Invocation(("-o", "", "-c", FLAGS)),
    "option followed by command": Invocation(("-o", "-c", FLAGS)),
    "option pipefail": Invocation(("-o", "pipefail", "-c", FLAGS)),
    "option posix": Invocation(("-o", "posix", "-c", FLAGS)),
    "option interactive": Invocation(("-o", "interactive", "-c", FLAGS)),
    "option privileged": Invocation(("-o", "privileged", "-c", FLAGS)),
    "option editors": Invocation(("-o", "vi", "-o", "emacs", "-c", FLAGS)),
    "option nolog": Invocation(("-o", "nolog", "-c", "set -o")),
    "option debug": Invocation(("-o", "debug", "-c", "set -o")),
    "option stdin": Invocation(("-o", "stdin", "-c", BOTH), AFTER),
    "option unknown": Invocation(("-o", "no-such-option", "-c", FLAGS)),
    "unknown short option": Invocation(("-z", "-c", FLAGS)),
    "unknown plus option": Invocation(("+z", "-c", FLAGS)),
    "unknown bundle": Invocation(("-efz", "-c", FLAGS)),
    "unknown long option": Invocation(("--not-a-shell-option", "-c", FLAGS)),
    "unknown option name": Invocation(("-z",), argv0="custom-shell"),
    "unsupported hash flag": Invocation(("-h", "-c", FLAGS)),
    "unsupported keyword flag": Invocation(("-k", "-c", FLAGS)),
    "default environment": Invocation(("-c", ENVIRONMENT)),
    "missing path": Invocation(("-c", ENVIRONMENT), env={"PATH": None}),
    "empty path": Invocation(("-c", ENVIRONMENT), env={"PATH": ""}),
    "empty identity": Invocation(("-c", ENVIRONMENT), env={"SHELL": "", "SHLVL": "", "_": ""}),
    "inherited identity": Invocation(("-c", ENVIRONMENT), env={
        "USER": "user", "LOGNAME": "login", "SHELL": "/bin/false", "SHLVL": "8",
        "_": "inherited", "OLDPWD": "/old", "CJSH_VERSION": "keep", "LINENO": "12",
    }),
    "inherited shell state": Invocation(("-c", ENVIRONMENT), env={
        "OPTIND": "9", "OPTARG": "word", "IFS": ",", "POSIXLY_CORRECT": "0",
        "PS1": "primary> ", "PS2": "continue> ", "PS4": "trace> ",
    }),
    "inherited zero index": Invocation(("-c", 'echo "$OPTIND"'), env={"OPTIND": "0"}),
    "inherited invalid index": Invocation(("-c", "echo unexpected"), env={"OPTIND": "bad"}),
    "inherited negative index": Invocation(("-c", "echo unexpected"), env={"OPTIND": "-1"}),
    "inherited large index": Invocation(("-c", "echo unexpected"), env={"OPTIND": "2147483648"}),
    "empty prompts": Invocation(("-c", ENVIRONMENT), env={"PS1": "", "PS2": "", "PS4": ""}),
    "empty shell state": Invocation(("-c", ENVIRONMENT), env={
        "PS1": "", "PS2": "", "PS4": "", "OPTIND": "", "OPTARG": "", "IFS": "",
    }),
    "working directory dot": Invocation(("-c", 'echo "$PWD"; pwd; mkdir dir; cd dir; pwd'), env={"PWD": "{cwd}/./"}),
    "working directory parent": Invocation(("-c", 'echo "$PWD"; pwd; pwd -P'), env={"PWD": "{cwd}/../work"}),
    "working directory repeated slash": Invocation(("-c", 'echo "$PWD"; pwd; mkdir dir; cd dir; pwd'), env={"PWD": "{cwd}///"}),
    "working directory relative": Invocation(("-c", 'echo "$PWD"; pwd'), env={"PWD": "."}),
    "working directory wrong inode": Invocation(("-c", 'echo "$PWD"; pwd'), env={"PWD": "{cwd}/.."}),
    "invalid working directory": Invocation(("-c", 'echo "$PWD"; pwd'), env={"PWD": "/absent"}),
    # A login shell can read /etc/profile. Keep these probes inside the temporary home.
    "command profile": Invocation(("-c", BOOT), env=BOOT_ENV, files=PROFILES),
    "file profile": Invocation(("script",), env=BOOT_ENV,
                               files={**PROFILES, "script": BOOT.encode() + b"\n"}),
    "stdin profile": Invocation(("-s",), BOOT.encode() + b"\n", env=BOOT_ENV, files=PROFILES),
    "interactive command profile": Invocation(("-ic", BOOT, "arg0", "arg1"),
                                              env=BOOT_ENV, files=PROFILES),
    "interactive stdin profile": Invocation(("-is",), BOOT.encode() + b"\n",
                                            env=BOOT_ENV, files=PROFILES),
    "interactive privileged profile": Invocation(("-ipc", BOOT), env=BOOT_ENV, files=PROFILES),
    "interactive relative profile": Invocation(("-ic", BOOT), env={"ENV": "./startup"},
                                               files=PROFILES),
    "interactive quoted path": Invocation(("-ic", BOOT), env={"ENV": "${HOME}/rc file"},
                                         files=PROFILES),
    "interactive missing profile": Invocation(("-ic", BOOT), env={"ENV": "$HOME/absent"},
                                              files=PROFILES),
    "interactive empty profile": Invocation(("-ic", BOOT), env={"ENV": ""}, files=PROFILES),
}

for label, text in (
    ("read", 'read line\necho next\necho "<$line>"\n'),
    ("external", 'cat\necho next\n'),
    ("function", 'f() { read line; }\nf\necho next\necho "<$line>"\n'),
    ("closed", 'exec <&-\necho after\n'),
    ("nul", 'echo be\0fore\nread line\necho n\0ext\necho "<$line>"\n'),
    ("buffer boundary", 'read line\n#' + 'x' * 8192 + '\necho "length=${#line}"\n'),
):
    CASES[f"regular stdin {label}"] = Invocation(("-s",), text.encode(), regular_input=True)

for label, text in (
    ("first error", ":\nfoo\nif then\nignored\n"),
    ("incomplete", ":\ncat <<EOF\nfoo\nEOF\nif (\n"),
    ("unclosed document", ":\ncat <<END\nopen\n"),
    ("failed group", ":\nif true; then\necho )\nfi\nignored\n"),
    ("not terminated", "echo ok"),
    ("empty", "# ignore\n\n \n"),
    ("multiple", "echo x\n\necho ok\n"),
    ("no final newline", "echo x\n\necho ok"),
    ("unclosed quote", ":\n:\necho '\nx\n"),
):
    for flags in ("-n", "-nv", "-v"):
        prefix = f"syntax stream {label} {flags}"
        CASES[prefix + " stdin"] = Invocation((flags,), text.encode())
        CASES[prefix + " file"] = Invocation((flags, "script"), files={"script": text.encode()})
        CASES[prefix + " command"] = Invocation((flags + "c", text))

for label, env_value in (
    ("literal", "./startup"),
    ("parameter", "$HOME/startup"),
    ("quoted", '"$HOME/startup"'),
    ("command", "$(printf ./startup)"),
    ("backquote", "`printf ./startup`"),
    ("parameter default", "${missing:-./startup}"),
    ("parameter undefined", "${missing:?bad}"),
    ("arithmetic", "./startup$((1+1))"),
    ("arithmetic invalid", "$((1/0))"),
    ("tilde", "~/startup"),
    ("escaped", "./start\\up"),
    ("glob", "./start*"),
):
    for home in ("{cwd}", None):
        key = f"startup expansion {label} {'with' if home else 'without'} home"
        CASES[key] = Invocation(("-ic", "echo main"), env={"ENV": env_value, "HOME": home},
                                 files={"startup": b"echo sourced\n", "startup2": b"echo math\n"})

for label, value in (
    ("command", "$(echo ./startup)"),
    ("backquote", "`echo ./startup`"),
    ("assign", "${x:=./startup}"),
    ("undefined", "${x:?bad}"),
    ("open command", "$(echo ./startup"),
    ("empty result", "$(exit 7)"),
    ("failed command", "$(echo ./startup; exit 4)"),
    ("missing command", "$(foo_unavailable)"),
    ("open parameter", "${x"),
    ("open backquote", "`echo ./startup"),
    ("arithmetic", "$((1+2))"),
    ("open arithmetic", "$((1+2)"),
    ("division", "$((1/0))"),
    ("nested", "${x:-$(printf ./startup)}"),
    ("nested backquote", "${x:-`printf ./startup`}"),
    ("trailing newlines", r'$(printf "./startup\n\n")'),
    ("escaped", r"\$HOME/startup"),
    ("conditional", "${x:+$(echo unexpected >&2)}"),
    ("literal", "echo bad >effect"),
    ("space", "$(echo './startup file')"),
    ("separator", "$(printf './startup;echo unsafe')"),
    ("multi-line", "$(printf './startup\nfile')"),
):
    CASES[f"startup status {label}"] = Invocation(
        ("-ic", "echo result=$? x=$x; a=test; echo assigned=$? x=$x", "custom"),
        env={"ENV": value}, files={"startup": b"echo init=$?\nfalse\n", "3": b"echo math\n",
                                  "startup file": b"echo with-space\n",
                                  "startup\nfile": b"echo with-newline\n"})

# Keep only standard descriptors, then allow one pipe and one previous input.
for label, body, limits in (
    ("subshell", "(echo child)", (3, 4, 5)),
    ("background", "(echo bg)& wait", (3, 4)),
    ("file", "(echo sub) >/dev/null", (3, 4, 5)),
    ("duplicate", "(echo child >&2)", (3, 4, 11)),
    ("closed output", "exec 1>&-; (echo child)", (11, 12, 14, 18)),
    ("closed error", "exec 2>&-; (echo child >&2)", (11, 18)),
    ("two stages", "echo hello | cat", (3, 4, 5, 6)),
    ("three stages", "echo hello | cat | cat", (4, 5, 6, 7)),
    ("four stages", "echo hello | cat | cat | cat", (5, 6, 8)),
    ("nested pipeline", "(echo hello | cat)", (3, 5)),
    ("conditional", "if echo hi | cat; then echo good; fi", (4, 5)),
    ("trap", "trap 'echo bye' EXIT; echo hi | cat", (4, 5)),
    ("substitution", "v=$(echo data); echo $v", (3, 4, 5, 6)),
    ("argument", 'echo "$(echo data)"', (4, 5)),
    ("external", "(echo one); (echo two >&2); cat </dev/null", (3, 4, 10, 11)),
):
    for limit in limits:
        script = f"ulimit -n {limit}; {body}\necho after\n"
        CASES[f"descriptor limit stdin {label} {limit}"] = Invocation((), script.encode(), descriptor_limit=limit)
        CASES[f"descriptor limit command {label} {limit}"] = Invocation(("-c", script), descriptor_limit=limit)

for label, body, limits in (
    ("file", "/bin/echo test >output", (3, 4, 10, 11)),
    ("error", "/bin/echo test >&2", (3, 4, 11)),
    ("multiple", "/bin/echo test 3>&1 >output", (4, 5, 11)),
    ("missing", "missingcommand </dev/null", (4, 11)),
    ("child", "(cat </dev/null)", (4, 11)),
    ("group", "(cat) </dev/null", (4, 11)),
    ("prefix", "a=1 cat </dev/null", (4, 11)),
    ("negated", "! cat </dev/null", (4, 11)),
    ("first stage", "cat </dev/null | cat", (5, 11)),
    ("last stage", "echo data | cat </dev/null", (5, 11)),
    ("capture", "x=$(cat </dev/null)", (5, 11)),
    ("background", "cat </dev/null & wait $!", (4, 11)),
    ("replace", "exec cat </dev/null", (4, 11)),
):
    for limit in limits:
        script = f"ulimit -n {limit}; {body}; echo status=$?\necho after\n"
        CASES[f"descriptor limit program {label} {limit}"] = Invocation(("-c", script), descriptor_limit=limit)

for command in (":", "echo go", "/bin/echo go", "exec", "(echo go)"):
    for redirect in ("4>out", "4</dev/null", "4>&1", "4<&0", "4<>out", "4>>out", "4>|out"):
        script = f"ulimit -n 4; {command} {redirect}; echo status=$?; echo ok >&4; echo after=$?"
        CASES[f"descriptor limit target {command} {redirect}"] = Invocation(("-c", script), descriptor_limit=4)

for label, body in (
    ("descriptor", "ulimit -n 11; . ./inner; echo rc=$?"),
    ("command failure", "echo first\nno_such_command\necho next"),
    ("syntax error", "echo start\nif then\nfi"),
    ("arithmetic error", "echo $((1/0))\necho next"),
    ("parameter error", "echo ${x:?bad}\necho next"),
    ("substitution error", "echo ${x^^}\necho next"),
    ("nested syntax", ". ./bad\necho next"),
    ("nested return", ". ./early\necho nested=$?"),
    ("false", "false\necho next"),
    ("set e", "set -e\nfalse\necho next"),
    ("return", "echo before\nreturn 7\necho after"),
    ("exit", "echo before\nexit 7\necho after"),
):
    CASES[f"startup file {label}"] = Invocation(
        ("-ic", 'echo main=$?'), env={"ENV": "./startup"},
        files={"startup": (body + "\n").encode(), "inner": b"echo loaded\n",
               "bad": b"echo (\necho hidden\n", "early": b"return 9\necho hidden\n"})

for label, action in (
    ("substitution", "x=$(f hi); echo result=$?:$x"),
    ("substitution file", "x=$(f hi <p/f); echo result=$?:$x"),
    ("backquote", "x=`f hi`; echo result=$?:$x"),
    ("group", "(f hi); echo result=$?"),
    ("variable", 'cmd=f; x=$("$cmd" hi); echo result=$?:$x'),
):
    code = ("mkdir p q; echo 'f() { echo loaded:$1; }' >p/f; "
            "ln -s /bin/false q/f; PATH=p%func:q:/bin; " + action)
    for option in ("-m", "+m"):
        CASES[f"terminal path {label} {option}"] = Invocation(
            (option, "-c", code), terminal=True)

for label, command in (
    ("absolute", "exec /missing_cjsh_command"),
    ("relative", "exec ./missing_cjsh_command"),
    ("search", "exec missing_cjsh_command"),
    ("directory", "exec ./"),
    ("denied", "exec ./plain"),
    ("prefix", "command exec ./missing_cjsh_command"),
    ("bad option", "exec -bad"),
    ("redirect", "exec >absent/file"),
):
    for mode, args in (("input", ("-i", "+m")), ("command", ("-ic", command)),
                       ("script", ("-i", "main"))):
        script = (command + "\necho next=$?\n").encode()
        files = {"plain": b"echo plain\n"}
        if mode == "script":
            files["main"] = script
        CASES[f"startup exec {mode} {label}"] = Invocation(
            args, script if mode == "input" else b"echo after=$?\n", files=files)

# A failed command string can resume at standard input. A file retains its own input.
for name, command in (
    ("false", "false"),
    ("missing", "missing_cjsh_test_command"),
    ("return", "return 2"),
    ("interrupt", 'kill -s INT "$$"'),
    ("status 130", "(exit 130)"),
    ("exit", "exit 2"),
    ("option", "set -o wrong"),
    ("errexit", "set -e; false"),
    ("nounset", "set -u; echo $x"),
    ("null", "echo ${x:?oops}"),
    ("substitution", "echo ${x^^}"),
    ("arithmetic", "echo $((1/0))"),
    ("syntax", "echo ("),
    ("readonly", "readonly x=1; x=2"),
    ("special", ": >absent/output"),
    ("regular", "echo >absent/output"),
    ("eval syntax", 'eval "echo ("'),
    ("eval parameter", "eval 'echo ${x:?oops}'"),
    ("function error", "f() { echo ${x:?oops}; }; f"),
    ("shift", "shift"),
    ("read", "read x"),
):
    text = f"echo line1\n{command}\necho line3\n"
    more = b'echo "retry:$?:$-"\necho after\n'
    CASES[f"recover command {name}"] = Invocation(("-ic", text), more)
    CASES[f"recover command stdin {name}"] = Invocation(("-isc", text), more)
    CASES[f"recover stdin {name}"] = Invocation(("-i",), text.encode() + more)
    CASES[f"recover file {name}"] = Invocation(("-i", "runfile"), more, files={"runfile": text.encode()})


for name in ("TERM", "INT", "HUP", "PIPE", "RTMIN", "RTMAX"):
    number = getattr(signal, "SIG" + name, None)
    if number is None:
        continue
    for label, action in (("set", "'echo caught'"), ("reset", "-")):
        command = f'trap {action} {name}; trap; kill -{name} "$$"; echo alive'
        CASES[f"inherited ignore {label} {name}"] = Invocation(("-c", command), ignore_signal=number)


# The final line lacks a newline in each of these inputs.
for label, substitution in (("command", "$(echo sub)"), ("backquote", "`echo sub`")):
    text = f"PS4='+{substitution} '; set -x; :; echo after".encode()
    CASES["trace eof stdin " + label] = Invocation((), text)
    CASES["trace eof file " + label] = Invocation(("runfile",), files={"runfile": text})
    CASES["trace eof source " + label] = Invocation(("-c", ". ./runfile"), files={"runfile": text})


# Run each signal in a new session. Disable job control to isolate trap behavior.
for name in ("USR1", "TERM", "HUP", "INT", "QUIT", "PIPE", "URG"):
    number = getattr(signal, "SIG" + name, None)
    if number is None:
        continue
    for option in ("-i", "+i"):
        for initial, ignored in (("default", None), ("inherited", number)):
            for label, action in (
                ("keep", ":"),
                ("reset", f"trap - {name}"),
                ("handler", f"trap 'echo caught' {name}"),
                ("ignore", f"trap '' {name}"),
            ):
                text = f'{action}\nkill -s {name} "$$"\necho survived-$?\n'
                key = f"signal {option} {name} {initial} {label}"
                CASES[key + " command"] = Invocation((option, "+m", "-c", text),
                                                    ignore_signal=ignored)
                CASES[key + " stdin"] = Invocation((option, "+m"), text.encode(),
                                                  ignore_signal=ignored)


# Monitor mode can use a controlling terminal while all streams use pipes.
for options in (("-im",), ("-m",), ("+m",)):
    for name in ("TERM", "INT", "QUIT", "PIPE", "XFSZ"):
        child = f"/bin/sh -c 'kill -s {name} \"$$\"'"
        for location, text in (
            ("single", child),
            ("redirected", child + " >/dev/null"),
            ("left", child + " | true"),
            ("right", "true | " + child),
            ("wait", child + " & wait $!"),
            ("wait all", child + " & wait"),
        ):
            script = f"ulimit -c 0; {text}; echo status=$?; exit 0"
            key = f"terminal signal {options[0]} {name} {location}"
            CASES[key] = Invocation((*options, "-c", script), terminal=True)

for options in (("-m",), ("-im",), ("-i", "+m"), ("+m",)):
    label = " ".join(options)
    for name in ("TSTP", "TTIN", "TTOU"):
        check = f"import signal as s; print(s.getsignal(s.SIG{name}) == s.SIG_IGN)"
        child = f"{shlex.quote(sys.executable)} -c {shlex.quote(check)}"
        number = getattr(signal, "SIG" + name)
        for action, trap in (("keep", ":"), ("clear", f"trap - {name}"),
                             ("handler", f"trap 'echo caught' {name}"), ("ignore", f"trap '' {name}")):
            script = f"{trap}; {child}; set -m; {child}; set +m; {child}"
            key = f"terminal inherited {label} {name} {action}"
            CASES[key] = Invocation((*options, "-c", script), ignore_signal=number, terminal=True)
            if options[0] in ("-m", "-im"):
                body = f"{trap}; (exec {child}); x=$(exec {child}); echo $x"
                CASES[f"child stop {label} {name} {action}"] = Invocation(
                    (*options, "-c", body), ignore_signal=number, terminal=True)
        script = f"trap '' {name}; {child}; set -m; {child}; set +m; {child}; trap - {name}; {child}"
        CASES[f"terminal reset {label} {name}"] = Invocation(
            (*options, "-c", script), ignore_signal=number, terminal=True)
    # Keep the child and the probe on the same input line. The next prompt
    # can then report the result before the shell reads the wait command.
    finished = 'exit 17 & p=$!; while kill -0 "$p" 2>/dev/null; do :; done'
    for name, script in (
        ("notice consumed", finished + '\nwait "$p"'),
        ("notice listed", finished + '\njobs\nwait "$p"'),
        ("notice pending", finished + '; wait "$p"'),
        ("background input", 'tail -n 1 & wait\necho first\necho second'),
        ("wait", "exit 11& wait $!"),
        ("wait all", "exit 11& wait"),
        ("jobs", "exit 11& wait $!; jobs; wait $!"),
        ("wait twice", "exit 11& wait $!; wait $!"),
        ("next wait", "exit 11& wait $!\nwait $!"),
        ("next jobs", "exit 11& wait $!\njobs\nwait $!"),
        ("unknown", "exit 11& wait $! $$"),
        ("terminated", """sh -c 'kill -s TERM "$$"' & wait $!"""),
        ("bg disabled", "exit 11& set +m; bg; echo bg:$?; wait $!"),
        ("fg disabled", "exit 11& set +m; fg; echo fg:$?"),
    ):
        CASES[f"terminal jobs {label} {name}"] = Invocation(options, (script + "\n").encode(),
                                                           terminal=True)

    # A name selects the first stage of a job that starts under job control.
    for name, script in (
        ("words", "exit 11& wait '%exit 1'; echo $?"),
        ("empty substring", "exit 11& wait '%?'; echo $?"),
        ("first stage", "true | exit 11& wait '%?rue'; echo $?"),
        ("later stage", "true | exit 11& wait '%?exit'; echo $?"),
        ("whole pipeline", "true | exit 11& wait '%true | exit'; echo $?"),
        ("ambiguous", "true& true x& wait %true; echo $?"),
        ("control enabled later", "set +m; exit 11& set -m; wait %exit; echo $?"),
        ("control disabled later", "set -m; exit 11& set +m; wait %exit; echo $?"),
    ):
        CASES[f"job name {label} {name}"] = Invocation((*options, "-c", script), terminal=True)


# Keep both named jobs available until wait can inspect them.
CASES["wait for two named jobs after separate prompts"] = Invocation(
    ("-m",), b"mkfifo first second\nread x <first&\necho 1 >second&\n"
    b"exit 11& read x <second; echo $x; wait %echo %exit; r=$?; echo >first; wait; exit $r\n", terminal=True)


for options in (("-m",), ("-im",)):
    # Use wait and a FIFO line to control which jobs can finish before each prompt.
    for name, script in (
        ("all", "exit 1& exit 2& exit 3& wait"),
        ("named", "true& echo 1& exit 11& wait %echo %exit %true"),
        ("redirected", "echo a >a& echo b >b& echo c >c& exit 1& wait\ncat a b c"),
        ("listed", "exit 1& exit 2& exit 3& wait; jobs"),
        ("oldest active", "mkfifo fifo\nread x <fifo& exit 1& exit 2& wait %3 %2\necho >fifo; wait"),
        ("newest active", "mkfifo fifo\nexit 1& exit 2& read x <fifo& wait %2 %1\necho >fifo; wait"),
        ("reuse", "mkfifo fifo\nexit 1& read x <fifo& exit 3& wait %1 %3\nexit 4& wait %1\necho >fifo; wait"),
        ("many", "".join(f"exit {i}& " for i in range(1, 17)) + "wait"),
    ):
        CASES[f"job marks {options[0]} {name}"] = Invocation(
            options, (script + "\n").encode(), terminal=True)
    for name, action in (
        ("resume", "bg >/dev/null; echo pid=${!:+set}; wait $!"),
        ("fg disabled", "set +m; fg"),
        ("bg disabled", "set +m; bg; wait"),
        ("foreground", "fg"),
    ):
        script = """sh -c 'kill -s STOP "$$"; exit 17'\n""" + action + "\n"
        CASES[f"stopped job {options[0]} {name}"] = Invocation(options, script.encode(), terminal=True)
    for name in ("TSTP", "TTIN", "TTOU"):
        script = f"""sh -c 'kill -s {name} "$$"; exit 17'\nbg; wait\n"""
        CASES[f"stop signal {options[0]} {name}"] = Invocation(options, script.encode(), terminal=True)


for label, command in (
    ("literals", r""": 'a' "b" 'abc "$foo" \d\\ ff' "\`" '\' '`' '!' 'ü'"""),
    ("escapes", r""": \' \" \* a\ b a\\b \$ \` \;"""),
    ("parameters", r""": $v "${v}" ${v} $11 $@ $* $# $- $? $$ $! ${v-x} ${v:-a b}"""),
    ("substitutions", r""": "$v" "$(echo hi)" `echo hi` $((1+2)) $(( $x * 3 ))"""),
    ("quoted", r""": "$" "$:" "$!" '\\' "x\z" "\$v" "\*" '*?'"""),
    ("redirection", """a=123 x='a b' : < /dev/null 2>&1 > /dev/null 9>&-"""),
    ("subshell", "(:; false)"),
    ("group", "{ :; :; }"),
    ("if", "if true; then :; else :; fi"),
    ("for", "for i in a b; do :; done"),
    ("implicit words", "for i do :; done"),
    ("while", "while false; do echo; done"),
    ("until", "until true; do echo; done"),
    ("case", "case a in a) :;; b) false;; esac"),
    ("function", "f() { :; }"),
    ("negate", "! false"),
    ("and", "true && false"),
    ("or", "false || :"),
    ("pipeline", "false|echo hey"),
    ("redirected group", "{ :; ( : ); :; } > /dev/null"),
    ("assignments", "a=b c=d"),
    ("redirection only", ">log"),
    ("moved redirection", ">log : 2>f"),
    ("redirected subshell", "(:) </dev/null"),
    ("descriptors", ": <>a 1>|b 2>>c"),
    ("close descriptors", ": 3<&- 4>&-"),
    ("descriptor variable", ": 2>&$fd"),
    ("case alternatives", "case x in x|y) echo Hi ;; b) ;; esac"),
    ("else if", "if :; then :; elif :; then :; fi"),
    ("nested background", "{ : & :; }"),
    ("and or", "( false && : || : )"),
    ("empty loop", "for i in; do :; done"),
    ("quoted loop", 'for i in "a b" c; do echo "$i"; done'),
    ("redirected while", "while :; do break; done >foo"),
    ("nested substitutions", r""": "$@" "${v-$(printf hi)}" "${n:-'ab'}" "${a-b"ab"}" "${#v}" """),
    ("escaped quotes", r""": "" '' "hi!$" '\n' '\t' "\\" \"x\" "'a'" "\$x" "\`" "\"" """),
    ("escaped dollar", r""": $ ! \! %#\\$ a\ b\ c `:` """),
    ("negated pipe", "! : | false"),
    ("long", ": " + "1234567890" * 24),
    ("quotes", r""": '` \\$ * #. ! ^ | & > < ( ) { }' "'\t" """),
):
    CASES[f"job text {label}"] = Invocation(("-m",), (command + " & wait $!\n").encode(), terminal=True)
CASES["job text document"] = Invocation(("-m",), b": <<EOF & wait $!\nbody\nEOF\n", terminal=True)


# A foreground child can interrupt the shell while it waits. A background list
# without job control inherits ignored INT and QUIT dispositions.
for options in (("-i", "+m"), ("+i", "+m"), ("-i", "-m"), ("+i", "-m")):
    for name in ("INT", "QUIT", "TERM"):
        for action, trap in (("keep", ":"), ("clear", f"trap - {name}"),
                             ("handler", f"trap 'echo caught' {name}"), ("ignore", f"trap '' {name}")):
            command = f"""{trap}
sh -c 'kill -s {name} "$PPID"'
echo survived
"""
            prefix = f"child signal {' '.join(options)} {name} {action}"
            CASES[prefix + " foreground"] = Invocation(options, command.encode(), terminal=True)
            script = "ulimit -c 0\n{\n" + command + "} & wait $!\necho status=$?\n"
            CASES[prefix + " background"] = Invocation(options, script.encode(), terminal=True)

    for name in ("INT", "QUIT"):
        script = f"""trap '' {name}; {{ trap - {name}; sh -c 'kill -s {name} "$PPID"'; echo survived; }} & wait $!\n"""
        CASES[f"child reset {' '.join(options)} {name}"] = Invocation(
            options, script.encode(), terminal=True)
    for target, cmd in (("self", 'sh -c \'kill -s INT "$$"\''),
                        ("parent", 'sh -c \'kill -s INT "$PPID"\'')):
        key = f"reset trap {' '.join(options)} {target} continued"
        CASES[key] = Invocation(
            options, f"trap 'echo trapped; trap - INT' INT; {cmd}; echo status=$?\necho next\n".encode(),
            terminal=True)
    for mode, open_group, close_group in (
        ("group", "(", ")"), ("substitution", "x=$(", '); s=$?; ${x:+echo "$x"}; exit $s'),
    ):
        for action in ("", "trap - INT"):
            script = f"""trap 'echo trapped; trap - INT' INT
{open_group}
{action}

sh -c 'kill -s INT $PPID'
echo not printed

{close_group}

"""
            key = f"reset trap {' '.join(options)} {mode} {action or 'keep'}"
            CASES[key] = Invocation(options, script.encode(), terminal=True)
    for name, command in (
        ("child", """sh -c 'kill -s INT "$$"'"""),
        ("group", """(exec sh -c 'kill -s INT "$$"')"""),
        ("substitution", """x=$(exec sh -c 'kill -s INT "$$"')"""),
        ("last child of group", """(sh -c 'kill -s INT "$$"')"""),
        ("last child of substitution", """x=$(sh -c 'kill -s INT "$$"')"""),
        ("child before command", """(sh -c 'kill -s INT "$$"'; echo survived)"""),
        ("substitution before command", """x=$(sh -c 'kill -s INT "$$"'; echo survived)"""),
        ("child group document", """(sh <<'EOF'\nkill -s INT "$$"\nEOF\n)"""),
        ("child substitution document", """x=$(sh <<'EOF'\nkill -s INT "$$"\nEOF\n)"""),
        ("indirect status", """(sh -c 'exit 130')"""),
        ("status", "(exit 130)"),
        ("background", """sh -c 'kill -s INT "$$"' & wait $!"""),
    ):
        script = f"trap 'echo caught:$?' INT; {command}; echo status=$?\n"
        CASES[f"child interrupt {' '.join(options)} {name}"] = Invocation(
            options, script.encode(), terminal=True)

# A preceding interrupt can leave a reused terminal without a foreground process group.
# Run each signal case in a fresh session. Compare a controlling terminal and its absence.
for mode, begin, end in (
    ("subshell", "(", ")"),
    ("substitution", "x=$(", '); s=$?; ${x:+echo "$x"}; exit $s'),
):
    for outer, initial in (("default", ""), ("clear", "trap - INT"),
                           ("handler", "trap 'echo trapped; trap - INT' INT")):
        for inner, action in (("keep", ""), ("clear", "trap - INT")):
            script = f"""{initial}
{begin}
{action}

sh -c 'kill -s INT $PPID'
echo not printed

{end}

"""
            for terminal in (False, True):
                name = f"monitor interrupt {mode} {outer} {inner} tty={terminal}"
                CASES[name] = Invocation(("+i", "-m"), script.encode(),
                                         terminal=terminal, regular_input=True)


CASES["adjacent parentheses in a substitution"] = Invocation(
    ("-m",), b"""x=$((exec sh -c 'echo "word"')); echo after\n""", terminal=True)
for target, cmd in (
    ("child", """sh -c 'kill -s INT "$$"'"""),
    ("before command", """sh -c 'kill -s INT "$$"'; echo after"""),
    ("subshell", """(exec sh -c 'kill -s INT "$$"')"""),
    ("exit status", "exit 130"),
    ("reset ignore", """trap - INT; sh -c 'kill -s INT "$PPID"'; echo after"""),
):
    for label, trap in (("default", ":"), ("ignore", "trap '' INT"),
                        ("handler", "trap 'echo caught' INT")):
        for options in (("+i", "-m"), ("-i", "-m"), ("+i", "+m")):
            name = f"substitution signal {target} {label} {' '.join(options)}"
            script = f'{trap}; x=$( {cmd} ); echo "rc=$? x=$x"\necho next\n'
            CASES[name] = Invocation(options, script.encode(), terminal=True)


# Compare the process relation because an ordinary exit can obscure a signal.
for form, text in (
    ("final", "(CMD)"), ("nested", "( (CMD) )"), ("after colon", ":; (CMD)"),
    ("before colon", "(CMD); :"), ("and", ": && (CMD)"), ("or", "false || (CMD)"),
    ("before or", "(CMD) || :"), ("negated", "! (CMD)"), ("background", "(CMD)& wait"),
    ("group", "{ (CMD); }"), ("redirected", "(CMD) 2>/dev/null"),
    ("redirected group", "{ (CMD); } 2>/dev/null"),
    ("if", "if :; then (CMD); fi"), ("else", "if false; then :; else (CMD); fi"),
    ("case", "case a in a) (CMD);; esac"), ("nested command", "( :; CMD )"),
    ("exit trap", 'trap "echo action" EXIT; (CMD)'),
    ("ignore", "trap '' INT; (CMD)"), ("trap", "trap : INT; (CMD)"),
    ("function", "func() { (CMD); }; func"), ("eval", "eval '(CMD)'"),
    ("loop", "for i in a; do (CMD); done"), ("pipeline", ": | (CMD)"),
):
    body = text.replace("CMD", """exec sh -c 'echo "$PPID"'""")
    if form == "eval":
        body = """eval '(exec sh -c "echo \\$PPID")'"""
    script = 'x=$( ' + body + ' ); case "$x" in "$$") echo same;; *action) echo action;; *) echo other;; esac\n'
    for options in (("+m",), ("-m",)):
        CASES[f"tail process {form} {options[0]}"] = Invocation(
            options, script.encode(), terminal=True)


for label, script in (
    ("complete", "exit 11& wait $!\nwait $!\n"),
    ("explicit", "exit 11& wait $!; exit 0\n"),
    ("jobs", "exit 11& wait $!; jobs; wait $!\n"),
):
    CASES[f"terminal file {label}"] = Invocation(("-m", "runfile"), files={"runfile": script.encode()},
                                                terminal=True)
    CASES[f"terminal command {label}"] = Invocation(("-m", "-c", script), terminal=True)
    CASES[f"terminal source {label}"] = Invocation(("-m", "-c", ". ./runfile"),
                                                  files={"runfile": script.encode()}, terminal=True)


for options in ("-sc", "-isc"):
    for label, prefix in (
        ("assignment", "v=1"),
        ("substitution", "v=$(false)"),
        ("definition", "f() { :; }"),
        ("redirection", ">out"),
        ("group", "{ echo inner; echo tail; }"),
        ("pipeline", "true | false"),
        ("condition", "if false; then :; else echo branch; fi"),
        ("negated", "! v=1"),
        ("negated failure", "! false"),
        ("negated pipeline", "! true | false"),
        ("loop", "for i in; do :; done"),
        ("case", "case x in y) :;; esac"),
        ("nested assignment", "v=$(echo a; echo b)"),
        ("eval", 'eval "echo first; echo second"'),
        ("source", ". ./lib"),
        ("calls", "func; func"),
        ("logical", "v=1 && echo next"),
        ("arithmetic", "v=$((3 + 2))"),
        ("function", "func"),
    ):
        text = f"{prefix}; echo extra\necho tail\n"
        CASES[f"pending return {label} {options}"] = Invocation(
            (options, "func() { echo first; echo second; }; return 4"), text.encode(),
            files={"lib": b"echo first; echo second\n"})

for label, failure in (
    ("syntax", "if then"),
    ("parameter", "echo ${u?bad}"),
    ("readonly", "readonly u; u=3"),
    ("nounset", "set -u; echo $u"),
    ("arithmetic", "echo $((1/0))"),
):
    tail = b"x=good; echo recovered=$x\necho done\n"
    CASES[f"recover assignment {label} command"] = Invocation(("-isc", failure), tail)
    CASES[f"recover assignment {label} startup"] = Invocation(("-ic", failure), tail)
    CASES[f"recover assignment {label} trap"] = Invocation(
        ("-c", """trap 'x=ok; echo "exit:$?:$x"' 0; """ + failure))
    CASES[f"recover assignment {label} stdin"] = Invocation(("-i",), failure.encode() + b"\n" + tail)


def run(binary, flags, case, root):
    root.mkdir()
    env = {"PATH": "/usr/bin:/bin", "HOME": str(root), "LC_ALL": "C", "TERM": "dumb"}
    for name, value in case.env.items():
        if value is None:
            env.pop(name, None)
        else:
            env[name] = value.replace("{cwd}", str(root))
    for name, data in case.files.items():
        path = root / name
        path.write_bytes(data)
        path.chmod(0o600)
    return run_invocation(binary, [case.argv0, *flags, *case.args], root, env, case.stdin,
                          ignore_signal=case.ignore_signal, terminal=case.terminal,
                          regular_input=case.regular_input)


def compare(binary, reference, case):
    with tempfile.TemporaryDirectory(prefix="cjsh-dash-startup-") as temp:
        root = Path(temp).resolve() / "work"
        expected = run(reference, [], case, root)
        root.rename(root.parent / "reference")
        actual = run(binary, ["--dialect", "dash"], case, root)
    return expected, actual


def compare_all(binary, reference, names=None):
    check_reference(binary, reference)
    names = names or CASES
    failures = sum(report(name, *compare(binary, reference, CASES[name])) for name in names)
    return failures, len(names)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--reference", type=Path, default=Path("/usr/bin/dash"))
    parser.add_argument("--case", choices=CASES, action="append")
    args = parser.parse_args()
    return summary(*compare_all(args.binary.resolve(), args.reference.resolve(), args.case))


if __name__ == "__main__":
    sys.exit(main())
