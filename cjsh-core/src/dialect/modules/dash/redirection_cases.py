# redirection_cases.py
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


"""Check descriptor lifetimes, expansion order, here-documents and file effects."""

# These commands leave too few descriptors for sanitizer diagnostics.
LOW_DESCRIPTOR_LIMITS = {
    "descriptor limit dot open": 'echo "echo ok" >lib; ulimit -n 0; . ./lib; echo status=$?',
    "descriptor limit dot copy": 'echo "echo ok" >lib; ulimit -n 4; . ./lib; echo status=$?',
    "descriptor limit no spare": 'ulimit -n 3; echo first >out; echo "$?"',
    "descriptor limit first spare": 'ulimit -n 4; echo first >out; echo "$?"',
    "descriptor limit open error": 'ulimit -n 4; echo first >missing/out; echo "$?"',
    "descriptor limit redirect stderr": 'ulimit -n 4; echo first 2>out; echo "$?"',
    "descriptor limit low input": 'ulimit -n 4; read x </dev/null; echo "$?:$x"',
    "descriptor limit low output": 'ulimit -n 4; echo first >out',
    "descriptor limit low closed": 'ulimit -n 4; echo first 3>out; echo "$?"',
    "descriptor limit explicit duplicate": 'ulimit -n 4; echo first 3>&1; echo "$?"',
    "descriptor limit same descriptor": 'ulimit -n 0; echo first >&1; echo "$?"',
    "descriptor limit duplicate": 'ulimit -n 0; echo first >&2; echo "$?"',
    "descriptor limit special": 'ulimit -n 4; : >out; echo after',
    "descriptor limit exec": 'ulimit -n 4; exec >out; echo after',
    "descriptor limit builtin": 'ulimit -n 0; echo hi >out',
    "descriptor limit input": 'echo first >input; ulimit -n 0; read x <input; echo "$?:$x"',
    "descriptor limit compound": 'ulimit -n 0; { echo hi; } >out; echo "$?"',
}

