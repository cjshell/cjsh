#!/usr/bin/env python3

# test_scoped_dialects.py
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

"""Check dialect semantics, scope restoration, and the lifetime of script definitions."""

from itertools import product
from pathlib import Path
from reprlib import Repr
from shlex import quote
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_recorded_cases import read_cases
from test_shell_dialect import run


MODULES = Path(__file__).resolve().parents[2] / "cjsh-core/src/dialect/modules"
PROBES = {
    "cjsh": ('false | true; printf "<%s>\\n" "$PIPESTATUS"', "<1 0>"),
    "posix": ('printf "posix=%s\\n" "$POSIXLY_CORRECT"', "posix=1"),
    "bash": ('a=(red blue); echo "${BASH_VERSINFO[0]}:${a[1]}"', "5:blue"),
    "zsh": ('a=(red blue); print -r -- "${a[1]}"', "red"),
}

STATUS = "cjshopt dialect status"
FRAME = STATUS + '; echo "posix=${POSIXLY_CORRECT-unset}"'
RESULT = 'echo "rc=$?"; ' + STATUS


def frame(dialect):
    return dialect + "\nposix=" + ("1" if dialect == "posix" else "unset") + "\n"


def check_transitions(check, probes=PROBES):
    # The harness omits USER and LOGNAME. A container UID can lack a passwd entry.
    for session in probes:
        check("initialize shell defaults without inherited user names",
              f"{FRAME}; " + 'echo "${PWD:+cwd}:${SHLVL-unset}:${IFS+ifs}:${PS1+ps1}:${CJSH_VERSION+version}"',
              frame(session) + "cwd:1:ifs:ps1:version\n", session)

    for session, target in product(probes, repeat=2):
        probe, result = probes[target]
        body = f"{STATUS}; {probe}"
        check(f"evaluate {target}", f"cjshopt dialect eval {target} -- {quote(body)}; {RESULT}",
              f"{target}\n{result}\nrc=0\n{session}\n", session)

        definition = f"later() {{ {body}; return 17; }}"
        check(f"call sticky {target} twice",
              f"cjshopt dialect eval {target} {quote(definition)}; "
              f"later; {RESULT}; later; {RESULT}; cjshopt dialect functions",
              f"{target}\n{result}\nrc=17\n{session}\n" * 2 + f"later: {target}\n", session)

        check(f"inherit {target} in subshell and command substitution",
              f"cjshopt dialect eval {target} " +
              quote(f'({STATUS}; cjshopt dialect {session}); echo "$({STATUS})"; {STATUS}') +
              f"; {STATUS}", (target + "\n") * 3 + session + "\n", session)

        check(f"change active dialect to {target} inside a scope",
              f"cjshopt dialect eval {session} " +
              quote(f"cjshopt dialect {target}; {FRAME}") + f"; {FRAME}",
              frame(target) + frame(session), session)

        reader = 'unset got; echo line | read got; echo "<${got-unset}>"'
        expected = "<line>" if target == "zsh" else "<unset>"
        check(f"read in the final pipeline stage in {target}",
              f"cjshopt dialect eval {target} {quote(reader)}; {STATUS}",
              f"{expected}\n{session}\n", session)

        loop = ('for step in 1 2 3; do if [ "$step" = 2 ]; then continue; fi; '
                f'later; echo "$step:$?"; {STATUS}; done')
        check(f"repeat a sticky {target} function in a loop",
              f"cjshopt dialect eval {target} {quote(definition)}; {loop}",
              "".join(f"{target}\n{result}\n{i}:17\n{session}\n" for i in (1, 3)), session)

        args = ("two words", "", "--", "$HOME", "*", "a;b", "a'b")
        check(f"run {target} with literal arguments",
              f"show() {{ {STATUS}; printf '<%s>\\n' \"$@\"; return 19; }}; "
              f"cjshopt dialect run {target} -- show {' '.join(map(quote, args))}; {RESULT}",
              target + "\n" + "".join(f"<{value}>\n" for value in args) +
              f"rc=19\n{session}\n", session)

        contents = (f'{STATUS}; printf "%s:<%s>:<%s>\\n" "$#" "$1" "$2"; '
                    f'{definition}; return 23; echo unreachable')
        check(f"source {target} with return and sticky definition",
              f"set -- outer; printf '%s\\n' {quote(contents)} > './script file'; "
              f"cjshopt dialect source {target} -- './script file' 'a b' ''; {RESULT}; "
              f'echo "$#:$1"; later; {RESULT}',
              f"{target}\n2:<a b>:<>\nrc=23\n{session}\n1:outer\n"
              f"{target}\n{result}\nrc=17\n{session}\n", session)

        for inner in probes:
            nested = (f'{FRAME}; cjshopt dialect eval {inner} {quote(FRAME + "; false")}; '
                      f'echo "inner=$?"; {FRAME}')
            check(f"restore {target} after nested {inner}",
                  f"cjshopt dialect eval {target} {quote(nested)}; {FRAME}",
                  frame(target) + frame(inner) + "inner=1\n" + frame(target) + frame(session),
                  session)
            trap = f"trap {quote('calls=$((calls+1)); ' + FRAME)} USR1"
            fire = f"kill -s USR1 $$; {FRAME}"
            check(f"run a sticky {target} signal trap twice in {inner}",
                  f"calls=0; cjshopt dialect eval {target} {quote(trap)}; "
                  f"cjshopt dialect eval {inner} {quote(fire + '; ' + fire)}; "
                  f'trap - USR1; {FRAME}; echo "$calls"',
                  (frame(target) + frame(inner)) * 2 + frame(session) + "2\n", session)


def check_control_flow(check):
    for session, target in product(PROBES, repeat=2):
        for code in (0, 37):
            body = f"{FRAME}; return {code}; echo unreachable"
            check(f"return {code} from a {target} eval in a function",
                  f"f() {{ cjshopt dialect eval {target} {quote(body)}; echo unreachable; }}; "
                  f"f; echo rc=$?; {FRAME}", frame(target) + f"rc={code}\n" + frame(session),
                  session)
        for action in ("break", "continue", "break 2", "continue 2"):
            body = f"{FRAME}; {action}; echo unreachable"
            transfer = f"cjshopt dialect eval {target} {quote(body)}; echo unreachable"
            if action.endswith(" 2"):
                transfer = f"for inner in x y; do {transfer}; done; echo unreachable"
            iterations = 1 if action.startswith("break") else 2
            check(f"{action} from a {target} eval in a loop",
                  f"for i in 1 2; do {FRAME}; {transfer}; done; {FRAME}",
                  (frame(session) + frame(target)) * iterations + frame(session), session)


