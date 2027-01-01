#!/usr/bin/env python3

# test_isolation.py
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

"""Check Dash scope restoration against the dialects in this binary."""

import os
from pathlib import Path
from reprlib import Repr
import select
import signal
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / "tests/core"))
from pty_support import utf8_locale
from test_shell_dialect import TRUE, external_utility, run
from builtin.path_markers import REFERENCE_CRASHES
from sticky_options import check_sticky
from stream_input import BUFFER_SIZE, buffered_prefix
import differential
import startup


STATUS = "cjshopt dialect status"
# A plain function uses the caller's rules. Only Dash inherits v by default.
PROBE = r"""v=outer; probe() { local v; printf '<%s>\n' "$v"; v=inner; }"""


def check_pair(check, other):
    local = "<outer>\n" if other == "dash" else "<>\n"
    trace = f"dash\n<outer>\n{other}\n{local}dash\n<outer>\nouter\n"
    check(f"repeat session switches through {other}",
          f"{PROBE}; i=0; while [ $i -lt 64 ]; do "
          f"{STATUS}; probe; cjshopt dialect {other}; {STATUS}; probe; "
          f'cjshopt dialect dash; {STATUS}; probe; echo "$v"; i=$((i+1)); done',
          trace * 64)

    word = r"""printf '<%s>\n' $'text'"""
    result = "<$text>\n" if other == "dash" else "<text>\n"
    check(f"restore the {other} grammar after nested Dash quotes",
          f"{word}; cjshopt dialect dash {{ {word}; "
          f"cjshopt dialect {other} {{ {word}; }}; {word}; }}; {word}",
          f"{result}<$text>\n{result}<$text>\n{result}", session=other)

    # Dash formats a double. The other dialects can keep more digits in a long double.
    number = r"""printf '%.0f\n' 9007199254740993"""
    check(f"restore the {other} numeric precision after a Dash block",
          f"{number} >before; cjshopt dialect dash {{ {number}; }}; {number} >after; "
          'read first <before && read last <after && [ "$first" = "$last" ]',
          "9007199254740992\n", session=other)

    check(f"restore Dash after nested {other} blocks",
          f"{PROBE}; cjshopt dialect {other} {{ {STATUS}; probe; "
          f"cjshopt dialect dash {{ {STATUS}; probe; set -f; false; }}; "
          f'echo "inner=$?"; {STATUS}; probe; }}; {STATUS}; probe; echo "$v"',
          f"{other}\n{local}dash\n<outer>\ninner=1\n{other}\n{local}dash\n<outer>\nouter\n")

    check(f"restore {other} locals and arguments after a sticky Dash return",
          f"v=global; cjshopt dialect eval dash 'inside() {{ local v; {STATUS}; "
          'echo "$v:$1"; v=changed; return 17; }\'; '
          f"cjshopt dialect {other} {{ outside() {{ local v=caller; inside nested; "
          f'echo "$?:$v:$1"; {STATUS}; }}; }}; outside arg; echo "$v"; {STATUS}',
          f"dash\ncaller:nested\n17:caller:arg\n{other}\nglobal\ndash\n")

    check(f"restore {other} after return through a Dash block",
          f": > probe.txt; f() {{ cjshopt dialect dash {{ set -f; {STATUS}; "
          "echo probe.*; return 19; }; echo unreachable; }; "
          f'f; echo "$?"; echo probe.*; {STATUS}',
          f"dash\nprobe.*\n19\nprobe.txt\n{other}\n", session=other)

    check(f"retain a session change to {other} across local -",
          f": >one.glob; f() {{ local -; set -f; cjshopt dialect {other}; }}; f; {STATUS}; "
          "echo *.glob; cjshopt dialect dash; echo *.glob",
          f"{other}\none.glob\none.glob\n")
    for path in ("/bin", ".:/bin"):
        check(f"recheck the Dash command cache after cd in {other} with {path}",
              f"mkdir d; hash -r; PATH={path}; hash cat; cjshopt dialect {other} {{ cd d; }}; hash",
              "/bin/cat*\n")
    check(f"preserve a waited job across an empty block in {other}",
          f'(exit 31) & p=$!; wait "$p"; echo first=$?; cjshopt dialect {other} {{ :; }}; '
          'wait "$p"; echo second=$?', "first=31\nsecond=31\n")
    check(f"release a waited job when {other} reuses its slot",
          f'(exit 31) & p=$!; wait "$p"; cjshopt dialect {other} {{ {TRUE}; }}; '
          'wait "$p"; echo second=$?', "second=127\n")

    check(f"preserve the Dash sticky selection around {other}",
          f"{PROBE}; cjshopt dialect dash --sticky; kept() {{ {STATUS}; probe; }}; "
          f"cjshopt dialect {other} {{ peer() {{ {STATUS}; probe; }}; }}; "
          f"again() {{ {STATUS}; probe; }}; cjshopt dialect {other}; "
          f'kept; peer; again; {STATUS}; echo "$v"',
          f"dash\n<outer>\n{other}\n{local}dash\n<outer>\n{other}\nouter\n")

    check(f"restore {other} after a child rejects Dash syntax",
          f"(cjshopt dialect eval dash 'if then'); echo rc=$?; {STATUS}",
          f"rc=2\n{other}\n", session=other, error="syntax error")

    check(f"exit through a Dash block in {other}",
          f"trap '{STATUS}' EXIT; cjshopt dialect dash {{ {STATUS}; exit 8; }}; echo bad",
          f"dash\n{other}\n", session=other, status=8)

    check(f"preserve the Dash binding of PIPESTATUS during a pipeline in {other}",
          f"export PIPESTATUS=caller; cjshopt dialect {other} {{ false | true; }}; "
          'echo "$PIPESTATUS"; printenv PIPESTATUS', "caller\ncaller\n")


    check(f"preserve the Dash binding of PIPESTATUS across a session in {other}",
          f"export PIPESTATUS=caller; cjshopt dialect {other}; false | true; cjshopt dialect dash; "
          'echo "$PIPESTATUS"; printenv PIPESTATUS', "caller\ncaller\n")


