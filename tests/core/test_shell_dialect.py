#!/usr/bin/env python3

# test_shell_dialect.py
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

"""Shell dialect selection, option behavior, and script dispatch."""

import os
from pathlib import Path
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile


def run(shell, prefix, script, source="command", extra=(), argv0=None, arguments=()):
    with tempfile.TemporaryDirectory(prefix="cjsh-dialect-test-") as tmp:
        root = Path(tmp)
        (root / "nested").mkdir()
        env = {"HOME": tmp, "PATH": "/usr/bin:/bin", "LC_ALL": "C", "TERM": "dumb"}
        if "--no-config" not in prefix:
            (root / ".cjshenv").write_text("echo native-startup\n")
            for name in (".bashrc", ".bash_profile", "bash_env"):
                (root / name).write_text("echo bash-startup\n")
            env["BASH_ENV"] = str(root / "bash_env")
        argv = [argv0 or shell, *prefix, *extra]
        data = None
        if source == "command":
            argv += ["-c", script, *arguments]
        elif source == "eval":
            argv += ["-c", "eval " + shlex.quote(script)]
        elif source == "stdin":
            data = script
        else:
            name = "script.cjsh" if source.startswith("cjsh") else "script"
            (root / name).write_text(script)
            if source == "file":
                argv += [name]
            elif source == "dot":
                argv += ["-c", ". ./script"]
            elif source == "source":
                argv += ["-c", ". ./script; cjshopt dialect status"]
            else:
                argv += ["-c", "./script.cjsh" + ("; :" if source == "cjsh_compound" else "")]
        # The dialect cases supply the script and flags for the selected binary.
        # nosemgrep: dangerous-subprocess-use-tainted-env-args
        proc = subprocess.Popen(argv, executable=shell, cwd=tmp, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=True, start_new_session=True)
        try:
            stdout, stderr = proc.communicate(data, timeout=8)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.communicate()
            raise AssertionError(f"timeout: {argv}")
        return proc.returncode, stdout, stderr


