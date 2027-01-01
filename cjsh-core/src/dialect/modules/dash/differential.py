#!/usr/bin/env python3

# differential.py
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


"""Compare scripts with Dash in fresh directories. Preserve bytes, status and files."""

import argparse
from contextlib import ExitStack
import fcntl
from importlib import import_module
import os
from pathlib import Path
import pty
import resource
import shlex
import signal
import stat
import subprocess
import sys
import tempfile
import termios

MODULE = Path(__file__).resolve().parent
sys.path.insert(0, str(MODULE.parents[4] / "tests/core"))
from test_recorded_cases import read_cases

CASES = {
    "ordinary LINENO": 'echo "${LINENO-unset}"; LINENO=text; echo "$LINENO"',
    "account variables": 'echo "${USER-unset}:${LOGNAME-unset}:${SHELL-unset}:${OLDPWD-unset}"',
    "ordinary underscore": 'echo "${_-unset}"; _=given; echo text; echo "$_"',
    "lookup paths": 'type /bin ./ /dev/null; command -v /dev/null',
    "lookup cached utility": 'type cat; type cat; command -v cat; command -V cat',
    "lookup keywords": 'type for do done case in esac if then elif else fi while until function select coproc ! { } [[ ]]',
    "no readonly functions": 'readonly -f x; echo after',
    "unset equals": 'a=abc; unset a=b; echo "<${a-unset}>"',
    "local export again": 'export y=glob; f() { local y=here; unset y; export y; y=ok; printenv y; }; f; printenv y',
    "declare local export": 'f() { local abc=1; unset abc; export abc; export -p | grep abc; }; f; export -p | grep abc',
    "quoted variable values": """v="'a''b''"; export v; export -p | grep '^export v='; set | grep '^v='""",
    "export unset local inheritance": 'unset v; export v; f() { local v; v=inner; printenv v; }; f; echo "${v-unset}"',
    "export outer local": 'f() { local v; export v; g; }; g() { export -p | grep "^export v"; }; f',
    "export local unset": 'export v=a; f(){ local v; unset v; export -p | grep "^export v"; v=inner; printenv v; }; f; printenv v',
    "export unset reassign": 'f(){ local v=abc; export v; unset v; export -p|grep "^export v"; v=ok; printenv v; }; f',
    "export global unset": 'export v=a; unset v; export -p |grep "^export v"; v=ok; printenv v',
    "function special local": 'local() { :; }; echo ok',
    "set variable listing": 'set',
    "set split assignment": """a=1; b='hello world'; set | grep '^[ab]='""",
    "set reserved option": 'set -o braceexpand; echo ok',
    "set named extension": 'set -o errexit_severity; echo ok',
    "set attached name": 'set -oerrexit; echo "$-"',
    "set long extension": 'set --errexit-severity=warning; echo "$-"',
    "set long unknown": 'set --bad; echo ok',
    "set plus operand": 'set -o +x; echo ok',
    "set empty operand": 'set -o ""; echo ok',
    "set lone plus": 'set -- first; set +; echo "$#:$1"',
    "set lone dash": 'set -- first; set -; echo "$#:$1"',
    "set list then noglob": 'set -of; echo "$-"',
    "set list after noglob": 'set -fo; echo "$-"',
    "set error with earlier flags": 'set -euo pipefail',
    "set negative operand": 'set -- -o; set -o -e; echo "$-"',
    "set through command": 'command set -o what; echo "$?"',
    "set earlier flag retained": 'command set -fk; echo "$?:$-"',
    "set long end operand": 'set -o --; echo ok',
    "set dash operand": 'set -o -; echo ok',
    "set clustered operand": 'set -oallexport -f; echo "$-"',
    "set vi": 'set -V; echo "$-"; set -I; echo "$-"',
    "option storage": 'set -p; echo "$-"; set -o debug; set -o; set +p; set +o debug; echo "$-"',
    "option editor names": 'set -o vi; set -o emacs; echo "$-"; set -V; echo "$-"; set -E; echo "$-"',
    "option runtime input": 'set -s; echo "$-"; set -i; echo "$-"; set +i; set +s; echo "$-"',
    "option runtime names": 'set -o stdin; echo "$-"; set +o stdin; set -o interactive; echo "$-"; set +o interactive',
    "option local flags": 'set -p; f() { local -; set +p; set -o debug; echo "$-"; }; f; echo "$-"; set -o | grep debug',
    "option case": 'set -o ERREXIT; echo "$-"',
    "option invalid switch": 'set +k; echo "$-"',
    "trace quotes": """set -x; a='x y'; echo "$a" """,
    "trace assignment": """set -x; a='x y' echo ok""",
    "trace expansion": """set -x; echo 'abc $v' a"*"b""",
    "verbose set": 'set -v\necho after',
    "posix variable": 'printf "%s\\n" "${POSIXLY_CORRECT-unset}"',
    "pipeline variable": 'false | true; echo "${PIPESTATUS-unset}"',
    "dollar quotes": r"""printf '%s\n' $'a\tb' $"c d" """,
    "case fallthrough": 'case x in x) echo a ;& y) echo b ;; esac',
    "case continuation": 'case x in x) echo a ;;& y) echo b ;; esac',
    "here string": 'cat <<< word',
    "pipe stderr": 'echo hello |& cat',
    "process substitution": 'cat <(echo word)',
    "array": 'a=(one two)',
    "function keyword": 'function f() { :; }',
    "special function": 'eval() { :; }',
    "function name": 'bad-name() { echo ok; }; bad-name',
    "brackets": '[[ test ]]; echo "$?"',
    "arithmetic command": '((1)); echo "$?"',
    "select": 'select x in a; do echo "$x"; done',
    "source": 'source ./missing; echo "$?"',
    "extension": 'command -v declare; command -v typeset; command -v source; command -v shopt',
    "builtin lookup": 'type local echo test printf read export . if',
    "unknown command": 'no_such_utility',
    "substitution": 'x=abcd; echo "${x:1}"',
    "parameter error": 'unset x; echo "${x?missing}"; echo after',
    "nounset": 'set -u; echo "$missing"; echo after',
    "arithmetic error": 'echo "$((1/0))"; echo after',
    "readonly": 'readonly x=1; x=2; echo after',
    "shift": 'set -- a; shift 2; echo after',
    "options": 'echo "$-"; set -efu; echo "$-"',
    "option list": 'set -o',
    "pipefail": 'set -o pipefail; echo after',
    "test operator": '[ a == a ]; echo "$?"',
    "let": 'let x=1; echo "$?"',
    "printf option": 'printf -v x foo; echo "$?:${x-unset}"',
    "read option": 'read -a x </dev/null; echo "$?"',
    "error trap": 'trap : ERR; echo "$?"',
    "return": 'return 4; echo after',
    "break": 'break; echo after',
    "exit": 'exit 7',
    "brace expansion": 'echo a{b,c} {1..3}',
    "glob dot": 'touch .file; printf "%s\\n" .*',
    "arithmetic exponent": 'echo "$((2**3))"',
    "arithmetic base": 'echo "$((2#11))"',
    "arithmetic variable": 'v="1+2"; echo "$((v))"',
    "arithmetic increment": 'x=2; echo "$((++x)):$x"',
    "nested expansion": 'unset x; echo "${x:-${y:-abc}}"',
    "split local": 'f() { x="a b"; local y=$x; echo "$y"; }; f',
    "split export": 'v="a b"; export x=$v; echo "$x"',
    "redirection": 'echo before; cat < absent; echo "$?"',
    "syntax order": 'echo first\necho (\n',
    "noexec order": 'echo first; echo (',
    "aliases": "alias a='echo alias'\na",
    "bad output path": 'echo test > absent/target; echo "$?"',
    "bad fd": 'echo hi >&9; echo "$?"',
    "noclobber": 'set -C; : >f; echo a >f; echo "$?"',
    "command -v first name": 'command -v nosuch echo; echo "$?"',
    "invalid trap name": 'trap xx NOTEXIST; echo "$?"',
    "test unary file": 'test -a /; echo "$?"',
    "test operator under negation": 'test ! foo == bar; echo "$?"',
    "modulo zero": 'echo "$((6%0))"',
    "misplaced fi": 'fi',
    "missing fi": 'if true; then echo hi;',
    "empty condition": 'if then',
    "unexpected and": 'echo a; && false',
    "null parameter": 'x=""; echo "${x:?}"',
    "unexpected opening parenthesis": 'echo (foo)',
    "emacs option": 'set -E; echo "$-"',
    "hash option": 'set -h; echo "$-"',
    "keyword option": 'set -k; echo "$-"',
    "set posix": 'set -o posix; echo "$-"',
    "nul substitution": r"""v=$(printf 'a\0b'); echo "$v" """,
    "unset optind": 'unset OPTIND; echo unexpected',
    "missing dot": '. ./missing; echo after',
}