def check_bindings(check, enabled):
    if "bash" in enabled:
        for descriptor in (10, 11, 19):
            check(f"keep persistent descriptor {descriptor} after the input closes",
                  f"""printf '%s\\n' 'cjshopt dialect eval bash "exec {descriptor}>out_fd"' >lib; """
                  f""". ./lib; cjshopt dialect eval bash 'echo after >&{descriptor}; exec {descriptor}>&-'; """
                  "cat out_fd", "after\n")
        for label, command in (
            ("builtin", ":"),
            ("external", TRUE),
            ("pipeline", f": | {TRUE}"),
            ("group", "( : )"),
        ):
            check(f"keep a script descriptor private in a Bash {label}",
                  f"""printf '%s\\n' 'cjshopt dialect eval bash "if {command} 2>/dev/null <&10; """
                  """then echo open; else echo closed; fi"' 'echo next' >lib; . ./lib""",
                  "closed\nnext\n")
        for command in ("read -t 0 -u 10", "read -u 10 line", "mapfile -u 10 -n 1 lines"):
            check(f"hide a script descriptor from {command}",
                  f"""printf '%s\\n' 'cjshopt dialect eval bash "if {command} 2>/dev/null; """
                  """then echo open; else echo closed; fi"' '#""" + "x" * 9000 +
                  """' 'echo next' >lib; . ./lib""", "closed\nnext\n")
        for descriptor in (10, 11, 12):
            check(f"save a redirected source when Bash opens descriptor {descriptor}",
                  f"""printf '%s\\n' 'cjshopt dialect eval bash "exec {descriptor}>kept"' """
                  """'echo during' >lib; . ./lib >taken; echo parent; """
                  f"""cjshopt dialect eval bash 'echo second >&{descriptor}; exec {descriptor}>&-'; """
                  "cat taken kept", "parent\nduring\nsecond\n")
        check("hide a saved output from a nested duplication",
              """f() { cjshopt dialect eval bash 'if : 2>/dev/null >&10; then echo open; """
              """else echo closed; fi'; }; f >taken; cat taken""", "closed\n")
        check("restore stdout after a nested close",
              """f() { cjshopt dialect eval bash 'exec 10>&-'; echo body; }; """
              """f >taken; echo parent; cat taken""", "parent\nbody\n")
        check("preserve a source descriptor across all stages of a pipeline",
              """printf '%s\\n' 'cjshopt dialect eval bash "echo exposed 2>/dev/null <&11 """
              """| cat 2>/dev/null 10>&-"' 'echo next' >lib; . ./lib""", "next\n")
        check("keep two persistent descriptors after nested input closes",
              """printf '%s\\n' 'cjshopt dialect eval bash "exec 10>a 11>b"' >inner; """
              """echo '. ./inner' >outer; . ./outer; """
              """cjshopt dialect eval bash 'echo first >&10; echo second >&11; exec 10>&- 11>&-'; """
              "cat a b", "first\nsecond\n")
        check("merge Bash aliases into the Dash listing",
              "alias first=ok; cjshopt dialect bash { alias zed=last; }; alias",
              "first='ok'\nzed='last'\n")
        check("resume option parsing after a nonnumeric outer OPTIND",
              "declare +i OPTIND; OPTIND=bad; cjshopt dialect dash { f() { local OPTIND=2; "
              'echo $OPTIND; }; f; echo restored=$OPTIND; set -- -a; getopts a flag; '
              'echo "$?:$flag:$OPTIND"; }',
              "2\nrestored=bad\n0:a:2\n", session="bash")
        for start in ("", "OPTIND=3; "):
            for value in ("bad", "1+1"):
                check(f"refuse the OPTIND value {value} after {start!r} in Bash",
                      f"{start}(cjshopt dialect eval dash 'OPTIND={value}; echo unexpected') "
                      '2>/dev/null; echo "$OPTIND"; OPTIND=1+1; echo "$OPTIND"',
                      f"{3 if start else 1}\n2\n", session="bash")
        check("keep Bash command paths out of Dash",
              f'cjshopt dialect bash {{ hash -p {TRUE} cjsh_test_mapped; }}; '
              'command -v cjsh_test_mapped; echo "$?"; '
              'cjshopt dialect bash { hash -t cjsh_test_mapped; }', f"127\n{TRUE}\n")
        check("keep the Dash hash across another profile reset",
              'hash cat; before=$(hash); cjshopt dialect bash { hash -r; }; '
              '[ "$before" = "$(hash)" ]; echo "$?"', "0\n")
        check("restore the hash on a session switch",
              f'hash -p {TRUE} cjsh_test_mapped; cjshopt dialect dash; '
              'command -v cjsh_test_mapped; echo "$?"; hash -r; cjshopt dialect bash; '
              'hash -t cjsh_test_mapped', f"127\n{TRUE}\n", session="bash")
    for other in enabled:
        check(f"restore a temporary OPTIND after switching to {other}",
              f"set -- -a -b; OPTIND=2; OPTIND=1 cjshopt dialect {other}; "
              'cjshopt dialect dash; getopts ab x; echo "$x:$OPTIND"', "b:3\n")
        check(f"restore a temporary PIPESTATUS after switching to {other}",
              f"export PIPESTATUS=outer; PIPESTATUS=temp cjshopt dialect {other}; "
              'cjshopt dialect dash; echo "$PIPESTATUS"; printenv PIPESTATUS', "outer\nouter\n")
        names = ("PIPESTATUS",)
        if other in {"bash", "cjsh"}:
            names += ("SHELLOPTS", "BASHOPTS")
        if other == "posix":
            names += ("POSIXLY_CORRECT",)
        for name in names:
            check(f"keep an unexported local {name} private across a switch to {other}",
                  f'{name}=outer; f() {{ local {name}=inner; {name}=temp cjshopt dialect {other}; '
                  f'printenv {name}; echo $?; }}; f; printenv {name}; echo $?; '
                  f'cjshopt dialect dash; echo "${name}"; printenv {name}; echo $?',
                  "1\n1\nouter\n1\n")
            check(f"end a function prefix on {name} after a nested prefix selects {other}",
                  f'unset {name}; f() {{ local {name}=inner; printenv {name}; '
                  f'{name}=second cjshopt dialect {other}; }}; {name}=first f; '
                  f'printenv {name}; echo $?; cjshopt dialect dash; '
                  f'echo "${{{name}-unset}}"; printenv {name}; echo $?', "inner\n1\nunset\n1\n")
    if "posix" in enabled:
        for action in ("PIPESTATUS=temp cjshopt dialect dash",
                       "f() { cjshopt dialect dash; }; PIPESTATUS=temp f",
                       "f() { PIPESTATUS=second cjshopt dialect dash; }; PIPESTATUS=first f"):
            check(f"discard the POSIX pipeline status after {action}",
                  f"false | true; {action}; "
                  'echo "${PIPESTATUS-unset}"; printenv PIPESTATUS; echo $?; '
                  'cjshopt dialect posix; cjshopt dialect dash; echo "${PIPESTATUS-unset}"',
                  "unset\n1\nunset\n", session="posix")
        check("keep a Dash assignment after the POSIX pipeline status expires",
              "false | true; f() { cjshopt dialect dash; export PIPESTATUS=kept; }; "
              'PIPESTATUS=temp f; echo "$PIPESTATUS"; printenv PIPESTATUS', "kept\nkept\n",
              session="posix")
        check("restore a local without restoring the POSIX pipeline status",
              "f() { local PIPESTATUS=inner; PIPESTATUS=temp cjshopt dialect dash; "
              'echo "$PIPESTATUS"; }; f; echo "${PIPESTATUS-unset}"', "inner\nunset\n",
              session="posix")
        check("preserve both bindings when a temporary assignment selects POSIX",
              "export POSIXLY_CORRECT=outer; POSIXLY_CORRECT=temp cjshopt dialect posix; "
              'echo "$POSIXLY_CORRECT"; printenv POSIXLY_CORRECT; cjshopt dialect dash; '
              'echo "$POSIXLY_CORRECT"; printenv POSIXLY_CORRECT', "1\n1\nouter\nouter\n")
        check("discard a POSIX command prefix when the ordinary variable returns",
              "export POSIXLY_CORRECT=outer; cjshopt dialect posix; "
              "POSIXLY_CORRECT=temp cjshopt dialect dash; "
              'echo "$POSIXLY_CORRECT"; printenv POSIXLY_CORRECT', "outer\nouter\n")
        check("keep a temporary POSIX selector out of the exported environment",
              "unset POSIXLY_CORRECT; POSIXLY_CORRECT=temp cjshopt dialect posix; "
              'echo "$POSIXLY_CORRECT"; printenv POSIXLY_CORRECT; echo $?; cjshopt dialect dash; '
              'echo "${POSIXLY_CORRECT-unset}"; printenv POSIXLY_CORRECT; echo $?',
              "1\n1\nunset\n1\n")
    for other in ("bash", "cjsh"):
        if other not in enabled:
            continue
        check(f"preserve the initial exports of {other}",
              'export SHELLOPTS BASHOPTS; before=$(printenv SHELLOPTS && printenv BASHOPTS) || exit 90; '
              'cjshopt dialect dash { unset SHELLOPTS BASHOPTS; }; '
              'after=$(printenv SHELLOPTS && printenv BASHOPTS) || exit 91; '
              '[ "$before" = "$after" ]; echo $?', "0\n", session=other)
        check(f"leave initial variables of {other} unexported",
              'cjshopt dialect dash { export SHELLOPTS=body BASHOPTS=new; }; '
              'printenv SHELLOPTS; echo $?; printenv BASHOPTS; echo $?', "1\n1\n", session=other)
        check(f"retain computed exports across a session switch from {other}",
              'export SHELLOPTS BASHOPTS; before=$(printenv SHELLOPTS && printenv BASHOPTS) || exit 90; '
              f'cjshopt dialect dash; cjshopt dialect {other}; '
              'after=$(printenv SHELLOPTS && printenv BASHOPTS) || exit 91; '
              '[ "$before" = "$after" ]; echo $?', "0\n", session=other)
        check(f"preserve a computed export after an ordinary unset in {other}",
              f'export SHELLOPTS; cjshopt dialect dash; unset SHELLOPTS; cjshopt dialect {other}; '
              '[ "$SHELLOPTS" = "$(printenv SHELLOPTS)" ]; echo $?', "0\n", session=other)
        for name in ("SHELLOPTS", "BASHOPTS"):
            check(f"export the computed {name} while a Dash local still exists in {other}",
                  f'export {name}=outer; f() {{ local {name}=inner; {name}=temp cjshopt dialect {other}; '
                  f'printenv {name} >got; read -r v <got; [ "${name}" = "$v" ]; echo $?; }}; '
                  f'f; cjshopt dialect dash; echo "${name}"; printenv {name}', "0\nouter\nouter\n")
            check(f"restore a temporary {name} after switching to {other}",
                  f"export {name}=outer; {name}=temp cjshopt dialect {other}; "
                  f'printenv {name} >got; read -r v <got; [ "${name}" = "$v" ]; echo $?; '
                  'cjshopt dialect dash; '
                  f'echo "${name}"; printenv {name}', "0\nouter\nouter\n")
            check(f"keep a temporary {name} inside a function across a round trip to {other}",
                  f'{name}=outer; f() {{ cjshopt dialect {other}; cjshopt dialect dash; '
                  f'echo "${name}"; }}; {name}=temp f; echo "${name}"; printenv {name}; echo $?',
                  "temp\nouter\n1\n")
            check(f"restore an unexported {name} when a function selects {other}",
                  f'{name}=outer; f() {{ cjshopt dialect {other}; }}; {name}=temp f; '
                  f'printenv {name}; echo $?; cjshopt dialect dash; '
                  f'echo "${name}"; printenv {name}; echo $?', "1\nouter\n1\n")
            check(f"export {name} to the first program after returning in {other}",
                  f'export {name}=global; f() {{ local {name}=inside; cjshopt dialect {other}; }}; '
                  f'f; printenv {name} >got; read -r v <got; [ "$v" = "${name}" ]; echo $?; '
                  f'cjshopt dialect dash; printenv {name}', "0\nglobal\n")
            check(f"preserve the global export under a local {name} in {other}",
                  f'export {name}=global; f() {{ local {name}=inside; cjshopt dialect {other}; }}; '
                  f'f; [ "${name}" = "$(printenv {name})" ]; echo $?; cjshopt dialect dash; '
                  f'echo "${name}"; printenv {name}', "0\nglobal\nglobal\n")
    if "posix" in enabled:
        check("preserve global and local exports across a POSIX session",
              'export POSIXLY_CORRECT=global; f() { local POSIXLY_CORRECT=inner; '
              'cjshopt dialect posix; }; f; echo "$POSIXLY_CORRECT"; printenv POSIXLY_CORRECT; '
              'cjshopt dialect dash; echo "$POSIXLY_CORRECT"; printenv POSIXLY_CORRECT',
              "1\n1\nglobal\nglobal\n")
    if "bash" in enabled:
        check("keep a disabled Bash builtin out of Dash",
              'enable -n printf; cjshopt dialect dash { command -v printf; '
              'v=$(printf "head %q" a 2>/dev/null); echo "$?:$v"; }; type -t printf',
              "printf\n2:head \nfile\n", session="bash")
        check("restore the Dash builtin table after enable",
              'cjshopt dialect bash { enable -n local printf; }; type local printf; '
              'f() { local x=ok; echo "$x"; }; f; cjshopt dialect bash { type -t printf; }',
              "local is a special shell builtin\nprintf is a shell builtin\nok\nfile\n")
        for attr, initial, value in (("-i", "7", "1+2"), ("-u", "AB", "lower")):
            check(f"inherit a visible value without the {attr} attribute",
                  f'declare {attr} v={initial}; cjshopt dialect dash {{ '
                  f'f() {{ local v; echo "$v"; v={value}; echo "$v"; }}; f; }}; echo "$v"',
                  f"{initial}\n{value}\n{initial}\n", session="bash")
        check("preserve indexed values across a scalar local",
              'v=(one two); cjshopt dialect dash { f() { local v; echo "$v"; '
              'v=inner; echo "$v"; }; f; }; echo "${v[@]}"', "one\ninner\none two\n", session="bash")
    if "zsh" in enabled:
        check("keep the caller cursor across an implicit Zsh OPTIND",
              'unset GETOPTS_POS; set -- -ab; getopts ab flag; '
              'cjshopt dialect zsh { z() { :; }; z; }; getopts ab flag; '
              'echo "$flag:$OPTIND:${GETOPTS_POS-unset}"', "b:2:unset\n")
        check("use the sticky dialect of a local exit action",
              "f() { trap ':' EXIT; cjshopt dialect dash { trap 'cjshopt dialect status' EXIT; }; "
              "}; f; echo done", "dash\ndone\n", session="zsh")