def check_builtin_forms(check):
    for name in (*PROBES, "sh"):
        target = "posix" if name == "sh" else name
        for option in (f"--dialect {name}", f"--dialect={name}"):
            check(f"eval {option} joins words after --",
                  f"eval {option} -- cjshopt dialect status; {RESULT}",
                  f"{target}\nrc=0\ncjsh\n")
            for command in ("source", "."):
                check(f"{command} {option} accepts a file with a leading dash",
                      f"echo '{STATUS}' > ./-probe; PATH=.:$PATH; "
                      f"{command} {option} -- -probe; {RESULT}",
                      f"{target}\nrc=0\ncjsh\n")

    for session in ("bash", "zsh", "posix"):
        for name in ("eval", "source", "."):
            command = f"{name} --dialect cjsh " + ("echo bad" if name == "eval" else "./helper")
            script = f"echo 'echo bad' > helper; {command}; {RESULT}"
            if session == "posix" and name == ".":
                check(command, script, "", session, status=2, error="invalid option")
            elif session == "posix" and name == "source":
                check(command, script, "", session, status=2, error="POSIX009")
            elif session == "posix":
                check(command, script, f"rc=127\n{session}\n", session, error="command not found")
            elif session == "zsh" and name == "eval":
                check(command, script, "rc=127\nzsh\n", session, error="--dialect: command not found")
            elif session == "zsh":
                check(command, script, "rc=127\nzsh\n", session,
                      error="cannot read file: --dialect")
                check(f"{name} uses --dialect as the filename",
                      'echo \'print -r -- "operands:$1:$2"; return 5\' > ./--dialect; '
                      f"PATH=.:$PATH; {command}; {RESULT}",
                      "operands:cjsh:./helper\nrc=5\nzsh\n", session)
            else:
                check(command, script, f"rc=2\n{session}\n", session, error="invalid option")


def check_operand_order(check):
    increment = "$((i+=1))"
    operands = (
        (increment, "$i", "0:2"),
        (increment, '"$i"', "0:2"),
        (increment, "${i}", "0:2"),
        ('"$i"', increment, "1:2"),
        (increment, increment, "1:3"),
        (increment, "2", "0:2"),
        (increment, '"2"', "0:2"),
        ('"-2"', "-2", "0:1"),
    )
    for mode, command, (left, right, result) in product(PROBES, ("test", "["), operands):
        expression = f"{command} {left} -eq {right}" + (" ]" if command == "[" else "")
        script = f'i=1; {expression}; echo "$?:$i"'
        check(f"expand {expression} from left to right", script, result + "\n", mode)
        definition = f"compare() {{ {script}; }}"
        check(f"expand {expression} in a sticky {mode} function",
              f"cjshopt dialect eval {mode} {quote(definition)}; compare; {STATUS}",
              f"{result}\ncjsh\n")


def check_pipeline_output(check):
    for session in PROBES:
        for size in (0, 1, 510, 511, 512, 513, 4095, 4096, 4097):
            payload = "x" * size
            pipe = f"printf '{payload}' | /bin/cat; echo '{payload}' | /bin/cat"
            check(f"write {size} bytes with printf and echo in {session}",
                  f"cjshopt dialect eval {session} {quote(pipe)}; {STATUS}",
                  payload * 2 + "\ncjsh\n")
        for arguments, expected in (('"%s" "a b"', "a b"), (r"'a\nb'", "a\nb"),
                                    ("-- -n", "-n"), ("'%%'", "%"), ("'αß'", "αß")):
            pipe = f"printf {arguments} | /bin/cat"
            check(f"format {arguments} in a {session} pipeline",
                  f"cjshopt dialect eval {session} {quote(pipe)}; {STATUS}",
                  expected + "cjsh\n")


def check_operands_and_errors(check):
    for session in PROBES:
        for action in ("eval", "source", "run"):
            check(f"{action} needs a dialect",
                  f"cjshopt dialect {action}; {RESULT}", f"rc=2\n{session}\n",
                  session, error="missing dialect name")
            check(f"{action} rejects unknown dialect before execution",
                  f"cjshopt dialect {action} unknown echo bad; {RESULT}",
                  f"rc=2\n{session}\n", session, error="invalid dialect")
        for action, error in (("run sh --", "missing command operand"),
                              ("source bash --", "missing file operand"),
                              ("functions extra", "does not accept")):
            check(f"invalid operands for {action}", f"cjshopt dialect {action}; {RESULT}",
                  f"rc=2\n{session}\n", session, error=error)
        check("empty eval succeeds", f"cjshopt dialect eval bash --; {RESULT}",
              f"rc=0\n{session}\n", session)
        check("run propagates a failing command",
              f"cjshopt dialect run sh false; {RESULT}", f"rc=1\n{session}\n", session)
        check("a child cannot replace a parent definition",
              f"cjshopt dialect eval bash 'f() {{ {STATUS}; }}'; "
              f"(cjshopt dialect eval zsh 'f() {{ {STATUS}; }}'; f); f; {STATUS}",
              f"zsh\nbash\n{session}\n", session)

    for command in ("eval", "source", "."):
        for option, error in (("--dialect", "requires a dialect name"),
                              ("--dialect=bad", "invalid dialect"),
                              ("--dialect bad", "invalid dialect")):
            check(f"{command} rejects {option}", f"{command} {option}; {RESULT}",
                  "rc=2\ncjsh\n", error=error)

    for source in ("command", "file", "stdin", "eval", "dot"):
        check(f"scoped function from {source}",
              f"cjshopt dialect eval sh 'f() {{ {FRAME}; }}'; f; {FRAME}",
              frame("posix") + frame("cjsh"), source=source)
    check("source searches the explicit path",
          f"echo '{STATUS}' > nested/helper; echo 'echo wrong' > helper; "
          f"cjshopt dialect source bash -p nested helper; {RESULT}",
          "bash\nrc=0\ncjsh\n")
    check("missing source restores the caller",
          f"cjshopt dialect source posix ./missing; {RESULT}", "rc=1\ncjsh\n",
          error="cannot read file")
    check("POSIX eval syntax error exits with status 2",
          f"cjshopt dialect eval posix '[[ a = a ]]; echo bad'; {RESULT}",
          "", status=2, error="POSIX001")
    check("a child syntax error leaves the parent context intact",
          f"(cjshopt dialect eval posix '[[ a = a ]]'); {RESULT}",
          "rc=2\ncjsh\n", error="POSIX001")


def check_builtin_overrides(check, enabled):
    if not {"cjsh", "zsh"}.issubset(enabled):
        return
    check("restore ordinary alias commands after a scoped override",
          "alias plain=before; cjshopt dialect eval zsh 'alias -s suffix=value; alias -Ls'; "
          "alias -p; unalias plain; alias -p",
          "alias -s suffix=value\nalias plain='before'\n")


def check_array_writers(check, enabled):
    for session in ("bash", "cjsh"):
        if session not in enabled:
            continue
        check("update a stack entry and an ordinary array",
              'pushd -n alpha >/dev/null; DIRSTACK[1]=beta; DIRSTACK[0]=ignored; '
              'echo "${DIRSTACK[1]}:${#DIRSTACK[@]}"; dirstack=(same rest); '
              'echo "${dirstack[0]}:${dirstack[1]}"', "beta:2\nsame:rest\n", session)