MODES = ("command", "file", "stdin", "eval", "source", "syntax")


def run(binary, flags, script, mode, root):
    args = ["dash", *flags]
    data = b""
    if mode in ("file", "source"):
        (root / "script").write_text(script + "\n")
        args.extend(["script"] if mode == "file" else ["-c", ". ./script"])
    elif mode == "stdin":
        data = (script + "\n").encode()
    elif mode == "eval":
        args.extend(["-c", "eval " + shlex.quote(script)])
    else:
        if mode == "syntax":
            args.append("-n")
        args.extend(["-c", script])
    env = {"PATH": "/usr/bin:/bin", "HOME": str(root), "LC_ALL": "C", "TERM": "dumb"}
    return run_invocation(binary, args, root, env, data)


def run_invocation(binary, args, root, env, data, ignore_signal=None, timeout=10, terminal=False,
                   regular_input=False):
    # Keep the three streams separate even when the shell controls a terminal.
    with ExitStack() as stack:
        descriptors = ()
        if terminal:
            master, slave = pty.openpty()
            stack.callback(os.close, master)
            stack.callback(os.close, slave)
            descriptors = (slave,)

        no_cores = resource.getrlimit(resource.RLIMIT_CORE)[0] == 0

        def prepare_child():
            resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
            if terminal:
                fcntl.ioctl(slave, termios.TIOCSCTTY, 0)
                os.close(slave)
            if ignore_signal:
                signal.signal(ignore_signal, signal.SIG_IGN)

        channel = subprocess.PIPE
        if regular_input:
            channel = stack.enter_context(tempfile.TemporaryFile(dir=root))
            channel.write(data)
            channel.seek(0)
            data = None
        proc = stack.enter_context(subprocess.Popen(
            args, executable=binary, cwd=root, env=env, stdin=channel,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, pass_fds=descriptors,
            start_new_session=True, umask=0o022,
            preexec_fn=prepare_child if ignore_signal or terminal or not no_cores else None,
        ))
        try:
            out, err = proc.communicate(data, timeout=timeout)
        except subprocess.TimeoutExpired:
            # The session can contain a separate foreground process group.
            if terminal:
                try:
                    foreground = os.tcgetpgrp(master)
                    if foreground > 0 and foreground != proc.pid:
                        os.killpg(foreground, signal.SIGKILL)
                except OSError:
                    pass
            try:
                os.killpg(proc.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            proc.wait(timeout=timeout)
            raise
    files = {}
    for path in root.rglob("*"):
        mode = path.lstat().st_mode
        content = None
        if stat.S_ISLNK(mode):
            content = os.readlink(path)
        elif stat.S_ISREG(mode):
            content = path.read_bytes()
        files[str(path.relative_to(root))] = mode, content
    return proc.returncode, out, err, files


SANITIZERS = os.environ.get("CJSH_TEST_SANITIZERS") == "1"


def needs_descriptors(limit):
    # UBSan uses a pipe for vptr checks. LeakSanitizer opens the process directory at exit.
    return SANITIZERS and limit is not None and limit < 5


def check_reference(binary, reference):
    if Path(binary).samefile(reference):
        raise SystemExit("Select a reference executable that differs from the shell under test.")


def compare_rows(binary, reference, label, script, rows, data=b""):
    """Run a batch that produces one line per row and has no other effects."""
    check_reference(binary, reference)
    with tempfile.TemporaryDirectory(prefix="cjsh-dash-rows-") as tmp:
        root = Path(tmp).resolve() / "work"
        env = {"PATH": "/usr/bin:/bin", "LC_ALL": "C", "HOME": str(root), "TERM": "dumb"}

        def output(exe, flags):
            root.mkdir()
            args = ["dash", *flags, "-c", script]
            code, out, err, files = run_invocation(exe, args, root, env, data, timeout=60)
            if code or err or files or not out.endswith(b"\n"):
                raise RuntimeError((label, exe, code, err[:1000], files, out[-80:]))
            lines = out[:-1].split(b"\n")
            if len(lines) != len(rows):
                raise RuntimeError((label, exe, "wrong line count", len(rows), len(lines)))
            return lines

        expected = output(reference, [])
        root.rename(root.parent / "reference")
        actual = output(binary, ["--dialect", "dash"])
    failures = 0
    for row, left, right in zip(rows, expected, actual):
        if left != right:
            failures += 1
            if failures <= 10:
                print(f"FAIL {label} {row!r} expected {left!r}, got {right!r}")
    print(f"{label}  {len(rows)-failures}/{len(rows)}")
    return failures


def collect_cases():
    cases = {name: script for name, script, _, _ in read_cases(MODULE / "cases.txt")}
    groups = [CASES]
    scripts = ["arithmetic", "grammar", "signals", "words"]
    paths = [MODULE / f"{name}.py" for name in scripts]
    paths.extend(sorted(MODULE.glob("*_cases.py")))
    paths.extend(sorted((MODULE / "builtin").glob("*.py")))
    for path in paths:
        module = ".".join(path.relative_to(MODULE).with_suffix("").parts)
        groups.append(import_module(module).CASES)
    for group in groups:
        duplicate = cases.keys() & group.keys()
        if duplicate:
            raise ValueError(f"Duplicate cases {sorted(duplicate)}")
        cases.update(group)
    return cases


def report(label, expected, actual, fields=("status", "stdout", "stderr", "files")):
    if expected == actual:
        return 0
    print(f"FAIL {label}")
    for field, left, right in zip(fields, expected, actual):
        if left != right:
            print(f"  {field} expected {left!r}, got {right!r}")
    return 1


def summary(failures, total):
    print(f"{total - failures}/{total} matched ({100 * (total-failures)/total:.2f}%), {failures} failed")
    return int(bool(failures))


def compare(binary, reference, names=None, modes=None, *, cases=None):
    check_reference(binary, reference)
    if cases is None:
        cases = collect_cases()
    failures = total = 0
    for name in names or cases:
        for mode in modes or MODES:
            with tempfile.TemporaryDirectory(prefix="cjsh-diff-") as tmp:
                root = Path(tmp).resolve() / "work"
                root.mkdir()
                expected = run(reference, [], cases[name], mode, root)
                root.rename(root.parent / "reference")
                root.mkdir()
                actual = run(binary, ["--dialect", "dash"], cases[name], mode, root)
            total += 1
            failures += report(f"{name} ({mode})", expected, actual)
    return failures, total


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--reference", type=Path, default=Path("/usr/bin/dash"))
    parser.add_argument("--mode", choices=MODES, action="append")
    parser.add_argument("--case", metavar="NAME", action="append")
    parser.add_argument("--list", action="store_true", help="List the available case names.")
    special = parser.add_mutually_exclusive_group()
    special.add_argument("--reference-crashes", action="store_true",
                         help="Compare inputs that can terminate the reference with a signal.")
    special.add_argument("--reference-variations", action="store_true",
                         help="Compare inputs that produce different results on repeated reference runs.")
    args = parser.parse_args()
    if args.reference_crashes:
        from builtin.path_markers import REFERENCE_CRASHES
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        cases = REFERENCE_CRASHES
    elif args.reference_variations:
        from builtin.path_markers import UNSYNCHRONIZED_PIPELINE
        from flow_cases import VARIABLE_TRACE
        cases = {"trace after unset PS4": VARIABLE_TRACE,
                 "unsynchronized pipeline": UNSYNCHRONIZED_PIPELINE}
    else:
        cases = collect_cases()
    if args.list:
        print(*cases, sep="\n")
        return 0
    for name in args.case or ():
        if name not in cases:
            parser.error(f"Unknown case {name!r}. Use --list to see the case names.")
    return summary(*compare(args.binary.resolve(), args.reference.resolve(), args.case, args.mode,
                            cases=cases))


if __name__ == "__main__":
    sys.exit(main())