# dash 0.5.13.6, ksh 93u+m/1.0.10, and Zsh 5.9.
SHARED_CASES = [
    ('set -- a b c d; n=1; shift n+1; echo "$?:$*"; shift 1.8; echo "$?:$*"; shift unset_count; echo "$?:$*"',
     '0:c d\n0:d\n0:d\n'),
    ('x=ab; p=; printf \'<%s>\\n\' "${x/$p/X}" "${x/#$p/X}" "${x/%$p/X}"; x=; printf \'<%s>\\n\' "${x//$p/X}" "${x/$p/X}"',
     '<Xab>\n<Xab>\n<abX>\n<X>\n<X>\n'),
    ('test -t wrong 2>/dev/null; echo "$?"; [ -t ]; echo "$?"', '1\n1\n'),
    ('test \'\' -eq 0; echo "$?"; test \' \' -lt 1; echo "$?"', '0\n0\n'),
    ('alias cj_sub=echo; echo "$(cj_sub sub)"', 'sub\n'),
    ('alias cj_alias=echo; eval "cj_alias ok"', 'ok\n'),
    ("alias cj_probe=echo; echo 'cj_probe ok' >child; . ./child", 'ok\n'),
    ("alias cj_test=echo; eval 'unalias cj_test; cj_test before'", 'before\n'),
    ("alias cj_a=echo cj_b='ls -l' cj_c=; alias cj_a cj_b cj_c", "cj_a=echo\ncj_b='ls -l'\ncj_c=''\n"),
    ("alias cj_x=echo cj_y='a b'; alias | grep '^cj_'", "cj_x=echo\ncj_y='a b'\n"),
    ('function g { echo "g:$0"; }; function f { echo "f:$0"; g; echo "end:$0"; }; orig=$0; f; test "$orig" = "$0" && echo restored',
     'f:f\ng:g\nend:f\nrestored\n'),
    ('function main { echo "main:$0"; }; function source { echo "source:$0"; }; main; source',
     'main:main\nsource:source\n'),
    ('x=1; echo $((2**-1 * 5)) $(((-2)**-3)); ((x=2**-2)); echo "$?:$x"', '2.5 -0.125\n0:0.25\n'),
    ('printf \'%s\\n\' \'a\\,b,\' | { read -d , word; printf \'<%s>\' "$word"; }', '<ab>'),
    ('printf \'%s\\n\' \'a\\\' \'b,\' | { read -d , a b; printf \'<%s|%s>\' "$a" "$b"; }', '<a\nb|>'),
    ('printf \'%s\\n\' \'hello\\ world  test\' | { IFS=\'\\ \' read a b; printf \'<%s|%s>\' "$a" "$b"; }',
     '<hello|world  test>'),
    ('printf \'%s\\n\' \'x\\  \\ \' | { IFS=\'x \' read a b; printf \'<%s|%s>\' "$a" "$b"; }', '<|>'),
    ('f() { return -7; }; f; echo "$?"; f() { return 360; }; f; echo "$?"', '-7\n360\n'),
    ("trap 'echo bye' RETURN 2>/dev/null; echo $?; trap", '1\n'),
    ('echo "${PIPESTATUS-notset}"; false | true; echo "${PIPESTATUS-notset}"; PIPESTATUS=chosen; echo "$PIPESTATUS"',
     'notset\nnotset\nchosen\n'),
    ('RANDOM=42; a=$RANDOM; RANDOM=42; b=$RANDOM; test "$a" = "$b" && test "$a" != 42 && test "$a" -ge 0 && test "$a" -le 32767 && echo ok',
     'ok\n'),
    ('printf "<%s>" {X,,Y,}; printf "<%s>" {,}; printf "<%s>" x{,}y; echo', '<X><><Y><><><><xy><xy>\n'),
    ('x={one,two}; echo "$x"; y=pre{1..3}; echo "$y"; echo key={X,Y}', '{one,two}\npre{1..3}\nkey=X key=Y\n'),
    ('i=0; echo {x,y,z}-$((i++)); echo $i; echo $((i++))-{a,b}; echo $i', 'x-0 y-0 z-0\n1\n1-a 1-b\n2\n'),
    ('x=3; echo {1..$x} {1..$((x+1))} {1..\'2\'}; echo {"a,b",c} {a\\,b,c} {\\*,x}',
     '1 2 3 1 2 3 4 1 2\na,b c a,b c * x\n'),
    ('v="a b"; printf "<%s>\\n" {c,$v,d} {x,y}-$v; echo {"{x,y}",z}',
     '<c>\n<a b>\n<d>\n<x-a b>\n<y-a b>\n{x,y} z\n'),
    ('echo {a,b}$(echo x >> count; printf t); cat count; echo {a,b}{a,b,}', 'at bt\nx\naa ab a ba bb b\n'),
    ("n=7; printf '%d|' 010 08 2#11 n n+3 1.9 1+2 0x10; printf '%.1f\\n' 2+3.5", '10|8|3|7|10|1|3|16|5.5\n'),
    ('n=3; printf \'%d|\' \'n=7\' \'++n\' \'n++\'; echo "$?:$n"', '7|8|8|0:9\n'),
    ("printf '%d:%u:%.2f\\n' +077 2#11 1.25+2; printf '%d\\n' undefined_cjsh", '77:3:3.25\n0\n'),
    ('printf -v out \'%d:%s\' \'3+4\' test; echo "$out"', '7:test\n'),
    (r'''printf '\n' | read -A a; echo "$?:${#a[@]}"; read -A a </dev/null; echo "$?:${#a[@]}"''',
     "0:1\n1:1\n"),
    (r'''printf '  a b  \n' | read -r; printf '<%s>' "$REPLY"''', "<a b>"),
    (r'''printf '  a b  \n' | IFS= read; printf '<%s>' "$REPLY"''', "<  a b  >"),
    (r'''printf 'a:b:c\n' | IFS=: read -rA parts; printf '<%s>' "${parts[@]}"''', "<a><b><c>"),
    (r'''printf 'a\\ b c\n' | read -A parts; printf '<%s>' "${parts[@]}"''', "<a b><c>"),
    (r'''printf 'a b\n' | read 'name?Name: '; printf '<%s>' "$name"''', "<a b>"),
    (r'''printf 'abc\n' > data; read -t 0 word <data; echo "$?:$word"''', "0:abc\n"),
    ('read -p value </dev/null 2>/dev/null; echo "$?"', "1\n"),
    ('PATH=$PWD/nested; for b in shopt mapfile readarray compgen bind complete compopt caller help; '
     'do command -v "$b" || :; done; command -v typeset', "typeset\n"),
    ('printf "#!/bin/sh\\necho external\\n" > nested/shopt; chmod +x nested/shopt; '
     'PATH=$PWD/nested; shopt', "external\n"),
    (': > nested/file.txt; : > nested/ok; : > nested/.hid; GLOBIGNORE="*.txt"; '
     'printf "%s\\n" nested/*', "nested/file.txt\nnested/ok\n"),
    ('echo "${BASH_VERSINFO-na}:${BASHPID-na}:${BASH_SUBSHELL-na}:${BASH_COMMAND-na}"; '
     'f() { echo "${BASH_SOURCE-na}:${BASH_LINENO-na}:${FUNCNAME-na}"; }; f', "na:na:na:na\nna:na:na\n"),
    ('SHELLOPTS=one; BASHOPTS=two; BASH_VERSINFO=three; echo "$SHELLOPTS:$BASHOPTS:$BASH_VERSINFO"',
     "one:two:three\n"),
    ('echo "$((08)) $((010)) $((0x10)) $((2#11))"', "8 10 16 3\n"),
    ('x=.25; [[ $x -gt 0 ]] && echo yes; [[ .99 -lt 1 ]] && echo yes', "yes\nyes\n"),
    ('typeset -F x; x+=2.5; echo "$x"; ((x=3)); echo "$x"', "2.5000000000\n3.0000000000\n"),
    ('x=1.75; y=x; echo "$((y+.5))"', "2.25\n"),
    ('typeset -F x=1.5; x+=2.25; echo "$x"; x=2; echo "$x"', "3.7500000000\n2.0000000000\n"),
    ('((.25)) && echo true; ((0.0)) || echo false', "true\nfalse\n"),
    ('x=before; echo after | read x; echo "$x"', "after\n"),
    (r'print -nr -- "a\tb"; print "c\td"', "a\\tbc\td\n"),
    ('whence print; whence -v print', "print\nprint is a shell builtin\n"),
    ('set -A a one "two words"; printf "<%s>" "${a[@]}"', "<one><two words>"),
    ('x=1.5; n=$((x*2 + .125)); echo "$n:$((1.5e1 / 4))"', "3.125:3.75\n"),
    ('echo "$((.5 < 1 && 0.25 != 0.0)) $((1 ? -2.75 : 1.0/0))"', "1 -2.75\n"),
]
SCRIPT_CASES = {
    "dash": [
        ('set -- a b; shift 1 unused; echo "$?:$*"; command shift 2 2>/dev/null; echo "$?:$*"; command shift -- 2>/dev/null; echo "$?:$*"',
         '0:b\n2:b\n2:b\n'),
        ('command set -o errtrace 2>/dev/null; echo "$?"; for x in a; do command break x 2>/dev/null; echo "$?"; command continue x 2>/dev/null; echo "$?"; done',
         '2\n2\n2\n'),
        ('[ -a / ] 2>/dev/null; echo "$?"; test -N / 2>/dev/null; echo "$?"; test -e /; echo "$?"',
         '2\n2\n0\n'),
        ('[ -z -a ] ] 2>/dev/null; echo "$?"; [ -z -a -a ]; echo "$?"; test -n -a x 2>/dev/null; echo "$?"',
         '2\n1\n2\n'),
        ('alias cj_a=echo; alias -p cj_a 2>/dev/null; echo "$?"', "'cj_a=echo'\n1\n"),
        ('command local a=b; echo "$?:${a-unset}"; command local -; echo "$?"', '0:unset\n0\n'),
        ('f() { return 360; }; f; echo "$?"; f() { return " 42 "; }; f; echo "$?"', '360\n42\n'),
        ('umask 022; umask 002 077 2>/dev/null; echo $?; umask; umask -p 2>/dev/null; echo $?; umask invalid 2>/dev/null; echo $?',
         '0\n0002\n2\n2\n'),
        ('umask 022; umask 10077 2>/dev/null; echo $?; umask; umask 0888 2>/dev/null; echo $?; umask',
         '0\n0077\n2\n0077\n'),
        ("trap 'echo bye' EXIT; trap 'echo go' INT; trap EXIT; trap; trap INT; trap",
         "trap -- 'echo go' INT\n"),
        ('trap \'echo bye\' EXIT; (trap); echo ONE; echo "$(trap)"; echo TWO; trap | cat',
         "ONE\ntrap -- 'echo bye' EXIT\nTWO\nbye\n"),
        ('trap \'echo bye\' EXIT; echo "$(echo ok; trap)"; trap \'\' INT; (trap); trap | cat',
         "ok\ntrap -- '' INT\ntrap -- '' INT\nbye\n"),
        ("trap 'echo hello' INT; trap - SIGINT 2>/dev/null; echo $?; trap; trap - int; echo $?; trap",
         "1\ntrap -- 'echo hello' INT\n0\n"),
        ('trap \'echo hi\' INT; trap \'echo end\' EXIT; echo "`trap`"; echo "$(trap; echo a)"; trap 0',
         "trap -- 'echo end' EXIT\ntrap -- 'echo hi' INT\na\n"),
        ('false | true; echo "${PIPESTATUS-unset}"; PIPESTATUS=mine; false; echo "$PIPESTATUS"',
         'unset\nmine\n'),
        ('wait %% 2>/dev/null; echo "$?"; wait %foo 2>/dev/null; echo "$?"; wait -n 2>/dev/null; echo "$?"',
         '2\n2\n2\n'),
        ('/bin/sh -c \'exit 4\' & p=$!; wait; wait "$p" 2>/dev/null; echo "$?"; wait %% 2>/dev/null; echo "$?"',
         '4\n4\n'),
        ('wait -n 2>/dev/null; echo "$?"; wait -p p 2>/dev/null; echo "$?"; wait -f 2>/dev/null; echo "$?"',
         '2\n2\n2\n'),
        ('/bin/sh -c \'exit 4\' & p=$!; kill -0 %% 2>/dev/null; echo "$?"; wait "$p"; echo "$?"', '1\n4\n'),
        ('kill -l 9 15; kill -l 143; kill -l 128 2>/dev/null; echo "s=$?"; kill -l TERM 2>/dev/null; echo "n=$?"',
         'KILL\nTERM\ns=2\nn=2\n'),
        ('kill -n 0 $$ 2>/dev/null; echo "$?"; kill -s 9999 $$ 2>/dev/null; echo "$?"; kill -SIG0 $$ 2>/dev/null; echo "$?"; kill -0 $$; echo "$?"',
         '2\n2\n2\n0\n'),
        ('kill -l 0 2>/dev/null; echo $?; kill -l 129 2>/dev/null; echo $?; kill -L 2 2>/dev/null; echo $?',
         '2\nHUP\n0\n2\n'),
        ('/bin/sh -c \'exit 4\' & p=$!; wait "$p"; echo "$?"; wait "$p" 2>/dev/null; echo "$?"', '4\n4\n'),
        ('/bin/sh -c \'exit 4\' & p=$!; wait %% 2>/dev/null; echo "$?"; wait %% 2>/dev/null; echo "$?"; wait "$p" 2>/dev/null; echo "$?"',
         '4\n4\n4\n'),
        ('set -- -abcTake -d val -- tail; while getopts ":abc:d:" o; do echo "$o:$OPTIND:${OPTARG-unset}"; done; echo "$o:$OPTIND:${OPTARG-unset}"',
         'a:2:\nb:2:\nc:2:Take\nd:4:val\n?:5:val\n'),
        ('set -- -x -a -b; while getopts ":ab:" o; do echo "$o:$OPTIND:${OPTARG-unset}"; done; echo "$o:$OPTIND:${OPTARG-unset}"',
         '?:2:x\na:3:\n::4:b\n?:4:b\n'),
        ('set -- -ab; getopts ab o; echo "$o:$OPTIND"; set -- -cd -e; while getopts cde o; do echo "$o:$OPTIND"; done; echo "$o:$OPTIND"',
         'a:2\nc:2\nd:2\ne:3\n?:3\n'),
        ('OPTIND=9; getopts f o -f -f; echo "$?:${o-none}:$OPTIND:${OPTARG-unset}"; set -- -a; echo "O=$OPTIND"; getopts a o; echo "$?:${o-none}:$OPTIND"',
         '0:f:2:\nO=2\n0:a:2\n'),
        ('set -- -ab; getopts ab o; echo "$o:$OPTIND"; f() { echo in:$OPTIND; getopts cd p; echo "$?:$p:$OPTIND"; }; f -cd; getopts ab o; echo "$?:$o:$OPTIND"',
         'a:2\nin:2\n0:c:2\n0:b:2\n'),
        ('set -- -a -b -c -d; getopts abcd o; echo "$o:$OPTIND"; shift; getopts abcd o; echo "$o:$OPTIND"; set -- -a -b -d; echo "$OPTIND"; getopts abcd o; echo "$o:$OPTIND"',
         'a:2\nb:2\n2\na:2\n'),
        ('set -u; getopts ab n -a; echo "$n:$OPTARG:$OPTIND"; getopts ab n -a; echo "$n:$OPTARG:$OPTIND"',
         'a::2\n?::2\n'),
        ('printf \'x y\\n\' > input; REPLY=old; read < input 2>/dev/null; echo "$?:$REPLY"', '2:old\n'),
        ('printf \'x y\\n\' > input; read -r <input 2>/dev/null; echo "$?"; read -rd : x <input 2>/dev/null; echo "$?:$x"',
         '2\n2:\n'),
        ('printf \'a b\\n\' > input; read -p foo a b <input; echo "$?:$a:$b"', '0:a:b\n'),
        ('IFS=\'x \'; echo \'x\\  \\ \' | (read a b; printf \'<%s>\' "$a" "$b")', '<>< >'),
        ('for v in \'a b \\x\' \'a b\\z\' \'a \\xy\' \'a \\x \\y c\'; do printf \'%s\\n\' "$v" | (read a; printf \'[%s]\' "$a"); done',
         '[a b][a bz][a xy][a x y c]'),
        ('printf \'[%q]\' test 2>/dev/null; echo "$?"; printf \'%(\' 2>/dev/null; echo "$?"', '[2\n2\n'),
        ("printf '%06s|%-06s|%06c|%06b\\n' a a c d", '00000a|a     |00000c|00000d\n'),
        ("printf '%b|' '\\x41' '\\E' '\\141' '\\0141' '\\Z'; printf '\\\\|\\E|\\Z|\\cX\\n'",
         'A|\\E|a|a|\\Z|\\|\\E|\\Z|\\cX\n'),
        ("printf '%b' '\\xg'", '\x00g'),
        ('type -t pwd 2>/dev/null; echo "$?"; type -a pwd 2>/dev/null; echo "$?"', "2\n2\n"),
        ('alias hi="echo hello"; f() { :; }; type hi f if : no_cjsh_cmd; echo "$?"',
         "hi is an alias for echo hello\nf is a shell function\nif is a shell keyword\n"
         ": is a special shell builtin\nno_cjsh_cmd: not found\n127\n"),
        ("alias hi='echo hello'; command -v hi pwd; command -V hi; command -v no_cjsh_cmd; echo \"$?\"",
         "alias 'hi=echo hello'\nhi is an alias for echo hello\n127\n"),
        ('PATH=/bin; type sh; command -V sh; type /bin/sh',
         "sh is /bin/sh\nsh is a tracked alias for /bin/sh\n/bin/sh is /bin/sh\n"),
        ('command -V no_cjsh_cmd; echo "$?"; command -v pwd if', "no_cjsh_cmd: not found\n127\npwd\n"),
        ('x=2; echo "$((++x)):$x/$((--x)):$x"', "2:2/2:2\n"),
        ('f() {\n echo outer:$LINENO\n g() { echo inner:$LINENO; }\n g\n echo last:$LINENO\n}\nf',
         "outer:2\ninner:1\nlast:5\n"),
        ("echo $LINENO\ng() {\n echo G:$LINENO\n}\nf() {\n echo F:$LINENO\n g\n"
         " echo F2:$LINENO\n}\nf",
         "1\nF:2\nG:2\nF2:4\n"),
        ("echo top:$LINENO\nf() {\n echo outer:$LINENO\n g() { echo inner:$LINENO; }\n g\n"
         " echo last:$LINENO\n}\nf\necho after:$LINENO",
         "top:1\nouter:2\ninner:1\nlast:5\nafter:9\n"),
        ("""eval 'f() {
 echo eval-f:$LINENO
 g() { echo eval-g:$LINENO; }
 g
 echo eval-last:$LINENO
}'
f""",
         "eval-f:2\neval-g:1\neval-last:5\n"),
        ("echo top:$LINENO\nf()\n{\n echo first:$LINENO\n local a=one \\\n"
         " b=two\n echo after:$LINENO:$a:$b\n}\nf",
         "top:1\nfirst:3\nafter:6:one:two\n"),
        ('f() {\n E=env local v=var\n echo "$E $v"\n}\nf\necho "after:${E-unset}:${v-unset}"',
         "env var\nafter:env:unset\n"),
        ('x=outer\nf() {\n x=inner local x\n echo "inside:$x"\n}\nf\necho "after:$x"',
         "inside:inner\nafter:inner\n"),
        ('x=outer\nf() {\n x=prefix local x=local\n echo "inside:$x"\n}\nf\necho "after:$x"',
         "inside:local\nafter:prefix\n"),
        ('set -euaCf; case $- in *uaC*fe*) echo ok;; esac', "ok\n"),
        ('case $- in *h*) echo unexpected;; *) echo ok;; esac', "ok\n"),
        ('x=outer; f() { local x; echo "$x"; x=inner; }; f; echo "$x"', "outer\nouter\n"),
        ('f() { local -; set -u; }; f; echo "${x-unset}"', "unset\n"),
        ('f() { local -; set -o pipefail; false | true; echo "$?"; }; f; false | true; echo "$?"', "1\n0\n"),
        ('x=before; echo after | read x; echo "$x"', "before\n"),
        (r'echo -n -n "a\tb"; echo -e x; echo "$(echo -e y)"', "-n a\tb-e x\n-e y\n"),
        ('echo "${POSIXLY_CORRECT-unset}"', "unset\n"),
    ],
    "ksh93": SHARED_CASES + [
        ("a=(x y); typeset -n r='a[-1]'; echo ${!r} $r", 'a[1] y\n'),
        ('typeset -A a; typeset -n ref=\'a[$x]\'; ref=ok; echo "${!a[@]}" $ref', '$x ok\n'),
        ('typeset -A a; typeset -n ref=\'a[$(echo 2)]\'; ref=ok; echo "${!a[@]}" $ref', '$(echo 2) ok\n'),
        ('typeset -F1 x=1.34; echo $x $((x*100)); x+=0.04; echo $x $((x*100)); typeset -F3 x;echo $x',
         '1.3 134\n1.4 138\n1.380\n'),
        ('typeset -F2 a=1.2345; typeset -E a; echo $a; typeset -F a;echo $a', '1.23\n1.2300000000\n'),
        ('typeset -F2 x=1.234; unset x; x=42;echo $((x+1)); typeset -F2 x=1.234; integer x=7; echo $((x+1))',
         '43\n8\n'),
        ('typeset -F2 v=1.23456789;typeset -F v;echo $v; typeset -F1 v;echo $v $((v*10))',
         '1.2345678900\n1.2 12.3456789\n'),
        ('set -- a b; shift 1 unused; echo "$?:$*"; command shift 2 2>/dev/null; echo "$?:$*"; command shift -1 2>/dev/null; echo "$?:$*"',
         '0:b\n1:b\n2:b\n'),
        ('for v in a; do command break x 2>/dev/null; echo "$?"; command continue 0 2>/dev/null; echo "$?"; done; break; echo ok',
         '1\n1\nok\n'),
        ('x="/_/"; print -r -- "${x////c}" "${x//\\//c}" "${x///c}" "${x///}"',
         '/c//c_/c//c c_c c/c_c/c /_/\n'),
        ('echo "$(( + )):$(( + + ))"; i=1; echo "$((+i=42)):$i"; test + -eq 0; echo "$?"', '0:0\n42:42\n0\n'),
        ('test ! -a /; echo "$?"; test ! -o glob; echo "$?"; test ! -a \'\'; echo "$?"', '1\n1\n0\n'),
        ('op=-t; test $op; echo "$?"; test -t; echo "$?"; test -t $missing; echo "$?"; test ! -t; echo "$?"',
         '0\n1\n0\n0\n'),
        ('test -t; echo "$?"\n[ -t ]; echo "$?"\ntest ! -t; echo "$?"', '1\n1\n0\n'),
        ('set -u; test not_defined -eq 0 2>/dev/null; echo "$?"', '2\n'),
        ('a=3; test \'a+1\' -eq 4; echo "$?"; [ \'a+=2\' -eq 5 ]; echo "$?:$a"; test b -eq 0; echo "$?"',
         '0\n0:5\n0\n'),
        ('[ 0xff -eq 255 ]; echo "$?"; [ -64#a -eq -10 ]; echo "$?"; test 1.5 -lt 1.75; echo "$?"',
         '0\n0\n0\n'),
        ('test 1/0 -eq 0 2>/dev/null; echo "$?"; [ 1+ -eq 1 ] 2>/dev/null; echo "$?"', '2\n2\n'),
        ('test -o glob; echo "$?"; test -o \'?errexit\'; echo "$?"; test -o \'?missing\'; echo "$?"; set -f; [[ -o glob ]]; echo "$?"',
         '0\n0\n1\n1\n'),
        ('[ -z -a ] ]; echo "$?"; [ -z -a -a ] 2>/dev/null; echo "$?"; test -n x extra; echo "$?"; test -z y extra; echo "$?"',
         '1\n2\n0\n1\n'),
        ('alias cj_a=echo cj_b=\'a b\'; alias -p cj_b; alias cj_a none 2>/dev/null; echo "$?"',
         "alias cj_b='a b'\ncj_a=echo\n1\n"),
        ('alias cj_a=echo nonexistent_cj; echo "$?"; alias cj_b=foo cj_a; echo "$?"; alias cj_a',
         '0\n0\ncj_a=echo\n'),
        ('alias cj_a=echo; alias -- cj_a; echo "$?"; unalias -a extra; echo "$?"', '0\n0\n'),
        ('typeset -A m=([a]=$(false) [b]=2); echo "rc:$?"; typeset -p m',
         "rc:0\ntypeset -A m=([a]='' [b]=2)\n"),
        ('m=([a]=$(false) [b]=2); echo "rc:$?"; typeset -p m', "rc:1\ntypeset -A m=([a]='' [b]=2)\n"),
        ('function fun { typeset q=foo; q=([k]=${q-none} [b]=2); typeset -p q; }; q=global; fun; echo after=$q',
         'typeset -A q=([b]=2 [k]=none)\nafter=global\n'),
        ('typeset -A m=([old]=x); m=("${m[old]-none}" hi); typeset -p m', 'typeset -a m=(x hi)\n'),
        ('typeset -a a=(v); a+=([key]=foo); typeset -p a', "typeset -a a=(v '[key]=foo')\n"),
        ('echo \'echo "from:$0"\' >child; g() { echo "$0"; }; function f { g; . ./child; echo "$0"; }; f',
         'f\nfrom:f\nf\n'),
        ('orig=$0; f() { test "$0" = "$orig" && echo same; }; f', 'same\n'),
        ('set -- old one; set -; echo "$#:$*"; set + - -v x y; echo "$#:$*"', '2:old one\n4:- -v x y\n'),
        ('set -o pipe_fail; false | true; echo "$?"; set +o pipefail; false | true; echo "$?"', '1\n0\n'),
        ('command set -o errtrace 2>/dev/null; echo status=$?; set -o functrace; echo status=$?',
         'status=2\nstatus=0\n'),
        ("trap 'echo ERR' ERR; ((0)) >/dev/null; echo result:$?; ((0)) | ((0)); echo result:$?",
         'result:1\nERR\nresult:1\n'),
        ("set -e; trap 'echo err' ERR; ((0)); echo status:$?; echo after", 'status:1\nafter\n'),
        ("trap 'echo err:$?:$LINENO' ERR\n((0))\necho after1\n((1==2))\necho after2\n[[ 1 = 2 ]]\necho done",
         'after1\nafter2\nerr:1:6\ndone\n'),
        ("trap 'echo dbg:$LINENO' DEBUG\necho a |\ncat\nfalse || true\ntrue && echo yes\n{ true; } | cat\necho done",
         'dbg:3\na\ndbg:4\ndbg:4\ndbg:5\ndbg:5\nyes\ndbg:6\ndbg:7\ndone\n'),
        ("printf '<%#x><%#04X><%#8x><%#-8x><%#.4x><%#.0x><%#08.3x>' 0 42 0 12 42 0 1",
         '<0x0><0X002A><     0x0><0xc     ><0x002a><><0x00000001>'),
        ("printf '%z' 42; echo :$?; printf '%-z' 42; echo :$?; printf '%zx' 12", '%:0\n%:0\nc'),
        ('printf \'%d\' "\'ab" 2>/dev/null; echo :$?; printf \'%d\' "\'a\'"; echo :$?', '97:1\n97:0\n'),
        ("printf '%d|%u' ' -42x' '-123z' 2>/dev/null; echo :$?", '42|123:1\n'),
        ("printf '%d|%u|%x' 9007199254740993 9223372036854775807 9223372036854775807; echo :$?",
         '9007199254740992|9223372036854775807|7fffffffffffffff:0\n'),
        ("printf '%u' 18446744073709551616; echo :$?; printf '%d' 18446744073709551616 2>/dev/null; echo :$?",
         '9223372036854775807:0\n9223372036854775807:1\n'),
        ("printf '%u|%d' -18446744073709551615 -18446744073709551616 2>/dev/null; echo :$?",
         '9223372036854775808|-9223372036854775808:1\n'),
        ("typeset -A a; a[0]=$'(\\n)'; typeset -p a; a[0]=hi; typeset -p a",
         "typeset -A a=([0]=$'(\\n)')\ntypeset -A a=([0]=hi)\n"),
        ("a=(); a+=([foo]=one); typeset -p a; a[0]=$'(\\n)'; typeset -p a",
         "typeset -A a=([0]=() [foo]=one)\ntypeset -A a=([0]=$'(\\n)' [foo]=one)\n"),
        ('echo $((missing+1)); a=3; s=a+1; echo $((s+3)); echo $((0 ? 1 : b=2)); echo $b', '1\n7\n2\n2\n'),
        ('x=$(printf \'a\\0b\\n\'); y=$(printf \'a\\n\\0b\\n\'); printf \'<%s|%s>\' "$x" "$y"', '<a|a\n>'),
        ('printf \'a\\0b\\nc\\n\' | { read -n 3 x; echo "$?:<$x>"; read y; echo "$?:<$y>"; }', '0:<a>\n0:<>\n'),
        ('printf \'a\\0b\\nc\\n\' | { read -N 3 x; echo "$?:<$x>"; read y; echo "$?:<$y>"; }', '0:<a>\n0:<>\n'),
        ("echo $(( '\\x41' )) $(( '\\101' )) $(( '\\0' )) $(( '\\377' ))", '65 65 0 255\n'),
        ("echo $(( '\\t' )) $(( '\\q' )) $(( '' ))", '9 113 39\n'),
        ("echo $(( 'A'+1 )) $(('1' + 2)) $(( '\\n' + 1 )) $(( ' ' )) $((L'Z'))", '66 51 11 32 90\n'),
        ('(( x=\'A\' )); echo "$?:$x"; let "y=\'B\'"; echo "$?:$y"', '0:65\n0:66\n'),
        ('echo $(( 0**-1 )) $(( 2**-2 * 16 ))', 'inf 4\n'),
        ('printf -v v \'a\\0b\'; printf \'<%s:%s>\' "${#v}" "$v"', '<1:a>'),
        ('printf \'  foo\\nbar\\n\' | { read -rd \'\' v; printf \'%s:<%s>\' "$?" "$v"; }', '1:<foo\nbar\n>'),
        ('printf \'foo\\nbar,\' | { read -d , a b; printf \'<%s|%s>\' "$a" "$b"; }', '<foo\nbar|>'),
        ('read -n -1 </dev/null 2>/dev/null; echo status=$?; read -N invalid </dev/null 2>/dev/null; echo status=$?',
         'status=1\nstatus=2\n'),
        ('x=\'a b\'; cmd=typeset; $cmd y=$x; command $cmd z=$x; echo "$y:$z"', 'a:a\n'),
        ('x=\'a b\'; cmd=export; "$cmd" y=$x; command typeset z=$x; \'typeset\' w=$x; echo "$y:$z:$w"',
         'a:a b:a b\n'),
        ('f() { return 3+4; }; f; echo $?; f() { return 17abc; }; f; echo $?; f() { return 9 8; }; f; echo $?',
         '3\n17\n9\n'),
        ('f() { return 271; }; f; echo $?; (f); echo $?; value=$(f); echo $?', '271\n15\n15\n'),
        ('umask 022; umask 002 077 2>/dev/null; echo $?; umask; umask -p 2>/dev/null; echo $?; umask invalid 2>/dev/null; echo $?',
         '0\n0002\n2\n1\n'),
        ('umask 022; umask 10077 2>/dev/null; echo $?; umask; umask 0888 2>/dev/null; echo $?; umask',
         '0\n0077\n1\n0077\n'),
        ('exec -- 3>&1; echo hi >&3; echo status:$?', 'hi\nstatus:0\n'),
        ("trap 'echo bye' EXIT; trap 'echo go' INT; trap '' TERM; trap; trap -p TERM INT HUP; trap - EXIT",
         "trap -- '' TERM\ntrap -- 'echo go' INT\ntrap -- 'echo bye' EXIT\n\necho go\n"),
        ('trap \'echo bye\' EXIT; (trap); echo ONE; echo "$(trap)"; echo TWO; trap | cat',
         "trap -- 'echo bye' EXIT\nONE\ntrap -- 'echo bye' EXIT\nTWO\nbye\n"),
        ("trap 'echo end' EXIT; trap 'echo start\necho second' USR1; trap true HUP; trap -p",
         "trap -- $'echo start\\necho second' USR1\ntrap -- true HUP\ntrap -- 'echo end' EXIT\nend\n"),
        ("trap 'echo bye' EXIT; trap -p EXIT; trap 0; trap -p EXIT; echo $?", 'echo bye\n0\n'),
        ("trap 'echo hello' INT; command trap INT 2>/dev/null; echo $?; trap -p INT; trap - INT; trap -p INT",
         '1\necho hello\n'),
        ('echo "${UID-unset}:${EUID-unset}"; UID=hello; EUID=there; echo "$UID-$EUID"',
         'unset:unset\nhello-there\n'),
        ('echo "${HOSTNAME-unset}:${HOSTTYPE-unset}:${OSTYPE-unset}:${MACHTYPE-unset}"',
         'unset:unset:unset:unset\n'),
        ('echo "${DIRSTACK+set}:${SRANDOM+set}:${EPOCHSECONDS+set}:${EPOCHREALTIME+set}:${HISTCMD+set}"',
         '::::\n'),
        ('echo "start:${_-unset}"; echo A B; echo "result:$_"', 'start:unset\nA B\nresult:\n'),
        ('wait %% 2>/dev/null; echo "$?"; wait %foo 2>/dev/null; echo "$?"; wait -n 2>/dev/null; echo "$?"',
         '0\n0\n2\n'),
        ('/bin/sh -c \'exit 4\' & p=$!; wait; wait "$p" 2>/dev/null; echo "$?"; wait %% 2>/dev/null; echo "$?"',
         '4\n0\n'),
        ('wait -n 2>/dev/null; echo "$?"; wait -p p 2>/dev/null; echo "$?"; wait -f 2>/dev/null; echo "$?"',
         '2\n2\n2\n'),
        ('kill -l 1 3 129 130 143 257 271; kill -l HUP INT TERM; kill -l 128 256; echo $?',
         'HUP\nQUIT\nHUP\nINT\nTERM\nHUP\nTERM\n1\n2\n15\nEXIT\nEXIT\n0\n'),
        ('kill -l EXIT ERR DEBUG; kill -L HUP; kill -l 0; echo $?', '0\n128\n130\n1\nEXIT\n0\n'),
        ('OPTIND=9; getopts f o -f -f; echo "$?:${o-none}:$OPTIND:${OPTARG-unset}"; set -- -a; echo "O=$OPTIND"; getopts a o; echo "$?:${o-none}:$OPTIND"',
         '1:?:9:unset\nO=9\n1:?:9\n'),
        ('set -- -c ten -d; getopts "c:d" bad- 2>/dev/null; echo "$?:$OPTIND:${OPTARG-unset}"', '1:1:unset\n'),
        ('set -- -abc; getopts abc n; function f { getopts cd k; echo "$k:$OPTIND"; }; f -cd; getopts abc n; echo "$n:$OPTIND"',
         'c:1\nb:1\n'),
        ('set -- -a -b -c -d; OPTIND=2; f() { echo "in:$OPTIND"; getopts abcd o; echo "$o:$OPTIND"; }; f -c -d; echo "out:$OPTIND"; getopts abcd o; echo "$o:$OPTIND"',
         'in:2\nd:3\nout:3\nc:4\n'),
        ('typeset -a x=(); typeset -A y=(); typeset -p x y', 'typeset -a x\ntypeset -A y=()\n'),
        ('typeset -i n=2; export n; readonly n; typeset -p n; typeset -A h; h[foo]="X Y"; typeset -p h',
         "typeset -x -r -i n=2\ntypeset -A h=([foo]='X Y')\n"),
        ('x=$\'a\\nb\'; y="a\'b"; typeset -p x y; typeset -a v=("$x" "$y"); typeset -p v',
         "x=$'a\\nb'\ny=$'a\\'b'\ntypeset -a v=($'a\\nb' $'a\\'b')\n"),
        ('typeset -a a; typeset -A b; typeset -p a b; typeset n; typeset -p n',
         'typeset -a a\ntypeset -A b=()\n'),
        ('v=\'a b\'; printf \'<%s>\\n\' "{"$v \'{\'$v \\{$v a{$v a{b}$v',
         '<{a>\n<b>\n<{a>\n<b>\n<{a>\n<b>\n<a{a b>\n<a{b}a b>\n'),
        ("echo \\{x{a,b} \\{x\\}{a,b} {a,b}x\\{y{c,d}; echo '{'{a,b}",
         '{x{a,b} {x}{a,b} ax{yc ax{yd bx{yc bx{yd\n{a {b\n'),
        ('echo {1..8..3}; echo {1..8..-3}; echo {8..1..3}; echo {8..1..-3}; echo {2..3..0}; echo {1..4..0}x{a,b}',
         '1 4 7\n1\n8\n8 5 2\n{2..3..0}\n{1..4..0}xa {1..4..0}xb\n'),
        ('echo {1..4..8}; echo {4..1..8}; echo {3..3..-2}; echo {1..8..-4}; echo {8..1..-4}; echo {-3..1..-2}',
         '1\n4\n3\n1\n8 4\n-3\n'),
        ('echo {a..f}; echo {f..a}; echo {a..f..2}; echo {a..f..-2}; echo {f..a..2}; echo {f..a..-2}; echo {a..f..0}; echo {A..c}',
         'a b c d e f\nf e d c b a\na c e\na\nf\nf d b\n{a..f..0}\n{A..c}\n'),
        ('echo {01..03}; echo {01..003}; echo {001..03}; echo {1..003}; echo {01..3}; echo {09..12}; echo {007..010}; echo {010..007}; echo {+01..3}',
         '1 2 3\n1 2 3\n1 2 3\n1 2 3\n1 2 3\n{09..12}\n7 8\n8 7\n1 2 3\n'),
        ('echo {-02..2}; echo {-1..03}; echo {01..-02}; echo {-02..-01}; echo {1..7..02}; echo {0..04..2}',
         '-2 -1 0 1 2\n-1 0 1 2 3\n1 0 -1 -2\n-2 -1\n1 3 5 7\n0 2 4\n'),
        ('HOME=/fake; echo {a,}~/foo; echo {~/foo,~}; echo ~/{a,b}; echo x{~,y}',
         'a~/foo ~/foo\n~/foo ~\n/fake/a /fake/b\nx~ xy\n'),
        ('echo {{a,b}; echo {a,{b,c}}; echo {{a,b}}; echo {{1..3},z}', '{{a,b}\na b c\n{{a,b}}\n1 2 3 z\n'),
        ('echo {010..012} {0x9..0xC} {9..0xb} {1..5..03} {1..4..09} {01..04..0}x{a,b}',
         '8 9 10 9 10 11 12 9 10 11 1 4 {1..4..09} {01..04..0}xa {01..04..0}xb\n'),
        ('b="{a,b}"; c="a,b"; echo $b; echo {$c}; echo {a\\,b,c}; echo {\'a,b\',c}; echo {\'a\',\'b\'}',
         'a b\na b\na,b c\na,b c\na b\n'),
        ('echo \\{{a,b}; echo {x{a,b}y,z}; echo {a,{b,c}}{3..1..1}', '{{a,b}\nxay xby z\na3 b3 c3\n'),
        ('f() echo "$1"; f hello; function if { :; }; echo ok', "hello\nok\n"),
        ('false && invalid-name() { :; }; echo ok', "ok\n"),
        ('typeset -a a=(one two); readonly b=(a b); echo "${a[1]}:${b[1]}"', "two:b\n"),
        ('command typeset -a a=(one two); echo "${a[1]}"', "two\n"),
        ("printf '%b|' '\\x41' '\\u0041' '\\e' '\\E' '\\141' '\\0141' '\\Z'; printf '\\x41|\\u0041|\\E|\\Z|\\cX\\n'",
         '\\x41|\\u0041|\\e|\x1b|\\141|a|\\Z|A|A|\x1b|Z|\x18\n'),
        ("echo -e '\\x41\\141\\0141\\u0061'; echo -E hi; echo -e 'a\\cb' next; echo fin",
         '\\x41\\141a\\u0061\n-E hi\na fin\n'),
        ("print '\\141\\0141\\x41\\u0041\\e\\E\\Z'", '\\141a\\x41\\u0041\\e\x1b\\Z\n'),
        ('printf \'%q\\n\' \'a b\' "hi\'yo" \'\' foo \'x=y\' \'=x\' \'#fn\' \'a,b\' \'*\'',
         "'a b'\n$'hi\\'yo'\n''\nfoo\nx=y\n'=x'\n'#fn'\na,b\n'*'\n"),
        ('printf \'[%d]\' \'3oops\' 2>/dev/null; echo "$?"; printf \'%d\\n\' 64#a', '[3]1\n10\n'),
        ('printf -v 2bad \'%s\' hello 2>/dev/null; echo "$?"', '1\n'),
        ('printf \'%\'; echo "$?"', '%0\n'),
        ("alias hi='echo hello'; f() { :; }; PATH=/bin; type if hi : f sh; type -a pwd; command -v hi",
         "if is a keyword\nhi is an alias for 'echo hello'\n: is a special shell builtin\n"
         "f is a function\nsh is a tracked alias for /bin/sh\npwd is a shell builtin\n"
         "pwd is /bin/pwd\n'echo hello'\n"),
        ('PATH=/bin; whence -q no_cjsh_cmd; echo "$?"; whence -t if pwd sh; type -p pwd; '
         'type -P pwd; command -V typeset', "1\nkeyword\nbuiltin\nfile\n/bin/pwd\n/bin/pwd\n"
         "typeset is a special shell builtin\n"),
        ('f() { :; }; whence -f f 2>/dev/null; echo "$?"; type -q f; echo "$?"', "1\n0\n"),
        ('type 2>/dev/null; echo "$?"; command -v 2>/dev/null; echo "$?"', "2\n2\n"),
        (': > nested/ex; chmod +x nested/ex; PATH=nested; x=$(type -p ex); '
         'test "$x" = "$PWD/nested/ex" && echo yes', "yes\n"),
        (r'''printf 'a b\n' | read -a arr; echo "$?:${arr[0]}:${arr[1]}"''', "0:a:b\n"),
        ('case abc in @(abc|def)) echo match;; esac', "match\n"),
        (': > nested/foo.cc; : > nested/bar.h; echo nested/@(*.cc|*.h)', "nested/bar.h nested/foo.cc\n"),
        ('x=abbb; echo "${x%%+(b)}"', "a\n"),
        (r'''y=old; printf '  a b\n' | read -n 4 x y; printf '<%s>' "$x" "$y"''', "<  a ><old>"),
        (r'''printf 'a:b\n' | read -d : -n 3 x; echo "$?:$x"''', "0:a:b\n"),
        (r'''printf 'a\\b\n' | read -n 3 x; printf '<%s>' "$x"''', "<a\\b>"),
        (r'''printf 'a\nb\n' | read -N 3 x; printf '<%s>' "$x"''', "<a\nb>"),
        (r'''x=old; printf a | read -N 2 x; echo "$?:<$x>"''', "1:<>\n"),
        (r'''printf a | read -n 2 x; echo "$?:<$x>"''', "0:<a>\n"),
        (r'''read -n invalid </dev/null 2>/dev/null; echo "$?"''', "2\n"),
        ('PATH=$PWD/nested; for b in declare local dirs popd pushd enable history logout which; '
         'do command -v "$b" || :; done; command -v typeset', "typeset\n"),
        ('a=foo; foo=bar; echo "${!a}"', "a\n"),
        ('foo=bar; typeset -n ref=foo; echo "${!ref}"', "foo\n"),
        ('i=1; a=(zero one two); typeset -n ref="a[i]"; i=2; echo "$ref"; '
         'ref=changed; echo "${a[1]}:${a[2]}"', "one\nchanged:two\n"),
        ('typeset -A a=([x]=one [y]=two); i=x; typeset -n ref="a[$i]"; '
         'i=y; echo "$ref"', "one\n"),
        ('unset a; echo "${!a:-fallback}"', "a\n"),
        ('i=5; a=([i]=ABC [X]=x); echo "${!a[@]}:${a[i]}:${a[X]}"', "X i:ABC:x\n"),
        ('i=5; typeset -a a; a=([i]=ABC [X]=x); echo "${!a[@]}:${a[i]}:${a[X]}"',
         "X i:ABC:x\n"),
        ('v="1 2 3"; a=($v [i]=$v); typeset -p a; echo "${!a[@]}:${a[3]}:${a[5]}"',
         "typeset -a a=(1 2 3 '[i]=1' 2 3)\n0 1 2 3 4 5:[i]=1:3\n"),
        ('a=(old); a+=([5]=x); typeset -p a; echo "${!a[@]}:${a[1]}:${a[5]}"',
         "typeset -a a=(old '[5]=x')\n0 1:[5]=x:\n"),
        ('a+=([foo]=z); typeset -p a; echo "${!a[@]}:${a[foo]}"',
         "typeset -A a=([foo]=z)\nfoo:z\n"),
        ('typeset -a a; a+=([foo]=z); typeset -p a; echo "${!a[@]}:${a[0]}"',
         "typeset -a a=(z)\n0:z\n"),
        ('typeset empty; typeset -p empty; typeset x=foo; '
         'typeset -x exported="two words"; typeset -i n=1+2; '
         'typeset -a a=(one "two words"); typeset -p x exported n a',
         "x=foo\ntypeset -x exported='two words'\ntypeset -i n=3\n"
         "typeset -a a=(one 'two words')\n"),
        ('typeset -x -i n=1+2; typeset -u u=foo; typeset -p n u; '
         'typeset -l -u x=foo; x=bar; typeset -u -l y=FOO; y=BAR; echo "$x:$y"',
         "typeset -x -i n=3\ntypeset -u u=FOO\nBAR:bar\n"),
        ('typeset -F 3 x=1.234567; echo "$x"; typeset -p x; '
         'typeset -F0 whole=3.7; echo "$whole"; typeset -p whole',
         "1.235\ntypeset -F 3 x=1.235\n4\ntypeset -F 0 whole=4\n"),
        ('typeset -A assoc=([k]=v); key=k; '
         "test -v assoc[$key]; echo unquoted_test=$?; [[ -v assoc[$key] ]]; "
         "echo unquoted_bracket=$?; test -v 'assoc[$key]'; echo quoted_test=$?; "
         "[[ -v 'assoc[$key]' ]]; echo quoted_bracket=$?",
         "unquoted_test=0\nunquoted_bracket=0\nquoted_test=1\nquoted_bracket=1\n"),
        ('typeset declared=(); typeset -C explicit; typeset -p declared explicit',
         "typeset -C declared=()\ntypeset -C explicit=()\n"),
        ('a=(); typeset -p a; echo "<${a}>:<${a[0]}>:${!a[@]}:${#a[@]}"',
         "typeset -C a=()\n<(\n)>:<(\n)>:0:1\n"),
        ('a=(); a+=([foo]=z); typeset -p a; '
         'echo "<${a[0]}>:<${a[foo]}>:${!a[@]}"',
         "typeset -A a=([0]=() [foo]=z)\n<(\n)>:<z>:0 foo\n"),
        ('a=(); a+=(x y); typeset -p a; echo "${!a[@]}:<${a[1]}>:<${a[2]}>"',
         "typeset -a a=([1]=x [2]=y)\n1 2:<x>:<y>\n"),
        ('a=(); a+=z; typeset -p a; echo "<$a>:${!a[@]}"', "a=z\n<z>:0\n"),
        ('typeset -A foo=([key]=value1); foo=([key]="${foo[key]} value2"); '
         'echo "<${foo[key]}>"', "< value2>\n"),
        ('typeset -a a=(old); a=([0]="${a[0]} new"); echo "<${a[0]}>"',
         "< new>\n"),
        ('typeset -a a=(old); a=(x "${a[0]}"); echo "<${a[0]}>:<${a[1]}>"',
         "<x>:<old>\n"),
        ('typeset -A foo=([key]=value1); foo+=([key]="${foo[key]} value2"); '
         'echo "<${foo[key]}>"', "<value1 value2>\n"),
        ('typeset -A foo=([key]=value1); typeset -A foo=([key]="${foo[key]} value2"); '
         'echo "<${foo[key]}>"', "< value2>\n"),
        ('typeset -A m=([old]=v); m=(one foo); typeset -p m',
         "typeset -a m=(one foo)\n"),
        ('typeset -A m=([old]=v); '
         'm=([one]=foo [two]=${m[one]-no} [old]=${m[old]-none}); typeset -p m',
         "typeset -A m=([old]=none [one]=foo [two]=foo)\n"),
        ('a=old; a=([x]="${a-unset}"); typeset -p a',
         "typeset -A a=([x]=unset)\n"),
        ('a=(); a=([x]="${a-unset}"); typeset -p a',
         "typeset -A a=([x]=unset)\n"),
        ('typeset -A m=([old]=old); m+=([one]=foo [two]=${m[one]-no}); typeset -p m',
         "typeset -A m=([old]=old [one]=foo [two]=foo)\n"),
        ('typeset -A foo=([key]=value1); name=foo; '
         'eval "$name=([key]=\\"\\${foo[key]} value2\\")"; echo "<${foo[key]}>"',
         "< value2>\n"),
        ('a=(); b=$a; typeset -p a b; echo "<$b>"',
         "typeset -C a=()\nb=$'(\\n)'\n<(\n)>\n"),
        ('a=(); a[2]=z; typeset -p a; echo "${!a[@]}:<${a[2]}>"',
         "typeset -a a=([2]=z)\n2:<z>\n"),
        ('a[4194303]=x; echo "${a[4194303]}"', "x\n"),
        ('typeset -a sparse; sparse[0]=x; sparse[2]=z; typeset -p sparse; '
         'typeset -A map; map[plain]=word; map["two words"]="two words"; typeset -p map',
         "typeset -a sparse=([0]=x [2]=z)\n"
         "typeset -A map=([plain]=word ['two words']='two words')\n"),
        ('a["1"]=double; a[\'2\']=single; a[3+\'4\']=math; '
         'typeset -p a; echo "${#a[@]}:${a[1]}:${a[2]}:${a[7]}"',
         "typeset -a a=([1]=double [2]=single [7]=math)\n3:double:single:math\n"),
        ('integer n=1+2; float f=1.2345678912345; nameref ref=n; '
         'typeset -p n f ref; echo "$n:$f:$ref"; whence -v integer float nameref',
         "typeset -l -i n=3\ntypeset -l -E f=1.234567891\ntypeset -n ref=n\n"
         "3:1.234567891:3\ninteger is a shell builtin\nfloat is a shell builtin\n"
         "nameref is a shell builtin\n"),
        ('a=(one two); nameref r="a[1]"; echo "${!r}:$r"; r=changed; '
         'echo "${a[1]}"; typeset -p r',
         "a[1]:two\nchanged\ntypeset -n r='a[1]'\n"),
        ("pat='[^]]'; s='ab^cd^'; echo ${s//$pat/z}", "zzzzzz\n"),
        ('for p in "a*c" "a|b" "(a)" "[a]" "a{2}" "a?" \'a\\b\' "a.c"; do for s in "$p" aac a aa b abc ab; do '
         '[[ $s =~ ^"$p"$ ]] && printf "<%s>" "$s"; done; done; echo',
         '<a*c><a|b><(a)><[a]><a{2}><a?><a\\b><a.c><aac><abc>\n'),
        ('[[ foo123 =~ ([a-z]+)([0-9]+) ]]; echo "${BASH_REMATCH[0]-unset}:${BASH_REMATCH[1]-unset}"',
         "unset:unset\n"),
        ('IFS=:; set -- x "y z"; at="$@"; bare=$@; star="$*"; bare_star=$*; '
         'echo "$at|$bare|$star|$bare_star"', "x y z|x y z|x:y z|x:y z\n"),
        ('typeset -E3 sci=1234; echo "$sci"; typeset -p sci',
         "1.23e+03\ntypeset -E 3 sci=1.23e+03\n"),
        ('x=foo; typeset -u x; typeset -p x; a=1+2; typeset -i a; typeset -p a; '
         'typeset -u -i both=1+2; typeset -p both; echo "$x:$a:$both"',
         "typeset -u x=FOO\ntypeset -i a=3\ntypeset -u -i both=3\nFOO:3:3\n"),
        ("alias say='print hi'; whence -v if say; whence say", "if is a keyword\nsay is an alias for 'print hi'\n'print hi'\n"),
        ('PATH=/bin; whence -v sh :; whence -vp sh', "sh is a tracked alias for /bin/sh\n: is a special shell builtin\n/bin/sh\n"),
        (r'print "line\cend" next; print stuff', "line stuff\n"),
        ('echo "$((3.5%2)) $((1.0/0)) $((0.0/0))"', "1 inf nan\n"),
        ('n=2.5; a=(one two three); echo "${a[n]}"', "three\n"),
        ('x=outer; function f { typeset x=inner; g; echo "$x"; }; function g { echo "$x"; }; f; echo "$x"',
         "outer\ninner\nouter\n"),
        ('x=outer; f() { typeset x=inner; }; f; echo "$x"', "inner\n"),
        ('typeset -i n=2+3; set -A a -- first second; echo "$n:${a[0]}:${a[1]}"', "5:first:second\n"),
        ('f() { return 4; }; f; echo "$?"', "4\n"),
        ('((n=1.25)); ((n+=.75)); echo "$n:$((n * 2.5))"', "2:5\n"),
    ],
    "zsh": SHARED_CASES + [
        ('for mode in zsh sh csh ksh; do emulate "$mode" -c \'if [[ -o shortloops ]]; then echo "short:$mode"; else echo "long:$mode"; fi\'; done',
         'short:zsh\nlong:sh\nshort:csh\nlong:ksh\n'),
        ('f(){ emulate -L sh; eval \'repeat 2 echo missing\' 2>/dev/null; echo $?; }; f; [[ -o shortloops ]] && echo ok; repeat 2 echo hi',
         '1\nok\nhi\nhi\n'),
        ('unsetopt shortloops; setopt shortrepeat; emulate zsh; [[ -o shortloops && ! -o shortrepeat ]] && echo reset; emulate -L sh; [[ ! -o shortloops ]] && echo sh',
         'reset\nsh\n'),
        ('foo() { echo yes; }; declare -f foo >/dev/null; echo $?; declare -f bar >/dev/null; echo $?',
         '0\n1\n'),
        ('f() { print hello; }; declare -f missing >/dev/null; echo $?; declare -f f missing >/dev/null; echo $?; typeset -f missing f >/dev/null; echo $?',
         '1\n1\n1\n'),
        ('repeat 3 do print -r -- tick; done',
         'tick\ntick\ntick\n'),
        ('repeat 3 print -r -- short',
         'short\nshort\nshort\n'),
        ('repeat 3 { print -r -- brace; }',
         'brace\nbrace\nbrace\n'),
        ('count=2; repeat count do print -r -- "iteration:$count"; (( count += 1 )); done; print -r -- "after:$count"',
         'iteration:2\niteration:3\nafter:4\n'),
        ('repeat 0 do print -r -- never; done; print -r -- done',
         'done\n'),
        ('repeat 4 do print -r -- tick; break; done; print -r -- after',
         'tick\nafter\n'),
        ('i=0; repeat 3 do (( i += 1 )); if (( i == 2 )); then continue; fi; print -r -- "$i"; done; print -r -- "after:$i"',
         '1\n3\nafter:3\n'),
        ('for x (a b) print -r -- "$x"',
         'a\nb\n'),
        ('for x (a b) do print -r -- "$x"; done',
         'a\nb\n'),
        ('for x (a b) { print -r -- "$x"; }',
         'a\nb\n'),
        ('i=0; while (( i < 2 )) { print -r -- "$i"; (( i += 1 )); }; print -r -- done',
         '0\n1\ndone\n'),
        ('repeat 2 print -n x && print -n y; print done',
         'xyxydone\n'),
        ('repeat 2; do echo a; done',
         'a\na\n'),
        ('repeat 2\ndo echo a; done',
         'a\na\n'),
        ('repeat 2\necho ok',
         'ok\nok\n'),
        ('repeat -2 print bad; print $?',
         '0\n'),
        ('repeat 2+1 print ok',
         'ok\nok\nok\n'),
        ('repeat "1 + 2" print ok',
         'ok\nok\nok\n'),
        ('for x (a b); do echo $x; done',
         'a\nb\n'),
        ('for x (a b)\n {echo $x}',
         'a\nb\n'),
        ('for x (a b)\necho $x',
         'a\nb\n'),
        ('for x in a b; print -n $x; print done',
         'abdone\n'),
        ('set -- a b; for x; print $x',
         'a\nb\n'),
        ('for x (a b) print -n $x && print -n y; print done',
         'aybydone\n'),
        ('for a b in 1 2 3 4 5; do print -r -- "$a:$b"; done',
         '1:2\n3:4\n5:\n'),
        ('for x () echo hi; print done',
         'done\n'),
        ('if [[ x == x ]] { echo yes } else { echo no }',
         'yes\n'),
        ('if (( 0 )) { echo yes } elif (( 1 )) { echo elif } else { echo no }',
         'elif\n'),
        ('if (( 1 )) echo yes',
         'yes\n'),
        ('i=0; while (( i++ < 2 )) print $i; echo done',
         '1\n2\ndone\n'),
        ('i=0; until (( i++ >= 2 )) { print $i }; echo done',
         '1\n2\ndone\n'),
        ('for x (1 2) for y (a b) print -n $x$y; echo',
         '1a1b2a2b\n'),
        ('repeat 2 repeat 2 echo ok',
         'ok\nok\nok\nok\n'),
        ('if (( 0 )) { echo fail } elif (( 1 )) echo ok',
         'ok\n'),
        ('if (( 0 )) { echo yes } else { echo no }',
         'no\n'),
        ('if [[ a == a ]] echo a && echo b; echo c',
         'a\nb\nc\n'),
        ('foreach x (a b); echo $x; end',
         'a\nb\n'),
        ('foreach x (a b)\nprint -r -- "$x"\nend',
         'a\nb\n'),
        ('foreach x (a b) echo $x; end',
         'a\nb\n'),
        ('for x (a "b c") print -r -- $x',
         'a\nb c\n'),
        ('repeat 2 do false; done; echo $?; repeat 0 false; echo $?',
         '1\n0\n'),
        ('a=(a b); for x ($a) echo $x',
         'a\nb\n'),
        ('set -- arg1 arg2; for a b; do echo "$a:$b"; done',
         'arg1:arg2\n'),
        ('for x (a b c) { print -n $x; } ; echo $x',
         'abcc\n'),
        ('function fn() echo ok; fn',
         'ok\n'),
        ('unsetopt shortloops; eval \'repeat 2 echo no\' 2>/dev/null; echo $?; setopt shortrepeat; eval \'repeat 2 echo hi\'',
         '1\nhi\nhi\n'),
        ('unsetopt shortloops; eval \'for x (a b) echo $x\' 2>/dev/null; echo $?; eval \'for x (a b) { echo $x }\'',
         '1\na\nb\n'),
        ('whence -w repeat; whence -w foreach; whence -w end',
         'repeat: reserved\nforeach: reserved\nend: reserved\n'),
        ('f() repeat 2 print -r -- "$1"; f ok',
         'ok\nok\n'),
        ('f() echo "$1"; f hi',
         'hi\n'),
        ('repeat 2 print x | cat; print after',
         'x\nx\nafter\n'),
        ('n=1; repeat \'n+1\' { echo $n; (( n+=1 )); }; echo $n',
         '1\n2\n3\n'),
        ('for a b (a b c) echo "$a:$b"; echo "$a:$b"',
         'a:b\nc:\nc:\n'),
        ('repeat 0 echo no; echo yes',
         'yes\n'),
        ('for x (a b) print -r -- "$x" | cat',
         'a\nb\n'),
        ('if (( 0 )) echo hidden; echo $?; if (( 1 )) { echo yes } else { echo hidden }',
         '0\nyes\n'),
        ('f() { repeat 2 do return 4; done; }; f; echo $?',
         '4\n'),
        ('for x (a b) { if [[ $x = a ]] { continue }; print $x }',
         'b\n'),
        ('i=0; while (( i++ < 2 )) { if (( i == 1 )) { continue }; echo $i }; echo end',
         '2\nend\n'),
        ('fn(){echo hello}; fn',
         'hello\n'),
        ('fn(){}; fn; echo hi',
         'hi\n'),
        ('() {echo "$1"} abc',
         'abc\n'),
        ('{echo yes;} always {echo bye;}',
         'yes\nbye\n'),
        ('() { echo a{b,c}}',
         'ab ac\n'),
        ('f() {echo \'a}\' ;}; f',
         'a}\n'),
        ('set -- OUTER A B; () { print -r -- "in:$#:$1:$2"; } one two; print -r -- "out:$#:$1:$2"',
         'in:2:one:two\nout:3:OUTER:A\n'),
        ('function { print -r -- "in:$#:$1:$2"; } one two; print -r -- done',
         'in:2:one:two\ndone\n'),
        ('function () { echo "in:$0:$#:$1"; } foo',
         'in:(anon):1:foo\n'),
        ('v=outer; () { local v=inner; print -r -- "$0:$v:$1:$2"; return 3; } "a b" c; echo "$?:$v"',
         '(anon):inner:a b:c\n3:outer\n'),
        ('() (echo "$0:$1") abc',
         '(anon):abc\n'),
        ('set -- a; () { echo "inner:$#"; }; echo "outer:$#"',
         'inner:0\nouter:1\n'),
        ('v=(a b); () { local -a v=(i j); typeset -ga words; words=("$v[@]" "$@"); print -l -- "$v[@]"; } "x y" z; print -r -- "${(j:,:)words}:${(j:,:)v}"',
         'i\nj\ni,j,x y,z:a,b\n'),
        ('() { echo "$@"; } one two >out; cat out',
         'one two\n'),
        ('{ false; } always { echo "cleanup:$?:$TRY_BLOCK_ERROR:$TRY_BLOCK_INTERRUPT"; true; }; echo "after:$?"',
         'cleanup:1:0:0\nafter:1\n'),
        ('{ true; } always { false; }; echo "after:$?"',
         'after:0\n'),
        ('f(){ { return 7; } always { echo "cleanup:$?"; return 9; }; }; f; echo $?',
         'cleanup:7\n7\n'),
        ('for x in 1 2; do { break; } always { echo cleanup; }; echo no; done; echo yes',
         'cleanup\nyes\n'),
        ('noglob printf "<%s>" *.not-here a{b,c}; echo; [[ -o glob ]] && echo after',
         '<*.not-here><ab><ac>\nafter\n'),
        ('noglob builtin print -r -- *.nada; noglob echo a{b,c}',
         '*.nada\nab ac\n'),
        ('f(){ { echo body; } always { return 4; }; echo more; }; f; echo "$?"',
         'body\n0\n'),
        ('echo "before:$TRY_BLOCK_ERROR:$TRY_BLOCK_INTERRUPT"; { echo "try:$TRY_BLOCK_ERROR"; } always { echo "final:$TRY_BLOCK_ERROR"; }; echo "after:$TRY_BLOCK_ERROR"',
         'before:-1:-1\ntry:-1\nfinal:0\nafter:-1\n'),
        ('{ () { echo "$1"; } inner; } always { echo cleanup; }',
         'inner\ncleanup\n'),
        ('{ } always { echo "empty:$?"; }; () {}; echo "emptyfn:$?"',
         'empty:0\nemptyfn:0\n'),
        ('chpwd() { echo "hook:$#"; return 5; }; cd nested; echo "$?"; cd -q ..; cd -qP nested; cd .; echo "$?"',
         'hook:0\n0\nhook:0\n0\n'),
        ('f(){ () { echo "$@" } inner }; f; { echo group } always { echo cleanup }',
         'inner\ngroup\ncleanup\n'),
        ('{ { echo *.missing; echo wrong; } always { echo "error:$TRY_BLOCK_ERROR:$?"; TRY_BLOCK_ERROR=0; }; echo "final:$?"; } 2>/dev/null',
         'error:1:1\nfinal:1\n'),
        ('{ { echo $((1/0)); echo wrong; } always { echo "error:$TRY_BLOCK_ERROR:$?"; TRY_BLOCK_ERROR=0; }; echo "final:$?"; } 2>/dev/null',
         'error:1:1\nfinal:1\n'),
        ('f(){ { echo hi; return 4; } always { echo cleanup; }; echo no; }; f; echo "$?"',
         'hi\ncleanup\n4\n'),
        ('() { print -r -- "$0:$#:$1"; } \'a b\' >out; cat out',
         '(anon):1:a b\n'),
        ('() { echo "$0:$@"; } a{b,c}; echo done',
         '(anon):ab ac\ndone\n'),
        ('a=(\'b 4\' \'a 005\' \'b 03\' \'a 2\' \'a 11\' \'a 20\' \'a 10\' \'a 5\'); print -rl -- "${(@on)a}"',
         'a 2\na 005\na 5\na 10\na 11\na 20\nb 03\nb 4\n'),
        ('a=(10 2 01 001 1 00 0 3 20 02); print -r -- ${(on)a}; print -r -- ${(On)a}; print -r -- ${(Oa)a}',
         '0 00 001 01 1 02 2 3 10 20\n20 10 3 2 02 1 01 001 00 0\n02 20 3 0 00 1 001 01 2 10\n'),
        ('a=(z B a A b); print -r -- ${(i)a}; print -r -- ${(oi)a}; print -r -- ${(Oi)a}',
         'a A B b z\na A B b z\nz B b a A\n'),
        ('a=(apple banana app apricot); print -rl -- "${(@M)a:#ap*}"; echo ${(j:,:)${(M)a:#a*}}',
         'apple\napp\napricot\napple,app,apricot\n'),
        ('x=$\'a b\\nhi\\t\\a\\r\\047\\\\!\\033\'; print -r -- "${(q+)x}"; print -r -- "${(qqqq)x}"; print -r -- "${(b)x}"',
         '$\'a b\\nhi\\t\\C-G\\C-M\\\'\\\\!\\C-[\'\n$\'a b\\nhi\\t\\a\\r\\\'\\\\\\!\\033\'\na b\nhi	\n\'\\\\!\n'),
        ('for v in \'\' hello "hello world" "x\'y" \'*z\' \'#hi\' \'~\' \'a|b\' \'a<b\' \'a#b\' \'a:b\'; do print -r -- "${(b)v}|${(q+)v}|${(qqqq)v}"; done',
         '|\'\'|$\'\'\nhello|hello|$\'hello\'\nhello world|\'hello world\'|$\'hello world\'\nx\'y|\'x\'\\\'\'y\'|$\'x\\\'y\'\n\\*z|\'*z\'|$\'*z\'\n\\#hi|\'#hi\'|$\'#hi\'\n\\~|\'~\'|$\'~\'\na\\|b|\'a|b\'|$\'a|b\'\na\\<b|\'a<b\'|$\'a<b\'\na\\#b|\'a#b\'|$\'a#b\'\na:b|a:b|$\'a:b\'\n'),
        ('a=foo.bar/x_z-aBC:def2G3; print -r -- ${(C)a}; a="1first abc2Foo"; print -r -- ${(C)a}',
         'Foo.Bar/X_Z-Abc:Def2g3\n1first Abc2foo\n'),
        ('a=(aa bb cc); print -rl -- "${(M)a:#??}" "${(M)a:#bb}" "${(@M)a:#bb}"',
         '\n\nbb\n'),
        ('a=(aa bb cc); print -r -- "${(M)a:#a*}" ${(M)a:#c*}; print -r -- "${a:#a*}"',
         'aa bb cc cc\n\n'),
        ('a=(b a b c); print -r -- ${(Oa)a}; print -r -- ${(Oau)a};echo ${(oa)a}',
         'c b a b\nc a b\nb a b c\n'),
        ('x=\'*?[]()|\\$#~^<>{} a+b=!-\'; print -r -- "${(b)x}"; setopt extendedglob; print -r -- "${(b)x}"; setopt shglob; print -r -- "${(b)x}"',
         '\\*\\?\\[\\]\\(\\)\\|\\\\$\\#\\~\\^\\<\\>{} a+b=!-\n\\*\\?\\[\\]\\(\\)\\|\\\\$\\#\\~\\^\\<\\>{} a+b=!-\n\\*\\?\\[\\]\\(\\)\\|\\\\$\\#\\~\\^\\<\\>{} a+b=!-\n'),
        ('a=(u v w); print -r -- ${(o)a} ${(O)a}; x=(1 10 2 12); echo ${(on)x}',
         'u v w w v u\n1 2 10 12\n'),
        ('a=(a b cc); print -r -- ${(M)a:#?}; print -r -- ${(M)a:#c*}; print -r -- ${(j:_:)${(M)a:#?}}',
         'a b\ncc\na_b\n'),
        ('v=abc; print -r -- "${(qqq)v}"; echo ${(qqqq)v}; echo ${(q+)v}',
         '"abc"\n$\'abc\'\nabc\n'),
        ('a=\'x y\'; z=(${=a-c d}); printf \'[%s]\\n\' "$z[@]"; unset a; z=(${=a-c d}); printf \'[%s]\\n\' "$z[@]"',
         '[x]\n[y]\n[c]\n[d]\n'),
        ('a=\'one two\'; printf \'<%s>\\n\' "${=a-default words}"; printf \'<%s>\\n\' "${=b-default words}"',
         '<one>\n<two>\n<default>\n<words>\n'),
        ('a=\'\'; b=(); printf \'<%s>\\n\' ${=a:-x y}; echo "[${=a-x y}]"',
         '<x>\n<y>\n[]\n'),
        ('a=\'a b\'; setopt shwordsplit; printf \'<%s>\\n\' ${==a}',
         '<a b>\n'),
        ('a=(one \'two three\'); printf \'<%s>\\n\' "${=a}"; printf \'[%s]\\n\' ${=a[2]}',
         '<one>\n<two>\n<three>\n[two]\n[three]\n'),
        ('IFS=:; a=\'x:y::z\'; printf \'<%s>\\n\' "${=a}"; v=${=a}; print -r -- "[$v]"',
         '<x>\n<y>\n<>\n<z>\n[x:y::z]\n'),
        ('a=\'q r\'; printf \'[%s]\\n\' "${=b-${a}}"; printf \'(%s)\\n\' "${=a:+x y}"',
         '[q r]\n(x)\n(y)\n'),
        ('printf \'<%s>\\n\' "${(@)${(@f)$(printf \'a  on\\nb  off\')}%% *}"',
         '<a>\n<b>\n'),
        ('typeset -ag hooks; if (( ! ${hooks[(I)h]} )); then hooks+=(h); fi; echo "$hooks[*]"; if (( ! ${hooks[(I)h]} )); then hooks+=(h); fi; echo "$hooks[*]"',
         'h\nh\n'),
        ('foo=; (( ${+foo} )) && echo yes; (( ! ${+bar} )) && echo no',
         'yes\nno\n'),
        ('a=(one.txt two.md three.txt); printf \'<%s>\\n\' "${(@)a%.txt}"',
         '<one>\n<two.md>\n<three>\n'),
        ('a=(prefixone prefixtwo); print -r -- "${(j:,:)a#prefix}"',
         'one,prefixtwo\n'),
        ('a=(prefixone prefixtwo); print -r -- "${(j:,:)${(@)a#prefix}}"',
         'one,two\n'),
        ('a=(file.mp3 file.tar.gz other); print -rl -- "${(@)a%%.*}"',
         'file\nfile\nother\n'),
        ('a=(one.txt two.md three.txt); print -rl -- "${(@)a//.txt/.rst}"',
         'one.rst\ntwo.md\nthree.rst\n'),
        ('a=(ONE a b); print -rl -- "${(@L)a#O}"',
         'ne\na\nb\n'),
        ('a=(one.txt two.md); print -r -- "${a%.txt}"',
         'one.txt two.md\n'),
        ('a=(foo bar); echo "${a[1]#f}"',
         'oo\n'),
        ('a=(one.txt two.txt); print -r -- "${(j:,:)${(@)a%.txt}}"',
         'one,two\n'),
        ('a=($\'a\\n\\n\' b); print -rl -- "${(@)a%%$\'\\n\'*}"',
         'a\nb\n'),
        ('a=(ab ab); printf \'<%s>\\n\' ${a#a}; printf \'<%s>\\n\' "${a#a}"',
         '<b>\n<b>\n<b ab>\n'),
        ('a=(ab ab); printf \'<%s>\\n\' ${(j:,:)a#a}',
         '<b,b>\n'),
        ('text=\'cmd "two words" $(print INJECTED) escaped\\ space\'; words=( ${(z)text} ); print -r -- "n=$#words"; for w in "${words[@]}"; do print -r -- ${(qqq)w}; done',
         'n=4\n"cmd"\n"\\"two words\\""\n"\\$(print INJECTED)"\n"escaped\\\\ space"\n'),
        ('text=\'cmd "two words" $(print INJECTED) escaped\\ space\'; words=( ${(Z+n+)text} ); print -r -- "n=$#words"; for w in "${words[@]}"; do print -r -- ${(qqq)w}; done',
         'n=4\n"cmd"\n"\\"two words\\""\n"\\$(print INJECTED)"\n"escaped\\\\ space"\n'),
        ('raw="\'two words\'"; print -r -- ${(qqq)${(Q)raw}}',
         '"two words"\n'),
        ('a=(one two); print -rn -- "${(pj:\\n:)a}"',
         'one\ntwo'),
        ('text=$\'one\\n\\ntwo\\n\'; parts=( "${(@ps:\\n:)text}" ); print -r -- "n=$#parts"; for p in "${parts[@]}"; do print -r -- ${(qqq)p}; done',
         'n=4\n"one"\n""\n"two"\n""\n'),
        ('line=\'bindkey ^I menu-complete\'; print -r -- "${line[(s: :w)2]}"',
         '^I\n'),
        ('x=$\'foo "a b" x\\\\ y|other;print ok\\nsecond # stuff\'; printf \'<%s>\\n\' "${(z)x}"',
         '<foo>\n<"a b">\n<x\\ y>\n<|>\n<other>\n<;>\n<print>\n<ok>\n<;>\n<second>\n<#>\n<stuff>\n'),
        ('x=$\'foo "a b" x\\\\ y|other;print ok\\nsecond # stuff\'; printf \'<%s>\\n\' "${(Z+n+)x}"',
         '<foo>\n<"a b">\n<x\\ y>\n<|>\n<other>\n<;>\n<print>\n<ok>\n<second>\n<#>\n<stuff>\n'),
        ('x=$\'foo # hi\\nbar\\nbaz\'; printf \'<%s>\\n\' "${(Z+c+)x}"; printf \'<%s>\\n\' "${(Z+C+)x}"',
         '<foo>\n<# hi>\n<;>\n<bar>\n<;>\n<baz>\n<foo>\n<;>\n<bar>\n<;>\n<baz>\n'),
        ('text=\'print "xy\'; print -rl -- "${(z)text}"',
         'print\n"xy\n'),
        ('a=\'hi "t u"\'; set -- "$a"; print -rl -- "${(z)1}"; print -rl -- "${(z)@}"',
         'hi\n"t u"\nhi\n"t u"\n'),
        ('x=\'  a   b   c \'; print -r -- "${x[(s: :w)1]}:${x[(s: :w)2]}:${x[(s: :w)-1]}"; print -r -- "$x[(w)2]"',
         'a:b:\nb\n'),
        ('x=\'abc  foo xyz\'; x[(w)2]=OK; print -r -- "$x"',
         'abc  OK xyz\n'),
        ('x=\'one:two::four\'; echo "$x[(s.:.w)-1]"; echo "$x[(s.:.w)2,(s.:.w)3]"',
         'four\ntwo::four\n'),
        ('x=\'echo "a b" $(echo "x")\'; print -rl -- ${(Q)${(z)x}}; printf \'<%s>\\n\' "${(@Q)${(z)x}}"',
         'echo\na b\n$(echo "x")\n<echo>\n<a b>\n<$(echo "x")>\n'),
        ('x=$\'abc\\ndef\\nghi\'; echo "$x[(f)2]"',
         'def\n'),
        ('v=banana; echo "${v[(i)an]}:${v[(I)an]}:${v[(r)an]}:${v[(R)an]}"; '
         'a[3]=x; echo "${+a[1]}:${+a[2]}:${+a[3]}"; echo "${+v[99]}"',
         '2:4:a:a\n1:1:1\n1\n'),
        ('a=(first second); n=1; echo "${+a[n++]}:$n"; typeset -A h=(one value); '
         'echo "${+h[one]}:${+h[\'one\']}"', '1:2\n1:0\n'),
        ('v=hello; echo "${+v:-no}:${+gone:-no}:${+v:+yes}:${+gone:+yes}"; '
         'printf "<%s>" "${(@f)$(printf \'one\\ntwo\\n\')}"; echo', 'hello:no:yes:\n<one><two>\n'),
        ('a=(apple "a*" grape); x="a*"; printf "<%s>" "${(@)a:#$x}"; echo; '
         'printf "<%s>" "${(@)a:#a*}"; echo', '<apple><grape>\n<grape>\n'),
        ('empty=""; a=(alpha "" omega); typeset -A m=(a first b ""); key=b; '
         'echo "${+empty}:${+unset}:${+a}:${+a[2]}:${+a[4]}:${+m}:${+m[$key]}:${+m[other]}"',
         '1:0:1:1:0:1:1:0\n'),
        ('typeset -a a; typeset -A h; typeset s; echo "${+a}:${+a[1]}:${+h}:${+s}:${+a[@]}:${+1}"; '
         'set -- ""; echo "${+1}"', '1:0:1:1:1:0\n1\n'),
        ('echo "${+functions[compdef]}"; compdef(){ :; }; echo "${+functions[compdef]}"; '
         'unset -f compdef; echo "${+functions[compdef]}"', '0\n1\n0\n'),
        ('setopt nounset; echo "${+gone}:${+gone[1]}"; a=(); (( ${+a} )) && print yes', '0:0\nyes\n'),
        ('a=(one two); print -r -- $+a $+a[1] $+a[3] $+gone', '1 1 0 0\n'),
        ('a=(alpha beta alpine "" beta); echo "${a[(i)a*]}:${a[(I)a*]}:${a[(r)a*]}:'
         '${a[(R)a*]}:${a[(Ie)a*]}:${a[(I)beta]}"', '1:3:alpha:alpine:0:5\n'),
        ('a=(one two); echo "${a[(i)missing]}:${a[(I)missing]}:${a[(r)missing]}:${a[(R)missing]}"; '
         'echo "${a[(I)missing]:-bad}:${a[(r)missing]:-good}"', '3:0::\n0:good\n'),
        ('a=(red "r*" "red hat"); p="r*"; echo "${a[(I)$p]}:${a[(Ie)$p]}:${a[(i)r*]}:${a[(Ie)r*]}"; '
         '(( ${a[(I)red]} )) && echo found', '3:2:1:2\nfound\n'),
        ('a=(first last first); setopt ksharrays; echo "${a[(i)first]}:${a[(I)first]}:'
         '${a[(i)none]}:${a[(I)none]}"', '0:2:3:0\n'),
        ('typeset -A h=(one alpha two beta); echo "${h[(i)o*]}:${h[(I)o*]}:${h[(r)a*]}:'
         '${h[(R)a*]}:${(k)h[(R)a*]}"', 'one:one:alpha:alpha:one\n'),
        ('a=(); echo "${a[(i)x]}:${a[(I)x]}"; unset a; echo "${a[(i)x]}:${a[(I)x]}"; '
         'echo "${+a[(I)q]}"', '1:0\n:\n0\n'),
        ('arr=(alpha "" "two words" alfa); printf "<%s>" "${(@)arr:#a*}"; echo; '
         'printf "<%s>" ${(@)arr:#a*}; echo', '<><two words>\n<two words>\n'),
        ('a=(abc def abc gh); a=("${(@)a:#abc}"); echo "${#a}:$a"; a=("${(@)a:#*}"); echo "${#a}"',
         '2:def gh\n0\n'),
        ('v="two words"; print -r -- "${(q)v}" "${(q-)v}" "${(qq)v}"; '
         'v=abc; print -r -- "${(q)v}" "${(q-)v}" "${(qq)v}"',
         "two\\ words 'two words' 'two words'\nabc abc 'abc'\n"),
        ('v="isn\'t"; print -r -- "${(q)v}" "${(q-)v}" "${(qq)v}"; '
         'v=""; print -r -- "${(q)v}" "${(q-)v}" "${(qq)v}"',
         "isn\\'t isn\\'t 'isn'\\''t'\n'' '' ''\n"),
        ("v=$'one\\ntwo words\\n\\nthree\\n'; printf '<%s>' ${(f)v}; echo; "
         'printf "<%s>" "${(@f)v}"; echo; printf "<%s>" "${(f)v}"; echo',
         '<one><two words><three>\n<one><two words><><three><>\n<one><two words><three><>\n'),
        ('typeset -A a=(key "two words"); printf "<%s>" "${(@kv)a}"; echo; '
         'printf "<%s>" ${(kv)a[@]}; echo; print -r -- "${(j: :)${(kv)a[@]}}"',
         '<key><two words>\n<key><two words>\nkey two words\n'),
        ('v="two words"; print -r -- "${(qqq)v}"; a=("one two" "three four"); '
         'printf "<%s>" "${(@q)a}"; echo; print -r -- "${(q)a[1]}"',
         '"two words"\n<one\\ two><three\\ four>\none\\ two\n'),
        ('a=(a b c); echo "${(j:,:)${(@)a:#b}}"; p="b"; printf "<%s>" "${(@)a:#$p}"; echo',
         'a,c\n<a><c>\n'),
        ('for name in vi emacs; do [[ -o $name ]] && echo $name:on || echo $name:off; done;set -o vi; echo $?; set -o emacs;echo $?',
         'vi:off\nemacs:off\n0\n0\n'),
        ('s(){ for m in vi emacs; do [[ -o $m ]] && echo -n +$m || echo -n -$m; done; echo; }; s;setopt vi; s; setopt emacs; s; unsetopt emacs; s; unsetopt vi; s; setopt vi emacs; s',
         '-vi-emacs\n+vi-emacs\n-vi+emacs\n-vi-emacs\n-vi-emacs\n-vi+emacs\n'),
        ('setopt vi; emulate sh; [[ -o vi ]] && echo vi; emulate -R zsh; [[ -o vi ]] && echo vi; echo done',
         'vi\ndone\n'),
        ('setopt emacs; f() { setopt localoptions vi; [[ -o vi && ! -o emacs ]] && echo vi; }; f; [[ -o emacs && ! -o vi ]] && echo emacs; :',
         'vi\nemacs\n'),
        ('set -o vi; [[ -o vi ]] && echo yes; set -o emacs; [[ ! -o vi && -o emacs ]] && echo emacs; set +o emacs; [[ ! -o emacs && ! -o vi ]] && echo none; :',
         'yes\nemacs\nnone\n'),
        ('setopt -Fy; [[ -o noglob && -o shwordsplit ]] && echo yes; unsetopt -F; [[ -o glob ]] && echo done',
         'yes\ndone\n'),
        ('setopt -oSH_WORD_SPLIT; [[ -o shwordsplit ]] && echo yes; setopt +y; [[ ! -o shwordsplit ]] && echo off',
         'yes\noff\n'),
        ('emulate sh -F -c \'[[ -o noglob ]] && echo yes\'; emulate',
         'yes\nzsh\n'),
        ('emulate zsh -yc \'[[ -o shwordsplit ]] && echo split\'',
         'split\n'),
        ('emulate zsh -c -o shwordsplit \'[[ -o shwordsplit ]] && echo ok\'; emulate',
         'ok\nzsh\n'),
        ('emulate sh; emulate zsh -f -c \'[[ -o noglob ]] && echo yes\'; emulate',
         'yes\nsh\n'),
        ('emulate zsh -oSH_WORD_SPLIT -c \'[[ -o shwordsplit ]] && echo yes\'',
         'yes\n'),
        ('emulate sh; set -f; [[ -o noglob ]] && echo glob; set +f; [[ -o glob ]] && echo on; '
         'emulate dash; emulate; emulate rksh; emulate', 'glob\non\nzsh\nksh\n'),
        ('x=old; x=new :; echo $x; setopt posixbuiltins; x=new :; echo $x; command print -r ok',
         'old\nnew\nok\n'),
        ('[[ foo == (foo|bar) ]] && echo group; setopt shglob; [[ foo == (foo|bar) ]] || echo literal; '
         'unsetopt shglob; [[ foo == (foo|bar) ]] && echo again', 'group\nliteral\nagain\n'),
        ('p="(a|b)"; for s in a "$p"; do [[ $s == "$p" ]] && echo "1:$s"; [[ $s == $p ]] && echo "2:$s"; '
         '[[ $s == \'(a|b)\' ]] && echo "3:$s"; [[ $s == \\(a\\|b\\) ]] && echo "4:$s"; '
         'case $s in "$p") echo "5:$s";; esac; done',
         '1:(a|b)\n2:(a|b)\n3:(a|b)\n4:(a|b)\n5:(a|b)\n'),
        ('p="(a|b)"; x="ab"; y="${p}c"; echo "${x#"$p"}:${y#"$p"}:${x/"$p"/z}:${y/"$p"/z}"; '
         'a=(a b "$p"); echo ${a:#"$p"}; [[ ab == "$p"(a|b) || ab != (a|b)"b" ]] || echo mixed',
         'ab:c:ab:zc\na b\nmixed\n'),
        ('setopt extendedglob; for p in "^a" "a~b" "a#" "<1-9>" "(#i)a"; do '
         '[[ $p == "$p" && b != "$p" && a != "$p" && 5 != "$p" && A != "$p" ]] && echo -n ok; done; echo',
         'okokokokok\n'),
        ('emulate; s="a b"; emulate sh; emulate; set -- $s; echo $#; '
         '[[ -o shglob && -o posixbuiltins && -o ksharrays ]] && echo sh-options; '
         'emulate zsh; set -- $s; echo $#; emulate',
         'zsh\nsh\n2\nsh-options\n1\nzsh\n'),
        ('setopt prompt_subst interactive_comments nullglob; emulate zsh; '
         '[[ -o promptsubst && -o interactivecomments && ! -o nullglob ]] && echo kept; '
         'emulate -R zsh; [[ ! -o promptsubst && ! -o interactivecomments && -o rcs ]] && echo reset',
         'kept\nreset\n'),
        ('emulate sh -c \'emulate; result=kept; false\'; echo "$?:$result"; emulate; '
         'emulate zsh -o shwordsplit -c \'[[ -o shwordsplit ]] && echo split\'; '
         '[[ ! -o shwordsplit ]] && echo restored', 'sh\n1:kept\nzsh\nsplit\nrestored\n'),
        ('emulate sh -c \'show_mode(){ emulate; }\'; show_mode; emulate', 'sh\nzsh\n'),
        ('setopt nullglob; inner(){ emulate -L zsh; [[ ! -o nullglob && -o localtraps ]] && echo inner; }; '
         'outer(){ emulate -L sh; setopt nullglob; inner; emulate; return 7; }; '
         'outer; echo $?; emulate; [[ -o nullglob && ! -o localoptions ]] && echo restored',
         'inner\nsh\n7\nzsh\nrestored\n'),
        ('f(){ setopt shwordsplit; setopt local_options; unsetopt aliases; return 9; }; f; echo $?; '
         '[[ -o aliases && ! -o shwordsplit ]] && echo local; '
         'g(){ setopt localoptions shwordsplit; unsetopt localoptions; }; g; '
         '[[ -o shwordsplit ]] && echo global', '9\nlocal\nglobal\n'),
        ('trap "echo outer" USR1; f(){ setopt localoptions local_traps; trap "echo inner" USR1; '
         'g; trap; }; g(){ trap - USR1; trap "" INT; trap; }; f; trap',
         "trap -- '' INT\ntrap -- 'echo inner' USR1\ntrap -- 'echo outer' USR1\n"),
        ('f(){ trap "echo before" USR1; setopt localtraps; trap "echo after" USR1; '
         'unsetopt localtraps; }; f; trap', "trap -- 'echo after' USR1\n"),
        ('trap "echo outer" EXIT; f(){ trap "echo returned" EXIT; echo fn; }; f; echo caller',
         'fn\nreturned\ncaller\nouter\n'),
        ('[[ ! -o interactive && ! -o zle ]] && echo script; '
         'setopt interactive 2>/dev/null; echo $?; setopt zle 2>/dev/null; echo $?; '
         'setopt -o shwordsplit +o aliases; [[ -o shwordsplit && ! -o aliases ]] && echo changed',
         'script\n1\n1\nchanged\n'),
        ('emulate -L zsh -c true 2>/dev/null; echo $?; emulate sh -c 2>/dev/null; echo $?; '
         'emulate zsh extra 2>/dev/null; echo $?; emulate', '1\n1\n1\nzsh\n'),
        ('typeset -F1 x=1.34; echo $x $((x*100)); x+=0.04; echo $x $((x*100));typeset -F3 x;echo $x',
         '1.3 134.\n1.4 138.\n1.380\n'),
        ('float price=12.5; integer count=1+2; echo $((price*count)); typeset -p price count',
         '37.5\ntypeset -E price=1.250000000e+01\ntypeset -i count=3\n'),
        ('typeset -E 4 x=12.3456; typeset -F0 y=2; declare -FE z=3.25; typeset -p x y z',
         'typeset -E x=1.235e+01\ntypeset -F y=2.0000000000\ntypeset -F z=3.2500000000\n'),
        ('float -F 3 rate=9.1254; ((rate++)); echo $rate; typeset -E 6 rate; echo $rate; integer rate; echo $rate',
         '10.125\n1.01254e+01\n10\n'),
        ('typeset -F2 outer=12.3125; f() { local -E3 outer=123; echo $outer; }; f; echo $outer; echo $((outer*16))',
         '1.23e+02\n12.31\n197.\n'),
        ('typeset -F2 a; float b; integer c; echo $a:$b:$c; typeset -p a b c',
         '0.00:0.000000000e+00:0\ntypeset -F a=0.00\ntypeset -E b=0.000000000e+00\ntypeset -i c=0\n'),
        ('typeset -F2 v=4.125; v+=0.125; echo $v; typeset -i v; echo $v; float v=2;echo $v',
         '4.25\n4\n2.000000000e+00\n'),
        ('{ set -C; echo first >>x; echo "$?"; /bin/echo next >>y; echo "$?"; [[ ! -e x && ! -e y ]] && print missing; echo start >>!x;echo end >>x; cat x; } 2>/dev/null',
         '1\n1\nmissing\nstart\nend\n'),
        ('{ setopt noclobber; : 3>>file; echo "$?"; { echo text >&3; } 3>>|file; echo old >!file;echo new >>|file;echo again >>file;cat file; } 2>/dev/null',
         '1\nold\nnew\nagain\n'),
        ('set -C; { echo a; echo b >&2; } &>!out; { echo c; echo d >&2; } &>>|out; { echo e; echo f >&2; } >>&out; cat out',
         'a\nb\nc\nd\ne\nf\n'),
        ('set -C; { echo a;echo b >&2; } >&!f; { echo c;echo d >&2; } >>&|f; cat f; echo next &>|f; echo again &>>!f; cat f',
         'a\nb\nc\nd\nnext\nagain\n'),
        ('{ setopt noclobber; setopt append_create; echo one >>f;unsetopt append_create;echo two >>f;echo three >>none;echo "$?";cat f; } 2>/dev/null',
         '1\none\ntwo\n'),
        ('{ : >f; setopt noclobber clobber_empty;echo allowed >f; echo blocked >f; echo "$?";cat f; : >empty; unsetopt clobber_empty;echo blocked >empty;echo "$?";test ! -s empty && echo empty; } 2>/dev/null',
         '1\nallowed\n1\nempty\n'),
        ('set -- j k l; a=(a b c); b=(x y); shift a b; echo "$?:$*:${a[*]}:${b[*]}"; shift -p a; echo "$?:${a[*]}"; shift -p 2;echo "$?:$*";shift argv;echo "$?:$*"',
         '0:j k l:b c:y\n0:b\n0:j\n0:\n'),
        ('a=(a b c); b=(x); shift 2 a b 2>/dev/null;echo "$?:${a[*]}:${b[*]}"; shift -p 2 a b 2>/dev/null; echo "$?:${a[*]}:${b[*]}"',
         '1:c:x\n2:c:x\n'),
        ('a=(); a[4]=yes; shift 2 a; echo "${#a[@]}:${a[2]}"; shift -p a; echo "${#a[@]}"', '2:yes\n1\n'),
        ('for x in x;do for y in y; do break 1+1;echo no;done;echo bad;done;echo yes', 'yes\n'),
        ('x=a/b; y=\'a\\/b\'; for p in "$x" "$y"; do print -r -- "$p" "${p//"a\\/b"/q}" "${p//\'a\\/b\'/q}" "${p//"$y"/q}" "${p//$y/q}"; done',
         'a/b q q a/b a/b\na\\/b a\\/b a\\/b q q\n'),
        ('i=5;echo $((++(i))) "$i";echo $(((i)++)) "$i"; echo $(((i)=3)) "$i";echo $(((i=7)++)) "$i"',
         '6 6\n6 7\n3 3\n7 8\n'),
        ('a[$((1 + 1))]=yes; print -r -- "${a[2]}"', 'yes\n'),
        ('unsetopt BAD_PATTERN; echo no[such; setopt KSH_GLOB; echo bad[such; setopt BAD_PATTERN; [[ -o badpattern ]]; echo $?',
         'no[such\nbad[such\n0\n'),
        ('unsetopt badpattern; a[5 + 3]= 2>/dev/null; echo status=$?', 'status=127\n'),
        ('x=abc; printf \'<%s>\\n\' ${x//b/\'q\'} "${x//b/\'q\'}" ${x//b/"q"} "${x//b/"q"}"',
         "<aqc>\n<a'q'c>\n<aqc>\n<aqc>\n"),
        ('x=a/b; print -r -- "${x/\'/\'/q}" "${x//a\'/\'b/q}" "${x//\'a\'\\/b/q}" "${x//"a"\\/b/q}" "${x//"a\\/b"/q}"',
         'a/b a/b q q q\n'),
        ('x="\'a/b\'";print -r -- "${x//\'a/b\'/q}" "${x//\'a\'\\/b/q}"', "b'/q/b' 'q'\n"),
        ('touch -t 202001020305 f; [ -N f ]; echo "$?"; [[ -N f ]]; echo "$?"', '0\n0\n'),
        ('test -a / 2>/dev/null; echo "$?"; test -R HOME 2>/dev/null; echo "$?"; test -o nounset 2>/dev/null; echo "$?"',
         '2\n2\n2\n'),
        ('[ / -nt missing ]; echo "$?"; test missing -ot /; echo "$?"; [[ / -nt missing ]]; echo "$?"; [[ missing -ot / ]]; echo "$?"',
         '1\n1\n1\n1\n'),
        ('test \' 1\' -eq 1; echo "$?"; test \'1 \' -eq 1 2>/dev/null; echo "$?"; [ - -eq 0 ]; echo "$?"',
         '0\n2\n0\n'),
        ('alias cj_a=echo cj_b=\'a b\'; alias -L cj_b; alias cj_a none; echo "$?"',
         "alias cj_b='a b'\ncj_a=echo\n1\n"),
        ('alias cj_a=echo; alias -p cj_a 2>/dev/null; echo "$?"; unalias 2>/dev/null; echo "$?"', '1\n1\n'),
        ("alias cj_a='x=y' cj_b='a~b' cj_c='hi!'; alias cj_a cj_b cj_c", "cj_a='x=y'\ncj_b='a~b'\ncj_c=hi!\n"),
        ('a=(2 3); IFS=+; echo "$((a)):$a:${a:-none}"', '5:2+3:2+3\n'),
        ('f() { local -a a; a=(2 3); IFS=+; echo "$((a)):$a:${a:-none}"; }; f', '5:2+3:2+3\n'),
        ('a=(alpha beta); IFS=,; echo "${a#al}:${a:-foo}:${a%%ta}"', 'pha,beta:alpha,beta:alpha,be\n'),
        ('typeset -A a=(x 1 y 2); IFS=+; echo $((a)); f() { local -A b=(a 4 b 5); echo $((b)); }; f', '3\n9\n'),
        ('g() { echo "g:$0"; }; f() { echo "f:$0"; g; echo "end:$0"; }; f', 'f:f\ng:g\nend:f\n'),
        ('echo \'echo "file:$0"\' >nested/data; PATH=./nested:$PATH; . data; source data',
         'file:data\nfile:data\n'),
        ('echo \'echo "from:$0"\' >child; f() { source child arg; . ./child; echo "$0"; }; f',
         'from:child\nfrom:./child\nf\n'),
        ('g() { echo "g:$0"; }; f() { unsetopt FUNCTION_ARG_ZERO; echo "f:$0"; g; . ./child; }; echo \'echo "$0"\' >child; f; setopt functionargzero; g',
         'f:f\ng:f\nf\ng:g\n'),
        ('set -B; [[ ! -o beep ]] && echo beep; set +B; [[ -o beep ]] && echo beep', 'beep\nbeep\n'),
        ('set -E; [[ -o pushd_silent ]] && echo silent; set +E; [[ ! -o pushdsilent ]] && echo loud',
         'silent\nloud\n'),
        ('set +569X; [[ ! -o notify && ! -o bgnice && ! -o autolist && ! -o listtypes ]] && echo off; set -569X; [[ -o autolist && -o notify ]] && echo on',
         'off\non\n'),
        ("set -o no_clobber; set +o | grep -E '^set [-+]o (noclobber|norcs|shwordsplit)$'",
         'set -o noclobber\nset -o norcs\nset +o shwordsplit\n'),
        ('set +f; [[ -o RCS ]] && echo yes; set -f; [[ -o NORCS ]] && echo no', 'yes\nno\n'),
        ('set -- old one; set -; echo "$#:$*"; set + - -v x y; echo "$#:$*"', '0:\n4:- -v x y\n'),
        ('set -f; echo n*; set -F; echo n*; set +F; echo n*; set +f; [[ -o rcs ]] && echo rcs',
         'nested\nn*\nnested\nrcs\n'),
        ('set -o extended_glob; [[ -o extendedglob ]] && echo ext; set -o NO_GLOB; echo n*; set -o glob; echo n*',
         'ext\nn*\nnested\n'),
        ('setopt GLOB_DOTS NULL_GLOB; echo absent*; set -o pipe_fail; false | true; echo "$?"', '\n1\n'),
        ('set -T; mydir="$PWD/nested"; cd mydir; echo "${PWD:t}"', 'nested\n'),
        ('set -I; echo a{b,c}; set +I; echo a{b,c}', 'a{b,c}\nab ac\n'),
        ("setopt noclobber nounset nullglob; setopt | grep -E '^(noclobber|nounset|nullglob|norcs)$'",
         'noclobber\nnullglob\nnorcs\nnounset\n'),
        ('set -y; s=\'one two\'; set -- $s; echo "$#"; set +y; set -- $s; echo "$#"', '2\n1\n'),
        ("trap 'echo ERR:$?:$LINENO' ERR\nf() {\nfalse\necho in\nfalse\n}\nf\necho after",
         'ERR:1:1\nin\nERR:1:3\nafter\n'),
        ('trap \'echo ERR:$?:$LINENO\' ERR\n(false; echo sub)\nx=$(false; echo yes)\necho "x=[$x]"\nfalse & wait\necho ok',
         'ERR:1:2\nsub\nx=[ERR:1:3\nyes]\nok\n'),
        ("trap 'echo DBG:$LINENO' DEBUG\nf() {\necho in\necho out\n}\nf\necho ok",
         'DBG:2\nDBG:6\nDBG:1\nin\nDBG:2\nout\nDBG:7\nok\n'),
        ('trap \'echo DBG:$LINENO\' DEBUG\nif true; then echo ok; fi\nfor i in a b; do echo "$i"; done\n{ echo group; }\necho hi | cat\nfalse || true\necho done',
         'DBG:2\nDBG:2\nDBG:2\nok\nDBG:3\nDBG:3\na\nDBG:3\nb\nDBG:4\nDBG:4\ngroup\nDBG:5\nhi\nDBG:6\nDBG:7\ndone\n'),
        ('trap \'echo DBG:$LINENO\' DEBUG\n(echo sub)\nx=$(echo yes)\necho "x=[$x]"\necho done',
         'DBG:2\nDBG:2\nsub\nDBG:3\nDBG:4\nx=[DBG:3\nyes]\nDBG:5\ndone\n'),
        ('f() { echo first:$LINENO; echo second:$LINENO;\necho third:$LINENO; }\nf',
         'first:0\nsecond:0\nthird:1\n'),
        ('f()\n{\n\n echo first:$LINENO\n echo second:$LINENO\n}\nf', 'first:3\nsecond:4\n'),
        ("trap 'echo err:$LINENO:$?' ERR\nf() { false; }\nf; f; false\nf || echo caught\n:",
         'err:0:1\nerr:0:1\nerr:3:1\ncaught\n'),
        ("trap 'echo err:$?:$LINENO' ZERR\nf(){ return 3; }\nf\necho done", 'err:3:0\ndone\n'),
        ("trap 'echo ERR:$?:$LINENO' ERR\nf() { false; true; return 3; }\ng() { f; }\ng\necho end",
         'ERR:1:0\nERR:3:0\nend\n'),
        ("trap 'echo dbg:$LINENO' DEBUG\nfalse && true || false\nif false; then echo no; else echo yes; fi\nwhile false; do echo nope; done\ncase x in x) echo case;; esac\necho hi | cat | cat",
         'dbg:2\ndbg:3\ndbg:3\ndbg:3\nyes\ndbg:4\ndbg:4\ndbg:5\ndbg:5\ncase\ndbg:6\nhi\n'),
        ('echo $((0b101 + 0B11)); printf "%d,%u" 0b110 0B111', '8\n6,7'),
        ("printf '%d|%u|%x' 18446744073709551615 18446744073709551615 0xffffffffffffffff 2>/dev/null; echo :$?",
         '1844674407370955161|18446744073709551615|ffffffffffffffff:0\n'),
        ("printf '%d|%u|%u' -18446744073709551615 -18446744073709551615 18446744073709551616 2>/dev/null; echo :$?",
         '-1844674407370955161|16602069666338596455|1844674407370955161:0\n'),
        ('{ echo $((9223372036854775808)) $((0xffffffffffffffff)); } 2>/dev/null',
         '922337203685477580 1152921504606846975\n'),
        ('typeset -aU paths; paths=(one two one); typeset -p paths; paths+=(two three); typeset -p paths',
         'typeset -aU paths=( one two )\ntypeset -aU paths=( one two three )\n'),
        ('f() { typeset -aU names; names=(a a b); typeset -p names; }; f', 'typeset -aU names=( a b )\n'),
        ('IFS=+; a=(4 5 6); echo $((a)); IFS=; echo $((a))', '15\n456\n'),
        ('set -u; ((x++)) 2>/dev/null; echo $?:${x-N}; ((--y)) 2>/dev/null; echo $?:${y-N}', '2:1\n2:-1\n'),
        ('set -u; ((r=++o)) 2>/dev/null; echo $?:${r-N}:${o-N}; ((v+=4)) 2>/dev/null; echo $?:${v-N}',
         '2:N:1\n2:N\n'),
        ('s=1234; echo $((s[0])) $((s[1])) $((s[2])) $((s[-1])); ((s[2]++)); echo $s', '0 1 2 4\n1334\n'),
        ('setopt KSH_ARRAYS; s=1234; echo $((s[0])) $((s[1])); a=(42 3); echo $((a))', '1 2\n42\n'),
        ('a=(1 + 3); echo $((a)); a=(42); echo $((a)); typeset -A map; map[x]=3; echo $((map))', '4\n42\n3\n'),
        ('(( 1 ? a=1 : 42 )) 2>/dev/null; echo status:$?:${a-xxx}; echo $((1 ? (b=3) : 9))',
         'status:2:xxx\n3\n'),
        ('set -u; ((x=missing+2)) 2>/dev/null; echo status:$?:${x-xxx}', 'status:2:xxx\n'),
        ('typeset -p ZSH_SUBSHELL; echo "$?:$ZSH_SUBSHELL"', '0:0\n'),
        ('f(){ echo $ZSH_SUBSHELL; }; echo $(f); (echo $(echo $ZSH_SUBSHELL)); f | cat; : | f', '1\n2\n1\n0\n'),
        ('typeset -p LINES COLUMNS; LINES=3*3; COLUMNS+=7; typeset -p LINES COLUMNS',
         'typeset -i10 LINES=0\ntypeset -i10 COLUMNS=0\ntypeset -i10 LINES=9\ntypeset -i10 COLUMNS=7\n'),
        ('unset LINES COLUMNS; echo "$?:${LINES-unset}:${COLUMNS-unset}"; LINES=1+2; COLUMNS=12-5; typeset -p LINES COLUMNS',
         '0:unset:unset\ntypeset -i10 LINES=3\ntypeset -i10 COLUMNS=7\n'),
        ('f(){ local LINES=6+3; typeset -p LINES; echo $LINES; }; f; echo $LINES',
         'typeset -i10 LINES=9\n9\n0\n'),
        ('echo $ZSH_SUBSHELL; (echo $ZSH_SUBSHELL; (echo $ZSH_SUBSHELL)); echo $(echo $ZSH_SUBSHELL); echo $ZSH_SUBSHELL | cat; : | echo $ZSH_SUBSHELL',
         '0\n1\n2\n1\n1\n0\n'),
        ("printf '4+5\\n' | read LINES; echo $LINES; printf -v COLUMNS 3+4; echo $COLUMNS", '9\n7\n'),
        ("echo -e '\\0-'; echo -e '\\0x41!'; echo -e '\\0+101X'; printf '%b' '\\0 7x'",
         '\x00\nA!\n\x081X\n\x07x'),
        ("echo -e '\\0-101X' | od -An -tx1 | tr -d ' \\n'; print '\\0-1'; printf '\\0-1'",
         'f831580a\x00-1\n\x00-1'),
        ('echo $((0**-1)) $((2**-2 * 16))', 'Inf 4.\n'),
        ('(( 1/0 )) 2>/dev/null; echo D:$?; (( 1+ )) 2>/dev/null; echo A:$?; (( 1=1 )) 2>/dev/null; echo B:$?',
         'D:2\nA:2\nB:2\n'),
        ('(( x=\'A\' )) 2>/dev/null; echo "$?:$x"', '2:\n'),
        ('x=$\'a\\0b\'; printf \'%s|%b|%q|%c\' "$x" "$x" "$x" "$x"', "a\x00b|a\x00b|a$'\\0'b|a"),
        ("printf $'x\\0z: %s \\0 %s\\n' a b c d", 'x\x00z: a \x00 b\nx\x00z: c \x00 d\n'),
        ("printf '%s:' $'\\0$'; print -r -- $'\\0.$'", '\x00$:\x00.$\n'),
        ('s=$(printf \'a\\0b\'); echo "${#s}:$s"; printf \'%s\' "$s"; /usr/bin/printf \':%s\' "$s"',
         '3:a\x00b\na\x00b:a'),
        ('printf \'a\\0b\\n\' | { read x; printf \'%s:%s\' "${#x}" "$x"; }', '3:a\x00b'),
        ('printf -v v \'a\\0b\'; printf \'[%s|%.2s|%4b]\' "$v" "$v" "$v"', '[a\x00b|a\x00| a\x00b]'),
        ('printf \'x\\0y\\n\' >data; IFS= read -r v <data; printf \'%s\' "$v"', 'x\x00y'),
        ('printf \'x\\0y\\n\' | { read a b; printf \'<%s|%s>\' "$a" "$b"; }', '<x|y>'),
        ('set -- $(printf \'a\\0b\\0\'); printf \'%s:\' "$#"; printf \'[%s]\' "$@"', '3:[a][b][]'),
        ('IFS=:; set -- $(printf \'a:b:\'); printf \'%s:\' "$#"; printf \'[%s]\' "$@"', '3:[a][b][]'),
        ('unset IFS; set -- $(printf \'a\\0b\'); printf \'%s:\' "$#"; printf \'[%s]\' "$@"', '2:[a][b]'),
        ('x=$(printf \'\\0x\\0\\n\\n\'); printf \'<%s|%s|%s>\' "$x" "${x#?}" "${x%?}"',
         '<\x00x\x00|x\x00|\x00x>'),
        ('x=$\'\\0\'; test -n "$x"; echo "$?:${#x}:${#IFS}"', '0:1:4\n'),
        ('printf \'a:b:\\n\' | { IFS=: read a b; printf \'<%s|%s>\' "$a" "$b"; }', '<a|b:>'),
        ('printf \'xx\\n\' | { IFS=x read a b; printf \'<%s|%s>\' "$a" "$b"; }', '<|x>'),
        ('printf \'yes\\n\' >data; read -t v <data; echo "$?:$v"; read -t </dev/null 2>/dev/null; echo "$?"',
         '0:yes\n1\n'),
        ('printf \'%s\\n\' \'a\\b\\c\' | { IFS=\'\\\' read a b; printf \'<%s|%s>\' "$a" "$b"; }', '<a|bc>'),
        ('cd /; pushd /tmp; popd xyz; echo $OLDPWD; cd /; cd +0; echo $OLDPWD; dirs', '/tmp\n/\n/\n'),
        ('cd /; dirs /bad-missing-dir-cjsh /tmp; pushd +1 2>/dev/null; echo st:$?; dirs; popd 2>/dev/null; echo st:$?; dirs',
         'st:1\n/ /bad-missing-dir-cjsh /tmp\nst:1\n/ /tmp\n'),
        ('cd /; dirs /dev /tmp; dirs -z 2>/dev/null; echo st:$?; dirs -c -v; popd a b 2>/dev/null; echo st:$?; dirs',
         'st:1\n0\t/\n1\t/dev\n2\t/tmp\nst:1\n/ /dev /tmp\n'),
        ('cd /; dirs /tmp /dev; cd +0; dirs; cd -0; dirs; cd +0; echo st:$?; dirs',
         '/ /dev\n/dev\nst:0\n/dev\n'),
        ('cd /; pushd /tmp; pushd /dev; dirs -v; pushd +1; dirs; popd +1; dirs; popd; dirs',
         '0\t/dev\n1\t/tmp\n2\t/\n/tmp / /dev\n/tmp /dev\n/dev\n'),
        ('cd /; dirs /tmp /dev; dirs; dirs +1; dirs; dirs -1 -p; dirs; dirs -c; dirs',
         '/ /tmp /dev\n/ +1\n/ -1 -p\n/\n'),
        ('cd /; dirs /tmp /dev; dirs -v other; dirs -p other; dirs -l a b; dirs; dirs -- -foo; dirs',
         '0\t/\n1\t/tmp\n2\t/dev\n/\n/tmp\n/dev\n/ a b\n/ -foo\n'),
        ('cd /; HOME=/dev; pushd; dirs; pushd /tmp; pushd --; dirs; popd --; dirs; popd; dirs',
         '~ /\n~ /tmp /\n/tmp /\n/\n'),
        ('cd /; pushd /tmp; popd zzz; dirs; popd --; dirs; popd -z; echo st:$?; dirs', '/tmp /\n/\nst:0\n/\n'),
        ('cd /; pushd -z 2>/dev/null; echo rc:$?; pushd -n /tmp 2>/dev/null; echo n:$?; dirs; pushd -- /tmp; dirs',
         'rc:1\nn:1\n/\n/tmp /\n'),
        ('cd /; pushd -q /tmp; pushd tmp dev; dirs; popd -q +1; dirs; pushd -; dirs',
         '/dev /tmp /\n/dev /\n/dev /dev /\n'),
        ('cd /; dirs /dev /tmp; cd +2; dirs; cd -0; dirs; cd +1 2>/dev/null; echo st:$?; dirs',
         '/tmp /dev\n/dev\nst:1\n/dev\n'),
        ('cd /; cd /tmp; cd tmp dev; pwd; cd -; pwd; cd missing dev 2>/dev/null; echo st:$?; pwd',
         '/dev\n/tmp\nst:1\n/tmp\n'),
        ('setopt noglob; echo a=(x y); unsetopt noglob nomatch; echo a=(x); setopt nullglob; echo a=(x) ok',
         'a=(x y)\na=(x)\nok\n'),
        ('PATH=$PWD/nested; command echo hi 2>/dev/null; echo rc:$?; command -v echo; command -p echo OK',
         'rc:127\necho\nOK\n'),
        ('PATH=$PWD/nested; command eval \'a=foo\' 2>/dev/null; echo "<$a>:$?"; command export b=bar 2>/dev/null; echo "<$b>:$?"',
         '<>:127\n<>:127\n'),
        ('PATH=$PWD/nested; command builtin echo no 2>/dev/null; echo $?; command command -v echo 2>/dev/null; echo $?',
         '127\n127\n'),
        ('PATH=$PWD/nested; c=command; $c readonly x=hi 2>/dev/null; echo "$?:${x-unset}"; builtin export y=yes; echo "$y"',
         '127:unset\nyes\n'),
        ("n=7; f() { return 'n*3'; }; f; echo $?; f() { return 0x10; }; f; echo $?; f() { return invalid; }; f; echo $?",
         '21\n16\n0\n'),
        ('f() { return 8 9 2>/dev/null; echo "continued:$?"; }; f; echo "$?"', 'continued:1\n0\n'),
        ('umask 022; umask 002 077 2>/dev/null; echo $?; umask; umask -p 2>/dev/null; echo $?; umask invalid 2>/dev/null; echo $?',
         '1\n022\n1\n1\n'),
        ('umask 022; umask 10077 2>/dev/null; echo $?; umask; umask 0888 2>/dev/null; echo $?; umask',
         '0\n077\n1\n077\n'),
        ('umask 022; umask -S 007; umask; umask -S; umask 123; umask', '007\nu=rwx,g=rwx,o=\n0123\n'),
        ('trap \'echo bye\' EXIT; (trap); echo ONE; echo "$(trap)"; echo TWO; trap | cat', 'ONE\n\nTWO\nbye\n'),
        ("trap 'echo start; echo second' USR1; trap '# nothing' INT; trap true HUP; trap",
         "trap -- true HUP\ntrap -- '' INT\ntrap -- $'echo start\\necho second' USR1\n"),
        ("trap 'echo hello' HUP; trap foo; trap -p; trap -l; trap; trap -p INT; trap; trap -; trap",
         "trap -- 'echo hello' HUP\ntrap -- 'echo hello' HUP\ntrap -- -p INT\n"),
        ("trap 'echo hello' HUP; trap - hup 2>/dev/null; echo $?; trap; trap - SIGHUP; echo $?; trap",
         "1\ntrap -- 'echo hello' HUP\n0\n"),
        ("trap 'echo <' EXIT 2>/dev/null; echo $?; trap - EXIT", '1\n'),
        ("trap 'echo alert' ZERR; trap; trap - ERR; trap", "trap -- 'echo alert' ZERR\n"),
        ("trap 'echo go' INT; trap 'echo end' EXIT; (trap); trap | cat; trap INT EXIT; trap",
         "trap -- 'echo go' INT\n"),
        ('test "$HOST" = "$(hostname)" && echo host; test "$GID" = "$(id -g)" && echo gid; test "$EGID" = "$(id -g)" && echo egid; echo "${HOSTTYPE-unset}:${HOSTNAME-unset}"',
         'host\ngid\negid\nunset:unset\n'),
        ('echo "${DIRSTACK+set}:${SRANDOM+set}:${EPOCHSECONDS+set}:${EPOCHREALTIME+set}:${HISTCMD+set}"',
         '::::set\n'),
        ('PIPESTATUS=mine; true | false | true; echo "$?:$PIPESTATUS:$pipestatus:${pipestatus[2]}:${#pipestatus}"',
         '0:mine:0 1 0:1:3\n'),
        ('wait %% 2>/dev/null; echo "$?"; wait %foo 2>/dev/null; echo "$?"; wait -n 2>/dev/null; echo "$?"',
         '127\n127\n127\n'),
        ('/bin/sh -c \'exit 4\' & p=$!; wait; wait "$p" 2>/dev/null; echo "$?"; wait %% 2>/dev/null; echo "$?"',
         '4\n127\n'),
        ('wait -n 2>/dev/null; echo "$?"; wait -p p 2>/dev/null; echo "$?"; wait -f 2>/dev/null; echo "$?"',
         '127\n127\n127\n'),
        ('kill -l 1 3 129 130 143 257 271; kill -l HUP INT TERM; kill -l 128 256; echo $?',
         'HUP\nQUIT\nHUP\nINT\nTERM\nHUP\nTERM\n1\n2\n15\n128\n256\n0\n'),
        ('kill -l 0; kill -L 1 2>/dev/null; echo $?; kill -l INT; echo $?', '0\n1\n2\n0\n'),
        ('set -- -abcTake -d val -- tail; while getopts ":abc:d:" o; do echo "$o:$OPTIND:${OPTARG-unset}"; done; echo "$o:$OPTIND:${OPTARG-unset}"',
         'a:1:\nb:1:\nc:2:Take\nd:4:val\nd:5:val\n'),
        ('set -- -x -a -b; while getopts ":ab:" o; do echo "$o:$OPTIND:${OPTARG-unset}"; done; echo "$o:$OPTIND:${OPTARG-unset}"',
         '?:1:x\na:2:\n::3:b\n::4:b\n'),
        ('set -- -x -a -b; while getopts "ab:" o 2>/dev/null; do echo "$o:$OPTIND:${OPTARG-unset}"; done; echo "$o:$OPTIND:${OPTARG-unset}"',
         '?:1:\na:2:\n?:3:\n?:4:\n'),
        ('set -- -ab; getopts ab o; echo "$o:$OPTIND"; set -- -cd -e; while getopts cde o; do echo "$o:$OPTIND"; done; echo "$o:$OPTIND"',
         'a:1\nd:1\ne:2\ne:3\n'),
        ('OPTIND=9; getopts f o -f -f; echo "$?:${o-none}:$OPTIND:${OPTARG-unset}"; set -- -a; echo "O=$OPTIND"; getopts a o; echo "$?:${o-none}:$OPTIND"',
         '1:none:9:\nO=9\n1:none:9\n'),
        ('set -- -ab; getopts ab o; echo "$o:$OPTIND"; f() { echo in:$OPTIND; getopts cd p; echo "$?:$p:$OPTIND"; }; f -cd; getopts ab o; echo "$?:$o:$OPTIND"',
         'a:1\nin:1\n0:c:1\n0:b:1\n'),
        ('set -- -ab +c +dfoo -- -a; while getopts ":abcd:" o; do echo "$o:$OPTIND:${OPTARG-unset}"; done; echo "$o:$OPTIND:${OPTARG-unset}"',
         'a:1:\nb:1:\n+c:2:\n+d:4:foo\n+d:5:foo\n'),
        ('echo "start:${OPTARG-unset}"; unset OPTARG; set --; getopts a o; echo "$?:${o-unset}:$OPTIND:${OPTARG-unset}"; OPTIND=1; getopts a o --; echo "$?:${o-unset}:$OPTIND:${OPTARG-unset}"',
         'start:\n1:unset:1:unset\n1:unset:2:unset\n'),
        ('set -- -c foo -a; getopts c:a o; echo "$o:$OPTIND:$OPTARG"; f() { echo "in:$OPTIND:${OPTARG-unset}"; getopts x o; echo "$o:$OPTIND:${OPTARG-unset}"; }; f -x; echo "out:$OPTIND:${OPTARG-unset}"',
         'c:3:foo\nin:1:foo\nx:1:\nout:3:\n'),
        ('set -u; getopts ab n -a; echo "$n:$OPTARG:$OPTIND"; getopts ab n -a; echo "$n:$OPTARG:$OPTIND"',
         'a::1\na::2\n'),
        ('typeset -a x=(); typeset -A y=(); typeset -p x y', 'typeset -a x=(  )\ntypeset -A y=( )\n'),
        ('typeset -i n=2; export n; readonly n; typeset -p n; typeset -A h; h[foo]="X Y"; typeset -p h',
         "export -ir n=2\ntypeset -A h=( [foo]='X Y' )\n"),
        ('x=$\'a\\nb\'; y="a\'b"; typeset -p x y; typeset -a v=("$x" "$y"); typeset -p v',
         "typeset x=$'a\\nb'\ntypeset y='a'\\''b'\ntypeset -a v=( $'a\\nb' 'a'\\''b' )\n"),
        ('typeset -a a; typeset -A b; typeset -p a b; typeset n; typeset -p n',
         "typeset -a a=(  )\ntypeset -A b=( )\ntypeset n=''\n"),
        ('echo {1..8..3}; echo {1..8..-3}; echo {8..1..3}; echo {8..1..-3}; echo {2..3..0}; echo {1..4..0}x{a,b}',
         '1 4 7\n7 4 1\n8 5 2\n2 5 8\n2..3..0\n1..4..0xa 1..4..0xb\n'),
        ('echo {1..4..8}; echo {4..1..8}; echo {3..3..-2}; echo {1..8..-4}; echo {8..1..-4}; echo {-3..1..-2}',
         '1\n4\n3\n5 1\n4 8\n1 -1 -3\n'),
        ('echo {a..f}; echo {f..a}; echo {a..f..2}; echo {a..f..-2}; echo {f..a..2}; echo {f..a..-2}; echo {a..f..0}; echo {A..c}',
         'a b c d e f\nf e d c b a\n{a..f..2}\n{a..f..-2}\n{f..a..2}\n{f..a..-2}\n{a..f..0}\nA B C D E F G H I J K L M N O P Q R S T U V W X Y Z [ \\ ] ^ _ ` a b c\n'),
        ('echo {01..03}; echo {01..003}; echo {001..03}; echo {1..003}; echo {01..3}; echo {09..12}; echo {007..010}; echo {010..007}; echo {+01..3}',
         '01 02 03\n01 02 03\n001 002 003\n001 002 003\n01 02 03\n09 10 11 12\n007 008 009 010\n010 009 008 007\n{+01..3}\n'),
        ('echo {-02..2}; echo {-1..03}; echo {01..-02}; echo {-02..-01}; echo {1..7..02}; echo {0..04..2}',
         '-02 -01 000 001 002\n-1 00 01 02 03\n01 00 -1 -2\n-02 -01\n01 03 05 07\n0 2 4\n'),
        ('HOME=/fake; echo {a,}~/foo; echo {~/foo,~}; echo ~/{a,b}; echo x{~,y}',
         'a~/foo /fake/foo\n/fake/foo /fake\n/fake/a /fake/b\nx~ xy\n'),
        ('echo {{a,b}; echo {a,{b,c}}; echo {{a,b}}; echo {{1..3},z}', '{a {b\na b c\n{a} {b}\n1 2 3 z\n'),
        ('echo {01..03..+2} {+2..5} {-03..1} {-1..03} {00..-2} {001..3..02} {1..7..02} {1..04..002} {-1..-4..-02}',
         '{01..03..+2} {+2..5} -03 -02 -01 000 001 -1 00 01 02 03 00 -1 -2 001 003 01 03 05 07 01 03 -03 -01\n'),
        ('b="{a,b}"; c="a,b"; echo $b; echo {$c}; echo {a\\,b,c}; echo {\'a,b\',c}; echo {\'a\',\'b\'}',
         '{a,b}\n{a,b}\na,b c\na,b c\na b\n'),
        ('echo {1..3..-2}x{a,b}; echo {Z..a}; echo {3..1..-1}; echo {1..2..0}x{y,z}',
         '3xa 3xb 1xa 1xb\nZ [ \\ ] ^ _ ` a\n1 2 3\n1..2..0xy 1..2..0xz\n'),
        ("printf '%b|' '\\x41' '\\u0041' '\\e' '\\E' '\\141' '\\0141' '\\Z'; printf '\\x41|\\u0041|\\E|\\Z|\\cX\\n'; echo fin",
         'A|A|\x1b|\\E|\\141|a|\\Z|A|A|\\E|\\Z|fin\n'),
        ("print '\\141\\0141\\x41\\u0041\\e\\E\\Z'", 'a\x0c1AA\x1b\x1bZ\n'),
        ('printf \'%q\\n\' \'a b\' "hi\'yo" \'\' foo \'x=y\' \'=x\' \'#fn\' \'a,b\' \'*\' \'a\nb\'',
         "a\\ b\nhi\\'yo\n''\nfoo\nx=y\n\\=x\n\\#fn\na,b\n\\*\na$'\\n'b\n"),
        ('printf \'[%d]\' \'3oops\' 2>/dev/null; echo "$?"; printf \'[%d]\' 64#a 2>/dev/null; echo "$?"',
         '[0]1\n[0]1\n'),
        ('printf 2>/dev/null; echo "$?"; printf \'[%(%Y)T]\' 0 2>/dev/null; echo "$?"', '1\n[1\n'),
        ('PATH=/bin; type -p sh; type -P sh 2>/dev/null; echo "$?"; type -t if 2>/dev/null; echo "$?"',
         "sh is /bin/sh\n1\n1\n"),
        ('PATH=/bin; type -w if pwd sh no_cjsh_cmd; echo "$?"',
         "if: reserved\npwd: builtin\nsh: command\nno_cjsh_cmd: none\n1\n"),
        ('PATH=/bin; type -a typeset; whence -a pwd; which if pwd sh',
         "typeset is a reserved word\ntypeset is a shell builtin\npwd\n/bin/pwd\n"
         "if: shell reserved word\npwd: shell built-in command\n/bin/sh\n"),
        ('f() { echo one; echo two; }; type -f f; which f; command -V if :',
         "f () {\n\techo one\n\techo two\n}\nf () {\n\techo one\n\techo two\n}\n"
         "if is a reserved word\n: is a shell builtin\n"),
        ("alias hi='echo hello'; command -v hi; type hi; whence -c hi; command -V hi",
         "alias hi='echo hello'\nhi is an alias for echo hello\nhi: aliased to echo hello\n"
         "hi is an alias for echo hello\n"),
        ('PATH=.; type foo_no_cjsh; echo "$?"; type -a print foo_no_cjsh; echo "$?"',
         "foo_no_cjsh not found\n1\nprint is a shell builtin\n0\n"),
        ('type; echo "$?"; command -V; echo "$?"', "1\n1\n"),
        ('coproc { print -r -- ready; }; read -p x; echo "$?:$x"', "0:ready\n"),
        ('read -q x 2>/dev/null; echo "$?:$x"', "1:\n"),
        (r'''printf 'a' | read -u0 -k 3 x; echo "$?:$x"''', "1:a\n"),
        (r'''printf 'abc\n' | read '?Prompt: '; echo "$?:$REPLY"''', "0:abc\n"),
        (r'''printf 'x y\n' | read -A '?Prompt: ' arr; echo "${arr[1]}:${arr[2]}"''', "x:y\n"),
        (r'''x=old; printf '  a  b c\n' | read -e x y; echo "$?:$x:$y"''', "a\nb c\n0:old:\n"),
        (r'''printf 'a:b\n' | IFS=: read -EA arr; echo "$?:${arr[2]}"''', "a\nb\n0:b\n"),
        (r'''printf 'a:b\n' | IFS=: read -eA arr; echo "$?:${#arr[@]}"''', "a\nb\n0:0\n"),
        (r'''printf 'N' | read -e -u0 -q x; echo "$?:$x"''', "n1:\n"),
        (r'''printf 'x y\n' | read -A arr v 2>/dev/null; echo "$?"''', "1\n"),
        ('mkdir nested/sub; : > nested/sub/foo; : > nested/foo; ln -s sub nested/link; '
         'echo nested/**/foo; echo nested/**; echo nested/**/',
         "nested/foo nested/sub/foo\nnested/foo nested/link nested/sub\nnested/ nested/sub/\n"),
        ('mkdir nested/sub; : > nested/sub/foo; echo nested/**/**; echo nested/**/*(.)',
         "nested/sub nested/sub/foo\nnested/sub/foo\n"),
        (r'''printf 'a b\n' | read -A; printf '<%s>' "${reply[@]}"''', "<a><b>"),
        (r'''printf 'a::b:\n' | IFS=: read -A arr; printf '<%s>' "${arr[@]}"''', "<a><><b><>"),
        (r'''printf '1 2\n' | read -n 1 v; echo "$1:$v"''', "1:2\n"),
        (r'''printf 'ab\n' | read -u0 -k2 v; echo "$?:$v"''', "0:ab\n"),
        (r'''printf 'a\nb' | read -k 3 -u 0 v; echo "$?:$v"''', "0:a\nb\n"),
        (r'''printf 'ab\n' | read -ku0 v; echo "$?:$v"''', "0:a\n"),
        (r'''printf 'Yx' | read -qu0 v; echo "$?:$v"; printf 'x' | read -qu0 v; echo "$?:$v"''',
         "0:y\n1:n\n"),
        (r'''read -qu0 v </dev/null; echo "$?:$v"''', "2:n\n"),
        ('read -N 1 </dev/null 2>/dev/null; echo "$?"; read -a a </dev/null 2>/dev/null; echo "$?"',
         "1\n1\n"),
        ('PATH=$PWD/nested; command -v declare local dirs popd pushd enable which',
         "declare\nlocal\ndirs\npopd\npushd\nenable\nwhich\n"),
        (': > nested/.hid; : > nested/ok; setopt globdots; GLOBIGNORE="*"; '
         'echo nested/*; unset GLOBIGNORE; echo nested/*', "nested/.hid nested/ok\n" * 2),
        ('[[ left == (left|right) ]] && print yes; [[ other == (left|right) ]] || print no',
         "yes\nno\n"),
        ('[[ left == @(left) ]] || print no; setopt EXTENDED_GLOB; '
         '[[ left == @(left) ]] || print no; setopt KSH_GLOB; '
         '[[ left == @(left) ]] && print yes; unsetopt KSH_GLOB; '
         '[[ left == @(left) ]] || print no', "no\nno\nyes\nno\n"),
        (': > cjsh-zsh-left; : > cjsh-zsh-right; print -l -- (cjsh-zsh-left|cjsh-zsh-right)',
         "cjsh-zsh-left\ncjsh-zsh-right\n"),
        (': > a; : > b; chmod +x b; print -l -- nested(/) a(.) b(*) [ab](x) missing(N) a(/N)',
         "nested\na\nb\nb\n"),
        (': > "file name"; ln -s "file name" sym; print -l -- "file name"(.) sym(@); '
         'unsetopt NOMATCH; print -r -- missing(.)', "file name\nsym\nmissing(.)\n"),
        ('a=(one two); a[1,2]=(x); echo "$a"; print -r -- "nested(/)" nested\\(\\/\\)', "x\nnested(/) nested(/)\n"),
        ('false | true | false; echo "${pipestatus[1,2]}"', "1 0\n"),
        ('a=(a "b b" c); printf "<%s>" "${(@)a[2,3]}"; echo "${(j:,:)a[2,3]}"', "<b b><c>b b,c\n"),
        ('a=(one/a.txt two/b.txt three/c.txt); printf "<%s>" "${(@)a[2,-1]:t:r}"; '
         'echo "${a[2]:t}|${a[1,2]:t}|${(j:,:)a[1,2]:t}"', "<b><c>b.txt|b.txt|b.txt\n"),
        ('s=abcd; a=(aa bb cc dd); echo "${s[1]:u}|${s[0,2]}|${a[0,2]}|${#a[1,2]}"', "A|ab|aa bb|2\n"),
        ('s=abcdef; s[2,4]=xyz; echo "$s"; s[-2,-1]+=!; echo "$s"; s[1,0]=start; echo "$s"',
         "axyzef\naxyzef!\nstartaxyzef!\n"),
        ('a=(a b c d); a[2,3]=(X Y Z); echo "$a"; a[2,4]=Q; echo "$a"; a[1,2]=(); echo "$a"',
         "a X Y Z d\na Q d\nd\n"),
        ('a=(a b c); a[2]+=(x y); echo "$a"; a[1,2]+=Z; echo "$a"; a[2]=(a b); echo "$a"',
         "a b x y c\na bZ x y c\na a b x y c\n"),
        ('a=(a b c d); i=2; a[$i,-2]=("two words"); echo "$#a:$a"; a[-1]=(); echo "$#a:$a"',
         "3:a two words d\n2:a two words\n"),
        ('a=(a b); a[4,5]=(x y); echo "$#a:$a"; a[1,0]=(first); echo "$a"',
         "5:a b  x y\nfirst a b  x y\n"),
        ('a=(a b c); i=1; a[i++,2]=(x); echo "$a:$i"; a[-4]=X; echo "$a"', "x c:2\nX x c\n"),
        ('a=(a b c); i=1; a[$i,$((i+1))]=(D); echo "$a"; a[2,2]=(N); echo "$a"', "D c\nD N\n"),
        ('setopt KSH_ARRAYS; a=(a b c); a[0,1]=(x y); echo "${a[@]}"', "x y c\n"),
        ("alias say='print hi'; whence -v if say; whence say", "if is a reserved word\nsay is an alias for print hi\nprint hi\n"),
        ('whence -v missing_cjsh_tool; echo "$?"', "missing_cjsh_tool not found\n1\n"),
        ('typeset -A a; a[foo]=bar; echo "${(k)a}:${(v)a}:$a[foo]"', "foo:bar:bar\n"),
        ('setopt pipefail; false | true; echo "$?:${pipestatus[1]}:${pipestatus[2]}"', "1:1:0\n"),
        ('x=1.25; ((x++)); echo "$x"; ((y=.75)); ((y=2)); echo "$y"', "2.25\n2.0000000000\n"),
        ('x=1.25; echo "$((x++)) $((++x)) $((x--)) $((--x))"', "1.25 3.25 3.25 1.25\n"),
        ('a=(one two); a[4]=four; echo "$#a:$a"; unset "a[1]"; echo "$#a:$a"', "4:one two  four\n4: two  four\n"),
        ('a=(one two); echo "$a[0]:$a[-3]"', ":\n"),
        ('a=(foo/a.ext dir/b.txt); echo "${a:t:r}"; printf "<%s>" ${a:t:r}', "b\n<a><b>"),
        ('x=hello; x[1]=H; echo "$x"; x[-1]=O; echo "$x"', "Hello\nHellO\n"),
        ('false | true; echo "$pipestatus[1]:$pipestatus[2]:$pipestatus"', "1:0:1 0\n"),
        (r'echo "\E"; print "\E"', "\\E\n\x1b\n"),
        ('a=(one two three); setopt KSH_ARRAYS; echo "${a[1]}|$a[1]"', "two|one[1]\n"),
        ('a=(one "two words" three); printf "<%s>" "${(@)a}" $a[2,-1]', "<one><two words><three><two words><three>"),
        ('x=abcdef; n=2; echo "${x[$n,-2]}|${x[0]}|${#x[2,4]}"', "bcde||3\n"),
        ('x=abc; echo "${x:s/b/B/:u}"; p=a///b//; echo "${p:h}|${p:t}"', "ABC\na|b\n"),
        ('echo "$((3.5&2)) $((~.5))"', "2 -1\n"),
        ('echo "$((3.5%2)) $((1.0/0)) $((0.0/0))"', "1.5 Inf NaN\n"),
        ('a=(one two three); n=2.5; echo "${a[n]}"', "two\n"),
        ('a=(one "two words"); printf "<%s>" "$a[@]"', "<one><two words>"),
        ('p=/a/b/; echo "${p:t}|${p:h}"', "b|/a\n"),
        ('n="a b"; printf "<%s>" ${=n}', "<a><b>"),
        ('a=(one two three); echo "${(j:,:)a}"; print -l -- ${(@)a}', "one,two,three\none\ntwo\nthree\n"),
        ('x=abc; echo "$x[1]:${x[-1]}"; a=(one two three); echo "$a[1,2]"', "a:c\none two\n"),
        ('x=one; echo "${x:s/o/O/}"', "One\n"),
        ('s="a b"; set -- $s; echo "$#"; set -- x${s}y; echo "$#:$1"', "1\n1:xa by\n"),
        ('a=(one "two words"); printf "<%s>" $a; echo ":${a[1]}:${a[2]}:${a[-1]}"', "<one><two words>:one:two words:two words\n"),
        ('a=(one two); a[2]=new; echo "$a[1] $a[2] $#a ${a[0]-none}"', "one new 2 none\n"),
        ('a=(one two); n=2; echo "$a[$n] ${a[$n]} $a[n-1]"', "two two one\n"),
        ('s="a b"; setopt SH_WORD_SPLIT; set -- $s; echo "$#"; unsetopt shwordsplit; set -- $s; echo "$#"', "2\n1\n"),
        ('a=(one two); setopt KSH_ARRAYS; echo "${a[0]}:${a[1]}"; unsetopt KSH_ARRAYS; echo "$a[1]"', "one:two\none\n"),
        ('p="n*"; setopt GLOB_SUBST; echo $p; unsetopt GLOB_SUBST; echo $p', "nested\nn*\n"),
        ('setopt NULL_GLOB; [[ -o nullglob ]] && echo yes; echo missing*.zz; unsetopt NULL_GLOB NOMATCH; echo missing*.zz', "yes\n\nmissing*.zz\n"),
        ('p=/a/b/File.TAR.gz; echo "${p:t}|${p:h}|${p:r}|${p:e}|${p:u}|${p:l}|${p:t:r}"',
         "File.TAR.gz|/a/b|/a/b/File.TAR|gz|/A/B/FILE.TAR.GZ|/a/b/file.tar.gz|File.TAR\n"),
        (': > a; : > b; chmod +x b; print -l -- [ab](.) *(/) [ab](*)', "a\nb\nnested\nb\n"),
        ('((n=1.25)); ((n+=.75)); echo "$n:$((n * 2.5))"', "2.0000000000:5.\n"),
    ],
}