def check_function_exports(check, enabled):
    exported = "printenv 'BASH_FUNC_probe%%' >/dev/null && echo exported || echo absent"
    for session in PROBES:
        if session not in enabled:
            continue
        check("use the profile rule for function exports",
              f"set -a; probe() {{ :; }}; set +a; {exported}; unset -f probe; {exported}",
              ("absent" if session == "posix" else "exported") + "\nabsent\n", session)
    for session in ("bash", "cjsh"):
        if session not in enabled or "zsh" not in enabled:
            continue
        check("remove an exported function from a different dialect",
              f"probe() {{ :; }}; declare -fx probe; {exported}; "
              f"cjshopt dialect eval zsh 'unset -f probe'; {exported}",
              "exported\nabsent\n", session)


def check_process_exports(check):
    observe = 'echo "shell=<${probe-absent}>"; printenv probe || echo absent'
    for session, target in product(PROBES, repeat=2):
        body = (f'scoped() {{ local probe="in scope"; export probe; {STATUS}; {observe}; '
                'probe=prefix printenv probe; return 7; }')
        for value in (None, "", "two words"):
            setup = "unset probe" if value is None else f"export probe={quote(value)}"
            result = "absent" if value is None else value
            check(f"restore the export {value!r} after a sticky {target} function returns",
                  f"{setup}; cjshopt dialect eval {target} {quote(body)}; "
                  f'scoped; echo "rc=$?"; {STATUS}; {observe}',
                  f"{target}\nshell=<in scope>\nin scope\nprefix\nrc=7\n"
                  f"{session}\nshell=<{result}>\n{result}\n", session)


def check_posixly_correct(check):
    for session in ("cjsh", "bash", "zsh"):
        check("a non-POSIX scope shares an ordinary assignment",
              "POSIXLY_CORRECT=before; cjshopt dialect eval zsh 'POSIXLY_CORRECT=after'; "
              'echo "$POSIXLY_CORRECT"', "after\n", session)
        for value in ("", "caller value"):
            setup = f"export POSIXLY_CORRECT={quote(value)}; "
            observe = FRAME + "; printenv POSIXLY_CORRECT"
            original = f"{session}\nposix={value}\n{value}\n"
            check(f"restore POSIXLY_CORRECT={value!r} after a runtime switch",
                  setup + f"cjshopt dialect eval bash {quote('cjshopt dialect posix; ' + observe)}; "
                  + observe, "posix\nposix=1\n1\n" + original, session)
            nested = observe + f"; cjshopt dialect eval zsh {quote(observe)}; " + observe
            check(f"preserve POSIXLY_CORRECT={value!r} across nested scopes",
                  setup + f"cjshopt dialect eval posix {quote(nested)}; " + observe,
                  f"posix\nposix=1\n1\nzsh\nposix={value}\n{value}\nposix\nposix=1\n1\n" +
                  original, session)
        check("a temporary POSIX scope preserves a readonly variable",
              f"readonly POSIXLY_CORRECT=caller; cjshopt dialect eval posix '{FRAME}'; "
              '(POSIXLY_CORRECT=other) 2>/dev/null || echo blocked; echo "$POSIXLY_CORRECT"',
              "posix\nposix=1\nblocked\ncaller\n", session)
        check("a readonly declaration applies to the temporary POSIX variable",
              "POSIXLY_CORRECT=outer; cjshopt dialect eval posix "
              "'readonly POSIXLY_CORRECT=inside; echo \"$POSIXLY_CORRECT\"'; "
              'echo "$POSIXLY_CORRECT"; POSIXLY_CORRECT=next; echo "$POSIXLY_CORRECT"',
              "inside\nouter\nnext\n", session)
        check("a readonly declaration for an ordinary variable remains global",
              "cjshopt dialect eval posix 'readonly ordinary=inside'; "
              '(ordinary=other) 2>/dev/null || echo blocked; echo "$ordinary"',
              "blocked\ninside\n", session)
        check("a scoped typeset +r cannot unlock the caller's POSIXLY_CORRECT",
              "readonly POSIXLY_CORRECT=caller; cjshopt dialect eval posix "
              "'cjshopt dialect zsh; typeset +r POSIXLY_CORRECT'; "
              '(POSIXLY_CORRECT=other) 2>/dev/null || echo blocked; echo "$POSIXLY_CORRECT"',
              "blocked\ncaller\n", session)
        check("repeated switches in one scope restore the exported value",
              "export POSIXLY_CORRECT=caller; cjshopt dialect eval bash "
              "'cjshopt dialect posix; printenv POSIXLY_CORRECT; "
              "cjshopt dialect zsh; printenv POSIXLY_CORRECT; "
              "cjshopt dialect posix; printenv POSIXLY_CORRECT'; "
              "printenv POSIXLY_CORRECT; POSIXLY_CORRECT=updated; printenv POSIXLY_CORRECT",
              "1\ncaller\n1\ncaller\nupdated\n", session)

    check("restore a floating-point variable and its precision after POSIX evaluation",
          "typeset -F 3 POSIXLY_CORRECT=3.5; cjshopt dialect eval posix true; "
          'POSIXLY_CORRECT+=1.25; echo "$POSIXLY_CORRECT"', "4.750\n", "zsh")
    check("a local readonly declaration still protects the local variable",
          "POSIXLY_CORRECT=before; f() { local POSIXLY_CORRECT=localvalue; "
          "cjshopt dialect eval posix 'readonly POSIXLY_CORRECT'; "
          '(POSIXLY_CORRECT=other) 2>/dev/null || echo blocked; echo "$POSIXLY_CORRECT"; }; '
          'f; POSIXLY_CORRECT=after; echo "$POSIXLY_CORRECT"', "blocked\nlocalvalue\nafter\n")
    check("allexport exports the temporary variable only in POSIX mode",
          "set -a; cjshopt dialect eval posix 'printenv POSIXLY_CORRECT'; set +a; "
          'printenv POSIXLY_CORRECT || echo absent; echo "${POSIXLY_CORRECT-hidden}"',
          "1\nabsent\nhidden\n")
    for session in ("cjsh", "bash", "zsh"):
        check("a local POSIXLY_CORRECT cannot replace the global value",
              "POSIXLY_CORRECT=global; f() { local POSIXLY_CORRECT=localvalue; "
              "cjshopt dialect eval posix ':'; echo \"$POSIXLY_CORRECT\"; }; "
              'f; echo "$POSIXLY_CORRECT"', "localvalue\nglobal\n", session)

    for session in ("cjsh", "bash", "zsh"):
        for commands in (FRAME, f"{FRAME}; cjshopt dialect eval bash true; {FRAME}"):
            call = f"cjshopt dialect eval posix {quote(commands)}; "
            expected = frame("posix") * commands.count(STATUS)
            check(f"restore POSIXLY_CORRECT indices after {commands}",
                  "POSIXLY_CORRECT[3]=three; POSIXLY_CORRECT[9]=nine; " + call +
                  'echo "${POSIXLY_CORRECT[3]}:${POSIXLY_CORRECT[9]}"',
                  expected + "three:nine\n", session)
            check(f"restore POSIXLY_CORRECT keys after {commands}",
                  "typeset -A POSIXLY_CORRECT; POSIXLY_CORRECT[one]=first; "
                  "POSIXLY_CORRECT[two]=last; " + call +
                  'echo "${POSIXLY_CORRECT[one]}:${POSIXLY_CORRECT[two]}"',
                  expected + "first:last\n", session)
            if session != "zsh":
                check(f"restore POSIXLY_CORRECT name reference after {commands}",
                      "value=caller; typeset -n POSIXLY_CORRECT=value; " + call +
                      'echo "$value"; value=updated; echo "$POSIXLY_CORRECT"',
                      expected + "caller\nupdated\n", session)