CASES = {
    **LOW_DESCRIPTOR_LIMITS,
    "descriptor limit dot first slot": 'echo "echo ok" >lib; ulimit -n 11; . ./lib; echo status=$?',
    "descriptor limit dot repeat": 'echo "echo ok" >lib; ulimit -n 12; . ./lib; . ./lib; echo status=$?',
    "descriptor limit dot nesting": 'echo ". ./lib" >outer; echo "echo ok" >lib; ulimit -n 12; . ./outer; echo status=$?',
    "descriptor limit close stdin": 'exec 0<&-; echo ok',
    "descriptor scope function": 'f() { exec 2>err; }; f >out; echo after >&2',
    "descriptor scope group": '{ exec 2>err; } >out; echo after >&2',
    "descriptor scope same target": 'f() { exec 1>file; }; f >out; echo after',
    "descriptor scope new target": 'f() { exec 3>file; }; f >out; echo saved >&3',
    "descriptor limit backup": 'ulimit -n 11; echo first >out; echo "$?"',
    "descriptor limit boundary": 'ulimit -n 10; echo first >out; echo "$?"',
    "descriptor limit repeated": 'ulimit -n 12; echo first >one >two; echo "$?"',
    "descriptor limit multiple": 'ulimit -n 12; echo first >out 2>err; echo "$?"',
    "delimiter dollar malformed command": 'cat <<$(if)\nhere\n$(if)\n',
    "delimiter dollar quoted malformed command": 'cat <<"$(if)"\nhere\n$(if)\n',
    "delimiter dollar incomplete parameter": 'cat <<${a\nhere\n${a\n',
    "delimiter dollar nested": 'cat <<${a:-$(echo)}\nhere\n${a:-$(echo)}\n',
    "delimiter backtick malformed quoted": 'cat <<"`foo"\nhere\n`foo\n',
    "delimiter backtick malformed": 'cat <<`foo\nhere\n`foo\n',
    "delimiter dollar followed by command": 'cat <<$x\n$((1+2))\n$x\necho "$(echo after)"',
    "delimiter dollar command": 'cat <<$(a)\nhere\n$(a)\n',
    "delimiter dollar arithmetic": 'cat <<$((1))\nhere\n$((1))\n',
    "delimiter dollar quoted": 'cat <<"$(a)"\nhere\n$(a)\n',
    "delimiter dollar variable": 'cat <<${v:-a}\nhere\n${v:-a}\n',
    "delimiter backtick": 'cat <<`a`\nhere\n`a`\n',
    # Descriptor lifetime and duplication
    "redirect snapshot stdout": 'exec 3>&1; echo file >out; echo orig >&3; exec 3>&-; echo restored',
    "redirect snapshot group": '{ echo stdout; echo stderr >&2; } >out 2>&1; echo restored >&2',
    "redirect previous stdout": '{ echo stdout; echo stderr >&2; } 2>&1 >out; echo restored >&2',
    "redirect swap descriptors": '{ echo out; echo err >&2; } 3>&1 1>&2 2>&3 3>&-; echo restored',
    "redirect nested descriptors": (
        'exec 3>outer; { echo inner >&3; { echo nested >&3; } 3>nested; '
        'echo again >&3; } 3>inner; echo outer >&3; exec 3>&-'
    ),
    "redirect child descriptor": 'exec 4>log; (echo child >&4; exec 4>&-); echo parent >&4; exec 4>&-',
    "redirect external descriptor": 'exec 5>out; printf abc >&5; /bin/echo xyz >&5; exec 5>&-',
    "redirect input duplicate": "printf 'one\\ntwo\\n' >in; exec 4<in 5<&4; read a <&4; read b <&5; echo \"$a:$b\"",
    "redirect close input": 'read a <&-; echo "status=$?:${a-unset}"; echo after',
    "redirect close absent": 'exec 8>&-; echo "$?"; exec 8<&-; echo "$?"',
    "redirect close temporary": 'exec 4>out; : 4>&-; echo kept >&4; exec 4>&-',
    "redirect duplicate self": 'echo same >&1; echo "$?"; echo absent 8>&8; echo "$?"',
    "redirect duplicate input absent": 'echo skipped 4<&9; echo "$?"; echo after',
    "redirect variable descriptor": 'exec 7>out; n=7; echo a >&$n; echo b >&"$n"; exec 7>&-',
    "redirect variable close": 'n=-; echo closed >&"$n"; echo "$?"; echo restored',
    "redirect quoted descriptor": 'echo a "2">out; echo b \\2>>out; echo c 2 >>out',
    "redirect descriptor whitespace": 'n=" 1 "; echo a >&"$n"; echo "$?"',
    "redirect descriptor plus": 'n=+1; echo a >&"$n"; echo "$?"',
    "redirect function return": 'f() { echo inside; return 4; }; f >out; echo "$?"; echo after',
    "redirect function per invocation": 'f() { echo "$1"; } >"$1"; f one; f two; echo after',
    "redirect save original input": (
        "printf 'one\\ntwo\\n' >a; echo other >b; exec <a; "
        'read x; read y <b; read z; echo "$x:$y:$z"'
    ),
    "redirect read write mode": (
        "printf 'one\\ntwo\\n' >data; exec 3<>data; read x <&3; "
        'printf new >&3; exec 3>&-; echo "$x"'
    ),
    "redirect read write create": 'exec 3<>new; echo created >&3; exec 3<&-; cat new',
    "redirect read write stdin": 'echo value >in; read x <>in; echo "$?:$x"',
    # Expansion and execution order
    "redirect multiple outputs": "echo first >a >b; echo second >>a >>b; echo last",
    "redirect truncation between duplicates": 'echo initial >out; { echo saved >&3; echo final; } 3>>out >out',
    "redirect word whitespace": 'n="two words"; echo payload >$n; cat <"$n"',
    "redirect word IFS": 'IFS=:; n="a:b"; echo payload >$n; cat <$n',
    "redirect empty variable": 'unset target; echo lost >$target; echo "$?"; echo after',
    "redirect filename tilde": 'echo data >~/out; cat <~/out',
    "redirect variable before command": 'n=old; n=new echo "$n" >"$n"; echo "$n"',
    "redirect assign with expansion": 'unset n; echo "$n" >"${n:=out}"; echo "$n"',
    "redirect assignment only": 'unset v; v=assigned >"${v:-unset}"; echo "$?:$v"',
    "redirect substitution without command": '>$(printf file; exit 7); echo "$?"',
    "redirect substitution argument order": (
        'echo "$(echo argument >>order; echo data)" >"$(echo redirect >>order; echo out)"; echo "$?"'
    ),
    "redirect substitution in assignment": (
        'v=$(echo value >>order; echo ok) >"$(echo path >>order; echo log)"; echo "$?:$v"'
    ),
    "redirect substitution skipped branch": 'false && echo data >"$(echo hidden >seen; echo out)"; echo "$?"',
    "redirect two substitutions": (
        'echo data >"$(echo first >>trace; echo a)" >"$(echo second >>trace; echo b)"; echo "$?"'
    ),
    "redirect substitution fails": 'echo data >"$(false)"; echo "$?"; echo after',
    "redirect substitution stderr": 'v=$(echo inside >&2; echo captured) 2>log; echo "$?:$v"',
    "redirect substitution inherited output": 'exec 3>log; v=$(echo tolog >&3; echo data); echo "$?:$v"',
    "redirect pipeline override output": "echo payload >out | cat; echo completed",
    "redirect pipeline override input": "echo payload >in; : | cat <in; echo completed",
    "redirect pipeline group": "{ echo one; echo two >&2; } 2>&1 | cat >out; echo after",
    # Rejection, partial effects, and noclobber
    "redirect failed open after create": 'echo lost >first <missing >last; echo "$?"; echo after',
    "redirect failed open before create": 'echo lost <missing >file; echo "$?"; echo after',
    "redirect failed open with stderr": 'echo lost 2>err <missing; echo "$?"; echo after >&2',
    "redirect failed open suppress stderr": 'echo lost 2>&- <missing; echo "$?"; echo after >&2',
    "redirect failed open before duplicate": 'echo lost <missing 2>&1; echo "$?"; echo after',
    "redirect failed open special": 'export v=new <missing; echo "${v-unset}"; echo after',
    "redirect failed open command prefix": 'command export v=new <missing; echo "$?:${v-unset}"; echo after',
    "redirect failed open assignment": 'v=before; v=after <missing; echo "$?:$v"',
    "redirect failed open function": 'f() { echo called; }; f <missing; echo "$?"; echo after',
    "redirect failed open compound": '{ echo called; } <missing; echo "$?"; echo after',
    "redirect failed open subshell": '(echo called) <missing; echo "$?"; echo after',
    "redirect failed open exec": 'echo before; exec >absent/out; echo after',
    "redirect output directory": 'mkdir dir; echo no >dir; echo "$?"; echo after',
    "redirect missing parent": 'echo no >missing/out; echo "$?"; echo after',
    "redirect non directory parent": 'echo file >plain; echo no >plain/out; echo "$?"; echo after',
    "redirect noclobber override": 'set -C; echo a >out; echo b >out; echo "$?"; echo c >|out; echo "$?"',
    "redirect noclobber append": 'set -C; echo a >out; echo b >>out; echo "$?"',
    "redirect noclobber symlink": 'echo old >out; ln -s out link; set -C; echo new >link; echo "$?"',
    "redirect noclobber dangling": 'ln -s absent link; set -C; echo data >link; echo "$?"',
    "redirect noclobber device": 'set -C; echo test >/dev/null; echo "$?"',
    "redirect noclobber empty file": ': >empty; set -C; echo data >empty; echo "$?"',
    "redirect noclobber read write": 'echo old >out; set -C; echo data 3<>out >&3; echo "$?"',
    # Here-documents and command substitution
    "redirect here read then cat": '{ read line; echo "<$line>"; cat; } <<END\none\ntwo\nEND\necho after',
    "redirect here delayed expansion": 'v=old; v=new cat <<END\n$v\nEND\necho "$v"',
    "redirect here positional fields": 'set -- a "b c" d; IFS=:; cat <<END\n$@|$*|"$@"|"$*"\nEND',
    "redirect here tab expansion": 'v="   word"; cat <<-END\n\t\t$v\n\t\tEND',
    "redirect here omitted branch": 'false && cat <<END\n$(echo hidden >seen)\nEND\necho "$?"',
    "redirect here nested substitution": 'cat <<OUT\n$(cat <<IN\ninside\nIN\n)\nOUT\necho after',
    "redirect here literal parentheses": 'v=$(cat <<\'END\'\n) "$x" (\nEND\n); echo "<$v>"',
    "redirect here empty delimiter": "cat <<''\nplain $var\n\necho after",
    "redirect here empty body": 'cat <<END\nEND\necho "$?"',
    "redirect here variable delimiter": 'end=stop; cat <<$end\n$end literal\n$end\necho after',
    "redirect here multiple commands": 'cat <<A; cat <<B\nfirst\nA\nsecond\nB\necho after',
    "redirect here pipeline order": 'cat <<A | { cat; cat <<B\nfirst\nA\nsecond\nB\n}\necho after',
    "redirect here persistent input": 'exec 6<<END\nfirst\nsecond\nEND\nread a <&6; read b <&6; echo "$a:$b"',
    "redirect here failed redirection": 'cat <missing <<END\n$(echo seen >seen)\nEND\necho "$?"',
    "redirect here late failure": 'cat <<END <missing\n$(echo seen >seen)\nEND\necho "$?"',
    "redirect here earlier stderr": 'cat 2>err <<END\n$(echo inside >&2; echo data)\nEND\necho after >&2',
    "redirect here later stderr": 'cat <<END 2>err\n$(echo inside >&2; echo data)\nEND\necho after >&2',
    "redirect here earlier input": 'echo value >in; cat <in <<END\n$(read v; echo "$v")\nEND\necho after',
    "redirect here earlier extra fd": 'cat 3>out <<END\n$(echo inside >&3; echo data)\nEND\necho after',
    "redirect here before assignments": 'cat <<END\n${v:=value}\nEND\necho "$?:${v-absent}"',
    "redirect here assignment builtin": 'read x <<END\n${v:=value}\nEND\necho "$?:$x:${v-absent}"',
    "redirect here assignment pipe": 'cat <<END | cat\n${v:=value}\nEND\necho "$?:${v-absent}"',
    "redirect here assignment background": (
        'cat >out <<END &\n${v:=value}\nEND\nwait "$!"; echo "$?:${v-absent}"'
    ),
    "redirect here background failure": (
        'cat <missing <<END &\n$(echo seen >seen)\nEND\nwait "$!"; echo "$?"'
    ),
    "redirect here missing parameter": 'cat <<END\n${v:?missing}\nEND\necho "$?:${v-absent}"',
    "redirect here assignment error": 'v=old; v=new <<END\n${n:?missing}\nEND\necho "$?:$v"',
    "redirect here arithmetic error": 'cat <<END\n$((1/0))\nEND\necho "$?"',
    "redirect here skipped error": 'cat <missing <<END\n${v:?missing}\nEND\necho "$?"',
    "redirect here bare substitution status": '<<END\n$(echo word; exit 12)\nEND\necho "$?"',
    "redirect here failed open operand": (
        'cat <missing >"$(echo seen >seen; echo out)"; echo "$?"'
    ),
    "redirect here skip only document": (
        'cat <missing <<END >"$(echo output >out; echo file)"\n$(echo body >seen)\nEND\necho "$?"'
    ),
    "redirect here assignment subshell": '(cat) <<END\n${v:=value}\nEND\necho "$?:${v-absent}"',
    "redirect here assignment group": '{ cat; } <<END\n${v:=value}\nEND\necho "$?:${v-absent}"',
    "redirect here multiple assignments": 'cat <<A <<B\n${v:=first}\nA\n$v\nB\necho "$v"',
    "redirect here middle failure": (
        'cat <<A <missing <<B\n${v:=first}\nA\n${w:=second}\nB\necho "$?:$v:${w-absent}"'
    ),
    "redirect here persistent assignment": (
        'exec 6<<END\n${v:=value}\nEND\nread x <&6; echo "$?:$x:$v"; exec 6<&-'
    ),
    "redirect here special error": ': <<END\n${v:?failed}\nEND\necho "$?"',
    "redirect here negated error": '! cat <<END\n${v:?failed}\nEND\necho "$?"',
    "redirect here nounset": 'set -u; cat <<END\n$v\nEND\necho "$?"',
    "redirect here error on earlier stderr": 'read x 2>err <<END\n${v:?missing}\nEND\necho "$?"',
    "redirect here error on later stderr": 'cat <<END 2>err\n${v:?missing}\nEND\necho "$?"',
}


# Leading assignments and command prefixes change which errors abort a script.
for _name, _prefix in (("assignment", "v=new "), ("command", "command "),
                       ("both", "v=new command ")):
    for _command in (":", "true", "read x", "export q=1"):
        CASES[f"redirect special {_name} {_command}"] = (
            "v=old; " + _prefix + _command + ' <<END\n${n:?missing}\nEND\necho "$?:$v"'
        )
        CASES[f"redirect open {_name} {_command}"] = (
            "v=old; " + _prefix + _command + ' <absent; echo "$?:$v"'
        )