def main():
    cjsh = str(Path(sys.argv[1]).resolve())
    dialects = {"cjsh": "cjsh", "posix": "posix", "sh": "posix", "bash": "bash",
                "dash": "dash", "ksh93": "ksh93", "zsh": "zsh"}
    failures = total = 0

    def check(name, actual, expected):
        nonlocal failures, total
        total += 1
        if actual != expected:
            failures += 1
            print(f"FAIL {name}: {actual!r}; expected {expected!r}")

    def native(name, script, stdout, status=0, flags=()):
        result = run(cjsh, ["--no-config", *flags], script)
        check(name, result[:2], (status, stdout))

    native("default dialect", "cjshopt dialect status", "cjsh\n")
    comments = 'print alpha # beta\nsetopt interactivecomments\nprint gamma # delta\nexit\n'
    interactive = '[[ -o interactive && -o zle && ! -o interactivecomments ]] && echo interactive'
    native("Zsh interactive options", interactive, "interactive\n", flags=("--dialect=zsh", "-i"))
    expected = (0, "alpha # beta\ngamma\n")
    if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
        check("reference interactive options", run(reference, ["-f", "-i"], interactive)[:2],
              (0, "interactive\n"))
        check("reference interactive comments", run(reference, ["-f", "-i"], comments, "stdin")[:2], expected)
    check("Zsh interactive comments",
          run(cjsh, ["--no-config", "--dialect=zsh", "-i"], comments, "stdin")[:2], expected)
    native("last dialect wins", "cjshopt dialect status", "cjsh\n", flags=("--posix", "--dialect=cjsh"))
    native("runtime switches", "cjshopt dialect posix; cjshopt dialect status; cjshopt dialect cjsh; cjshopt dialect status", "posix\ncjsh\n")
    native("invalid dialect preserves selection", "cjshopt dialect typo 2>/dev/null; cjshopt dialect status", "cjsh\n")
    native("native pipeline representation", 'false | true; printf "<%s>\\n" "${PIPESTATUS[@]}"', "<1 0>\n")
    for script, status, output in (
        ('{ echo body; exit 7; } always { echo cleanup; }', 7, 'body\n'),
        ('{ echo *.not-here; } always { echo "error:$TRY_BLOCK_ERROR"; }; echo wrong', 1, 'error:1\n'),
        ('( ) { echo wrong; }', 1, ''),
    ):
        native("Zsh control flow " + script, script, output, status, flags=("--dialect=zsh",))
        if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
            check("Zsh reference control flow " + script, run(reference, ["-f"], script)[:2],
                  (status, output))
    native("Zsh builtin takes the first operand literally",
           'builtin; echo $?; builtin -- echo no; echo $?; builtin echo yes; builtin -x; echo $?',
           "0\n1\nyes\n1\n", flags=("--dialect=zsh",))
    native("Zsh command cannot overwrite an array in the parent",
           'a=(a b); PATH=$PWD/nested; command typeset a=(x y); echo "$?:${a[*]}"',
           "1:a b\n", flags=("--dialect=zsh",))
    native("Zsh builtin cannot declare an array literal", "builtin typeset a=(x y); echo bad",
           "", 1, flags=("--dialect=zsh",))
    native("Zsh external command handles its own glob failure",
           "/bin/echo no-such-*; echo st:$?; command -p echo no-such-*; echo st:$?",
           "st:1\nst:1\n", flags=("--dialect=zsh",))
    native("Zsh command lookup runs in the parent", "command -v no-such-*; echo bad",
           "", 1, flags=("--dialect=zsh",))
    for invalid in ("ZSH_SUBSHELL=9", "unset ZSH_SUBSHELL", "typeset -a LINES", "COLUMNS=(a b)",
                    "typeset +i COLUMNS", "typeset -F LINES", "read -A LINES </dev/null"):
        native("Zsh special variable " + invalid, invalid + "\necho bad", "", 1, flags=("--dialect=zsh",))
    for invalid in ("read -A LINES <<< 'a b'", "set -A COLUMNS 1 2"):
        native("Zsh keeps the builtin status for " + invalid, invalid + "\necho bad",
               "", flags=("--dialect=zsh",))
    native("Zsh rejects character constants in arithmetic", "echo $(( '1'+2 )); echo bad",
           "", 1, flags=("--dialect=zsh",))
    for assignment in ("a=(4 5 6)", "typeset -A a; a[first]=2; a[second]=4"):
        native("Zsh evaluates all array elements in arithmetic", assignment + "; echo $((a)); echo bad",
               "", 1, flags=("--dialect=zsh",))
    native("ksh93 rejects an unset name inside an arithmetic variable",
           "s=missing+1; echo $((s+3)); echo bad", "", 1, flags=("--dialect=ksh93",))
    native("ksh93 rejects a multi-character constant", "echo $(( 'ab' )); echo bad",
           "", 1, flags=("--dialect=ksh93",))
    native("ksh93 rejects a dollar quote in arithmetic", "echo $(( $'1'+2 )); echo bad",
           "", 1, flags=("--dialect=ksh93",))
    option_script = 'echo "$-"; set -aCeu; echo "$-"'
    for dialect, normal, standard_input, script in (
        ("zsh", "569Xf\n569CXaefu\n", "569Xfs\n569CXaefsu\n", "569Xf\n569CXaefu\n"),
        ("ksh93", "chsB\ncaehsuBC\n", "hsB\naehsuBC\n", "hB\naehuBC\n"),
    ):
        prefix = ["--no-config", "--dialect", dialect]
        for source in ("command", "file", "stdin", "eval", "dot"):
            output = standard_input if source == "stdin" else script if source == "file" else normal
            check(f"{dialect} option flags in {source}",
                  run(cjsh, prefix, option_script, source)[:2], (0, output))
            code = 2 if dialect == "ksh93" else 126 if source == "dot" else 1
            check(f"{dialect} invalid named option in {source}",
                  run(cjsh, prefix, "set -o errtrace; echo bad", source)[:2], (code, ""))
    for dialect, whole_input in (("ksh93", ("eval", "dot")), ("zsh", ("command", "eval"))):
        for source in ("command", "file", "stdin", "eval", "dot"):
            for program, by_line, together in (
                ("alias cj_probe='echo hello'; cj_probe same 2>/dev/null || echo old\n"
                 "cj_probe next 2>/dev/null || echo no", "old\nhello next\n", "old\nno\n"),
                ("alias cj_probe='echo first'\nalias cj_probe='echo second'; "
                 "cj_probe first 2>/dev/null || echo no\ncj_probe second 2>/dev/null || echo no",
                 "first first\nsecond second\n", "no\nno\n"),
                ("alias cj_probe=echo\nf() { cj_probe yes 2>/dev/null || echo no; }\n"
                 "unalias cj_probe\nf", "yes\n", "no\n"),
            ):
                expected = together if source in whole_input else by_line
                check(f"{dialect} alias timing in {source} for {program!r}",
                      run(cjsh, ["--no-config", "--dialect", dialect], program, source)[:2],
                      (0, expected))
    for script, standalone, nested in (
        ('echo "first:${_-unset}"\n: first\nprintf \'previous=%s\\n\' "$_"\n: second; : third\necho "list:$_"\n: left | : right\necho "pipe:$_"',
         'first:unset\nprevious=first\nlist:first\npipe:list:first\n',
         'first:unset\nprevious=\nlist:\npipe:\n'),
        (' : seed\nf() { : inner; echo "in:$_"; }\nf argument\necho "function:$_"\n{ : grouped; }\necho "group:$_"\nif true; then : test; fi\necho "if:$_"',
         'in:seed\nfunction:argument\ngroup:grouped\nif:group:grouped\n',
         'in:\nfunction:\ngroup:\nif:\n'),
        (' : seed\nx=value\necho "assignment:$_"\nexport testvar=word\necho "declaration:$_"\n! false\necho "negated:$_"\ntrue\necho "simple:$_"',
         'assignment:seed\ndeclaration:testvar\nnegated:declaration:testvar\nsimple:true\n',
         'assignment:\ndeclaration:\nnegated:\nsimple:\n'),
        (' : seed\n[ -n "$_" ]\necho "test:$_"\nword=\'one two\'\n: $word >out\necho "last:$_"\n: ""\necho "empty:${_-unset}"',
         'test:]\nlast:two\nempty:\n',
         'test:\nlast:\nempty:unset\n'),
    ):
        for source in ("command", "file", "stdin", "eval", "dot"):
            expected = nested if source in ("eval", "dot") else standalone
            check(f"ksh93 $_ in {source} for {script!r}",
                  run(cjsh, ["--no-config", "--dialect=ksh93"], script, source)[:2], (0, expected))
    native("ksh93 permits an unset underscore under nounset",
           'echo "$_:${_}:${#_}:${_:0}"; echo "${_-unset}"', "::0:\nunset\n",
           flags=("--dialect=ksh93", "-u"))
    check("ksh93 command name removes stdin flag",
          run(cjsh, ["--no-config", "--dialect=ksh93"], 'echo "$-"', arguments=("name",))[:2],
          (0, "chB\n"))
    native("Zsh startup glob options", 'echo "$-"; echo n*', "569FXf\nn*\n",
           flags=("--dialect=zsh", "-fF"))
    native("Zsh startup named option", 'echo "$-"; echo n*', "569FXf\nn*\n",
           flags=("--dialect=zsh", "-o", "NO_GLOB"))
    native("ksh93 startup named option", 'echo "$-"; echo n*', "cfhsB\nn*\n",
           flags=("--dialect=ksh93", "-o", "no_glob"))
    for mode, status in (("zsh", 1), ("ksh93", 2)):
        native(mode + " invalid startup option", "echo bad", "", status,
               flags=("--dialect", mode, "-o", "errtrace"))
        native(mode + " bad option before logical OR", "set -o invalid || echo bad", "", status,
               flags=("--dialect", mode))
    native("ksh93 rejects -T", "set -T; echo bad", "", 2, ("--dialect=ksh93",))
    native("ksh93 lists exec in set -o", 'set -o | grep "^exec " | awk \'{print $2}\'',
           "on\n", flags=("--dialect=ksh93",))
    for source, code in (("command", 0), ("file", 1), ("stdin", 1), ("eval", 1), ("dot", 126)):
        result = run(cjsh, ["--no-config", "--dialect=zsh"],
                     "printf -v 'a[' %s foo; echo bad", source=source)
        check("Zsh invalid printf target in " + source, result[:2], (code, ""))
    for operand in ("-n -1", "-t -0.5", "bad-name", "-A bad-name"):
        native("Zsh read rejects " + operand, "read " + operand + " </dev/null\necho bad",
               "", 1, flags=("--dialect=zsh",))
    for mode, result in (("dash", 2), ("ksh93", 3), ("zsh", 7)):
        for command in ("exit", "return"):
            native(f"{mode} {command} status operand", f"{command} 3+4; echo bad", "", result,
                   flags=("--dialect", mode))
        native(f"{mode} return at script scope", "return 42; echo bad", "", 42, flags=("--dialect", mode))
    for mode in ("dash", "ksh93"):
        native(f"{mode} exit uses the first operand", "exit 7 8; echo bad", "", 7, flags=("--dialect", mode))
    for mode, code in (("dash", 2), ("ksh93", 1), ("zsh", 1)):
        for command in ("break", "continue"):
            native(f"{mode} checks the count for {command}",
                   f"for x in a; do {command} 0; done; echo bad", "", code, ("--dialect", mode))
            native(f"{mode} checks a nonnumeric {command} count",
                   f"for x in a; do {command} invalid; done; echo bad", "", code, ("--dialect", mode))
        if mode != "zsh":
            native(f"{mode} cannot shift past the end", "set -- a; shift 2; echo bad", "",
                   code, ("--dialect", mode))
            native(f"{mode} rejects a negative shift", "shift -1; echo bad", "", 2,
                   ("--dialect", mode))
    native("Zsh rejects break outside a loop", "break; echo bad", "", 1, ("--dialect=zsh",))
    native("Zsh continues after a failed shift", 'set -- a; shift 2; echo "$?:$*"', "1:a\n",
           flags=("--dialect=zsh",))
    native("dash rejects an unsupported named option", "set -o errtrace; echo bad", "", 2,
           ("--dialect=dash",))
    native("dash rejects negative exit statuses", "exit -7", "", 2, flags=("--dialect=dash",))
    native("dash rejects an option terminator for return", "return -- 7", "", 2, flags=("--dialect=dash",))
    native("ksh93 exits with zero for a word", "exit invalid", "", flags=("--dialect=ksh93",))
    native("ksh93 rejects invalid status options", "exit -f", "", 2, flags=("--dialect=ksh93",))
    native("ksh93 preserves an explicit return through the EXIT trap",
           "f() { return 271; }; trap 'echo status:$?' EXIT; f", "status:271\n", 15, flags=("--dialect=ksh93",))
    native("Zsh exit uses arithmetic", "n=9; exit 'n * 3'", "", 27, flags=("--dialect=zsh",))
    native("Zsh exit trap receives the full value", "trap 'echo status:$?' EXIT; exit -7",
           "status:-7\n", 249, flags=("--dialect=zsh",))
    for mode in ("dash", "ksh93", "zsh"):
        native(f"{mode} stops after exec fails", "exec cjsh_no_such_dialect_tool; echo bad",
               "", 127, flags=("--dialect", mode))
    for mode, status in (("dash", 127), ("zsh", 1)):
        native(f"{mode} exec with only --", "exec -- 3>&1; echo bad >&3", "",
               status, flags=("--dialect", mode))
    native("dash treats -- as an executable", "exec -- /bin/echo bad", "", 127, flags=("--dialect=dash",))
    native("ksh93 rejects exec -l", "exec -l /bin/echo bad", "", 2, flags=("--dialect=ksh93",))
    native("Zsh exec accepts a login shell marker", "exec - /bin/echo ok", "ok\n", flags=("--dialect=zsh",))
    for option in ("-p", "-l"):
        native(f"dash rejects trap {option}", f"trap {option}; echo bad", "", 2, flags=("--dialect=dash",))
    native("ksh trap needs a signal", "trap 'echo done' EXIT; trap EXIT; echo bad", "done\n", 1,
           flags=("--dialect=ksh93",))
    native("ksh trap rejects -l", "trap -l; echo bad", "", 2, flags=("--dialect=ksh93",))
    native("Zsh and ksh93 keep separate variable attributes across dialect changes",
           'cjshopt dialect zsh; typeset -aU paths; paths=(one two one); '
           'cjshopt dialect ksh93; empty=(); typeset -p empty; '
           'cjshopt dialect zsh; paths+=(two three); typeset -p paths; '
           'cjshopt dialect ksh93; typeset -p empty',
           'typeset -C empty=()\ntypeset -aU paths=( one two three )\ntypeset -C empty=()\n')
    native("pipeline status follows the active dialect",
           'cjshopt dialect posix; false | true; echo "$PIPESTATUS"; '
           'cjshopt dialect ksh93; echo "${PIPESTATUS-unset}"; PIPESTATUS=mine; '
           'cjshopt dialect zsh; true | false; echo "$PIPESTATUS:$pipestatus"; '
           'cjshopt dialect dash; echo "$PIPESTATUS"; cjshopt dialect bash; true | false; '
           'echo "${PIPESTATUS[*]}"; cjshopt dialect dash; echo "${PIPESTATUS-unset}"; '
           'cjshopt dialect cjsh; false | true; echo "$PIPESTATUS"',
           "1 0\nunset\nmine:0 1\nmine\n0 1\nunset\n1 0\n")
    native("quoted native array elements remain separate", 'a=(a b); printf "<%s>\\n" "${a[@]}"', "<a>\n<b>\n")
    native("native errexit preserved", 'set -e; x=$(false; echo bad); echo bad', "", 1)
    native("native aliases preserved", 'alias cjsh_probe_echo=echo\ncjsh_probe_echo yes', "yes\n")
    native("native regex stores the whole match", '[[ abc =~ b ]]; printf "%s\\n" "${BASH_REMATCH[0]-unset}"', "b\n")
    native("subshell dialect isolated", '(cjshopt dialect posix; cjshopt dialect status); cjshopt dialect status', "posix\ncjsh\n")
    native("substitution dialect isolated", 'x=$(cjshopt dialect posix; cjshopt dialect status); echo "$x"; cjshopt dialect status', "posix\ncjsh\n")
    native("posix restores extglob", 'shopt -s extglob; cjshopt dialect posix; cjshopt dialect cjsh; shopt -q extglob', "")
    native("posix startup restores environment", 'cjshopt dialect cjsh; echo "${POSIXLY_CORRECT-unset}"', "unset\n", flags=("--posix",))
    native("posix runtime restores variable", 'POSIXLY_CORRECT=original; cjshopt dialect posix; echo "$POSIXLY_CORRECT"; cjshopt dialect cjsh; echo "$POSIXLY_CORRECT"', "1\noriginal\n")
    native("child inherits restored POSIXLY_CORRECT",
           "export POSIXLY_CORRECT=original; cjshopt dialect posix; printenv POSIXLY_CORRECT; "
           "cjshopt dialect cjsh; printenv POSIXLY_CORRECT", "1\noriginal\n")
    native("posix rejects shopt listing flag", ':', "", 2, flags=("--posix", "-O"))
    native("explicit shopt persists", 'shopt -s expand_aliases; cjshopt dialect posix; cjshopt dialect cjsh; shopt -q expand_aliases', "")
    native("native autocd default", 'shopt -q autocd', "")
    native("autocd defaults follow dialect", 'shopt -q autocd; echo "$?"; cjshopt dialect posix; shopt -q autocd; echo "$?"; cjshopt dialect cjsh; shopt -q autocd', "0\n127\n")
    native("explicit autocd survives dialect changes", 'shopt -u autocd; cjshopt dialect posix; cjshopt dialect cjsh; shopt -q autocd', "", 1)
    native("pattern defaults follow dialect", 'cjshopt dialect ksh93; x=abbb; echo "${x%%+(b)}"; '
           'cjshopt dialect posix; cjshopt dialect zsh; mkdir nested/sub; : > nested/sub/x; '
           'echo **/x; cjshopt dialect cjsh; shopt -q extglob; echo "$?"; shopt -q globstar',
           "a\nnested/sub/x\n1\n", 1)
    native("explicit pattern options survive dialect changes", 'shopt -s extglob globstar; '
           'cjshopt dialect ksh93; cjshopt dialect zsh; cjshopt dialect cjsh; shopt -q extglob globstar', "")
    native("posix suppresses explicit autocd", 'shopt -s autocd; cjshopt dialect posix; nested; printf "%s\\n" "$?"; cjshopt dialect cjsh; shopt -q autocd', "127\n")
    native("startup enables autocd", 'shopt -p autocd', "shopt -s autocd\n", flags=("-O", "autocd"))
    native("startup disables native autocd", 'shopt -p autocd', "shopt -u autocd\n", 1, flags=("+O", "autocd"))
    native("native interactive autocd", 'nested; printf "%s\\n" "${PWD##*/}"', "nested\n", flags=("-i",))
    native("native autocd can be disabled", 'shopt -u autocd; nested; printf "%s\\n" "$?"', "127\n", flags=("-i",))
    native("moved globstar interface", 'set -o globstar', "", 1)
    native("moved huponexit interface", 'set -o huponexit', "", 1)
    for dialect in dialects:
        flags = ("--dialect", dialect)
        native(dialect + " -e", 'false; echo bad', "", 1, (*flags, "-e"))
        native(dialect + " -C", 'echo one > artifact; echo two > artifact; cat artifact', "one\n", flags=(*flags, "-C"))
        native(dialect + " -v", 'echo yes', "yes\n", flags=(*flags, "-v"))
        native(dialect + " -h", 'echo yes', "yes\n", flags=(*flags, "-h"))
        native(dialect + " +i cancels -i", 'case $- in *i*) exit 1;; esac', "", flags=(*flags, "-i", "+i"))
    native("invocation shopt", 'shopt -q globstar', "", flags=("-O", "globstar"))
    native("command payload is data", 'printf "%s\\n" --bash', "--bash\n")
    for dialect in dialects:
        result = run(cjsh, ["--no-config", "--dialect", dialect],
                     'read -r value\ninput line\nprintf "%s\\n" "$value"\n', "stdin", ("-s",))
        check(dialect + " stdin shares read input", result[:2], (0, "input line\n"))

    native("posix dialect flag", "cjshopt dialect status", "posix\n", flags=("--dialect", "posix"))
    bash = ("--dialect", "bash")
    native("Bash printf -v ends the value at the first NUL",
           r"""printf -v v 'a\0b'; printf '<%s:%s>' "${#v}" "$v" """, "<1:a>", flags=bash)
    native("Bash dialect flag", "cjshopt dialect status", "bash\n", flags=bash)
    native("Bash dialect assignment", "cjshopt dialect status", "bash\n", flags=("--dialect=bash",))
    native("runtime Bash dialect", "cjshopt dialect bash; cjshopt dialect status", "bash\n")
    native("invalid dialect preserves Bash", "cjshopt dialect typo 2>/dev/null; cjshopt dialect status", "bash\n", flags=bash)
    native("native rejects inherit_errexit", "shopt -s inherit_errexit", "", 1)
    for option in ("checkwinsize", "promptvars"):
        native(f"native rejects {option}", f"shopt -s {option}", "", 1)
        native(f"native startup rejects {option}", ":", "", 2, ("-O", option))
        native(f"Bash enables {option}", f"shopt -q {option}", "", flags=bash)
        native(f"Bash disables {option} at startup", f"shopt -q {option}", "", 1, (*bash, "+O", option))
        native(f"preserve {option} across switches",
               f"shopt -u {option}; cjshopt dialect cjsh; cjshopt dialect bash; shopt -q {option}",
               "", 1, bash)
    native("native trap listing", "trap -p DEBUG", "trap -- - DEBUG\n")
    native("Bash unset traps", "trap -p DEBUG RETURN EXIT", "", flags=bash)
    native("Bash scalar and array snapshot", 'false | true; rc=$? pipes=("${PIPESTATUS[@]}"); '
           'echo "$rc:${pipes[*]}"', "0:1 0\n", flags=bash)
    native("Bash exported pipeline snapshot", 'true | false; export rc=$? pipes=("${PIPESTATUS[@]}"); '
           'echo "$rc:${pipes[*]}"', "1:0 1\n", flags=bash)
    native("Bash prompt status after builtin", 'false | true; cd .; echo "${PIPESTATUS[*]}"', "0\n", flags=bash)
    native("Bash prompt status after assignment", 'true | false; a=1; echo "${PIPESTATUS[*]}"', "0\n", flags=bash)
    native("Bash prompt escapes", r"""shopt -u promptvars; p='a\nb'; echo "${p@P}" """, "a\nb\n", flags=bash)
    native("Bash option condition", "[[ -o history ]] && exit 1; set -o pipefail; [[ -o pipefail ]]", "", flags=bash)
    native("Bash random values", 'n=$RANDOM; [[ -n $n && $n -ge 0 && $n -le 32767 ]]', "", flags=bash)
    native("native RANDOM stays unset", 'echo "${RANDOM-unset}"', "unset\n")

    native("Bash wins after POSIX", "cjshopt dialect status", "bash\n", flags=("--posix", *bash))
    native("POSIX wins after Bash", "cjshopt dialect status", "posix\n", flags=(*bash, "--posix"))
    for args, message in (
        (("-Z",), "invalid option: -Z"),
        (("-c",), "option requires an argument: -c"),
        (("--dialect", "nope"), "invalid dialect: nope"),
    ):
        for name, flags in (("cjsh", ("--posix",)), ("sh", ())):
            result = run(cjsh, [*flags, *args], "", "stdin", argv0=name)
            check(f"{name} {args} POSIX diagnostic", result,
                  (2, "", f"cjsh: startup: invalid argument: {message}\n"))
    for flags in ((), ("--posix", "--dialect=cjsh")):
        status, out, err = run(cjsh, [*flags, "-Z"], "", "stdin")
        check(f"{flags} native diagnostic", (status, out, "Usage: cjsh" in err), (1, "", True))

    for name in ("sh", "bash", "dash", "ksh93", "zsh"):
        result = run(cjsh, ["--no-config"], "cjshopt dialect status", argv0=name)
        check("invocation " + name, result[:2], (0, dialects[name] + "\n"))
        result = run(cjsh, ["--no-config", "--dialect=cjsh"], "cjshopt dialect status", argv0=name)
        check("override " + name, result[:2], (0, "cjsh\n"))

    result = run(cjsh, [*bash, "--login"], "cjshopt dialect sh; cjshopt dialect bash; cjshopt dialect status")
    check("only native startup, once", result[:2], (0, "native-startup\nbash\n"))
    native("Bash identity", 'echo "${BASH-unset} ${BASH_VERSION-unset} ${BASH_VERSINFO[0]-unset}"',
           "unset unset 5\n", flags=bash)
    native("Ksh declaration builtins stay gated in Bash",
           'builtin integer x=1; echo "$?:${x-unset}"', "1:unset\n", flags=bash)
    native("native -v associative lookup", "typeset -A assoc=([k]=v); key=k; "
           "test -v 'assoc[$key]'; echo test=$?; [[ -v 'assoc[$key]' ]]; echo bracket=$?",
           "test=0\nbracket=0\n")
    bash_assoc = ("--dialect", "bash")
    native("Bash -v associative lookup", "declare -A assoc=([k]=v); key=k; "
           "test -v 'assoc[$key]'; echo test=$?; [[ -v 'assoc[$key]' ]]; echo bracket=$?",
           "test=0\nbracket=0\n", flags=bash_assoc)

    ksh = ("--dialect", "ksh93")
    empty_nameref_array = 'typeset -n ref; echo hi; ref=(x y); echo ref=$ref'
    reference = os.environ.get("CJSH_KSH93_REFERENCE")
    reference_cases = (
        ("unbound nameref read", 'typeset -n ref; echo before; echo "ref=$ref"; echo after',
         (1, "before\n")),
        ("array assignment clears unbound nameref", empty_nameref_array,
         (0, "hi\nref=x\n")),
        ("associative declaration rejects indexed values",
         'typeset -A m=(one foo); echo after', (1, "")),
        ("associative append rejects indexed values",
         'typeset -A m=([old]=v); m+=(one foo); echo after', (1, "")),
        ("redirect descriptors accept one digit only",
         "echo hi 9>&1; echo hi 99>&1; echo hi 100>&1",
         (0, "hi\nhi 99\nhi 100\n")),
        ("reject nonnumeric descriptor duplication",
         "target=not-a-file-unit; echo one 1>&$target; echo status=$?",
         (0, "status=1\n")),
        ("closed self-duplication fails",
         ": 3>&3; echo after", (1, "")),
        ("closed descriptor move fails",
         ": 3>&3-; echo after", (1, "")),
        ("special builtin redirection failure stops the script",
         ": >/dev/null 2> /; echo after", (1, "")),
        ("append to both streams is unsupported",
         "echo hi &>> /dev/null", (3, "")),
        ("named descriptor closes after each command",
         "echo {myvar}>/dev/stdout; starting_fd=$myvar; "
         "echo x= {myvar}>/dev/stdout; echo $((myvar-starting_fd))",
         (0, "\nx=\n0\n")),
        ("quoted indexed subscript uses arithmetic",
         "a['foo']=bar; echo ${a['foo']}", (0, "bar\n")),
        ("spaced compound assignment",
         "a= (1 '2 3'); echo $a", (0, "1\n")),
        ("out of range assignment stops the script",
         "a[9]=x; a[-11]=E; echo after", (1, "")),
        ("out of range read stops the script",
         "a=(0 1 2 3 4); unset a[1]; unset a[4]; "
         "echo before; echo ${a[-5]}; echo after",
         (1, "before\n")),
        ("negative array slice clamps to the first element",
         'a=(v0 v1); echo "[${a[@]: -3}]"', (0, "[v0 v1]\n")),
        ("negative positional slice includes zero",
         'set -- a b; [[ ${@: -4} == "$0"* ]]; echo status=$?',
         (0, "status=0\n")),
        ("all empty array values use the null default",
         'a=("" ""); echo "${a[@]:-empty}"', (0, "empty\n")),
        ("nameref assignment to indexed target",
         "a=(X Y Z); typeset -n ref='a[0]'; ref[0]=foo; "
         "echo status=$?; echo ${a[@]}",
         (0, "status=0\nfoo Y Z\n")),
        ("nameref rejects whole-array subscript",
         "typeset -n ref='a[@]'; echo after", (1, "")),
        ("nameref rejects command substitution in subscript",
         "typeset -n ref='a[$(echo 2) + 1]'; echo after", (1, "")),
        ("Ksh rejects Bash indirect array defaults",
         '(echo "${!a[@]-default}"); echo status=$?', (0, "status=1\n")),
        ("unquoted positional splitting drops interior empties",
         'IFS=x; set -- one "" two; for i in $@; do echo -$i-; done; '
         'for i in $*; do echo -$i-; done',
         (0, "-one-\n-two-\n-one-\n-two-\n")),
        ("positional splitting keeps adjacent literal text",
         'set -- one two; printf "<%s>\\n" =$@=',
         (0, "<=one>\n<two=>\n")),
        ("unquoted at keeps a trailing empty parameter",
         'set -- one two ""; for i in $@; do printf "<%s>\\n" "$i"; done',
         (0, "<one>\n<two>\n<>\n")),
        ("unquoted star drops all empty positional parameters",
         'set -- "" ""; for i in $*; do echo bad; done; echo after',
         (0, "after\n")),
        ("empty parameter subscript selects index zero",
         "a=(one two); echo ${a[]}; echo status=$?", (0, "one\nstatus=0\n")),
        ("empty assignment subscript is a syntax error",
         "a=(one two); a[]=three; echo after", (3, "")),
    )
    for label, script, expected in reference_cases:
        native("Ksh " + label, script, expected[1], expected[0], ksh)
        if reference:
            result = run(reference, [], script)
            check("Ksh reference " + label, result[:2], expected)
    native("Ksh accepts maximum indexed array subscript", "a[4194303]=x; echo ${a[4194303]}",
           "x\n", flags=ksh)
    native("Ksh validates the source after earlier redirections",
           ": 8>f 8>&8; echo open=$?; : 8>&- 8>&8; echo after", "open=0\n", 1, ksh)
    native("Ksh applies special builtin rules to the expanded name",
           'name=:; "$name" 9>&9; echo after', "", 1, ksh)
    native("Ksh command prefix suppresses fatal special builtin errors",
           "command : 9>&9; echo status=$?", "status=1\n", flags=ksh)
    native("Ksh regex keeps quoted ERE metacharacters active",
           '[[ + =~ "+" ]]; echo plus=$?; [[ z =~ "." ]]; echo dot=$?',
           "plus=1\ndot=0\n", flags=ksh)
    native("Ksh malformed regex returns false", '[[ a =~ "*" ]]; echo status=$?',
           "status=1\n", flags=ksh)
    native("Ksh regex accepts bare operator characters",
           "[[ ';' =~ ; ]]; echo semi=$?; [[ '&' =~ & ]]; echo amp=$?; "
           "[[ '<>' =~ <> ]]; echo angle=$?",
           "semi=0\namp=0\nangle=0\n", flags=ksh)
    ksh_match_script = (
        'x=abc; [[ $x =~ (a)(b) ]]; printf "whole=<%s> zero=<%s> one=<%s> two=<%s> all=<%s> len=%s bash=%s\\n" '
        '"${.sh.match}" "${.sh.match[0]}" "${.sh.match[1]}" "${.sh.match[-1]}" '
        '"${.sh.match[*]}" "${#.sh.match[@]}" "${BASH_REMATCH-unset}"; '
        'printf "separate=<%s>\\n" "${.sh.match[@]}"; '
        '[[ $x =~ z ]]; echo "after=<${.sh.match[0]}>"')
    ksh_match_output = (
        "whole=<ab> zero=<ab> one=<a> two=<b> all=<ab a b> len=3 bash=unset\n"
        "separate=<ab>\nseparate=<a>\nseparate=<b>\n"
        "after=<ab>\n")
    native("Ksh regex captures live in .sh.match", ksh_match_script, ksh_match_output, flags=ksh)
    if reference:
        result = run(reference, [], ksh_match_script)
        check("Ksh reference regex captures", result[:2], (0, ksh_match_output))
    ksh_slash_script = r"""x=/_/
echo ${x////c}
echo ${x//'/'/c}
HOST_PATH=/foo/bar/baz
echo ${HOST_PATH////\\/}
echo ${HOST_PATH//'/'/\\/}
"""
    ksh_slash_output = r"""/c//c_/c//c
c_c
/\///\/f/\/o/\/o/\///\/b/\/a/\/r/\///\/b/\/a/\/z/\/
\/foo\/bar\/baz
"""
    native("Ksh parses slash delimiters in empty patterns", ksh_slash_script,
           ksh_slash_output, flags=ksh)
    if reference:
        result = run(reference, [], ksh_slash_script)
        check("Ksh reference slash delimiters", result[:2], (0, ksh_slash_output))
    native("Ksh global empty pattern matches every boundary",
           'x=-foo-; foo=; bar=; echo "${x//$foo$bar/bar}"; '
           'echo "${x/$foo$bar/bar}"; x=; echo "${x//$foo$bar/bar}"',
           "bar-barfbarobarobar-bar\nbar-foo-\nbar\n", flags=ksh)
    native("Ksh rejects indexed array subscript above maximum", "a[4194304]=x", "", 1, ksh)
    result = run(cjsh, ["--no-config", *ksh], "a=(one); a[-2]=bad; echo after")
    check("Ksh negative array index reports range failure",
          (result[0], "subscript out of range" in result[2]), (1, True))
    native("Bash defaults", "shopt -p autocd extglob expand_aliases huponexit inherit_errexit",
           "shopt -u autocd\nshopt -u extglob\nshopt -u expand_aliases\nshopt -u huponexit\nshopt -u inherit_errexit\n", 1, bash)
    native("Bash cd and dispatch", "cjshopt smart-cd status; cjshopt script-extension-interpreter status",
           "Smart cd is currently disabled.\nScript extension interpreter is currently disabled.\n", flags=bash)
    native("Bash subshell", "(cjshopt dialect status; cjshopt dialect sh; cjshopt dialect status); cjshopt dialect status",
           "bash\nposix\nbash\n", flags=bash)
    native("Bash substitution", 'v=$(cjshopt dialect status; cjshopt dialect cjsh; cjshopt dialect status); echo "$v"; cjshopt dialect status',
           "bash\ncjsh\nbash\n", flags=bash)
    native("pipeline switches", 'false | true; printf "<%s>\\n" "${PIPESTATUS[@]}"\n'
           'cjshopt dialect bash; false | true; printf "<%s>\\n" "${PIPESTATUS[@]}"\n'
           'cjshopt dialect sh; cjshopt dialect cjsh; false | true; printf "<%s>\\n" "${PIPESTATUS[@]}"',
           "<1 0>\n<1>\n<0>\n<1 0>\n")
    native("explicit options survive", "set -o pipefail; shopt -s autocd extglob expand_aliases huponexit; "
           "cjshopt dialect sh; cjshopt dialect bash; shopt -q autocd extglob expand_aliases huponexit && shopt -qo pipefail", "")
    native("explicit Bash options survive", "shopt -s inherit_errexit extglob; shopt -u expand_aliases; "
           "cjshopt dialect cjsh; cjshopt dialect posix; cjshopt dialect bash; "
           "shopt -q inherit_errexit extglob && ! shopt -q expand_aliases", "", flags=bash)
    native("deferred Bash shopt", "shopt -q inherit_errexit", "", flags=("-O", "inherit_errexit", *bash))
    native("final native rejects Bash shopt", ":", "", 2, (*bash, "-O", "inherit_errexit", "--dialect=cjsh"))
    severity = "set -o errexit_severity critical; set -e; cjshopt dialect bash; "
    native("Bash ignores native severity", severity + "false; echo bad", "", 1)
    native("native severity survives", severity + "cjshopt dialect cjsh; false; echo kept", "kept\n")
    native("Bash retains explicit dispatch", "cjshopt script-extension-interpreter status",
           "Script extension interpreter is currently enabled.\n",
           flags=("--posix", "--script-extension-interpreter", *bash))
    native("Bash restores the POSIX environment", 'export POSIXLY_CORRECT=original; cjshopt dialect sh; '
           'printenv POSIXLY_CORRECT; cjshopt dialect bash; printenv POSIXLY_CORRECT', "1\noriginal\n")
    native("Bash accepts set -o posix", "set -o posix; set +o posix; [[ a == a ]] && echo kept", "kept\n",
           flags=bash)
    # Oils builtin-special#30 enables POSIX mode only for a shell named exactly "bash".
    native("Bash prefix assignment before and after POSIX mode",
           'unset foo; foo=first :; echo "before=$foo"; set -o posix; foo=second :; echo "after=$foo"',
           "before=\nafter=second\n", flags=bash)
    # Oils builtin-type-bash#27 expects a keyword. POSIX mode uses the external time utility.
    for dialect, kind in (("bash", "keyword"), ("posix", "file")):
        native(dialect + " identifies time among keywords",
               'touch time && chmod +x time && PATH=$PWD && type -t for time ! fi do {',
               f"keyword\n{kind}\nkeyword\nkeyword\nkeyword\nkeyword\n", flags=("--dialect", dialect))
    for option in ("set -o invalid", "set -z", "shopt -z",
                   "set -o errexit_severity critical", "set --errexit-severity=critical"):
        native("Bash rejects " + option, option, "", 2, bash)
    for op in ("&^", "&^!"):
        native("native accepts " + op, "true " + op, "")
        native("Bash rejects " + op, "true " + op, "", 2, bash)
        native("Bash syntax check rejects " + op, "true " + op, "", 2, (*bash, "-n"))
        native("next command rejects " + op, "cjshopt dialect bash\ntrue " + op, "", 2)
        native("next command accepts " + op, "cjshopt dialect cjsh\ntrue " + op, "", flags=bash)
        native("quoted " + op, "echo '" + op + "'", op + "\n", flags=bash)

    # The recorded results also run on machines without the reference shells.
    for dialect, cases in SCRIPT_CASES.items():
        reference = os.environ.get(f"CJSH_{dialect.upper()}_REFERENCE")
        for script, output in cases:
            for source in ("command", "file", "stdin", "eval", "dot"):
                name = f"{dialect}/{source} {script}"
                expected = (0, output, "")
                if reference:
                    prefix = ["-f"] if dialect == "zsh" else []
                    check("reference " + name, run(reference, prefix, script, source), expected)
                check(name, run(cjsh, ["--no-config", "--dialect", dialect], script, source), expected)

    ksh = ("--dialect", "ksh93")
    sequential_failure = (
        "typeset -A a=([k]=old); trap 'typeset -p a' EXIT; "
        "a=([x]=hello [k]=${notfound:?missing}); echo next")
    native("ksh keeps earlier keyed values after a later expansion error",
           sequential_failure, "typeset -A a=([x]=hello)\n", 1, ksh)
    reference = os.environ.get("CJSH_KSH93_REFERENCE")
    if reference:
        result = run(reference, [], sequential_failure)
        check("ksh reference keyed assignment failure", result[:2],
              (1, "typeset -A a=([x]=hello)\n"))
    native("ksh rejects indexed values appended to an associative array",
           'typeset -A m=([old]=v); m+=(one foo); echo after', "", 1, ksh)
    native("ksh declaration rejects indexed values for an associative array",
           'typeset -A m=(one foo); echo after', "", 1, ksh)
    native("ksh stops after invalid nameref target", "ref='#'; typeset -n ref; echo after", "", 1, ksh)
    native("ksh stops after circular nameref", "typeset -n a=b; typeset -n b=a; echo after", "", 1, ksh)
    native("ksh stops after invalid declaration name", "typeset bad-name; echo after", "", 1, ksh)
    native("ksh stops script after invalid declaration name", "typeset bad-name\necho after", "", 1, ksh)
    native("ksh stops after array type conversion error",
           "typeset -a a=(x); typeset -A a; echo after", "", 1, ksh)
    native("ksh stops after invalid declaration option", "typeset -z a; echo after", "", 2, ksh)
    native("ksh stops after invalid negative presence subscript",
           "a=(one two); [[ -v a[-3] ]]; echo after", "", 1, ksh)
    native("ksh stops after invalid negative array read",
           'a=(one two); echo "${a[-3]}"; echo after', "", 1, ksh)

    dash = ("--dialect", "dash")
    dash_reference = os.environ.get("CJSH_DASH_REFERENCE")
    if shutil.which("locale") and "en_us.utf-8" in subprocess.run(
        ["locale", "-a"], capture_output=True, text=True, check=False
    ).stdout.lower():
        native("dash keeps startup locale after LC_ALL is unset",
               'env LC_ALL=en_US.UTF-8 "$0" --no-config --dialect dash -c '
               '"unset LC_ALL; touch hello hello.py hello_preamble.sh hello-test.sh; echo h*"',
               "hello hello_preamble.sh hello-test.sh hello.py\n", flags=dash)
    native("dash wildcard patterns include dot and dot-dot", "echo hi .*", "hi . ..\n", flags=dash)
    native("POSIX wildcard patterns keep dot and dot-dot hidden", "echo hi .*", "hi .*\n",
           flags=("--posix",))
    native("POSIX does not expose dash chdir", "chdir /tmp; echo status:$?",
           "status:127\n", flags=("--posix",))
    native("dash leaves unset underscore unset", 'echo "${_-unset}"', "unset\n", flags=dash)
    native("dash preserves inherited underscore", 'env _=inherited "$0" --no-config --dialect dash -c \'echo "[$_]"\'',
           "[inherited]\n", flags=dash)
    native("dash does not synthesize HOSTNAME",
           'env -u HOSTNAME "$0" --no-config --dialect dash -c \'echo "${HOSTNAME-unset}"\'',
           "unset\n", flags=dash)
    native("dash cd ignores extra operands",
           'mkdir foo; cd foo bar; echo status:$?; printf "%s\\n" "${PWD##*/}"',
           "status:0\nfoo\n", flags=dash)
    native("dash cd to a nonexistent directory returns status 2",
           "cd no_such_directory; echo status:$?", "status:2\n", flags=dash)
    native("dash cd cancels a nonexistent component before dot-dot",
           "cd no_such_directory/..; echo status:$?", "status:0\n", flags=dash)
    native("dash cd without OLDPWD succeeds", "cd - >/dev/null; echo status:$?",
           "status:0\n", flags=dash)
    native("dash readonly rejects subscript names with status 2", "readonly value[0]=x",
           "", 2, dash)
    native("dash export rejects subscript names with status 2", "export value[0]=x",
           "", 2, dash)
    native("dash readonly listings quote values and ignore operands",
           "readonly dash_readonly=value; readonly -p missing | grep dash_readonly",
           "readonly dash_readonly='value'\n", flags=dash)
    native("dash export print ignores operands",
           "export dash_export=value; export -p missing | grep dash_export",
           "export dash_export='value'\n", flags=dash)
    native("dash pwd keeps the logical path after its directory is removed",
           'mkdir gone; cd gone; rmdir "$PWD"; test "$(pwd)" = "$PWD"; echo status:$?',
           "status:0\n", flags=dash)
    native("dash provides chdir as a cd synonym", "chdir /tmp; pwd", "/tmp\n", flags=dash)
    native("dash parses arithmetic-looking commands as subshells",
           "(( 1 )); echo status:$?", "status:127\n", flags=dash)
    native("dash treats unset arithmetic variables as zero",
           'set -u; x=$(( y + 5 )); echo "x=$x"', "x=5\n", flags=dash)
    native("dash rejects quotes in arithmetic expansion",
           'echo $(( "1 + 2" * 3 ))', "", 2, dash)
    native("dash rejects expression-valued arithmetic variables",
           'x=1+2; echo $(( x * 3 ))', "", 2, dash)
    native("dash rejects array subscripts in arithmetic expansion",
           'echo $(( unset_value[0] ))', "", 2, dash)
    native("dash skips invalid substitutions in unselected branches",
           'if test -f /; then echo ${%}; else echo ok; fi', "ok\n", flags=dash)
    native("dash rejects invalid substitutions when reached", 'echo ${%}', "", 2, dash)
    native("dash test resolves ambiguous parentheses before ==",
           "test '(' == ')'; echo status:$?; test 0 -eq 0 -a '(' == ')'; echo status:$?",
           "status:0\nstatus:0\n", flags=dash)
    native("dash rejects arithmetic expansions with command lists",
           'echo $(( echo 1\necho 2\n(( x ))\n: $(( x ))\necho 3\n) )', "", 2, dash)
    native("dash syntax check rejects arithmetic expansions with command lists",
           'echo $(( echo 1\necho 2\n(( x ))\n: $(( x ))\necho 3\n) )', "", 2,
           flags=(*dash, "-n"))
    for source in ("file", "eval", "dot", "source", "stdin"):
        result = run(cjsh, ["--no-config", *dash], "echo ${%}\necho after", source=source)
        check("dash invalid substitution in " + source, result[:2], (2, ""))
    result = run(cjsh, ["--no-config", *dash], 'echo ${%}', extra=("-n",))
    check("dash noexec skips invalid substitution", result[:2], (0, ""))
    native("POSIX keeps recursive arithmetic variable values",
           'x=1+2; echo $(( x * 3 ))', "9\n", flags=("--posix",))
    native("dash empty aliases keep arithmetic-looking commands as subshells",
           "alias a=\n\na (( var = 0 ))\necho done", "done\n", flags=dash)
    native("dash treats [[ as a command", "[[ 1 == 1 ]]; echo \"$?\"", "127\n", flags=dash)
    native("dash syntax check treats [[ as a command", "[[ 1 == 1 ]]", "", flags=(*dash, "-n"))
    native("dash rejects extglob command syntax", "[[ x == @(x|y) ]]; echo after", "", 2, dash)
    native("dash treats function as a command", "function; echo status:$?", "status:127\n", flags=dash)
    native("dash alias -- reports an error and defines later names",
           "alias -- foo=echo\necho status:$?\nfoo x", "status:1\nx\n", flags=dash)
    native("dash named alias output quotes the full assignment",
           "alias foo='echo hi'; alias foo", "'foo=echo hi'\n", flags=dash)
    native("dash dot ignores positional arguments",
           "printf '%s\\n' 'echo src:$1:$2' > src; set -- one two; . ./src args to src; "
           "echo after:$1:$2:$#",
           "src:one:two\nafter:one:two:2\n", flags=dash)
    for label, script, status, output in (
        ("dot searches only PATH", "echo wrong >cmd; . cmd; echo after", 2, ""),
        ("dot accepts a directory", "mkdir dir; . ./dir; echo status:$?", 0, "status:0\n"),
        ("dot parses lists in order",
         "printf 'echo before\\neval() { :; }\\necho after\\n' >bad.sh; . ./bad.sh; echo outer",
         2, "before\n"),
        ("eval treats -- as command text", "eval --; echo status:$?", 0, "status:127\n"),
        ("eval treats options as command text", "eval -z; echo status:$?", 0, "status:127\n"),
        ("rejects special function names", "echo before; eval() { :; }; echo after", 2, ""),
        ("checks nested functions", "if false; then eval() { :; }; fi; echo after", 2, ""),
        ("runs earlier lines", "echo before\neval() { :; }\necho after", 2, "before\n"),
        ("eval checks complete lists", "eval 'echo before; eval() { :; }'; echo outer", 2, ""),
        ("eval runs earlier lines", "eval 'echo before\neval() { :; }'; echo outer", 2, "before\n"),
        ("local inherits readonly names", "readonly y=3; f() { local y; echo $y; }; f", 0, "3\n"),
        ("local stops on readonly assignments",
         "f() { readonly y; local x=1 y=$((x)); echo y=$y; }; f; echo after", 2, ""),
    ):
        if dash_reference:
            check("reference dash " + label, run(dash_reference, [], script)[:2], (status, output))
        native("dash " + label, script, output, status, dash)
    dash_empty_ifs_fields = (
        'set -- "" "" "" "" ""; IFS=; printf "<%s>\\n" =$@=; printf "<%s>\\n" =$*='
    )
    expected_empty_ifs_fields = "<=>\n<>\n<>\n<>\n<=>\n<=>\n<>\n<>\n<>\n<=>\n"
    if dash_reference:
        check("reference dash preserves empty positional fields with empty IFS",
              run(dash_reference, [], dash_empty_ifs_fields, source="command")[:2],
              (0, expected_empty_ifs_fields))
    native("dash preserves empty positional fields with empty IFS", dash_empty_ifs_fields,
           expected_empty_ifs_fields, flags=dash)
    dash_empty_ifs_test = (
        'set -- "" ""; IFS=; printf "<%s>\\n" "${*:+plus}:${@:+plus}:${*+plus}:${@+plus}"'
    )
    if dash_reference:
        check("reference dash tests joined positional parameters with empty IFS",
              run(dash_reference, [], dash_empty_ifs_test, source="command")[:2],
              (0, "<::plus:plus>\n"))
    native("dash tests joined positional parameters with empty IFS", dash_empty_ifs_test,
           "<::plus:plus>\n", flags=dash)
    native("dash special builtin assignments keep export state",
           "plain=bar :; printf 'shell:%s\\n' \"$plain\"; "
           "env | grep '^plain=' || echo hidden; export kept=old; kept=new :; "
           "env | grep '^kept='; set -a; all_export=bar :; env | grep '^all_export='",
           "shell:bar\nhidden\nkept=new\nall_export=bar\n", flags=dash)
    native("dash exec exports only its prefix assignments",
           "pre1=pre1 readonly x=x; pre2=pre2 exec sh -c "
           "'printf \"pre1=%s x=%s pre2=%s\\n\" \"$pre1\" \"$x\" \"$pre2\"'",
           "pre1= x= pre2=pre2\n", flags=dash)
    native("dash alias list output quotes the full assignment",
           "alias foo='echo hi'; alias", "'foo=echo hi'\n", flags=dash)
    native("dash unalias without operands succeeds", "unalias; echo status:$?", "status:0\n", flags=dash)
    native("dash looks up unsupported builtin names",
           "declare -f missing; echo declare:$?; typeset -p missing; echo typeset:$?; "
           "source missing; echo source:$?",
           "declare:127\ntypeset:127\nsource:127\n", flags=dash)
    native("dash can find an external unsupported builtin",
           "printf '#!/bin/sh\\necho external\\n' > declare; chmod +x declare; "
           "PATH=.:$PATH; declare -f missing",
           "external\n", flags=dash)
    native("dash redirection errors return status 2",
           "true < missing; echo builtin:$?; cat < missing; echo external:$?",
           "builtin:2\nexternal:2\n", flags=dash)
    native("dash limits redirection numbers to one digit",
           "echo hi 9>&1; echo hi 99>&1; echo hi 100>&1; 20> /dev/null; echo status:$?",
           "hi\nhi 99\nhi 100\nstatus:127\n", flags=dash)
    native("dash rejects moved file descriptors", ": 3>&3-; echo bad", "", 2, dash)
    native("dash treats subscript assignment as a command", "value[0]=x; echo status:$?",
           "status:127\n", flags=dash)
    native("dash echo maps invalid hex escapes to NUL", r"echo '\x' '\xg'", "\0 \0g\n", flags=dash)
    native("dash dollar quotes map invalid unicode to NUL",
           "w=$'\\uZ'; x=$'\\u{03bc'; y=$'\\z'; printf '<%s><%s><%s>\\n' \"$w\" \"$x\" \"$y\"",
           "<><><\\z>\n", flags=dash)
    native("dash dollar quote control escapes preserve non-letter values",
           "printf '<%s>\\n' $'\\c0\\c9-'", "<py->\n", flags=dash)
    native("dash removes positional prefix and suffix from edge values",
           'set -- 1a 2a 3a; printf "<%s>\\n" ${@%a} ${*%a}; set -- a1 a2 a3; '
           'printf "<%s>\\n" ${@#a}',
           "<1a>\n<2a>\n<3>\n<1a>\n<2a>\n<3>\n<1>\n<a2>\n<a3>\n", flags=dash)
    native("dash unset reveals outer locals",
           "value=global; inner() { local value=inner; unset value; echo $value; }; "
           "outer() { local value=outer; inner; echo $value; unset value; echo $value; }; outer",
           "\nouter\n\n", flags=dash)
    native("dash unset local masks global until function returns",
           'value=global; f() { local value=local; unset value; echo "x=${value-unset}"; }; '
           'f; echo "x=$value"', "x=unset\nx=global\n", flags=dash)
    native("dash splits unquoted dynamic local declarations",
           'f() { local "$1"; echo "x=$x|a=$a"; local $1; echo "x=$x|a=$a"; }; '
           'f "x=y a=b"', "x=y a=b|a=\nx=y|a=b\n", flags=dash)
    native("dash local without operands prints nothing",
           'f() { local value=one; local; echo status:$?; }; f', "status:0\n", flags=dash)
    native("dash defers invalid local names until function return",
           'f() { local bad-name=x; echo inside:$?; }; f; echo caller', "inside:0\n", 2, dash)
    native("dash completes local assignments before a bad name",
           'f() { local value=one bad-name=x; echo inside:$? value=$value; }; f; echo caller',
           "inside:0 value=one\n", 2, dash)
    native("dash defers invalid local names through eval",
           "f() { eval 'local bad-name=x'; echo inside:$?; }; f; echo caller", "inside:0\n", 2,
           dash)
    native("dash command local exits on an invalid name",
           "f() { command local bad-name=x; echo inside:$?; }; f; echo caller", "", 2,
           dash)
    native("dash command local leaves valid assignments alone",
           'f() { command local value=local; echo status:$? value=${value-unset}; }; f',
           "status:0 value=unset\n", flags=dash)
    native("dash command local returns option errors without exiting",
           "f() { command local -a value; echo status:$?; }; f; echo caller",
           "status:2\ncaller\n", flags=dash)
    native("dash exits before a function continues after an invalid local option",
           "f() { local -a value; echo inside; }; f; echo caller", "", 2, dash)
    for source in ("file", "dot", "source", "stdin"):
        result = run(cjsh, ["--no-config", *dash],
                     'f() { local bad-name=x; echo inside:$?; }; f; echo caller', source=source)
        check("dash invalid local in " + source, result[:2], (2, "inside:0\n"))
    native("dash rejects invalid unset names", "unset %", "", 2, dash)
    native("dash rejects subscript unset names", "unset 'value[0]'", "", 2, dash)
    native("dash readonly unset returns status 2", "readonly value=x; unset value; echo bad", "", 2, dash)
    native("POSIX keeps rejecting [[ syntax", "[[ 1 == 1 ]]", "", 2, ("--posix", "-n"))
    native("POSIX keeps rejecting function syntax", "function f { :; }", "", 2, ("--posix",))
    native("POSIX keeps rejecting declare", "declare -f missing", "", 2, ("--posix",))
    native("POSIX keeps rejecting subscript assignment", "value[0]=x", "", 2, ("--posix",))
    native("POSIX keeps rejecting arithmetic commands", "(( 1 )); echo bad", "", 2,
           ("--posix",))
    native("POSIX nounset still rejects unset arithmetic variables",
           'set -u; x=$(( y + 5 )); echo "x=$x"', "", 2, ("--posix",))
    native("POSIX invalid unset keeps status 1", "unset %", "", 1, ("--posix",))
    native("POSIX redirection errors keep status 1",
           "true < missing; echo builtin:$?; cat < missing; echo external:$?",
           "builtin:1\nexternal:1\n", flags=("--posix",))
    for script in ("set -h", "set -o hashall", 'echo "$((1,2))"', 'echo "$((2**3))"',
                   'echo "$((n++))"', 'echo "$((2#101))"'):
        native("dash rejects " + script, script + "; echo bad", "", 2, dash)
    arithmetic_continuation = (
        "echo \\\n$\\\n\\\n(\\\n\\\n(\\\n\\\n1\\\n\\\n \\\n + \\\n \\\n2\\\n\\\n)\\\n\\\n)\n"
    )
    expected_continuation = (0, "3\n")
    if dash_reference:
        check("reference dash stdin arithmetic continuation",
              run(dash_reference, [], arithmetic_continuation, source="stdin")[:2],
              expected_continuation)
    check("dash stdin arithmetic continuation",
          run(cjsh, ["--no-config", *dash], arithmetic_continuation, source="stdin")[:2],
          expected_continuation)
    native("dash local syntax", 'f() { local -; set -u; }', "", flags=(*dash, "-n"))
    native("dash rejects arrays", "a=(one two)", "", 2, dash)
    native("dash rejects POSIX case fallthrough", "case x in x) echo x ;& y) echo y ;; esac",
           "", 2, dash)
    native("dash local outside function", "local x; echo bad", "", 2, dash)
    dash_ulimit_all = "ulimit --all >/dev/null; echo status:$?"
    if dash_reference:
        check("reference dash rejects ulimit long options",
              run(dash_reference, [], dash_ulimit_all, source="command")[:2],
              (0, "status:2\n"))
    native("dash rejects ulimit long options", dash_ulimit_all, "status:2\n", flags=dash)
    # Both shells need descriptor 10 or higher for a backup. Sanitizers need lower descriptors.
    dash_ulimit_fd = (
        'limit=$(ulimit -Sn); ulimit -Sn 10; echo hi </dev/null; '
        'code=$?; ulimit -Sn "$limit"; echo status:$code'
    )
    if dash_reference:
        check("reference dash ulimit redirection status",
              run(dash_reference, [], dash_ulimit_fd, source="command")[:2],
              (0, "status:2\n"))
    native("dash ulimit redirection status", dash_ulimit_fd, "status:2\n", flags=dash)
    dash_ulimit_wrap = (
        "echo -n 'before '; ulimit -f; lim=$(( (1 << 62) + 1 )); "
        "ulimit -f $lim; echo status:$?; ulimit -f"
    )
    if dash_reference:
        check("reference dash ulimit file limit overflow",
              run(dash_reference, [], dash_ulimit_wrap, source="command")[:2],
              (0, "before unlimited\nstatus:0\n1\n"))
    native("dash ulimit file limit overflow", dash_ulimit_wrap,
           "before unlimited\nstatus:0\n1\n", flags=dash)
    for option in ("-n", "-f", "-p result", "--help"):
        script = f"wait {option}; echo status:$?"
        if dash_reference:
            check("reference dash rejects wait option " + option,
                  run(dash_reference, [], script, source="command")[:2],
                  (0, "status:2\n"))
        native("dash rejects wait option " + option, script, "status:2\n", flags=dash)
    native("POSIX keeps case fallthrough", "case x in x) echo x ;& y) echo y ;; esac",
           "x\ny\n", flags=("--posix",))
    native("dash and POSIX environment", 'export POSIXLY_CORRECT=old; cjshopt dialect posix\n'
           'cjshopt dialect dash\necho "$POSIXLY_CORRECT"; cjshopt dialect posix\n'
           'echo "$POSIXLY_CORRECT"; cjshopt dialect cjsh\necho "$POSIXLY_CORRECT"', "old\n1\nold\n")
    for dialect in ("dash", "ksh93", "zsh"):
        flags = ("--dialect", dialect)
        native(dialect + " POSIX return", "set -o posix; set +o posix; cjshopt dialect status",
               dialect + "\n", flags=flags)
        native(dialect + " isolation", '(cjshopt dialect bash; cjshopt dialect status); '
               'v=$(cjshopt dialect cjsh; cjshopt dialect status); echo "$v"; cjshopt dialect status',
               "bash\ncjsh\n" + dialect + "\n", flags=flags)
        native(dialect + " help as data", "echo --help", "--help\n", flags=flags)
    for dialect in ("ksh93", "zsh"):
        flags = ("--dialect", dialect)
        native(dialect + " keeps Bash glob filters local to Bash modes",
               ': > nested/.hid; : > nested/ok; : > nested/no; GLOBIGNORE="*/no"; echo nested/*\n'
               f'cjshopt dialect {dialect}\necho nested/*\n'
               'GLOBIGNORE="*/ok"; cjshopt dialect bash\necho nested/*',
               "nested/.hid nested/ok\nnested/no nested/ok\nnested/.hid nested/no\n", flags=bash)
        native(dialect + " readonly assignment", 'readonly x=ok; x=bad; echo bad\necho next', "", 1, flags)
        native(dialect + " raw print", r'print -r -- "\n" "two words"', "\\n two words\n", flags=flags)
        native(dialect + " command lookup", "whence print; whence -v print; whence missing_cjsh_tool", "print\nprint is a shell builtin\n", 1, flags)
        native(dialect + " print flags", r'print -n "a\tb"; print -r -- -n', "a\tb-n\n", flags=flags)
        native(dialect + " readonly array", 'readonly a=safe; set -A a lost 2>/dev/null; echo "$?:$a"', "1:safe\n", flags=flags)
        native(dialect + " decimal arithmetic", 'echo "$((1.5 + 2))"', "3.5\n", flags=flags)
    for dialect in ("cjsh", "bash", "posix", "dash"):
        # Some systems install an external print command.
        native(dialect + " excludes other dialect builtins",
               'PATH="$PWD/nested"; for b in print whence setopt unsetopt; do command -v "$b"; done',
               "", 127 if dialect == "dash" else 1, ("--dialect", dialect))
        native(dialect + " can still find an external print",
               ': > print; chmod +x print; PATH="$PWD"; test "$(command -v print)" = "$PWD/print"',
               "", flags=("--dialect", dialect))
    ksh = ("--dialect", "ksh93")
    zsh = ("--dialect", "zsh")
    for dialect, flags, syntax, sourced in (("ksh93", ksh, 3, 3), ("zsh", zsh, 1, 126)):
        for invalid in ("if", "echo >", "echo '", "[[ x == ]]", 'echo "${v^^}"', 'echo "${a[0],}"'):
            native(dialect + " invalid syntax " + invalid, invalid, "", syntax, flags)
            native(dialect + " invalid syntax with -n " + invalid, invalid, "", syntax, (*flags, "-n"))
        native(dialect + " eval syntax status", 'eval "if" 2>/dev/null; echo "$?"', f"{syntax}\n", flags=flags)
        native(dialect + " sourced syntax status", 'echo if > bad; . ./bad 2>/dev/null; echo "$?"',
               f"{sourced}\n", flags=flags)
        for expr in ('${x@Q}', '${a[@]@a}'):
            native(dialect + " rejects Bash conversion " + expr, 'echo before; echo "' + expr +
                   '"; echo after\necho next', "before\n", 1, flags)
            native(dialect + " skips unused conversion " + expr,
                   'false && echo "' + expr + '"; echo ok', "ok\n", flags=flags)
        for expr in ("++2", "--5", "2++3", "++(i+1)", "(i,j)++"):
            native(dialect + " rejects non-variable increment " + expr,
                   f'i=1; j=2; echo $(({expr})); echo after', "", 1, flags)
        for expr in ('echo $((1/0))', '[[ 2 -gt 1/0 ]]'):
            native(dialect + " fatal arithmetic " + expr, expr + '; echo after\necho next', "", 1, flags)
            native(dialect + " arithmetic in eval " + expr, "eval '" + expr +
                   "; echo after' 2>/dev/null; echo \"$?\"", "1\n", flags=flags)
            native(dialect + " arithmetic in dot " + expr, "echo '" + expr +
                   "; echo after' > bad; . ./bad 2>/dev/null; echo \"$?\"",
                   "126\n" if dialect == "zsh" else "1\n", flags=flags)
    for mixed in ("plain", "k=v", "[key]", "'words here'"):
        script = f"echo bad; a=([x]=value {mixed}); echo bad"
        native("ksh93 requires a subscript after a keyed element " + mixed, script, "", 3, ksh)
        native("ksh93 checks keyed arrays with -n " + mixed, script, "", 3, (*ksh, "-n"))
    native("ksh93 rejects a grouped increment target", 'i=1; echo $((++(i)))', "", 1, ksh)
    native("Zsh checks brackets under KSH_GLOB", 'setopt KSH_GLOB; echo bad[x', "", 1, zsh)
    native("ksh93 arithmetic failure in a test", '((1/0)) || echo no; echo after', "", 1, ksh)
    native("ksh93 declaration alias on the next line",
           'alias def=typeset\ndef -a arr=(a b); echo "${arr[1]}"', "b\n", flags=ksh)
    for bad_name in ("foo-bar", "eval", "typeset", "2abc", "pkg/f"):
        for declaration in (bad_name + "()", "function " + bad_name):
            script = "echo before; " + declaration + " { :; }; echo after"
            native("ksh93 rejects the definition of " + declaration, script, "before\n", 1, ksh)
            native("ksh93 skips function name checks with -n " + declaration, script, "", flags=(*ksh, "-n"))
    for prefix in ("declare -a", "local", "echo", "command echo", "let", "eval"):
        script = "echo before; " + prefix + " a=(one two); echo after"
        native("ksh93 array operand of " + prefix, script, "", 3, ksh)
        native("ksh93 skips array operand checks with -n " + prefix, script, "", flags=(*ksh, "-n"))
    for script in ("function f () { :; }", "function f if :; then :; fi"):
        native("ksh93 requires a brace group " + script, script, "", 3, ksh)
    native("ksh93 invalid definition in eval",
           "eval 'a-b() { :; }; echo no' 2>/dev/null; echo \"$?\"", "1\n", flags=ksh)
    native("ksh93 invalid definition in dot",
           "echo 'a-b() { :; }; echo no' > bad; . ./bad 2>/dev/null; echo \"$?\"", "1\n", flags=ksh)
    native("ksh93 arithmetic failure in a function", 'f() { ((1/0)); echo no; }; f; echo after', "", 1, ksh)
    native("ksh93 error in eval", "eval '((1/0))\necho no' 2>/dev/null; echo \"$?\"", "1\n", flags=ksh)
    for dialect, flags, file_status in (("ksh93", ksh, 1), ("zsh", zsh, 126)):
        for command in ("x=2", "typeset x=2", "export x=2", "readonly x=2"):
            script = f"eval 'readonly x=1; {command}\necho no'; echo status=$?"
            native(dialect + " stops eval on " + command, script, "status=1\n", flags=flags)
            script = f"printf 'readonly x=1; {command}\\necho no\\n' >f; . ./f; echo status=$?"
            native(dialect + " stops a sourced file on " + command, script,
                   f"status={file_status}\n", flags=flags)
        native(dialect + " stops only the inner eval on assignment errors",
               "eval 'eval \"x=\\$((1/0));echo no\";echo inner=$?';echo outer=$?",
               "inner=1\nouter=0\n", flags=flags)
        for suffix in ("", " >out"):
            native(dialect + " skips external commands with readonly prefixes" + suffix,
                   "readonly x=1; x=2 /bin/echo no" + suffix + ";echo status=$?",
                   "status=1\n", flags=flags)
        native(dialect + " rejects a readonly prefix on a function",
               "f() { echo bad; }; readonly x=1; x=2 f; echo no", "", 1, flags)
    native("ksh93 rejects a readonly prefix on typeset",
           "readonly x=1; x=2 typeset z; echo no", "", 1, ksh)
    native("ksh93 skips ordinary builtins with readonly prefixes",
           "readonly x=1; x=2 echo no; echo status=$?", "status=1\n", flags=ksh)
    native("zsh rejects a readonly prefix on a builtin",
           "readonly x=1; x=2 echo no; echo no", "", 1, zsh)
    native("Zsh command uses an external program even for echo",
           "readonly x=1; x=2 command echo no; echo status=$?", "status=1\n", flags=zsh)
    native("Zsh command lookup runs in the current shell",
           "readonly x=1; x=2 command -pv echo; echo no", "", 1, zsh)
    native("Zsh command without a program returns success",
           "readonly x=1; x=2 command --; echo status=$?", "status=0\n", flags=zsh)
    native("Zsh builtin with an unknown name fails without exiting",
           "readonly x=1; x=2 builtin unknown_program; echo status=$?", "status=1\n", flags=zsh)
    native("ksh93 stops eval on out of range writes",
           "eval 'a[9]=x; a[-11]=bad; echo no'; echo status=$?", "status=1\n", flags=ksh)
    native("ksh93 stops eval before the next line on expansion errors",
           "eval 'q=${none?failed}\necho no'; echo status=$?", "status=1\n", flags=ksh)
    native("ksh93 treats dollar brackets as ordinary text",
           'x=2; echo "$[1+2]" "$[$x + 3]"; echo $[1+2]', "$[1+2] $[2 + 3]\n$[1+2]\n", flags=ksh)
    native("ksh93 checks case operators before execution", 'false && echo "${x^^}"; echo after', "", 3, ksh)
    native("zsh checks case operators at expansion", 'false && echo "${x^^}"; echo after', "after\n", flags=zsh)
    native("zsh arithmetic command returns to the caller", '((1/0)) || echo yes', "yes\n", flags=zsh)
    native("Bash indirect expansion remains value based",
           'a=foo; foo=bar; echo "${!a}"', "bar\n", flags=bash)
    for command, operand in (("typeset", "s+=foo"), ("declare", "s+=(my array)"),
                             ("export", "e+=foo"), ("readonly", "r+=bar")):
        native("Zsh rejects " + command + " append declarations",
               "s=old; e=old; r=old; " + command + " " + operand + "; echo after", "", 1, zsh)
    native("Zsh rejects local append declarations",
           "f() { local s+=foo; echo after-function; }; f; echo after", "", 1, zsh)
    native("Zsh rejects expanded append declaration names",
           's=old; suffix=; typeset "s${suffix}+=foo"; echo after', "", 1, zsh)
    native("Zsh declare -F without names prints no functions",
           'foo() { :; }; declare -F', "", flags=zsh)
    native("Zsh rejects a numeric array declaration", "typeset -F2 a=(1 2); echo after", "", 1, zsh)
    native("Zsh rejects options after an attached precision", "typeset -F2x x=1.25", "", 1, zsh)
    native("Zsh rejects float options for integer", "integer -F x=1.25", "", 1, zsh)
    native("Zsh declares local variables at the top level",
           "local -F2 x=1.256; local -p x", "typeset -F x=1.26\n", flags=zsh)
    native("Zsh declare -F sets the floating-point attribute",
           'foo() { :; }; declare -F foo bar=2.75; typeset -p foo bar',
           "typeset -F foo=0.0000000000\ntypeset -F bar=2.7500000000\n", flags=zsh)
    native("Zsh declare -F rejects slash names",
           'ble/foo() { :; }; declare -F ble/foo; echo after', "", 1, zsh)
    native("Zsh rejects array append in typeset declarations",
           "s=old; typeset s+=(new value); echo after", "", 1, zsh)
    native("Zsh rejects indexed append in declare declarations",
           "declare d+=(d e); echo after", "", 1, zsh)
    native("Zsh rejects array append in export declarations",
           "export e+=(e x); echo after", "", 1, zsh)
    native("Zsh rejects array append in readonly declarations",
           "readonly r+=(r e); echo after", "", 1, zsh)
    native("Zsh rejects array append in local declarations",
           "f() { local l+=(l o); echo after-function; }; f; echo after", "", 1, zsh)
    native("Zsh rejects Bash indirect expansion", 'target=hello; value=target; echo "${!value}"',
           "", 1, zsh)
    native("Zsh rejects Bash array key expansion", 'a=(one two); echo "${!a[@]}"', "", 1, zsh)
    native("Zsh rejects semicolon in unquoted regex group",
           'echo before; [[ ";" =~ (;) ]]; echo after', "", 1, zsh)
    native("Zsh rejects ampersand in unquoted regex group",
           'echo before; [[ "&" =~ (&) ]]; echo after', "", 1, zsh)
    native("Zsh rejects angle operators in unquoted regex group",
           'echo before; [[ "<>" =~ (<>) ]]; echo after', "", 1, zsh)
    native("Zsh rejects ungrouped regex alternation",
           'echo before; [[ b =~ a|b ]]; echo after', "", 1, zsh)
    native("Zsh regex groups match the actual pattern",
           '[[ c =~ (a|b) ]] && echo bad; [[ b =~ (a|b) ]] && echo yes', "yes\n", flags=zsh)
    native("Zsh quoted regex operators stay literal", '[[ ";" =~ ";" ]] && echo yes',
           "yes\n", flags=zsh)
    native("Zsh escaped regex operators stay literal", '[[ ";" =~ \\; ]] && echo yes',
           "yes\n", flags=zsh)
    native("Zsh rejects odd associative array literals",
           'typeset -A a; a=(key value dangling); echo after', "", 1, zsh)
    native("Zsh indirect parameter flag", 'target=hello; name=target; echo "${(P)name}"; '
           'a=(one "two words"); name=a; echo "${(P)name}"; name="a[2]"; echo "${(P)name}"',
           "hello\none two words\ntwo words\n", flags=zsh)
    native("Zsh rejects unmatched Ksh @ glob", "echo @(cjsh_no_match)", "", 1, zsh)
    native("Zsh rejects unmatched Ksh + glob", "echo +(cjsh_no_match)", "", 1, zsh)
    native("Zsh keeps quoted Ksh glob text", 'echo "@(cjsh_no_match)"', "@(cjsh_no_match)\n", flags=zsh)
    native("Zsh rejects unclosed bracket glob", "echo [cjsh", "", 1, zsh)
    native("Zsh keeps quoted unclosed bracket glob", "echo '[cjsh'", "[cjsh\n", flags=zsh)
    native("Zsh empty array default operators", 'a1=(); a2=(""); a3=("" ""); '
           'echo "a1: [${a1[@]-unset}] [${a1[@]:-empty}]"; '
           'echo "a2: [${a2[@]-unset}] [${a2[@]:-empty}]"; '
           'echo "a3: [${a3[@]-unset}] [${a3[@]:-empty}]"; set --; '
           'echo "positionals: [${@-unset}] [${@:-empty}]"',
           "a1: [] [empty]\na2: [] []\na3: [ ] [ ]\npositionals: [] [empty]\n", flags=zsh)
    native("Zsh bare arrays preserve set state and join values",
           'a1=(); a2=("" ""); a3=(foo bar); '
           'echo "$a1, ${a1-(unset)}, ${a1:-(empty)};"; '
           'echo "$a2, ${a2-(unset)}, ${a2:-(empty)};"; '
           'echo "$a3, ${a3-(unset)}, ${a3:-(empty)};"',
           ', , (empty);\n ,  ,  ;\nfoo bar, foo bar, foo bar;\n', flags=zsh)
    native("Zsh sparse scalar array joins preserve holes",
           'a=(one); a[3]=three; print -r -- "<$a>:<${a-default}>"',
           '<one  three>:<one  three>\n', flags=zsh)
    native("Zsh scalar assignment replaces associative arrays",
           'typeset -A assoc; assoc[1]=1; assoc[2]=2; assoc=string; '
           'print -r -- "${assoc[1]} ${assoc[2]} ${assoc}"; '
           'typeset -A appended; appended[1]=old; appended+=string; '
           'print -r -- "${appended[1]} ${appended[2]} ${appended}"',
           "s t string\ns t string\n", flags=zsh)
    native("Zsh local scalar assignment replaces associative arrays",
           'f() { local -A assoc; assoc[1]=1; assoc[2]=2; assoc=string; '
           'print -r -- "${assoc[1]} ${assoc[2]} ${assoc}"; '
           'local -A appended; appended[1]=old; appended+=string; '
           'print -r -- "${appended[1]} ${appended[2]} ${appended}"; }; f',
           "s t string\ns t string\n", flags=zsh)
    native("Zsh star-array pattern operations use the joined scalar",
           'a=("-x-" "y-y" "-z-"); print -r -- "${a[*]#-}"; '
           'print -rl -- "${a[@]#-}"; IFS=:; print -r -- "${a[*]#-}"; '
           'b=(foo foo); print -r -- "${b[*]/foo/bar}"; print -rl -- "${b[@]/foo/bar}"',
           "x- y-y -z-\nx-\ny-y\nz-\nx-:y-y:-z-\nbar:foo\nbar\nbar\n", flags=zsh)
    native("Zsh bare arrays join with IFS in parameter defaults",
           'a=(one two); IFS=:; printf "default=<%s>\\n" "${a-default}"; '
           'printf "scalar=<%s>\\n" $a',
           'default=<one:two>\nscalar=<one>\nscalar=<two>\n', flags=zsh)
    native("Zsh KSH_ARRAYS uses the first scalar element",
           'setopt KSH_ARRAYS; a=(one); a[3]=three; '
           'print -r -- "<$a>:<${a[*]}>"',
           '<one>:<one   three>\n', flags=zsh)
    native("Zsh indexed element fallback operators",
           'a=(x ""); print -r -- "<${a[1]-fallback}>:<${a[1]#x}>:'
           '<${a[2]-fallback}>:<${a[2]:-fallback}>"; a=(); '
           'print -r -- "<${a[1]-fallback}>"',
           '<x>:<>:<>:<fallback>\n<fallback>\n', flags=zsh)
    native("Zsh associative element fallback operators",
           'typeset -A a; a[key]=value; a[empty]=""; '
           'print -r -- "<${a[key]-fallback}>:<${a[missing]-fallback}>:'
           '<${a[empty]-fallback}>:<${a[empty]:-fallback}>"',
           '<value>:<fallback>:<>:<fallback>\n', flags=zsh)
    native("Zsh replacement patterns quote expanded glob characters by default",
           'g="*"; v="a*b"; print -r -- "${v//$g/-}"; '
           'setopt GLOB_SUBST; print -r -- "${v//$g/-}"; '
           'unsetopt GLOB_SUBST; '
           "v='[\\\\f]'; x='\\\\f'; print -r -- ${v/\"$x\"/_}; "
           'print -r -- ${v/$x/_}',
           'a-b\n-\n[_]\n[_]\n', flags=zsh)
    native("Zsh global replacement inserts text for an empty pattern",
           'foo=; bar=; x=-foo-; print -r -- "${x//$foo$bar/bar}"; '
           'x=abc; print -r -- "${x:s/b/X/}:${x:gs/b/X/}"',
           'bar-barfbarobarobar-\naXc:aXc\n', flags=zsh)
    native("Zsh slash pattern replacement parsing",
           'x="/_/"; print -r -- "${x////c}" "${x//\\//c}" "${x///c}" "${x///}"; '
           'y="slash / brace } hi"; print -r -- "${y///}" "${y//\'/\'/z}" '
           '"${y//\\//z}"',
           '/c//c_/c/ c_c c/c_c/ /_/\n'
           'slash / brace } hi slash / brace } hi slash z brace } hi\n', flags=zsh)
    native("Zsh rejects spaced indexed assignment subscripts",
           'a[5 + 3]=', '', status=1, flags=zsh)
    native("Zsh rejects spaced indexed append subscripts",
           'a[5 + 3]+=', '', status=1, flags=zsh)
    native("Zsh NOMATCH rejects unmatched patterns by default",
           'print -r -- /cjsh_no_match_*', '', status=1, flags=zsh)
    native("Zsh glob no-match options select literal and empty results",
           'setopt NO_NOMATCH; print -r -- /cjsh_no_match_*; '
           'setopt NOMATCH NULL_GLOB; print -r -- /cjsh_no_match_*; '
           'setopt NO_NULL_GLOB NO_NOMATCH; print -r -- /cjsh_no_match_*',
           '/cjsh_no_match_*\n\n/cjsh_no_match_*\n', flags=zsh)
    for dialect, flags in (("bash", bash), ("ksh93", ksh)):
        native(dialect + " sparse array joins skip holes",
               'a=(one); a[4]=four; printf "<%s>\\n" "${a[*]}"',
               '<one four>\n', flags=flags)
    native("Zsh quotes do not literalize regex patterns",
           '[[ "a b" =~ "^(a b)$" ]] && echo yes; pat="^(a b)$"; '
           '[[ "a b" =~ "$pat" ]] && echo yes', "yes\nyes\n", flags=zsh)
    native("Zsh regex match variables",
           '[[ foo123 =~ ([a-z]+)([0-9]+) ]]; [[ failed =~ ([a-z]+)([0-9]+) ]]; '
           'echo "$MATCH:${match[1]}:${match[2]}:$MBEGIN:$MEND"',
           "foo123:foo:123:1:6\n", flags=zsh)
    native("Zsh invalid regex status", '[[ foo =~ * ]]; echo "status=$?"', "status=1\n", flags=zsh)
    native("Zsh regex RHS keeps tilde literal", 'HOME="^a$"; [[ $HOME =~ ~ ]]; echo "status=$?"',
           "status=1\n", flags=zsh)
    native("Zsh disables Ksh glob patterns in [[ ]] by default",
           '[[ --verbose == --@(help|verbose) ]]; echo "status=$?"', "status=1\n", flags=zsh)
    native("Zsh accepts kshglob at startup", '[[ foo == @(foo|bar) ]]', "",
           flags=(*zsh, "-O", "kshglob"))
    for dialect in ("cjsh", "bash", "posix", "dash", "ksh93"):
        result = run(cjsh, ["--no-config", "--dialect", dialect], "set -o kshglob")
        check(dialect + " rejects the Zsh option kshglob", result[0] != 0, True)
    native("Zsh setopt kshglob enables Ksh patterns in [[ ]]",
           'setopt kshglob; [[ --verbose == --@(help|verbose) ]]; echo "status=$?"',
           "status=0\n", flags=zsh)
    native("Zsh extendedglob does not enable Ksh patterns in [[ ]]",
           'setopt extendedglob; [[ --verbose == --@(help|verbose) ]]; echo "status=$?"',
           "status=1\n", flags=zsh)
    native("Zsh KSH_GLOB stays enabled when extendedglob is unset",
           'setopt kshglob; unsetopt extendedglob; [[ --verbose == --@(help|verbose) ]]; '
           'echo "status=$?"', "status=0\n", flags=zsh)
    native("Zsh kshglob expands filename patterns",
           ': > kshglob-foo; : > kshglob-bar; setopt kshglob; unsetopt extendedglob; '
           'print -l -- kshglob-@(foo|bar)',
           "kshglob-bar\nkshglob-foo\n", flags=zsh)
    native("Zsh kshglob survives option and dialect changes",
           'setopt kshglob; setopt extendedglob; cjshopt dialect cjsh; shopt -q extglob; echo "$?"\n'
           'cjshopt dialect zsh; [[ foo == @(foo|bar) ]]; echo "$?"\n'
           'unsetopt kshglob; [[ foo == @(foo|bar) ]]; echo "$?"', "1\n0\n1\n", flags=zsh)
    native("Zsh typeset -p formatting",
           'typeset -a a=(one "two words"); typeset -A assoc=([x]="y z"); '
           'typeset empty=""; typeset -p a assoc empty; declare -p empty',
           "typeset -a a=( one 'two words' )\n"
           "typeset -A assoc=( [x]='y z' )\n"
           "typeset empty=''\ntypeset empty=''\n", flags=zsh)
    native("Zsh array declarations convert and print empty arrays",
           'typeset -a indexed=(one two); typeset -A indexed; typeset -p indexed; '
           'typeset -A assoc=([x]=one); typeset -a assoc; typeset -p assoc; '
           'scalar=value; typeset -a scalar; typeset -p scalar; typeset -A empty; typeset -p empty',
           "typeset -A indexed=( )\n"
           "typeset -a assoc=(  )\n"
           "typeset -a scalar=(  )\n"
           "typeset -A empty=( )\n", flags=zsh)
    native("Zsh typeset -p scope and export formatting",
           'x=global; export y=exported; f() { local z=local; typeset -p x y z; }; f',
           "typeset -g x=global\nexport y=exported\ntypeset z=local\n", flags=zsh)
    native("Zsh typeset rejects namerefs", 'typeset -n ref=target; echo "status=$?"',
           "status=1\n", flags=zsh)
    native("Zsh typeset clears readonly attributes",
           'readonly r=r1; typeset +r r=r2; echo "status=$? r=$r"; r=r3; echo "r=$r"',
           "status=0 r=r2\nr=r3\n", flags=zsh)
    native("Zsh rejects string subscripts on indexed arrays",
           'a=(one two); unset -v \'a["key"]\'', "", 1, zsh)
    native("Zsh accepts string subscripts on associative arrays",
           'typeset -A a=([key]=value); unset -v \'a["key"]\'; echo "status=$?"',
           "status=0\n", flags=zsh)
    native("Zsh declares empty local values under nounset",
           'typeset empty; setopt nounset; echo "global=[$empty]"; '
           'f() { local local_empty; echo "local=[$local_empty]"; }; f',
           "global=[]\nlocal=[]\n", flags=zsh)
    native("Zsh bare declarations print existing values",
           'value=global; typeset value; f() { local item=bar; local item; }; f; '
           'typeset -a items=(one two); typeset items',
           "value=global\nitem=bar\nitems=( one two )\n", flags=zsh)
    native("Zsh typeset rejects array append syntax",
           'typeset s=abc; echo "$s"; typeset s+=(d e f); echo bad', "abc\n", 1, zsh)
    native("Zsh preserves quotes in associative array keys",
           'typeset -A a; a["foo"]=bar; print -r -- "<${a[foo]}>:<${a[\\"foo\\"]}>"; '
           'typeset -p a',
           '<>:<bar>\n' + "typeset -A a=( ['\"foo\"']=bar )\n", flags=zsh)
    native("Zsh preserves single quotes in associative array keys",
           "typeset -A a=([apple]=red ['banana']=yellow); "
           "print -r -- \"<${a[apple]}>:<${a['apple']}>:<${a[banana]}>:<${a['banana']}>\"",
           "<red>:<>:<yellow>:<>\n", flags=zsh)
    native("Zsh expands quoted dynamic associative keys",
           'typeset -A a; key=foo; a["$key"]=bar; '
           'print -r -- "<${a["$key"]}>:<${a[foo]}>"',
           '<bar>:<>\n', flags=zsh)
    native("Zsh does not expand associative keys twice",
           "typeset -A a; key='$literal'; literal=OTHER; a[$key]=one; "
           'print -r -- "<${a[$key]}>:<${a[$literal]}>:<${a[OTHER]}>"; typeset -p a',
           '<one>:<>:<>\n' + "typeset -A a=( ['$literal']=one )\n", flags=zsh)
    native("Zsh preserves quotes and backslashes in dynamic keys",
           'typeset -A a; key=\'slash\\\\quote"tail\'; a[$key]=value; '
           'print -r -- "<${a[$key]}>"',
           '<value>\n', flags=zsh)
    native("Zsh unset preserves quoted associative key text",
           "typeset -A a; key=foo; a[foo]=value; unset 'a[$key]'; "
           'print -r -- "<${a[foo]}>"; unset "a[$key]"; print -r -- "<${a[foo]}>"',
           '<value>\n<>\n', flags=zsh)
    native("Zsh unset keeps literal quoted associative subscripts",
           "typeset -A a=([key]=value); unset -v 'a[\"key\"]'; "
           'print -r -- "status=$? value=${a[key]}"',
           'status=0 value=value\n', flags=zsh)
    native("Zsh quoted unset indexed arrays keep one empty field",
           'print -rl -- 1 "${a[@]}" 2 ${a[@]} 3 "${a[*]}" 4 ${a[*]} 5',
           "1\n\n2\n3\n\n4\n5\n", flags=zsh)
    native("Zsh export rejects the Bash unexport option",
           'value=old; export value; export -n value=new; echo "status=$? value=$value"; '
           'printenv value',
           "status=1 value=old\nold\n", flags=zsh)
    native("Zsh export reports an invalid unexport option under errexit",
           'set -o errexit; export -n missing; echo bad', "", 1, zsh)
    native("Zsh local readonly errors stop the current list",
           'f() { readonly y; local x=1 y=$((x)); echo bad; }; f; echo bad', "", 1, zsh)
    native("Zsh local readonly errors stop later lines",
           'f() { readonly y\nlocal x=1 y=$((x))\necho bad\n}\nf\necho bad', "", 1, zsh)
    native("Zsh unset readonly errors stop the current list",
           'readonly R=foo; unset R; echo bad', "", 1, zsh)
    native("Zsh unset readonly errors stop later lines",
           'readonly R=foo\nunset R\necho bad', "", 1, zsh)
    native("Zsh unique array flag",
           'a=(x y x "two words" y); print -l -- ${(u)a}',
           "x\ny\ntwo words\n", flags=zsh)
    native("Zsh array case flags",
           'a=(hello "two words"); print -l -- ${(U)a}; print -l -- ${(L)a}; print -l -- ${(C)a}',
           "HELLO\nTWO WORDS\nhello\ntwo words\nHello\nTwo Words\n", flags=zsh)
    native("Zsh KSH_ARRAYS scalar length",
           'a=(hello world); setopt ksharrays; echo "${#a}:${#a[0]}:${#a[@]}"',
           "5:5:2\n", flags=zsh)
    native("Zsh split parameter flag", 'value="a::b:"; print -l -- ${(s.:.)value}; '
           'print -l -- "${(s.:.)value}"; value=abc; print -l -- ${(s::)value}',
           "a\nb\na\nb\na\nb\nc\n", flags=zsh)
    native("Zsh unique array attribute",
           'typeset -U a; a=(x y x); print -l -- $a; a+=(z x); print -l -- $a; typeset -p a',
           "x\ny\nx\ny\nz\ntypeset -aU a=( x y z )\n", flags=zsh)
    native("Zsh unique array attribute normalizes existing values",
           'a=(x y x); typeset -U a; print -l -- $a; a[4]=x; print -l -- $a',
           "x\ny\nx\ny\n", flags=zsh)
    native("Zsh scalar append adds an array element", 'a=(x y); a+=z; print -l -- ${a[@]}',
           "x\ny\nz\n", flags=zsh)
    native("Zsh array order flags", 'a=(z a b); print -l -- ${(o)a}; print -l -- ${(O)a}',
           "a\nb\nz\nz\nb\na\n", flags=zsh)
    for expr in ("x++", "++x", "x--", "--x"):
        native("KornShell floating increment " + expr, 'x=1.25; echo "$((' + expr + '))"', "", 1, ksh)
    for dialect in ("ksh93", "zsh"):
        native(dialect + " nounset status", 'set -u; echo "$missing"; echo bad\necho next',
               "", 1, ("--dialect", dialect))
    for script in ("print nested(.)", "print missing*.cjsh_no_match", 'v=abc; print "${v:s/abc}"',
                   'v=abc; print "${v:Z}"', 'v=abc; print "${v:t:Z}"', 'v=abc; print "${v:t/}"'):
        native("Zsh fatal expansion " + script, script + "; echo bad\necho next", "", 1, zsh)
    for script in ("a=(a b); a[0]=x", "a=(a b); a[0,0]=(x)", "s=abc; s[1,2]=(x y)",
                   "readonly -a a=(a b); a[1,2]=(new)", "readonly -a a=(a b); a=(new)"):
        native("Zsh invalid assignment " + script, script + "; echo bad\necho next", "", 1, zsh)
    native("Zsh invalid escape option", "print -e abc", "", 1, zsh)
    native("Zsh sparse array slices", 'a=(one); a[10000002]=x; a[2,3]=(z); '
           'echo "${a[1,3]}|${a[-2,-1]}|${a[-1]:u}|${#a[1,-1]}"', "one z | x|X|10000001\n", flags=zsh)
    native("Zsh sparse array length", 'a=(one); a[10000002]=x; echo "$#a:${#a[@]}"; echo "$a"',
           "10000002:10000002\n", 1, zsh)
    native("Zsh ignores out-of-range negative array unsets",
           'a=(one); unset -v "a[-2]"; echo "status=$? value=${a[1]}"; '
           'unset -v "a[-3]"; echo "status=$? value=${a[1]}"',
           "status=0 value=one\nstatus=0 value=one\n", flags=zsh)
    native("Zsh clamps negative array slice offsets",
           'a=(one two three); set -- one two; '
           'print -r -- "<${a[@]: -4}>:<${@: -3}>:<${*: -3}>"',
           "<one two three>:<one two>:<one two>\n", flags=zsh)
    native("Zsh function description", "f() { :; }; whence -v f", "f is a shell function from zsh\n", flags=zsh)
    native("Zsh missing name", "whence", "", 1, zsh)
    native("KornShell missing name", "whence", "", 2, ksh)
    native("Zsh qualifier syntax", 'print -l -- *(.) *(/) *(@)', "", flags=(*zsh, "-n"))
    native("Zsh qualifier filters", ': > a; : > .b; ln -s a sym; print -l -- *(.D) *(@) absent*(N)', ".b\na\nsym\n", flags=zsh)
    native("Zsh option isolation", 'setopt shwordsplit; (unsetopt shwordsplit); [[ -o shwordsplit ]] && echo yes', "yes\n", flags=zsh)
    native("Zsh bad option", 'setopt invalid_cjsh_option', "", 1, zsh)
    native("KornShell nested function scope", 'x=g; f() { echo "$x"; }; function h { typeset x=l; f; }; h; f', "l\ng\n", flags=ksh)
    for dialect in ("ksh93", "zsh"):
        flags = ("--dialect", dialect)
        native(dialect + " arithmetic precedence", 'x=$((2*1.5 + 3.25/2 - .5)); echo "$x"; '
               'echo "$((.5 ? 1.5 : 2.5)) $((0 && 1.0/0)) $((1 || 0.0))"', "4.125\n1.5 0 1\n", flags=flags)
        native(dialect + " arithmetic comparisons", 'echo "$((.5 < 1)) $((1.1 <= 1.1)) $((1.2 > 1)) '
               '$((2 >= 2.0)) $((3.5 != 3)) $((2.0 == 2)) $((!.5))"', "1 1 1 1 1 1 0\n", flags=flags)
        native(dialect + " invalid number", 'echo "$((1.3e+))"', "", 1, flags)
        native(dialect + " invalid print option", "print -Q", "", 1 if dialect == "zsh" else 2, flags)
        native(dialect + " invalid array name", "set -A 2bad value", "", 2, flags)
    native("Zsh literal variable glob", 's="*"; printf "<%s>" $s', "<*>", flags=zsh)
    native("Zsh glob qualifiers", ': > a; : > b; chmod +x b; print -l -- *(.) *(/) *(*)', "a\nb\nnested\nb\n", flags=zsh)
    for target, canonical in dialects.items():
        probe = 'cjshopt dialect status; echo "${POSIXLY_CORRECT-unset}"'
        if canonical not in ("posix", "dash"):
            probe += "; cjshopt smart-cd status"
            if canonical in ("ksh93", "zsh"):
                probe += '; whence print; command -v shopt; echo "$?"'
            else:
                probe += "; shopt -p autocd extglob expand_aliases huponexit; :"
        direct = run(cjsh, ["--no-config", "--dialect", target], probe)
        if canonical in ("ksh93", "zsh"):
            check(target + " builtin set", direct[1].splitlines()[-2:], ["print", "1"])
        check(target + " direct status", direct[1].splitlines()[:2],
              [canonical, "1" if canonical == "posix" else "unset"])
        for start in dialects:
            switched = run(cjsh, ["--no-config", "--dialect", start], "cjshopt dialect " + target + "\n" + probe)
            check(start + " to " + target, switched, direct)
    for dialect in dialects:
        for shebang in ("#!/bin/bash", "#!/usr/bin/env bash", "#!/usr/bin/env -S bash -e"):
            sources = ("file", "source", "cjsh", "cjsh_compound") if dialect == "cjsh" else ("file", "source")
            for source in sources:
                result = run(cjsh, ["--no-config", "--dialect", dialect],
                             shebang + "\ncjshopt dialect status\n", source)
                expected = (dialects[dialect] + "\n") * (2 if source == "source" else 1)
                check(dialect + " " + shebang + " " + source, result[:2], (0, expected))

    # Compatibility audit regression checks across dialects (Waves 1-5).
    native("posix rejects --posix -E", ":", "", 2, ("--posix", "-E"))
    native("posix rejects --posix -o errtrace", ":", "", 2, ("--posix", "-o", "errtrace"))
    native("runtime switch to posix disables errtrace and ERR trap",
           "set -E; trap 'echo ERR_LEAK' ERR; cjshopt dialect posix\n"
           "false; echo after", "after\n")
    native("runtime switch to posix disables DEBUG and RETURN traps",
           "trap 'echo DBG_LEAK' DEBUG; trap 'echo RET_LEAK' RETURN; "
           "cjshopt dialect posix >/dev/null\n"
           "f() { :; }; echo START; f; echo ok",
           "DBG_LEAK\nDBG_LEAK\nSTART\nok\n")
    native("runtime switch to posix keeps secure mode invariant",
           "cjshopt dialect posix\ncjshopt dialect cjsh\n"
           'printf "%s\\n" "${CJSH_HISTORY_FILE-unset}"', "unset\n",
           flags=("--secure",))
    native("EXIT_CODE writable and export -p round-trips",
           'EXIT_CODE=7; eval "$(export -p)"; printf "%s\\n" "$EXIT_CODE"', "7\n",
           flags=("--posix",))
    native("posix builtins do not hijack --help",
           'false --help; echo "f=$?"; echo --help; : --help', "f=1\n--help\n",
           flags=("--posix",))
    native("help topic prints builtin usage",
           "help shopt | head -n 1", "Usage: shopt [-pqsu] [-o] [OPTNAME ...]\n")
    native("help lists commands that treat --help as data",
           'help -- : true false echo test "[[" | grep "^Usage:"',
           "Usage: :\nUsage: true\nUsage: false\nUsage: echo [-neE] [STRING ...]\n"
           "Usage: test EXPRESSION\nUsage: [[ EXPRESSION ]]\n")
    native("help describes its own arguments", "help --help | head -n 1", "Usage: help [BUILTIN ...]\n")
    native("subshell resets traps while preserving trap inspection",
           'trap "echo H" USR1; t=$(trap); case "$t" in *USR1*) echo seen;; esac; '
           '(trap "echo SUB" USR1; sh -c \'kill -USR1 $PPID\')', "seen\nSUB\n",
           flags=("--posix",))
    native("empty command preserves command substitution exit status",
           '$(exit 7); echo $?; a=$(exit 9) >/dev/null; echo $?', "7\n9\n",
           flags=("--posix",))
    native("prefix assignments chain left to right",
           'A=old; A=foo B=$A sh -c \'printf "%s:%s\\n" "$A" "$B"\'; printf "%s\\n" "$A"',
           "foo:foo\nold\n", flags=("--posix",))
    native("local without value stays unset and shadows outer",
           'x=outer; f() { local x; printf "%s|" "${x-UNSET}"; x=inner; printf "%s|" "$x"; }; '
           'f; printf "%s\\n" "$x"', "UNSET|inner|outer\n", flags=bash)
    native("declare -a preserves existing array and converts scalar",
           'a=(x y); declare -a a; s=hello; declare -a s; '
           'printf "%s:%s:%s\\n" "${a[0]}" "${a[1]}" "${s[0]}"', "x:y:hello\n", flags=bash)
    native("local arrays drop a scalar value and reject changes of type",
           'f(){ local x=foo y=bar; declare -a x; declare -A y; declare -a x; declare -A y; '
           'declare -A x; echo $?; declare -a y; echo $?; echo "${x[0]}:${y[0]}"; }; f',
           "1\n1\n:\n", flags=bash)
    native("a local nameref retains its target name after declare +n",
           'f(){ local v=one; local -n n=v; echo "${n@a}"; declare +n n; echo "$n"; }; f',
           "\nv\n", flags=bash)
    native("readonly accepts scalar and compound array values",
           'readonly -a x=one; readonly -A y="[k]=two"; readonly -A m=([k]=three); '
           'readonly -a a=(four five); echo "${x[0]}:${y[k]}:${m[k]}:${a[1]}"; declare -p y',
           'one::three:five\ndeclare -Ar y=([0]="[k]=two" )\n', flags=bash)
    native("a readonly array rejects another array value",
           'readonly -a a=(four five)\nreadonly -a a=(other)\necho $?\nexport a=(other)\necho $?\n'
           'echo "${a[0]}"', "1\n1\nfour\n", flags=bash)
    native("readonly without a value keeps the array type",
           'declare -A m; readonly -a m; declare -p m; declare -a a; readonly -A a; declare -p a',
           "declare -Ar m\ndeclare -ar a\n", flags=bash)
    native("export -n appends to a local without exporting it",
           'f(){ local V=old; export V=local; printenv V; export -n V+=new; '
           'echo "$V"; printenv V || echo absent; }; f', "local\nlocalnew\nabsent\n", flags=bash)
    native("BASH_REMATCH and read -a store bracket values literally",
           '[[ "[0]=x" =~ ^(\\[0\\]=x)$ ]]; printf "%s|" "${BASH_REMATCH[1]}"; '
           'read -a r <<< "[0]=y"; printf "%s\\n" "${r[0]}"', "[0]=x|[0]=y\n", flags=bash)
    native("DEBUG and RETURN traps preserve status and PIPESTATUS",
           "d=0; r=0; trap 'd=$((d+1)); true' DEBUG; "
           "f() { trap 'r=$((r+1)); true' RETURN; (exit 3); }; "
           'f; s=$?; printf "%s:%s\\n" "$s" "$((d>0 && r>0))"',
           "3:1\n", flags=bash)
    native("indirect prefix expansion and nameref array expansion",
           'PRE_A=1; PRE_B=2; a=(one two); declare -n ra="a[@]"; '
           'printf "<%s>" "${!PRE_@}" "$ra"; echo', "<PRE_A><PRE_B><one><two>\n", flags=bash)
    native("array transforms and anchored empty pattern replacement",
           'a=(x y); printf "<%s>" "${a[@]/#/p_}" "${a[@]/%/_s}" "${a[@]^}"; echo',
           "<p_x><p_y><x_s><y_s><X><Y>\n", flags=bash)
    native("input redirection command substitution",
           'f=$(mktemp); printf "hi\\n" >"$f"; printf "<%s>\\n" "$(< "$f")"; rm -f "$f"',
           "<hi>\n", flags=bash)
    native("export -n and += and readonly array/unset",
           'export V=a; export V+=b; printenv V; export -n V; '
           'printenv V || echo unexported; readonly RO_UNSET; '
           'printf "%s\\n" "${RO_UNSET-unset}"',
           "ab\nunexported\nunset\n", flags=bash)
    native("shopt glob and match options",
           'd=$(mktemp -d); cd "$d"; : > .h; : > Alpha; '
           'shopt -s nullglob dotglob nocaseglob nocasematch; '
           'set -- *.none; printf "%s|" "$#"; '
           'printf "%s|" alpha*; '
           '[[ ABC == +(a|b|c) ]] && echo ok; rm -rf "$d"',
           "0|Alpha|ok\n", flags=bash)
    native("array LHS subscript spaces nested brackets and single-eval compound arith",
           'a[1 + 1]=X; i=(0); a[i[0]]=Y; a[x=3]=Z; arr=(10 20); k=0; '
           'c=$(( arr[k++] += 5 )); '
           'printf "%s:%s:%s:%s:%s:%s:%s\\n" "${a[2]}" "${a[0]}" "${a[3]}" "$x" "$c" "$k" "${arr[0]}"',
           "X:Y:Z:3:15:1:15\n", flags=bash)
    native("brace expansion with quotes and before tilde",
           'HOME=/fakehome; printf "<%s>" {a,b}_"c" {\'x\',\'y\'} ~{/a,/b}; echo',
           "<a_c><b_c><x><y></fakehome/a></fakehome/b>\n", flags=bash)
    native("named FD redirection open write read close and failure rollback",
           'f=$(mktemp); exec {fd}>"$f"; echo ok >&$fd; exec {fd}>&-; '
           'exec {rfd}<"$f"; read line <&$rfd; exec {rfd}<&-; '
           'unset badfd; exec {badfd}>/nonexistent_cjsh_dir/f 2>/dev/null; '
           'printf "%s:%s:%s\\n" "$line" "$?" "${badfd-UNSET}"; rm -f "$f"',
           "ok:1:UNSET\n", flags=bash)
    native("command -p with readonly PATH and set +h",
           'PATH=/nonexistent; readonly PATH; command -p ls /dev/null >/dev/null && echo ok',
           "ok\n", flags=("--posix",))
    native("LC_ALL=C counts bytes in parameter length",
           'LC_ALL=C; s=$(printf "\\303\\251"); printf "%s\\n" "${#s}"',
           "2\n", flags=("--posix",))
    native("set +o prints reusable options and set -o vi/emacs toggles",
           'set -o vi; set -o emacs; set +o | grep -q "^set -o emacs$" && echo ok',
           "ok\n", flags=("--posix",))
    native("unset HOME is not synthesized into environment",
           'env -u HOME "$0" --no-config --posix -c \'printf "%s\\n" "${HOME-UNSET}"\'',
           "UNSET\n", flags=("--posix",))
    native("bash mode dash-c sets c flag in dollar-minus",
           'case $- in *c*) echo has_c;; esac',
           "has_c\n", flags=bash)
    native("bash mode readonly assignment aborts semicolon list but not next line",
           'readonly R=1; R=2; echo bad\necho next',
           "next\n", flags=bash)
    native("bash mode failglob aborts semicolon list",
           'shopt -s failglob; echo *.cjsh_no_such_match 2>/dev/null; echo bad',
           "", status=1, flags=bash)
    native("bash mode caller builtin reports stack frame",
           'inner() { caller 0; }; outer() { inner; }; outer | grep -q "outer" && echo ok',
           "ok\n", flags=bash)

    # Scoped and sticky per-script dialects.
    native("scoped eval restores native cjsh dialect",
           'cjshopt dialect eval bash "cjshopt dialect status"; cjshopt dialect status',
           "bash\ncjsh\n")
    native("native eval --dialect shorthand works",
           'eval --dialect zsh "cjshopt dialect status"; cjshopt dialect status',
           "zsh\ncjsh\n")
    native("native eval --dialect=NAME shorthand works",
           'eval --dialect=posix "cjshopt dialect status"; cjshopt dialect status',
           "posix\ncjsh\n")
    native("non-native dialects reject eval --dialect",
           'eval --dialect bash "echo bad" 2>/dev/null; echo $?',
           "2\n", flags=bash)
    native("posix mode allows cjshopt dialect eval without changing session",
           r'cjshopt dialect eval bash "a=(x y); echo \${a[1]}"; cjshopt dialect status',
           "y\nposix\n", flags=("--posix",))
    native("sticky functions across bash posix zsh ksh93 dash in one native cjsh session",
           r'''
eval --dialect bash '
bash_fn() {
    local pipes=("${PIPESTATUS[@]}")
    local r=$RANDOM
    [[ -n $r && $r -ge 0 && $r -le 32767 ]] || return 1
    printf "bash:%s:%s:%s:%s\n" "$(cjshopt dialect status)" "${pipes[*]}" "${BASH_VERSINFO[0]}" "${COMP_WORDBREAKS:+set}"
}
'
eval --dialect zsh '
zsh_fn() {
    local ps="${pipestatus[*]}"
    local s="one two"
    local -a a
    a=(alpha beta)
    set -- $s
    print -r -- "zsh:$(cjshopt dialect status):$#:${a[1]}:${ps}:${GID:+gid}"
}
'
eval --dialect posix '
posix_fn() {
    printf "posix:%s:%s\n" "$(cjshopt dialect status)" "${POSIXLY_CORRECT-unset}"
}
'
eval --dialect ksh93 '
ksh_fn() {
    print -r -- "ksh:$(cjshopt dialect status):$((1.5 + 0.25))"
}
'
eval --dialect dash '
dash_fn() {
    local -
    set -f
    printf "dash:%s\n" "$(cjshopt dialect status)"
}
'
true | false
bash_fn
true | false
zsh_fn
posix_fn
ksh_fn
dash_fn
printf "session:%s:%s:%s:%s\n" "$(cjshopt dialect status)" "${RANDOM-unset}" "${POSIXLY_CORRECT-unset}" "${COMP_WORDBREAKS-unset}"
''',
           "bash:bash:0 1:5:set\nzsh:zsh:1:alpha:0 1:gid\nposix:posix:1\nksh:ksh93:1.75\ndash:dash\nsession:cjsh:unset:unset:unset\n")
    native("nested cross-dialect sticky call stack restores each frame",
           r'''
cjshopt dialect eval posix 'p_fn() { echo "p:$(cjshopt dialect status)"; }'
cjshopt dialect eval zsh 'z_fn() { echo "z1:$(cjshopt dialect status)"; p_fn; echo "z2:$(cjshopt dialect status)"; }'
cjshopt dialect eval bash 'b_fn() { echo "b1:$(cjshopt dialect status)"; z_fn; echo "b2:$(cjshopt dialect status)"; }'
b_fn
echo "top:$(cjshopt dialect status)"
''',
           "b1:bash\nz1:zsh\np:posix\nz2:zsh\nb2:bash\ntop:cjsh\n")
    native("Zsh scripts keep separate emulations",
           r'''
cjshopt dialect eval zsh 'emulate sh; one() { emulate; [[ -o shwordsplit ]] && echo split; }'
cjshopt dialect eval zsh 'two() { emulate; [[ ! -o shwordsplit ]] && echo joined; }'
two
one
two
cjshopt dialect status
''',
           "zsh\njoined\nsh\nsplit\nzsh\njoined\ncjsh\n")
    native("Zsh sticky emulation restores local options",
           r'''
cjshopt dialect eval zsh 'emulate sh -c "inner() { emulate; }"; outer() { emulate -L zsh; inner; emulate; }'
outer
cjshopt dialect status
''',
           "sh\nzsh\ncjsh\n")
    native("local Zsh EXIT restores the session trap",
           r'''
trap 'echo "outer:$(cjshopt dialect status)"' EXIT
cjshopt dialect eval zsh 'z() { emulate -L zsh; trap "echo local" EXIT; }'
z
cjshopt dialect status
''',
           "local\ncjsh\nouter:cjsh\n")
    native("local Zsh EXIT restores the trap dialect",
           r'''
cjshopt dialect eval bash 'trap "cjshopt dialect status" EXIT'
cjshopt dialect eval zsh 'f() { emulate -L zsh; trap "echo local" EXIT; }'
f
echo done
''',
           "local\ndone\nbash\n")
    native("nested Zsh evaluation restores its caller",
           r'''
cjshopt dialect eval zsh 'emulate sh; f() { emulate; cjshopt dialect eval zsh "emulate"; emulate; }'
f
cjshopt dialect eval zsh 'emulate'
cjshopt dialect status
''',
           "sh\nzsh\nsh\nzsh\ncjsh\n")
    native("Zsh functions restore each script emulation",
           r'''
cjshopt dialect eval zsh 'emulate sh; in_sh() { emulate; [[ -o shwordsplit ]] && echo split; }'
cjshopt dialect eval zsh 'emulate zsh; in_zsh() { emulate; in_sh; emulate; }'
in_zsh
cjshopt dialect status
''',
           "zsh\nsh\nsplit\nzsh\ncjsh\n")
    native("per-source sticky option isolation does not leak across scripts or to session",
           r'''
eval --dialect bash '
shopt -s extglob
fn_a() { shopt -q extglob && echo a=on || echo a=off; }
'
eval --dialect bash '
fn_b() { shopt -q extglob && echo b=on || echo b=off; }
'
fn_a
fn_b
shopt -q extglob && echo outer=on || echo outer=off
''',
           "a=on\nb=off\nouter=off\n")
    native("intra-script helper calls preserve live option changes within same sticky context",
           r'''
eval --dialect bash '
inner_helper() { case $- in *f*) echo inner=noglob;; *) echo inner=glob;; esac; }
outer_helper() { set -f; inner_helper; set +f; }
'
outer_helper
case $- in *f*) echo top=noglob;; *) echo top=glob;; esac
''',
           "inner=noglob\ntop=glob\n")
    native("scoped source and source --dialect handle positional args, return, and nested dot",
           r'''
cat <<'EOF' > child.bash
nested_helper() { printf "nested:%s:%s\n" "$(cjshopt dialect status)" "${BASH_VERSINFO[0]}"; }
EOF
cat <<'EOF' > main.bash
. ./child.bash
from_source() { printf "src:%s:%s\n" "$(cjshopt dialect status)" "$1"; }
printf "args:%s:%s\n" "$1" "$2"
return 7
EOF
source --dialect bash ./main.bash one two
echo "rc=$?"
from_source ok
nested_helper
cjshopt dialect status
''',
           "args:one:two\nrc=7\nsrc:bash:ok\nnested:bash:5\ncjsh\n")
    native("cjshopt dialect source posix works without POSIX source restriction",
           r'''
cat <<'EOF' > helper.sh
posix_from_file() { printf "pfile:%s:%s\n" "$(cjshopt dialect status)" "${POSIXLY_CORRECT-unset}"; }
EOF
cjshopt dialect source posix ./helper.sh
posix_from_file
cjshopt dialect status
''',
           "pfile:posix:1\ncjsh\n")
    native("cjshopt dialect run executes single command in target dialect",
           'cjshopt dialect run zsh -- print -l alpha beta; cjshopt dialect status',
           "alpha\nbeta\ncjsh\n")
    native("cjshopt dialect functions lists only sticky functions sorted",
           r'''
plain_fn() { :; }
cjshopt dialect eval zsh 'z_sticky() { :; }'
cjshopt dialect eval bash 'a_sticky() { :; }'
cjshopt dialect functions
''',
           "a_sticky: bash\nz_sticky: zsh\n")
    native("sticky traps run in defining dialect when triggered from native cjsh",
           r'''
eval --dialect bash '
trap '\''printf "dbg:%s:%s\n" "$(cjshopt dialect status)" "${BASH_VERSINFO[0]}"'\'' DEBUG
'
:
trap - DEBUG
cjshopt dialect status
''',
           "dbg:bash:5\ndbg:bash:5\ncjsh\n")
    native("sticky posix cd still runs native cjsh chpwd hook in native session",
           r'''
mkdir sub
hit=0
on_cd() { [[ -d "$PWD" ]] && hit=$((hit + 1)); printf "hook:%s:%s\n" "$(cjshopt dialect status)" "$hit"; }
hook add chpwd on_cd
cjshopt dialect eval posix 'go_sub() { cd "$1"; }'
go_sub sub
printf "after:%s:%s\n" "$(cjshopt dialect status)" "$hit"
''',
           "hook:cjsh:1\nafter:cjsh:1\n")
    native("user PIPESTATUS in zsh survives calling a sticky bash function",
           r'''
cjshopt dialect eval bash 'b_pipe() { true | false; printf "b:%s\n" "${PIPESTATUS[*]}"; }'
PIPESTATUS=custom
b_pipe
printf "z:%s\n" "$PIPESTATUS"
''',
           "b:0 1\nz:custom\n", flags=("--dialect", "zsh"))
    native("inner cjshopt dialect inside scoped eval does not leak to outer session",
           r'''
cjshopt dialect eval bash 'cjshopt dialect posix; cjshopt dialect status'
cjshopt dialect status
''',
           "posix\ncjsh\n")
    native("invalid dialect arguments return status 2 and preserve session",
           'cjshopt dialect eval nope "echo hi" 2>/dev/null; echo $?; cjshopt dialect status',
           "2\ncjsh\n")

    print(f"CJSH_TEST_COUNTS passed={total - failures} failed={failures} skipped=0")
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(main())