def check_pipestatus(check):
    check("restore the caller's precision after a Bash pipeline",
          "typeset -F 3 PIPESTATUS=3.5; cjshopt dialect eval bash 'true | false'; "
          'PIPESTATUS+=1.25; echo "$PIPESTATUS"', "4.750\n", "zsh")
    check("a readonly declaration for the temporary Bash array stays in its scope",
          "PIPESTATUS=outer; cjshopt dialect eval bash 'readonly PIPESTATUS'; "
          'echo "$PIPESTATUS"; PIPESTATUS=next; echo "$PIPESTATUS"',
          "outer\nnext\n", "zsh")
    check("a Bash callback cannot remove the caller's readonly declaration",
          "readonly PIPESTATUS=caller; cjshopt dialect eval bash 'f() { true | false; }'; f; "
          '(PIPESTATUS=other) 2>/dev/null || echo blocked; echo "$PIPESTATUS"',
          "blocked\ncaller\n", "zsh")
    check("a scoped typeset +r cannot unlock the caller's PIPESTATUS",
          "readonly PIPESTATUS=caller; cjshopt dialect eval bash "
          "'cjshopt dialect zsh; typeset +r PIPESTATUS'; "
          '(PIPESTATUS=other) 2>/dev/null || echo blocked; echo "$PIPESTATUS"',
          "blocked\ncaller\n", "zsh")
    check("a scope without pipeline status updates shares an ordinary assignment",
          "PIPESTATUS=before; cjshopt dialect eval zsh 'PIPESTATUS=after'; "
          'echo "$PIPESTATUS"', "after\n", "zsh")
    for target in ("cjsh", "posix", "bash"):
        check(f"a local PIPESTATUS does not replace the global value after {target}",
              f"PIPESTATUS=global; f() {{ local PIPESTATUS=localvalue; "
              f"cjshopt dialect eval {target} 'true | false'; "
              'echo "$PIPESTATUS"; }; f; echo "$PIPESTATUS"', "localvalue\nglobal\n", "zsh")
        check(f"restore exported PIPESTATUS after {target}",
              f"export PIPESTATUS=caller; cjshopt dialect eval {target} 'true | false'; "
              "printenv PIPESTATUS; PIPESTATUS=updated; printenv PIPESTATUS",
              "caller\nupdated\n", "zsh")
        for value in (None, "", "two words"):
            setup = "unset PIPESTATUS" if value is None else "PIPESTATUS=" + quote(value)
            result = "unset" if value is None else value
            for scoped, switch in ((target, ""), ("zsh", f"cjshopt dialect {target}; ")):
                commands = switch + "true | false; echo rc=$?"
                check(f"preserve PIPESTATUS={value!r} across {scoped} / {target}",
                      f"{setup}; cjshopt dialect eval {scoped} {quote(commands)}; "
                      'echo "<${PIPESTATUS-unset}>"',
                      f"rc=1\n<{result}>\n", "zsh")

    for target in ("cjsh", "posix", "bash"):
        call = f"cjshopt dialect eval {target} 'true | false'; "
        # Zsh fills the gaps between the first and last elements.
        check(f"preserve sparse PIPESTATUS after {target}",
              "PIPESTATUS[3]=three; PIPESTATUS[9]=nine; " + call +
              'echo "${PIPESTATUS[3]}:${PIPESTATUS[9]}:${#PIPESTATUS[@]}"',
              "three:nine:9\n", "zsh")
        check(f"preserve associative PIPESTATUS after {target}",
              "typeset -A PIPESTATUS; PIPESTATUS[one]=first; PIPESTATUS[two]=last; " + call +
              'echo "${PIPESTATUS[one]}:${PIPESTATUS[two]}:${#PIPESTATUS[@]}"',
              "first:last:2\n", "zsh")


def check_options(check):
    for command in ("eval", "source"):
        for success in (True, False):
            init = "shopt -s extglob; helper() { shopt -q extglob; echo flag=$?; }; "
            init += "true" if success else "false"
            if command == "source":
                setup = f"printf '%s\\n' {quote(init)} > init; source --dialect bash ./init"
            else:
                setup = "eval --dialect bash " + quote(init)
            flag = int(not success)
            check(f"{command} captures only successful option changes ({success})",
                  f"{setup}; echo init=$?; helper; shopt -q extglob; echo session=$?",
                  f"init={flag}\nflag={flag}\nsession=1\n")

    for target in ("bash", "cjsh"):
        check(f"{target} lists only its own options after a dialect switch",
              f"setopt AUTO_CONTINUE MULTIOS CHECK_JOBS; cjshopt dialect {target}; "
              'names=$(shopt -p | cut -d" " -f3 | sort); '
              'test "$(compgen -A shopt | sort)" = "$names"; echo names=$?; '
              'active=$(shopt -ps | cut -d" " -f3 | sort | paste -sd : -); '
              'test "$BASHOPTS" = "$active"; echo active=$?; '
              "cjshopt dialect zsh; [[ -o AUTO_CONTINUE && -o MULTIOS && -o CHECK_JOBS ]]; echo kept=$?",
              "names=0\nactive=0\nkept=0\n", "zsh")

    # The harness creates a directory named nested. Zsh uses -f for NO_RCS.
    options = "echo nes*"
    for target in PROBES:
        init = f"set -o noglob; inner() {{ {options}; }}; outer() {{ inner; set +o noglob; inner; }}"
        check(f"preserve live {target} options only within the same sticky context",
              f"cjshopt dialect eval {target} {quote(init)}; outer; inner; {options}",
              "nes*\nnested\nnes*\nnested\n")
        check(f"restore caller options after a failing {target} command",
              f"set -f; cjshopt dialect eval {target} {quote(options + '; false')}; "
              f"echo rc=$?; {options}", "nested\nrc=1\nnes*\n")
    check("two scripts in the same dialect keep separate option sets",
          f"eval --dialect bash {quote('set -f; a() { ' + options + '; b; ' + options + '; }')}; "
          f"eval --dialect bash {quote('b() { ' + options + '; }')}; a; b; {options}",
          "nes*\nnested\nnes*\nnested\nnested\n")