def check_options(check, enabled):
    check("discard a block's local option snapshot on return",
          'set -pf; f() { cjshopt dialect dash { local -; set -u; }; }; f; echo "$-"', "pf\n")
    check("save the caller options after local - in a completed block",
          'set -pf; f() { cjshopt dialect dash { local -; }; local -; set +fp; }; f; echo "$-"',
          "pf\n")
    check("preserve the first local snapshot during a nested block",
          'set -pf; f() { local -; set +p; cjshopt dialect dash { local -; }; set +f; }; '
          'f; echo "$-"', "pf\n")
    if "posix" in enabled:
        caret = 'case b in [^b]) echo match ;; *) echo other ;; esac'
        check("separate cached bracket expressions",
              f"{caret}; cjshopt dialect posix {{ {caret}; }}; {caret}", "match\nother\nmatch\n")
        check("retain the POSIX session when a Dash block saved local options",
              f"f() {{ cjshopt dialect dash {{ local -; :; }}; }}; f; {STATUS}",
              "posix\n", session="posix")
    if "zsh" in enabled:
        check("keep the Dash function out of Zsh evaluation frames",
              'f() { cjshopt dialect zsh { print -r -- "$ZSH_EVAL_CONTEXT"; '
              'print -r -- "${(j:,:)funcstack}"; }; }; f', "cmdarg\n\n")
    if "bash" in enabled:
        check("reset the private cursor after a shared OPTIND assignment",
              'set -- -ab; getopts ab x; cjshopt dialect bash { OPTIND=1; }; '
              'getopts ab x; echo "$x:$OPTIND"', "a:2\n")
        check("a local OPTIND from a Dash block uses its own cursor on return",
              'unset GETOPTS_POS; f() { cjshopt dialect dash { local OPTIND=1; }; }; '
              'f; echo "${GETOPTS_POS-unset}"', "unset\n", session="bash")
        check("reenable alias expansion while Bash disables it",
              "shopt -u expand_aliases; cjshopt dialect dash; alias a='echo good'; "
              "eval a; cjshopt dialect bash; shopt -q expand_aliases; echo $?",
              "good\n1\n", session="bash")
        check("preserve an explicit setting under a fixed value across local -",
              "set -o pipefail; cjshopt dialect dash; "
              "f() { local -; cjshopt dialect bash; }; f; cjshopt dialect status; "
              "false | true; echo $?", "bash\n1\n", session="bash")
        check("restore the exported option string when Bash returns to Dash",
              'export SHELLOPTS=caller; cjshopt dialect bash { set -f; }; '
              'echo "$SHELLOPTS"; printenv SHELLOPTS', "caller\ncaller\n")
        check("restore the exported option string when Bash resumes",
              'export SHELLOPTS; before=$SHELLOPTS; cjshopt dialect dash { '
              'cjshopt dialect bash { set -f; }; }; '
              '[ "$before" = "$(printenv SHELLOPTS)" ]; echo $?', "0\n", session="bash")
        check("restore the ordinary options after a Bash session",
              'export SHELLOPTS=caller; cjshopt dialect bash; set -f; cjshopt dialect dash; '
              'echo "$SHELLOPTS"; printenv SHELLOPTS', "caller\ncaller\n")
        check("restore ordinary variables after a nested session switch",
              'export SHELLOPTS=outer; cjshopt dialect bash { set -f; cjshopt dialect dash; '
              'echo "$SHELLOPTS"; printenv SHELLOPTS; }; echo "$SHELLOPTS"; printenv SHELLOPTS',
              "outer\n" * 4)
        check("do not create exported variables in the caller",
              'unset SHELLOPTS BASHOPTS; cjshopt dialect bash { export SHELLOPTS BASHOPTS; '
              'set -f; shopt -s nullglob; }; echo "${SHELLOPTS-unset}:${BASHOPTS-unset}"; '
              'printenv SHELLOPTS; printenv BASHOPTS; :', "unset:unset\n")
        check("restore the shopt variable after a scoped switch",
              'export BASHOPTS=caller; cjshopt dialect bash { shopt -s nullglob; '
              '[ "$BASHOPTS" = "$(printenv BASHOPTS)" ]; echo $?; }; '
              'echo "$BASHOPTS"; printenv BASHOPTS', "0\ncaller\ncaller\n")
        check("hide a retained result only while Bash is active",
              '(exit 17) & p=$!; wait "$p"; cjshopt dialect bash { jobs; wait "$p" 2>/dev/null; '
              'echo bash=$?; cjshopt dialect dash { wait "$p"; echo nested=$?; }; }; '
              'wait "$p"; echo outer=$?', "bash=127\nnested=17\nouter=17\n")
        check("restore multiple waited job numbers and marks",
              '(exit 17) & a=$!; (exit 18) & b=$!; wait; cjshopt dialect bash { :; }; '
              'wait "$a"; echo a=$?; wait "$b"; echo b=$?; jobs; wait "$b"; echo used=$?',
              "a=17\nb=18\n[2] + Done(18)                   \n[1] + Done(17)                   \nused=127\n")
        check("hide waited jobs after a Dash block",
              'cjshopt dialect dash { (exit 14) & p=$!; wait "$p"; echo $?; }; '
              'jobs; wait "$p" 2>/dev/null; echo $?', "14\n127\n", session="bash")
        check("hide waited jobs after a Dash session",
              '(exit 14) & p=$!; wait "$p"; echo $?; cjshopt dialect bash; '
              'jobs; wait "$p" 2>/dev/null; echo $?', "14\n127\n")
        check("keep running jobs available until wait consumes their status",
              '(exit 14) & p=$!; cjshopt dialect bash; wait "$p"; echo $?', "14\n")
        check("preserve a background signal across a Bash block",
              'mkfifo sync; sh -c \'read x <sync; kill -s TERM "$$"\' & p=$!; '
              'cjshopt dialect bash { echo go >sync; '
              'while kill -0 "$p" 2>/dev/null; do :; done; }; '
              'wait "$p"; echo "$?"; cjshopt dialect status', "143\ndash\n", error="terminated")
        check("mask pipefail in Dash and preserve the Bash override",
              "set -o pipefail; false | true; echo $?; cjshopt dialect dash; "
              "false | true; echo $?; cjshopt dialect bash; false | true; echo $?",
              "1\n0\n1\n", session="bash")
    if "cjsh" in enabled:
        check("a sticky Dash directory change calls a native session hook",
              "moved() { echo hook; cjshopt dialect status; }; hook add chpwd moved; "
              "cjshopt dialect dash { visit() { cd nested; cd .; }; }; visit; "
              "cjshopt dialect status", "hook\ncjsh\ncjsh\n", session="cjsh")
    if "zsh" in enabled:
        check("hide shell slots from Dash commands in a Zsh subshell",
              "(cjshopt dialect dash { jobs %1 >/dev/null 2>&1; echo $?; "
              "wait %1 2>/dev/null; echo $?; })", "2\n2\n", session="zsh")
        check("restore a Zsh subshell slot after a Dash job uses its number",
              "(cjshopt dialect dash { (exit 17) & p=$!; wait %1; echo first=$?; "
              'wait "$p"; echo again=$?; }; wait %1; echo restored=$?; '
              "cjshopt dialect dash { wait %1; echo retained=$?; }; "
              "wait %1 2>/dev/null; echo final=$?)",
              "first=17\nagain=17\nrestored=0\nretained=17\nfinal=127\n", session="zsh")
        check("let Zsh wait for a Dash process before its own slot",
              "(cjshopt dialect dash { (exit 17) & }; wait %1; echo real=$?; "
              "wait %1; echo reserved=$?; wait %1 2>/dev/null; echo gone=$?)",
              "real=17\nreserved=0\ngone=127\n", session="zsh")
        check("trace a sticky Zsh function without tracing the next Dash command",
              "PS4='trace '; cjshopt dialect zsh { f() { return 7; }; typeset -ft f; }; "
              "f 2>log; echo $?; cat log; case $- in *x*) echo leaked;; esac",
              "7\ntrace return 7\n")
        for other in enabled:
            if other == "zsh":
                continue
            check(f"ignore the Zsh trace mark in {other} and retain it on return",
                  "f() { return 7; }; typeset -ft f; "
                  f"cjshopt dialect {other} {{ f; echo $?; case $- in *x*) echo leaked;; esac; }}; "
                  "PS4='trace '; f 2>log; cat log", "7\ntrace return 7\n", session="zsh")
    check("restore private options after a nested block",
          'set -p; cjshopt dialect dash { set +p; set -o debug; echo "$-"; }; '
          'echo "$-"; set -o | grep debug', "\np\ndebug           off\n")
    check("retain private options with sticky functions",
          'cjshopt dialect dash { set -p; pflag() { echo "$-"; }; }; '
          'pflag; echo "$-"', "p\n\n")
    for end, status, expansion in (("true", 0, "probe.*"), ("false", 1, "probe.txt")):
        check(f"capture Dash options after {end}",
              ": > probe.txt; cjshopt dialect dash { set -f; kept() { echo probe.*; }; "
              f'{end}; }}; echo "$?"; kept; echo probe.*',
              f"{status}\n{expansion}\nprobe.txt\n")

    if "bash" in enabled:
        # Reuse one expression to exercise the bytecode cache across both transitions.
        arithmetic = 'echo "$((++x + 1)):$x"'
        check("isolate cached Bash increments from Dash unary signs",
              f"x=2; {arithmetic}; cjshopt dialect dash {{ {arithmetic}; }}; {arithmetic}",
              "4:3\n4:3\n5:4\n", session="bash")

        check("keep Bash localvar_inherit separate from Dash defaults",
              f"{PROBE}; shopt -u localvar_inherit; probe; cjshopt dialect dash; probe; "
              "cjshopt dialect bash; probe; shopt -q localvar_inherit; echo $?",
              "<>\n<outer>\n<>\n1\n", session="bash")

    if "posix" in enabled:
        locale = utf8_locale()
        if locale != "C":
            pattern = 'case é in ?) echo one;; ??) echo two;; esac'
            check("isolate byte patterns from character patterns in a UTF-8 locale",
                  f"LC_ALL={locale}; {pattern}; cjshopt dialect dash; {pattern}; "
                  f"cjshopt dialect posix; {pattern}", "one\ntwo\none\n", session="posix")
        check("restore the exported Dash variable across nested sh scopes",
              'echo "${POSIXLY_CORRECT-unset}"; export POSIXLY_CORRECT=chosen; '
              "cjshopt dialect sh { printenv POSIXLY_CORRECT; "
              "cjshopt dialect dash { printenv POSIXLY_CORRECT; }; "
              "printenv POSIXLY_CORRECT; }; printenv POSIXLY_CORRECT",
              "unset\n1\nchosen\n1\nchosen\n")