def check_zsh_emulation(check):
    probe = ('emulate; set -- $words; echo "$#:${POSIXLY_CORRECT-unset}"; '
             '[[ photo.jpg == (photo|snap)*.jpg ]] && echo group || echo literal; '
             '[[ photo.jpg == ph*.jpg ]] && echo matched')
    for session, inner in product(PROBES, repeat=2):
        for mode, result in (("sh", "sh\n2:unset\nliteral\nmatched\n"),
                             ("zsh", "zsh\n1:unset\ngroup\nmatched\n")):
            definition = (f'probe() {{ emulate -L {mode}; words="two fields"; {probe}; '
                          f'cjshopt dialect eval {inner} {quote(FRAME)}; {probe}; }}')
            check(f"restore Zsh {mode} emulation after a nested {inner} call",
                  f"cjshopt dialect eval zsh {quote(definition)}; probe; {FRAME}",
                  result + frame(inner) + result + frame(session), session)

        trap = f'trap "{STATUS}" EXIT'
        local = f"leave() {{ emulate -L zsh; {trap}; return 9; }}"
        check(f"restore a sticky {inner} trap after a local Zsh EXIT trap",
              f"cjshopt dialect eval {inner} {quote(trap)}; "
              f"cjshopt dialect eval zsh {quote(local)}; leave; {RESULT}",
              f"zsh\nrc=9\n{session}\n{inner}\n", session)


def check_directories(check):
    setup = ('unset CDPATH; base=$PWD; physical=$(pwd -P); mkdir -p nested/real/sub nested/d..t; '
             'ln -s real/sub nested/link; : >nested/real/file; ')
    body = ('cd -L ./nested///d..t/. && [ "$PWD" = "$base/nested/d..t" ] && '
            '[ "$OLDPWD" = "$base" ] && echo literal; '
            'cd -L ../link/.. && [ "$PWD" = "$base/nested" ] && echo logical; '
            'cd -P link/.. && [ "$PWD" = "$physical/nested/real" ] && echo physical; '
            'cd -L missing/.. 2>/dev/null; echo "missing=$?"; '
            'cd -L file/.. 2>/dev/null; echo "file=$?"; '
            'cd -P missing/.. 2>/dev/null || echo rejected')
    for session, target in product(PROBES, repeat=2):
        check(f"{target} cd follows its own parent rules and keeps the new directory",
              f"{setup}cjshopt dialect eval {target} {quote(body)}; "
              f'[ "$PWD" = "$physical/nested/real" ] && echo kept; {STATUS}',
              f"literal\nlogical\nphysical\nmissing=1\nfile=1\nrejected\nkept\n{session}\n",
              session)


def check_zsh_blocks(check):
    flags = 'echo "flags=${TRY_BLOCK_ERROR-unset}:${TRY_BLOCK_INTERRUPT-unset}"'
    normal = "flags=-1:-1\n"
    cleanup = "flags=0:0\n"
    check("repeat validates its body again after a dialect switch",
          "repeat 2 do echo pass; if false; then [[ x ]]; fi; cjshopt dialect posix; done",
          "pass\n", "zsh", status=2, error="POSIX001")
    for session in PROBES:
        outer = normal if session == "zsh" else "flags=unset:unset\n"
        definition = (f"leave() {{ {{ {flags}; return 17; }} always {{ "
                      f'echo "rc=$?"; {flags}; {STATUS}; }}; echo unreachable; }}')
        check("a sticky Zsh cleanup keeps the return status and both flags",
              f"cjshopt dialect eval zsh {quote(definition)}; leave; {RESULT}; {flags}",
              normal + "rc=17\n" + cleanup + f"zsh\nrc=17\n{session}\n" + outer, session)
        for label, command, status in (
                ("a function", "failcode() { return 130; }; failcode", 130),
                ("a subshell", "(exit 130)", 130),
                ("an external command", "/bin/sh -c 'exit 130'", 130),
                ("an interrupted child", "/bin/sh -c 'kill -s INT $$'", 130),
                ("an ignored signal", "trap '' INT; kill -s INT $$", 0),
                ("a trapped signal", "trap ':' INT; kill -s INT $$", 0)):
            body = f'{{ {command}; }} always {{ echo "rc=$?"; {flags}; }}; echo "after=$?"'
            check(f"a Zsh cleanup distinguishes {label} from a shell interrupt",
                  f"cjshopt dialect eval zsh {quote(body)}; {flags}; {STATUS}",
                  f"rc={status}\n" + cleanup + f"after={status}\n" + outer + session + "\n", session)

        recovery = ('{ { echo $((1/0)); echo unreachable; } always { '
                    f'{flags}; TRY_BLOCK_ERROR=0; }}; echo "handled=$?"; {flags}; }} 2>/dev/null')
        check("a Zsh cleanup handles a failed arithmetic expansion",
              f"cjshopt dialect eval zsh {quote(recovery)}; {RESULT}; {flags}",
              "flags=1:0\nhandled=1\n" + normal + f"rc=0\n{session}\n" + outer, session)

        # Zsh clears an error at the end of eval and of a sourced file.
        divide = "echo $((1/0)); echo unreachable"
        for label, setup, command, status in (
                ("eval", "", f"eval {quote(divide)}", 1),
                ("a function in eval", f"divide() {{ {divide}; }}; ", "eval divide", 1),
                ("a glob in eval", "", "eval 'echo *.not-here; echo unreachable'", 1),
                ("a nested eval", "", f"eval {quote('eval ' + quote(divide) + '; (exit 4)')}", 4),
                ("an unhandled cleanup in eval", "",
                 f"eval {quote('{ ' + divide + '; } always { :; }; echo unreachable')}", 1),
                ("a sourced file", f"print -r -- {quote(divide)} >failing; ", "source ./failing", 126)):
            handled = (f'{setup}{{ {{ {command}; echo "next=$?"; }} always {{ {flags}; }}; '
                       'echo "after=$?"; } 2>/dev/null')
            check(f"a Zsh cleanup ignores an error that ended in {label}",
                  f"cjshopt dialect eval zsh {quote(handled)}; {RESULT}; {flags}",
                  f"next={status}\n{cleanup}after=0\nrc=0\n{session}\n" + outer, session)
        reported = (f"{{ {{ eval {quote(divide)}; {divide}; }} always {{ {flags}; TRY_BLOCK_ERROR=0; }}; "
                    "echo handled; } 2>/dev/null")
        check("a Zsh cleanup reports an error after an eval handled one",
              f"cjshopt dialect eval zsh {quote(reported)}; {RESULT}; {flags}",
              f"flags=1:0\nhandled\nrc=0\n{session}\n" + outer, session)

        group = f"{{ false; }} always {{ {flags}; }}; {flags}"
        check("a Zsh cleanup restores readonly flags",
              "TRY_BLOCK_ERROR=4; TRY_BLOCK_INTERRUPT=9; readonly TRY_BLOCK_ERROR TRY_BLOCK_INTERRUPT; "
              f"cjshopt dialect eval zsh {quote(group)}; {flags}; {STATUS}",
              cleanup + "flags=4:9\nflags=4:9\n" + session + "\n", session)
        local = f"local_flags() {{ local TRY_BLOCK_ERROR=4 TRY_BLOCK_INTERRUPT=9; {group}; }}"
        check("a Zsh cleanup restores local flags",
              f"cjshopt dialect eval zsh {quote(local)}; local_flags; {flags}; {STATUS}",
              cleanup + "flags=4:9\n" + outer + session + "\n", session)
        unset = f"unset TRY_BLOCK_ERROR TRY_BLOCK_INTERRUPT; {group}"
        check("a Zsh cleanup respects an explicit unset",
              f"cjshopt dialect eval zsh {quote(unset)}; {STATUS}",
              "flags=unset:unset\n" * 2 + session + "\n", session)
        remove = f"{{ :; }} always {{ unset TRY_BLOCK_ERROR; }}; {flags}; {group}"
        check("an unset in a Zsh cleanup affects only the selected flag",
              f"cjshopt dialect eval zsh {quote(remove)}; {STATUS}",
              "flags=unset:-1\nflags=unset:0\nflags=unset:-1\n" + session + "\n", session)
        child = f"/bin/sh -c {quote(flags)}"
        exported = f"{{ :; }} always {{ {flags}; {child}; }}; {flags}"
        check("temporary Zsh cleanup flags preserve the exported values",
              "export TRY_BLOCK_ERROR=4 TRY_BLOCK_INTERRUPT=9; "
              f"cjshopt dialect eval zsh {quote(exported)}; {child}; {STATUS}",
              cleanup + "flags=4:9\n" * 3 + session + "\n", session)
        local = ("exported_flags() { local -x TRY_BLOCK_ERROR=4 TRY_BLOCK_INTERRUPT=9; "
                 f"{exported}; }}")
        check("temporary Zsh cleanup flags preserve local exports",
              f"cjshopt dialect eval zsh {quote(local)}; exported_flags; {flags}; {child}; {STATUS}",
              cleanup + "flags=4:9\n" * 2 + outer + "flags=unset:unset\n" + session + "\n", session)
        listing = "set | grep '^TRY_BLOCK_'"
        visible = f"{listing}; unset TRY_BLOCK_ERROR; {listing}"
        check("set lists Zsh cleanup flags until unset",
              f"cjshopt dialect eval zsh {quote(visible)}; {STATUS}",
              "TRY_BLOCK_ERROR=-1\nTRY_BLOCK_INTERRUPT=-1\nTRY_BLOCK_INTERRUPT=-1\n"
              + session + "\n", session)
        direct = ('echo "$TRY_BLOCK_ERROR:$TRY_BLOCK_INTERRUPT:${+TRY_BLOCK_ERROR}:'
                  '${+TRY_BLOCK_INTERRUPT}:$TRY_BLOCK_ERROR[2]"; '
                  'echo "$((TRY_BLOCK_ERROR + TRY_BLOCK_INTERRUPT))"')
        check("a Zsh scope supplies both flags for scalar, subscript, and arithmetic reads",
              f"cjshopt dialect eval zsh {quote(direct)}; {flags}; {STATUS}",
              "-1:-1:1:1:1\n-2\n" + outer + session + "\n", session)
        nested = f"{{ true; }} always {{ {flags}; {recovery}; {flags}; }}; {flags}"
        check("a nested Zsh arithmetic error restores the outer cleanup flags",
              f"cjshopt dialect eval zsh {quote(nested)}; {STATUS}",
              cleanup + "flags=1:0\nhandled=1\n" + cleanup * 2 + normal + session + "\n", session)

        loops = ('pairs() { for k v (a 1 b 2 c) print -r -- "<$k:$v>"; }; '
                 'twice() { repeat 2 pairs; }')
        check("sticky short loops use Zsh pairs and pad the last tuple",
              f"cjshopt dialect eval zsh {quote(loops)}; twice; {STATUS}",
              "<a:1>\n<b:2>\n<c:>\n" * 2 + session + "\n", session)

        hooks = (f'chpwd() {{ {STATUS}; return 5; }}; '
                 'visit() { cd -L nested; echo "$?"; cd -q ..; cd -qP nested; cd .; echo "$?"; }')
        check("a sticky Zsh cd runs chpwd only for changes without -q",
              f"cjshopt dialect eval zsh {quote(hooks)}; visit; {STATUS}",
              "zsh\n0\nzsh\n0\n" + session + "\n", session)

        for inner in PROBES:
            anon = ('value=outer; () { local value=inner; echo "$0:$#:<$1>:<$2>:$value"; '
                    f'cjshopt dialect eval {inner} {quote(FRAME)}; {STATUS}; return 9; '
                    '} "a b" ""; echo "$?:$value:$1"')
            check(f"a Zsh anonymous function restores its locals after {inner} eval",
                  f"set -- caller; cjshopt dialect eval zsh {quote(anon)}; {FRAME}",
                  "(anon):2:<a b>:<>:inner\n" + frame(inner) + "zsh\n9:outer:caller\n"
                  + frame(session), session)

            body = (f'for n (1 2) {{ {{ continue; }} always {{ {flags}; '
                    f'cjshopt dialect eval {inner} {quote(FRAME)}; {flags}; }}; echo unreachable; }}')
            check(f"a Zsh cleanup restores its flags after {inner} eval before continue",
                  f"cjshopt dialect eval zsh {quote(body)}; {FRAME}; {flags}",
                  (cleanup + frame(inner) + cleanup) * 2 + frame(session) + outer, session)


def check_sticky_switch(check):
    for target in PROBES:
        other = "bash" if target == "cjsh" else "cjsh"
        check(f"enable and clear sticky definitions without changing {target}",
              f"cjshopt dialect {target} --sticky; {STATUS}; "
              f"kept() {{ {STATUS}; }}; cjshopt dialect {target}; "
              f"plain() {{ {STATUS}; }}; cjshopt dialect {other}; "
              f"kept; plain; {STATUS}; cjshopt dialect functions",
              f"{target}\n{target}\n{other}\n{other}\nkept: {target}\n", target)
    check("plain eval and source retain the selected dialect across switches",
          f"printf '%s\\n' 'loaded() {{ {STATUS}; }}' > init; "
          f"cjshopt dialect bash --sticky; eval 'from_eval() {{ {STATUS}; }}'; "
          f"cjshopt dialect eval zsh 'inner() {{ {STATUS}; }}'; source ./init; "
          f"cjshopt dialect sh --sticky; trap '{STATUS}' EXIT; "
          f"cjshopt dialect cjsh; from_eval; inner; loaded; {STATUS}",
          "bash\nzsh\nbash\ncjsh\nposix\n", source="file")
    check("a sticky switch inside a scope leaves the outer selection intact",
          f"cjshopt dialect bash --sticky; "
          f"cjshopt dialect eval posix 'cjshopt dialect zsh --sticky; inner() {{ {STATUS}; }}'; "
          f"outer() {{ {STATUS}; }}; cjshopt dialect cjsh; inner; outer; {STATUS}",
          "zsh\nbash\ncjsh\n")
    check("sticky definitions share live options and retain them after the switch",
          "cjshopt dialect bash --sticky; probe() { echo nes*; }; "
          "set -f; probe; cjshopt dialect cjsh; set +f; probe; echo nes*",
          "nes*\nnes*\nnested\n")
    check("a fresh Zsh block uses the Bash default when it switches to Bash",
          "shopt -s extglob; cjshopt dialect zsh; "
          "cjshopt dialect zsh { cjshopt dialect bash; shopt -q extglob; echo inner=$?; }; "
          "cjshopt dialect bash; shopt -q extglob; echo outer=$?",
          "inner=1\nouter=0\n", "bash")
    check("a sticky switch captures Bash extglob separately from Zsh extendedglob",
          "shopt -s extglob; cjshopt dialect zsh --sticky; unsetopt extendedglob; "
          "kept() { [[ -o extendedglob ]]; echo zsh=$?; cjshopt dialect bash; "
          "shopt -q extglob; echo bash=$?; }; "
          "cjshopt dialect bash; shopt -u extglob; cjshopt dialect zsh; "
          "cjshopt dialect bash; kept; shopt -q extglob; echo outer=$?",
          "zsh=1\nbash=0\nouter=1\n", "bash")
    for args in ("unknown --sticky", "bash --bad", "bash --sticky extra", "status --sticky"):
        check(f"reject {args} without changing the sticky selection",
              f"cjshopt dialect zsh --sticky; cjshopt dialect {args}; {RESULT}; "
              f"kept() {{ {STATUS}; }}; cjshopt dialect cjsh; kept",
              "rc=2\nzsh\nzsh\n", error="invalid dialect")