def check_pipe_input(binary, flags, script, channel):
    """Control how many bytes the parser can read before the first command."""
    data = script.encode()
    if channel == "live":
        first, rest = data, b"echo second\n"
    else:
        size = BUFFER_SIZE if channel == "buffered" else BUFFER_SIZE // 2
        first, rest = data[:size], data[size:]
    with tempfile.TemporaryDirectory() as home:
        env = {"HOME": home, "PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb"}
        # communicate() writes at most PIPE_BUF bytes at once. Dash can read
        # between those writes. Queue the required prefix before the shell starts.
        r, w = os.pipe()
        with os.fdopen(r, "rb", buffering=0) as reader, os.fdopen(w, "wb", buffering=0) as writer:
            os.set_blocking(w, False)
            if writer.write(first) != len(first):
                raise AssertionError("The input pipe cannot hold the first chunk.")
            with subprocess.Popen([binary, *flags], cwd=home, env=env, start_new_session=True,
                                  stdin=reader, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as child:
                reader.close()
                try:
                    if channel != "buffered" and not select.select([child.stdout], [], [], 5)[0]:
                        raise AssertionError("The shell did not respond before the second chunk.")
                    if not select.select([], [writer], [], 5)[1] or writer.write(rest) != len(rest):
                        raise AssertionError("The shell did not accept the second chunk.")
                    writer.close()
                    out, err = child.communicate(timeout=10)
                except (OSError, subprocess.TimeoutExpired, AssertionError):
                    if child.poll() is None:
                        os.killpg(child.pid, signal.SIGKILL)
                    child.wait(timeout=5)
                    raise
                return child.returncode, out.decode(), err.decode()


def check_delayed_refill(binary, flags, consumer):
    """Let the parent refill after it starts a child that will read later."""
    with tempfile.TemporaryDirectory() as home:
        env = {"HOME": home, "PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb"}
        with subprocess.Popen([binary, *flags], cwd=home, env=env, start_new_session=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE) as child:
            first = ("mkfifo gate\nexec 7<&0; { read token <gate; cjshopt dialect bash; "
                     f"{consumer}; }} & echo READY\n")
            try:
                child.stdin.write(first.encode())
                child.stdin.flush()
                if not select.select([child.stdout], [], [], 5)[0]:
                    raise AssertionError("The reader did not reach the next input chunk.")
                ready = child.stdout.readline()
                if ready != b"READY\n":
                    raise AssertionError(f"Unexpected ready line {ready!r}")
                suffix = b"echo unblock >gate; wait\n: payload\necho end\n"
                out, err = child.communicate(suffix, timeout=10)
            except (BrokenPipeError, subprocess.TimeoutExpired, AssertionError):
                if child.poll() is None:
                    os.killpg(child.pid, signal.SIGKILL)
                child.wait(timeout=5)
                raise
            return child.returncode, (ready + out).decode(), err.decode()


def check_single_relay(binary, flags):
    """Count shell processes while a second external command waits."""
    with tempfile.TemporaryDirectory() as home:
        env = {"HOME": home, "PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb"}
        with subprocess.Popen([binary, *flags], cwd=home, env=env, start_new_session=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE) as child:
            first = ('cjshopt dialect bash { /usr/bin/printf READY; /usr/bin/sleep 2; }; '
                     'read v; echo "got:$v"\n')
            prefix = buffered_prefix(first)
            try:
                child.stdin.write(prefix.encode())
                child.stdin.flush()
                if not select.select([child.stdout], [], [], 5)[0]:
                    raise AssertionError("The external command did not announce readiness.")
                ready = os.read(child.stdout.fileno(), 5)
                deadline = time.monotonic() + 5
                processes = []
                observed = None
                count = -1
                while time.monotonic() < deadline:
                    processes = []
                    for entry in Path("/proc").iterdir():
                        if not entry.name.isdigit():
                            continue
                        try:
                            fields = (entry / "stat").read_text().rsplit(")", 1)[1].split()
                            if int(fields[3]) == child.pid:
                                processes.append((entry / "comm").read_text().strip())
                        except (OSError, ValueError, IndexError):
                            continue
                    if "sleep" in processes:
                        if observed is None:
                            observed = time.monotonic()
                        count = max(count, processes.count(Path(binary).name))
                        if time.monotonic() - observed >= 0.2:
                            break
                    time.sleep(0.01)
                child.stdin.write(b": payload\necho end\n")
                child.stdin.close()
                child.stdin = None
                out, err = child.communicate(timeout=10)
                return child.returncode, (ready + out).decode(), err.decode(), count
            except (BrokenPipeError, subprocess.TimeoutExpired, AssertionError):
                if child.poll() is None:
                    os.killpg(child.pid, signal.SIGKILL)
                child.wait(timeout=5)
                raise


def check_input(check, enabled):
    if "bash" in enabled:
        payload = "#" + "x" * 32768 + "\n"
        check("pass more than one buffer to a child",
              "cjshopt dialect bash; cat\n" + payload, payload, channel="pipe")
        check("hide a live read from a child trap",
              "cjshopt dialect bash; trap 'echo spurious' CHLD; "
              'read -r v; echo "$v"; read -r v; echo "more:$v"\nhello\n',
              "hello\nmore:echo second\n", channel="live")
        check("share a live pipe with a child", "cjshopt dialect bash; cat\nfirst\n",
              "first\necho second\n", channel="live")
        check("preserve data when a child consumes only the first prefix",
              "(cjshopt dialect bash; exec dd bs=1 count=6 2>/dev/null)\nfirst\necho tail\n",
              "first\ntail\nsecond\n", channel="live")
        # The harness keeps the pipe open until it sees the first output line.
        for label, action, data, expected in (
            ("read", 'read v; read -t 0; echo "$?:$v"', "hello", "1:hello\nsecond\n"),
            ("mapfile", 'mapfile -n 1 -t a; read -t 0; echo "$?:$a"', "hello", "1:hello\nsecond\n"),
            ("alias", 'exec 7<&0; read -u 7 v; read -u 7 -t 0; echo "$?:$v"; exec 7<&-',
             "hello", "1:hello\nsecond\n"),
            ("partial", 'read -r -n 2 v; read -t 0; echo "$?:$v"', "okecho next", "0:ok\nnext\nsecond\n"),
            ("resume", 'read v; read -t 0; echo "$?:$v"; read u; echo "more:$u"',
             "hello", "1:hello\nmore:echo second\n"),
            ("pipeline", 'cat | dd bs=1 count=6 2>/dev/null; echo tail',
             "hello", "hello\ntail\n"),
        ):
            for mode, command in (
                ("session", action),
                ("eval", f"cjshopt dialect eval bash '{action}'"),
                ("child", f"(cjshopt dialect bash; {action})"),
            ):
                check(f"probe a live pipe after {label} in a Bash {mode}",
                      f"{command}\n{data}\n", expected, channel="live",
                      session="bash" if mode == "session" else "dash")
        check("hide the saved input from a child",
              "cjshopt dialect bash; echo exposed 2>/dev/null <&10\necho next\n",
              "next\n", channel="pipe")

    for channel in ("pipe", "file"):
        if "bash" in enabled:
            buffered = "buffered" if channel == "pipe" else channel
            for external, expected in (("/usr/bin/true", ""),
                                       ("/usr/bin/true; /usr/bin/true", ""),
                                       ("/usr/bin/printf ready", "ready")):
                first = (f"cjshopt dialect bash {{ {external}; }}; read v; "
                         'echo "got:$v"\n')
                check(f"read past a buffered {channel} after {external}",
                      buffered_prefix(first) + ": payload\necho end\n",
                      f"{expected}got:: payload\nend\n", channel=buffered)
                if channel == "pipe":
                    first = (f"cjshopt dialect bash {{ {external}; }}; echo GATE; read v; "
                             'echo "got:$v"\n')
                    padding = "x" * (BUFFER_SIZE // 2 - 1)
                    check(f"read after half a pipe buffer with {external}",
                          buffered_prefix(first) + ": payload\necho end\n",
                          f"{expected}GATE\ngot:{padding}\nend\n", channel="partial")
            for redirect, expected in (("<data", "0:redirected\nend\n"),
                                       ("</dev/null", "1:\nend\n"), ("<&-", "1:\nend\n"),
                                       ("<&7", "0:echo end\n")):
                first = ("echo redirected >data; exec 7<&0; cjshopt dialect bash { /usr/bin/true; }; "
                         f'read a; read b {redirect}; echo "$a|$?:$b"\n')
                check(f"use {redirect} after a buffered read from a {channel}",
                      buffered_prefix(first) + ": one\necho end\n",
                      ": one|" + expected, channel=buffered)
            # The foreground reader cannot wait for the parent to refill its buffer.
            command = '(cjshopt dialect bash; read -r -t 1 v; echo "rc=$? v=$v")\n'
            check(f"see EOF in a foreground reader on a {channel}", command,
                  "rc=1 v=\n", channel=channel)
            padding = buffered_prefix(command).removeprefix(command)
            check(f"read after a buffer boundary in a foreground reader on a {channel}",
                  padding + command + ": payload\necho end\n",
                  "rc=0 v=: payload\nend\n", channel=buffered)
        for dialect in enabled:
            if dialect not in {"bash", "cjsh", "posix", "zsh"}:
                continue
            select = f"cjshopt dialect {dialect}"
            label = f"read from a {channel} after selecting {dialect}"
            tail = ': input\necho "<$v>"\n'
            for mode, code in (
                ("direct", f"{select}\nread v"),
                ("inline", f"{select}; read v"),
                ("block", f"{select} {{ read v; }}"),
                ("eval", f"cjshopt dialect eval {dialect} 'read v'"),
                ("function", f"f() {{ {select}; read v; }}\nf"),
                ("nul", f"echo ignored >/dev/null\n{select}\nread v"),
            ):
                script = code + "\n" + tail
                if mode == "nul":
                    script = script.replace("input", "in\0put")
                expected = "<: in\0put>\n" if mode == "nul" and dialect == "zsh" else "<: input>\n"
                check(f"{label} in {mode}", script, expected, channel=channel)
            check(f"{label} twice", select + '\nread v\n: first\nread w\n: second\necho "$v/$w"\n',
                  ": first/: second\n", channel=channel)
            check(f"{label} with temporary redirection",
                  f'echo redirected >data\n{select}\nread a <data\nread b\n: second\necho "$a/$b"\n',
                  "redirected/: second\n", channel=channel)
            check(f"return to a buffered {channel} from {dialect}",
                  'cjshopt dialect dash\nread v\necho next\necho "<$v>"\n', "next\n<>\n",
                  session=dialect, channel=channel)
        if "bash" in enabled:
            check(f"hide internal reads on a {channel} from CHLD traps",
                  "cjshopt dialect bash; trap 'echo spurious' CHLD; read -r v; echo \"$v\"\n"
                  "hello\n#" + "x" * 2048 + "\necho done\n",
                  "hello\ndone\n", channel=channel)
            for action, expected in (
                ('read -r -u 7 v; echo "got:$v"', "got:: payload"),
                ('mapfile -u 7 -n 1 -t a; echo "got:$a"', "got:: payload"),
                ('dd bs=1 count=10 <&7 2>/dev/null', ": payload"),
            ):
                check(f"read the next {channel} line in a delayed job with {action}",
                      "mkfifo gate\nexec 7<&0; { read token <gate; cjshopt dialect bash; "
                      + action + "; } &\necho first\necho unblock >gate; wait\n: payload\necho end\n",
                      f"first\n{expected}\nend\n", channel=channel)
            check(f"read a delayed {channel} line after an external command",
                  "mkfifo gate\nexec 7<&0; { read token <gate; cjshopt dialect bash; "
                  "read -r -u 7 v; echo \"got:$v\"; } &\n"
                  "cjshopt dialect bash { /usr/bin/true; }\n"
                  "echo unblock >gate; wait\n: payload\necho end\n",
                  "got:: payload\nend\n", channel=channel)
            for limit in (3, 4, 5, 6, 7, 8, 12, 16, 20, 21, 22):
                check(f"share a {channel} when descriptors stop at {limit}",
                      f'ulimit -n {limit}; (cjshopt dialect bash; read v; echo "got:$v")\n'
                      ': payload\necho end\n', "got:: payload\nend\n", channel=channel,
                      descriptor_limit=limit)
                check(f"read a {channel} after the session limits descriptors to {limit}",
                      f'ulimit -n {limit}; cjshopt dialect bash; read -t 1 v; echo "got:$v"\n'
                      ': payload\necho end\n', "got:: payload\nend\n", channel=channel,
                      descriptor_limit=limit)
                if limit <= 8:
                    check(f"refill a {channel} after lowering the descriptor limit to {limit}",
                          f"ulimit -n {limit}\n#" + "x" * 32768 + "\n"
                          '(cjshopt dialect bash; read -r v; echo "got:$v")\n: payload\necho end\n',
                          "got:: payload\nend\n", channel=channel, descriptor_limit=limit)
            for name, code in (
                ("read", 'read -r v; read -r u; echo "got:$u"'),
                ("mapfile", 'read -r v; mapfile -n 1 -t a; echo "got:$a"'),
                ("alias", 'exec 7<&0; read -r v; read -u 7 -r u; echo "got:$u"; exec 7<&-'),
                ("external", 'read -r v; printf "got:"; dd bs=1 count=10 2>/dev/null'),
            ):
                for mode, command in (
                    ("eval", f"cjshopt dialect eval bash '{code}'"),
                    ("child", f"(cjshopt dialect bash; {code})"),
                ):
                    check(f"continue a long {channel} after the first buffer with {name} in {mode}",
                          command + "\n" + "x" * 32768 + "\n: payload\necho end\n",
                          "got:: payload\nend\n", channel=channel)
            check(f"probe a pending line from a {channel}",
                  'cjshopt dialect bash\nread -t 0; echo ready=$?; read -r v\n: input\necho "$v"\n',
                  "ready=0\n: input\n", channel=channel)
            check(f"resume a partial read from a {channel}",
                  'cjshopt dialect bash\nIFS= read -r -n 2 v\n: echo second\necho "$v"\n',
                  "second\n: \n", channel=channel)
            check(f"leave a {channel} buffered after a readiness probe",
                  "cjshopt dialect eval bash 'read -t 0'; echo ready=$?; read v; "
                  'echo "got=<$v>"\necho next\n', "ready=0\ngot=<>\nnext\n", channel=channel)
            for name, command in (
                ("direct", "cjshopt dialect bash\nmapfile -t -n 1 a"),
                ("inline", "cjshopt dialect bash; mapfile -t -n 1 a"),
                ("block", "cjshopt dialect bash { mapfile -t -n 1 a; }"),
                ("eval", "cjshopt dialect eval bash 'mapfile -t -n 1 a'"),
            ):
                check(f"read a {channel} with mapfile in {name}",
                      command + '\n: input\ncjshopt dialect bash\necho "<${a[0]}>"\n',
                      "<: input>\n", channel=channel)
            check(f"share a {channel} with a mapfile callback",
                  "cjshopt dialect bash\nconsume() { read -r value; echo cb=$value; }\n"
                  "mapfile -t -s 1 -n 2 -c 1 -C consume a\n: skip\n: one\n: two\n: three\n: four\n"
                  'echo "${a[0]}/${a[1]}"\n', "cb=: two\ncb=: four\n: one/: three\n", channel=channel)
            check(f"resume a {channel} after a mapfile delimiter",
                  "cjshopt dialect bash; mapfile -t -d : -n 1 a\n:echo second\n"
                  'echo "<${a[0]}>"\n', "second\n<>\n", channel=channel)
            for name, command in (
                ("direct", "cjshopt dialect bash\ncat"),
                ("inline", "cjshopt dialect bash; cat"),
                ("block", "cjshopt dialect bash { cat; }"),
                ("eval", "cjshopt dialect eval bash 'cat'"),
                ("function", "f() { cjshopt dialect bash; cat; }\nf"),
                ("replace", "cjshopt dialect bash; exec cat"),
            ):
                check(f"share the remaining {channel} with an external command in {name}",
                      command + "\necho payload\n", "echo payload\n", channel=channel)
            for label, command in (
                ("redirection", "cat <&7"),
                ("inherited", "sh -c 'cat <&7'"),
                ("other stream", "sh -c 'cat <&7' </dev/null"),
                ("substitution", 'echo "$(cat <&7)"'),
                ("pipeline", "cat <&7 | cat"),
                ("replace", "exec cat <&7"),
            ):
                check(f"inherit an alias of the buffered {channel} in {label}",
                      f"cjshopt dialect bash\nexec 7<&0\n{command}\necho payload\n",
                      "echo payload\n", channel=channel)
            for label, action in (
                ("spawn", TRUE),
                ("fork", "( : )"),
                ("capture", f"v=$({TRUE})"),
                ("pipeline", "true | cat"),
            ):
                check(f"retain a {channel} alias after {label}",
                      f"cjshopt dialect bash; {action}; exec 7<&0\n"
                      'read -r -u 7 v; echo "got:$v"\n: payload\necho end\n',
                      "got:: payload\nend\n", channel=channel)
            check(f"preserve a {channel} after a child uses separate input",
                  "cjshopt dialect eval bash 'cat </dev/null'; read v; "
                  'echo "got=<$v>"\necho next\n', "got=<>\nnext\n", channel=channel)
            for name, command in (
                ("subshell", '(cjshopt dialect bash; read v; echo "read:$v")'),
                ("substitution", 'echo "$(cjshopt dialect bash; read v; echo read:$v)"'),
                ("pipeline", '{ cjshopt dialect bash; read v; echo "read:$v"; } | cat'),
                ("mapfile", '(cjshopt dialect bash; mapfile -t -n 1 a; echo "read:${a[0]}")'),
                ("external", '(cjshopt dialect bash; cat)'),
                ("exec", '(cjshopt dialect bash; exec cat)'),
            ):
                expected = "echo payload\necho end\n" if name in {"external", "exec"} else "read:echo payload\nend\n"
                check(f"select Bash inside {name} with a buffered {channel}",
                      command + "\necho payload\necho end\n", expected, channel=channel)
            check(f"change the {channel} descriptor in a mapfile callback",
                  "cjshopt dialect bash\necho replacement >data; exec 7<&0; cb() { exec 7<data; }; "
                  'mapfile -t -C cb -c 1 -u 7 -n 2 a; echo "${a[0]}/${a[1]}"\n: first\necho end\n',
                  ": first/replacement\nend\n", channel=channel)
            for prefix in ("", "exec "):
                check(f"recover the {channel} after a partial {prefix}read in a child",
                      f"(cjshopt dialect bash; {prefix}dd bs=1 count=2 2>/dev/null)\n"
                      ": echo suffix\necho end\n", ": suffix\nend\n", channel=channel)
            for name, command in (
                ("read", "read -u 7 line; echo read:$line"),
                ("mapfile", "mapfile -u 7 -t -n 1 a; echo read:${a[0]}"),
            ):
                check(f"consume the {channel} with {name} from a duplicate of standard input",
                      f"cjshopt dialect eval bash 'exec 7<&0; {command}; exec 7<&-'\n"
                      "echo payload\necho end\n", "read:echo payload\nend\n", channel=channel)
            for name, command in (
                ("subshell", '(read v; echo "read:$v")'),
                ("substitution", 'echo "$(read v; echo read:$v)"'),
                ("pipeline", '{ read v; echo "read:$v"; } | cat'),
            ):
                check(f"resume the {channel} after a {name}",
                      f"cjshopt dialect eval bash '{command}'\necho payload\necho end\n",
                      "read:echo payload\nend\n", channel=channel)


def check_resources(check):
    # Preserve the completed lookups if a definition inspects the active hash table.
    for name, script in REFERENCE_CRASHES.items():
        status = "s=0\n" if name == "path cache missing after" else ""
        check(f"complete {name} without a signal", script, "/bin/cat\n" + status + "/bin/cat\n")

    # Exercise frame reallocation, redefinition and descriptor cleanup under ASan.
    body = "probe"
    for _ in range(16):
        body = f"cjshopt dialect dash {{ {body}; }}"
    # Linux exposes descriptors in procfs. Compare each count with the first count.
    check("repeatedly replace and remove a nested sticky definition",
          f"{PROBE}; i=0; while [ $i -lt 64 ]; do "
          f"cjshopt dialect dash {{ kept() {{ {body}; }}; }}; kept > result; "
          "unset -f kept; if [ -d /proc/$$/fd ]; then set -- /proc/$$/fd/*; "
          'if [ "$i" -eq 0 ]; then count=$#; fi; [ "$count" -eq "$#" ] || exit 91; fi; '
          "i=$((i+1)); done; cat result; cjshopt dialect functions; "
          f'echo "$v"; {STATUS}', "<outer>\nouter\ndash\n")


def main(binary):
    flags = ["--no-config", "--no-sh-warning"]
    rc, output, errors = run(binary, flags, "cjshopt dialect --list")
    if rc or errors:
        raise AssertionError(f"Cannot list compiled dialects. {errors!r}")
    enabled = output.splitlines()
    if "dash" not in enabled:
        raise AssertionError(f"Missing Dash selector in {enabled!r}")

    total = failures = skipped = 0
    brief = Repr()
    brief.maxstring = 300

    def check(label, script, stdout, session="dash", status=0, error=None, channel=None,
              descriptor_limit=None):
        nonlocal total, failures, skipped
        if differential.needs_descriptors(descriptor_limit):
            print(f"SKIP {label} leaves too few descriptors for sanitizers.")
            skipped += 1
            return
        total += 1
        prefix = [*flags, "--dialect", session]
        if channel == "staged":
            rc, out, err = check_delayed_refill(binary, prefix, script)
            actual = rc, out, err
        elif channel in ("live", "buffered", "partial"):
            actual = check_pipe_input(binary, prefix, script, channel)
        elif channel == "relay":
            rc, out, err, count = check_single_relay(binary, prefix)
            actual = rc, out, err if count == 2 else err + f"Expected one relay, found {count - 1}."
        elif channel:
            case = startup.Invocation((), script.encode(), argv0="cjsh", regular_input=channel == "file")
            with tempfile.TemporaryDirectory() as temp:
                rc, out, err, _ = startup.run(binary, prefix, case, Path(temp) / "work")
                actual = rc, out.decode(), err.decode()
        else:
            actual = run(binary, prefix, script)
        matched = error in actual[2].lower() if error else not actual[2]
        if actual[:2] != (status, stdout) or not matched:
            failures += 1
            print(f"FAIL {label}\n  expected {brief.repr((status, stdout, error))}"
                  f"\n  got {brief.repr(actual)}")

    for other in enabled:
        if other in {"dash", "bash", "cjsh", "posix", "zsh"}:
            check_pair(check, other)
    check("interpret executable text files with the active dialect",
          "echo 'cjshopt dialect status' >plain; chmod +x plain; ./plain; PATH=. plain; exec ./plain",
          "dash\n" * 3)
    check("keep the active interpreter when SHELL and PATH change",
          "echo 'cjshopt dialect status' >plain; chmod +x plain; "
          f"export SHELL={external_utility('false')} PATH=.; "
          "plain; exec ./plain", "dash\ndash\n")
    check_bindings(check, enabled)
    check_options(check, enabled)
    check_resources(check)
    check_input(check, enabled)
    if "bash" in enabled:
        check("read after the parent refills a pipe", 'read -r -u 7 v; echo "got:$v"',
              "READY\ngot:: payload\nend\n", channel="staged")
        for consumer in ("dd", "exec dd"):
            check(f"run {consumer} after the parent refills a pipe",
                  f"{consumer} bs=1 count=10 <&7 2>/dev/null",
                  "READY\n: payload\nend\n", channel="staged")
        if sys.platform.startswith("linux") and Path("/proc").is_dir():
            check("keep one input relay across external commands", "",
                  "READYgot:: payload\nend\n", channel="relay")
    check_sticky(check, enabled)
    print(f"CJSH_TEST_COUNTS passed={total - failures} failed={failures} skipped={skipped}")
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main(str(Path(sys.argv[1]).resolve())))