def check_dialect_blocks(check):
    for session, target in product(PROBES, repeat=2):
        probe, result = PROBES[target]
        check(f"a {target} block keeps its functions after the closing brace",
              f"cjshopt dialect {target} {{\n"
              f"  later() {{ {STATUS}; {probe}; }}\n  later\n}}\n"
              f"{STATUS}; later; {STATUS}; cjshopt dialect functions",
              (f"{target}\n{result}\n{session}\n" * 2) + f"later: {target}\n", session)
    group = "( a & y=$!; jobs; print ok >a; wait $y )"
    for source in ("command", "file", "stdin", "eval", "dot"):
        for body in (group, f"( {group} )"):
            for suffix in ("", "; :"):
                marker = "+" if source == "command" and not suffix else " "
                check(f"Zsh job marker in a scoped {source} block with {body}{suffix}",
                      "mkfifo a; a(){ read x <a; }; " + f"cjshopt dialect zsh {{ {body}; }}{suffix}",
                      f"[2]  {marker} running    a\n", "zsh", source=source)
    check("nested blocks parse each body and restore the sticky session",
          """cjshopt dialect sh --sticky
cjshopt dialect bash {
    [[ ok == ok ]] && echo "${BASH_VERSINFO[0]}"
    cjshopt dialect zsh {
        for x (a b) { print -r -- "$x" }
        z() { cjshopt dialect status; }
    }
    b() { cjshopt dialect status; }
}
p() { cjshopt dialect status; }
cjshopt dialect cjsh
z; b; p; cjshopt dialect status""", "5\na\nb\nzsh\nbash\nposix\ncjsh\n", source="file")
    check("a block preserves its return status and restores the caller on return",
          f"f() {{ cjshopt dialect bash {{ {STATUS}; return 17; }}; echo bad; }}; f; {RESULT}",
          "bash\nrc=17\ncjsh\n")
    check("an ordinary switch ends sticky definitions only in the current block",
          f"cjshopt dialect zsh --sticky; cjshopt dialect bash {{ "
          f"kept() {{ {STATUS}; }}; cjshopt dialect bash; plain() {{ {STATUS}; }}; }}; "
          f"outer() {{ {STATUS}; }}; cjshopt dialect cjsh; kept; plain; outer",
          "bash\ncjsh\nzsh\n")
    check("a new sticky selection preserves options for earlier definitions",
          "cjshopt dialect bash { set -f; before() { echo nes*; }; "
          "cjshopt dialect cjsh --sticky; set +f; after() { echo nes*; }; }; before; after",
          "nes*\nnested\n")
    check("loop control crosses the block and restores the caller",
          f"for n in 1 2 3; do {STATUS}; cjshopt dialect sh {{ "
          f"{STATUS}; if [ $n = 1 ]; then continue; fi; break; }}; echo bad; done; {STATUS}",
          "cjsh\nposix\ncjsh\nposix\ncjsh\n")
    check("redirections apply to the block and here-documents can contain braces",
          "cjshopt dialect bash { cat <<'EOF'\n}\nEOF\n"
          f"eval 'later() {{ {STATUS}; }}'\n}} > result; cat result; later; {STATUS}",
          "}\nbash\ncjsh\n")
    for end, status in (("true", 0), ("false", 1)):
        check(f"a block that ends with {end} follows scoped option rules",
              "cjshopt dialect bash { shopt -s extglob; f() { shopt -q extglob; echo flag=$?; }; "
              f"{end}; }}; {RESULT}; f; shopt -q extglob; echo outer=$?",
              f"rc={status}\ncjsh\nflag={status}\nouter=1\n")
    check("a stored function retains the block when the shell prints it",
          "f() { cjshopt dialect zsh { print -r -- in-zsh; }; }; "
          f"body=$(declare -f f); unset -f f; eval \"$body\"; f; {STATUS}",
          "in-zsh\ncjsh\n")
    check("empty blocks succeed and assignments remain in the current shell",
          f"cjshopt dialect bash {{ value=kept; }}; false; cjshopt dialect zsh {{}}; "
          f'echo "$?:$value"; {STATUS}', "0:kept\ncjsh\n")
    check("command substitution uses the block grammar",
          f'echo "$(cjshopt dialect zsh {{ for n (a b) {{ print $n }} }})"; {STATUS}',
          "a\nb\ncjsh\n")
    check("quoted braces and ordinary command arguments keep their meaning",
          "printf '<%s>\\n' cjshopt dialect bash '{' '}'", "<cjshopt>\n<dialect>\n<bash>\n<{>\n<}>\n")
    check("an unknown block dialect cannot execute the body",
          "cjshopt dialect missing { echo bad; }", "", status=2, error="invalid dialect")
    check("an unfinished block cannot execute the body",
          "cjshopt dialect bash { echo bad; ", "", status=2, error="}")


def check_definitions(check):
    # Grow the stack, unwind it, and call the same definitions again.
    modes = list(PROBES) * 6
    definitions = []
    for index, mode in enumerate(modes):
        child = f"level_{index + 1}" if index + 1 < len(modes) else ":"
        body = f"level_{index}() {{ {FRAME}; {child}; {FRAME}; }}"
        definitions.append(f"cjshopt dialect eval {mode} {quote(body)}")
    trace = "".join(frame(mode) for mode in modes + modes[::-1])
    for session in PROBES:
        check(f"unwind {len(modes)} nested sticky calls twice",
              "; ".join(definitions) + f"; level_0; {FRAME}; level_0; {FRAME}",
              (trace + frame(session)) * 2, session)

    check("function redefinition replaces its dialect and removal clears the listing",
          f"cjshopt dialect eval bash 'f() {{ {STATUS}; }}'; "
          f"cjshopt dialect eval zsh 'f() {{ {STATUS}; }}'; f; cjshopt dialect functions; "
          f"f() {{ {STATUS}; }}; f; cjshopt dialect functions; "
          "cjshopt dialect eval zsh 'f() { :; }'; unset -f f; cjshopt dialect functions",
          "zsh\nf: zsh\ncjsh\n")
    check("new definitions in a sticky function inherit its context",
          f"cjshopt dialect eval zsh 'install() {{ made() {{ {STATUS}; }}; }}'; "
          f"install; unset -f install; made; cjshopt dialect functions; {STATUS}",
          "zsh\nmade: zsh\ncjsh\n")
    check("sticky context survives a session switch",
          f"cjshopt dialect eval bash 'f() {{ {STATUS}; }}'; "
          f"cjshopt dialect zsh; f; {STATUS}; cjshopt dialect posix; f; {STATUS}",
          "bash\nzsh\nbash\nposix\n")
    check("sticky exit trap keeps the defining dialect",
          f"cjshopt dialect eval bash {quote('trap ' + quote(STATUS) + ' EXIT')}; "
          f"{STATUS}; exit 7", "cjsh\nbash\n", status=7)
    check("removing a sticky exit trap prevents its callback",
          f"cjshopt dialect eval bash {quote('trap ' + quote(STATUS) + ' EXIT')}; "
          f"trap - EXIT; {STATUS}", "cjsh\n")


def check_registry(binary, enabled, check):
    default = enabled[0]
    flags = ["--no-config", "--no-sh-warning"]
    actual = run(binary, flags, STATUS)
    if actual != (0, default + "\n", ""):
        raise AssertionError(f"wrong default dialect: {actual!r}")
    rc, help_text, errors = run(binary, flags, "cjshopt dialect help")
    if rc or errors:
        raise AssertionError(f"cannot read dialect help: {errors!r}")
    selectors = help_text.split("<", 1)[1].split(">", 1)[0].split("|")
    rc, output, errors = run(binary, [*flags, "--dialect", "missing-dialect"], "echo unexpected")
    suggestions = [line[4:] for line in errors.splitlines() if line.startswith("Use ")]
    if rc != 2 or output or "invalid dialect: missing-dialect" not in errors:
        raise AssertionError(f"Expected a list of valid selectors. Got {(rc, output, errors)!r}")
    expected = " or ".join(selectors)
    if len(selectors) > 2:
        expected = ", ".join([*selectors[:-1], "or " + selectors[-1]])
    # The POSIX invocation suppresses diagnostic suggestions.
    expected_list = [] if default == "posix" else [expected]
    if suggestions != expected_list:
        raise AssertionError(f"Expected {expected_list!r} in the error. Got {suggestions!r}")
    for name in enabled:
        if name not in selectors:
            raise AssertionError(f"missing selector {name} in {selectors!r}")
        check("select a configured dialect", STATUS, name + "\n", name)
        check("list compiled dialects and preserve the active dialect",
              "cjshopt dialect --list; " + STATUS, "\n".join([*enabled, name, ""]), name)
        check("reject extra list arguments", "cjshopt dialect --list bad", "", name,
              status=2, error="--list does not accept additional arguments")
        cases = MODULES / name / "cases.txt"
        if cases.is_file():
            for label, script, status, output in read_cases(cases):
                check(label, script, output, name, status=status)
                if status == 0:
                    syntax = run(binary, [*flags, "--dialect", name, "-n"], script)
                    if syntax != (0, "", ""):
                        raise AssertionError(f"{name} -n rejects {label}: {syntax!r}")
        if name not in PROBES:
            check("restore the caller after a new dialect block",
                  f"cjshopt dialect {name} {{ {STATUS}; }}; {STATUS}", f"{name}\n{default}\n", default)
            check("retain the new dialect for a function",
                  f"cjshopt dialect eval {name} 'later() {{ {STATUS}; }}'; later; {STATUS}",
                  f"{name}\n{default}\n", default)
    for alias in set(selectors).difference(enabled):
        selected = run(binary, [*flags, "--dialect", alias], STATUS)
        if selected[0] or selected[1].rstrip() not in enabled or selected[2]:
            raise AssertionError(f"cannot resolve alias {alias}: {selected!r}")
        invoked = run(binary, flags, STATUS, argv0=alias)
        if invoked != selected:
            raise AssertionError(f"invoking {alias} gave {invoked!r}, expected {selected!r}")
    for name in set(PROBES).difference(enabled):
        if name in help_text.split() or name in selectors:
            raise AssertionError(f"help still mentions disabled dialect {name}")
        rc, output, errors = run(binary, [*flags, "--dialect", name], "echo unexpected")
        if not rc or output or "invalid dialect" not in errors:
            raise AssertionError(f"accepted disabled dialect {name}: {(rc, output, errors)!r}")
        check("reject a disabled dialect", f"cjshopt dialect {name}; {RESULT}",
              f"rc=2\n{default}\n", default, error="invalid dialect")
    if ("sh" in selectors) != ("posix" in enabled):
        raise AssertionError(f"wrong sh alias in {selectors!r}")
    if "posix" in enabled:
        check("resolve sh", STATUS, "posix\n", "sh")
    else:
        rc, output, _ = run(binary, [*flags, "--posix"], "echo unexpected")
        if not rc or output:
            raise AssertionError("accepted --posix without POSIX support")
    check_transitions(check, {key: PROBES[key] for key in enabled if key in PROBES})


def main(binary, enabled):
    total = failures = 0
    brief = Repr()
    brief.maxstring = 256

    def check(name, script, stdout, session="cjsh", status=0, error=None, source="command"):
        nonlocal total, failures
        total += 1
        actual = run(binary, ["--no-config", "--dialect", session], script, source)
        diagnostics_match = error in actual[2] if error else not actual[2]
        if actual[:2] != (status, stdout) or not diagnostics_match:
            failures += 1
            print(f"FAIL {session} {name}\n  expected {brief.repr((status, stdout, error))}"
                  f"\n  got {brief.repr(actual)}")

    if not enabled:
        rc, output, errors = run(binary, ["--no-config", "--no-sh-warning"], "cjshopt dialect --list")
        if rc or errors or not output:
            raise AssertionError(f"Cannot list compiled dialects. {errors!r}")
        enabled = output.splitlines()
    check_registry(binary, enabled, check)
    check_builtin_overrides(check, enabled)
    check_array_writers(check, enabled)
    check_function_exports(check, enabled)
    if set(PROBES).issubset(enabled):
        check_control_flow(check)
        check_builtin_forms(check)
        check_operand_order(check)
        check_pipeline_output(check)
        check_operands_and_errors(check)
        check_process_exports(check)
        check_posixly_correct(check)
        check_pipestatus(check)
        check_options(check)
        check_zsh_emulation(check)
        check_directories(check)
        check_zsh_blocks(check)
        check_sticky_switch(check)
        check_dialect_blocks(check)
        check_definitions(check)
    print(f"CJSH_TEST_COUNTS passed={total - failures} failed={failures} skipped=0")
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main(str(Path(sys.argv[1]).resolve()), sys.argv[2:]))
