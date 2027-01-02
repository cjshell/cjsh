#!/usr/bin/env sh

# test_prefix_locals.sh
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

if [ -n "$CJSH" ]; then
    CJSH_PATH="$CJSH"
else
    CJSH_PATH="$(cd "$(dirname "$0")/../../build" && pwd)/cjsh"
fi

# The expected results come from GNU Bash 5.3.20.
TESTS_PASSED=0
TESTS_FAILED=0

# check_mode MODE NAME SCRIPT EXPECTED. Compare the standard output of SCRIPT.
check_mode() {
    OUT=$("$CJSH_PATH" --no-config --dialect "$1" -c "$3" 2>/dev/null </dev/null)
    if [ "$OUT" = "$4" ]; then
        echo "PASS: $2 ($1)"
        TESTS_PASSED=$((TESTS_PASSED + 1))
    else
        echo "FAIL: $2 ($1, got '$OUT', expected '$4')"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

check() {
    check_mode cjsh "$@"
    check_mode bash "$@"
}

# Native mode keeps the prefix of a special builtin such as eval. It also stops a command that has a
# prefix for a readonly variable. These checks apply only to Bash mode.
check_bash() {
    check_mode bash "$@"
}

# A new local gets the value of a prefix of the function or of a caller.
check 'a local in a nested function' 'f() { g; }; g() { local A; echo "[$A]"; }; A=5 f; echo "[${A-unset}]"' \
    '[5]
[unset]'
check 'a local in a nested function two levels below' 'f() { g; }; g() { h; }; h() { local A; declare -p A; }; A=5 f' \
    'declare -x A="5"'
check 'a changed prefix value' 'f() { A=6; g; }; g() { local A; echo "[$A]"; }; A=5 f; echo "[${A-unset}]"' \
    '[6]
[unset]'
check 'a local of the caller that replaced the prefix' 'f() { local A=4; g; }; g() { local A; echo "[$A]"; }; A=5 f' \
    '[4]'
check 'a local of the caller without a prefix' 'f() { local A=4; g; }; g() { local A; echo "[$A]"; }; f' \
    '[]'
check 'a local with its own prefix in the caller' 'f() { A=6 local A; g; }; g() { local A; echo "[$A]"; }; A=5 f' \
    '[]'
check 'a prefix without an export' 'f() { export -n A; g; }; g() { local A; declare -p A; }; A=5 f' \
    'declare -- A="5"'
check 'an integer local in a nested function' 'f() { g; }; g() { declare -i A; declare -p A; A=1+1; echo $A; }; A=5 f' \
    'declare -ix A="5"
2'
check 'a prefix that the caller unset' 'A=0; f() { unset A; g; }; g() { local A; echo "[$A]"; }; A=5 f' \
    '[]'
check 'a local after unset of the local of the caller' 'f() { local A; unset A; A=4; g; }; g() { local A; echo "[$A]"; }; A=5 f' \
    '[]'
check 'a recursive function with a prefix' 'r() { local A; [ $1 -gt 0 ] && A=$1 r $(($1-1)); echo "$1:$A"; }; A=9 r 3; echo "[${A-unset}]"' \
    '0:1
1:2
2:3
3:9
[unset]'

# A local takes the place of the prefix variable, so unset removes both.
check 'unset in a nested function' 'A=0; g() { local A; h; echo "[$A]"; }; h() { unset A; echo "[$A]"; }; A=7 g; declare -p A' \
    '[0]
[0]
declare -- A="0"'
check 'unset of a local array in a nested function' 'A=0; g() { local A=(1 2); h; }; h() { unset A; echo "[$A]"; }; A=7 g; declare -p A' \
    '[0]
declare -- A="0"'
check 'unset in a nested function shows the local of a caller' 'A=0; f() { local A=1; A=7 g; echo "[$A]"; }; g() { local A=2; h; echo "[$A]"; }; h() { unset A; echo "[$A]"; }; f; echo "[$A]"' \
    '[1]
[1]
[1]
[0]'
check 'the environment after unset in a nested function' 'export A=0; g() { local A=1; h; printenv A; A=4; printenv A; }; h() { unset A; printenv A; }; A=7 g; printenv A' \
    '0
0
4
4'
check 'unset of a local keeps its export' 'f() { local A; unset A; echo "${A@a}"; A=3; printenv A; }; A=5 f; echo "[${A-unset}]"' \
    'x
3
[unset]'
check 'the environment after unset of a local' 'export A=0; f() { local A; unset A; printenv A; A=3; printenv A; }; A=5 f; printenv A' \
    '0
3
0'
check 'unset of a declaration with its own prefix' 'export A=0; f() { A=b declare -x A=3; unset A; printenv A; }; A=5 f; printenv A' \
    '0
0'
check 'unset of two locals' 'export A=0; f() { A=6 local A; unset A; echo "${A@a}"; printenv A; A=2; printenv A; g; }; g() { unset A; echo "[$A]"; printenv A; }; A=5 f; printenv A' \
    '
0
0
[0]
0
0'
check 'unset shows the prefix behind a local with its own prefix' 'export A=0; f() { A=6 local A; g; echo "[$A]"; }; g() { unset A; echo "[$A]"; printenv A; }; A=5 f; printenv A' \
    '[5]
5
[5]
0'
check_bash 'localvar_unset keeps the name local' 'shopt -s localvar_unset; A=0; g() { local A=1; h; echo "[$A]"; }; h() { unset A; echo "[${A-u}]"; }; A=7 g; echo $A' \
    '[u]
[]
0'

# A local of a declaration with its own prefix stays, with its value and attributes.
check 'a readonly local' 'f() { V=1 declare -r V=3; declare -p V; }; f; V=4; echo $V' \
    'declare -rx V="3"
4'
check 'a local that replaces an integer local' 'f() { local -i V=7; V=1 declare -x V=2+3; declare -p V; }; f; echo "[${V-unset}]"' \
    'declare -x V="2+3"
[unset]'
check 'a local that replaces an exported local' 'f() { local -x A=7; A=1 declare A=3; declare -p A; printenv A; }; f; echo "[${A-unset}]"' \
    'declare -x A="3"
3
[unset]'
check 'a local without a value of its own' 'f() { local A=7; A=1 declare A; declare -p A; }; f' \
    'declare -x A="1"'

# The prefix variable has no attributes of the variable that it hides.
check 'an integer variable behind a prefix' 'declare -i A=1; g() { A=x; echo "$A"; }; A=1 g; A=1+1; declare -p A' \
    'x
declare -i A="2"'
check 'the attributes of a prefix variable' 'declare -i A=1; f() { declare -p A; }; A=2+2 f; declare -p A' \
    'declare -x A="2+2"
declare -i A="1"'
check 'a lowercase variable behind a prefix' 'declare -l A=x; f() { A=ABC; declare -p A; }; A=QQ f; A=QQ; declare -p A' \
    'declare -x A="ABC"
declare -l A="qq"'
check 'an integer array behind a prefix' 'declare -ai A=(1 2); f() { A=3+3; declare -p A; }; A=5 f; A[0]=4+4; declare -p A' \
    'declare -x A="3+3"
declare -ai A=([0]="8" [1]="2")'
check 'an integer local behind a prefix' 'f() { local -i A=1; A=2+2 g; A=3+3; echo $A; }; g() { declare -p A; A=x; declare -p A; }; f' \
    'declare -x A="2+2"
declare -x A="x"
6'
check 'unset of a prefix shows an integer variable' 'declare -i A=1; f() { unset A; A=4+4; declare -p A; }; A=5 f; declare -p A' \
    'declare -i A="8"
declare -i A="8"'
check 'an integer variable without a value' 'declare -i A; f() { A=1; }; A=5 f; declare -p A' \
    'declare -i A'
check 'the environment of an exported integer variable' 'declare -ix A=1; f() { A=3+3; printenv A; }; A=5 f; A=4+4; printenv A' \
    '3+3
8'
check 'declare -g changes an integer behind a prefix' 'declare -i A=1; f() { declare -g A=2+2; echo $A; }; A=5 f; declare -p A' \
    '5
declare -i A="4"'
check 'export evaluates the integer behind its own prefix' 'declare -i A=1; A=5 export A=2+2; declare -p A' \
    'declare -ix A="4"'
check 'declare -x adds attributes behind its own prefix' 'A=1; A=5 declare -xu A=abc; declare -p A' \
    'declare -xu A="ABC"'
check 'declare -i with a prefix does not change the old variable' 'A=1; A=5 declare -i A=2+2; declare -p A' \
    'declare -- A="1"'

# A local can hide the readonly local of a caller, but not a readonly global.
check 'a readonly local of a caller' 'g() { local -r A=y; h; echo $A; }; h() { local A=1; A=3; echo $A; }; g; A=9; echo $A' \
    '3
y
9'
check 'a local array over a readonly local' 'g() { local -r A=y; h; echo $A; }; h() { local A=(1 2); echo "${A[@]}"; }; g' \
    '1 2
y'
check 'a name reference over a readonly local' 'g() { local -r A=y; h; }; h() { local -n A=B; B=3; echo $A; }; g' \
    '3'
check 'unset shows the readonly local again' 'g() { local -r A=y; h; (A=1); echo $A; }; h() { local A=3; i; echo "[$A]"; }; i() { unset A; echo "[$A]"; }; g' \
    '[y]
[y]
y'
check 'readonly locals in three functions' 'g() { local -r A=y; h; echo $A; }; h() { local -r A=3; echo $A; i; }; i() { local A=4; echo $A; }; g; A=1; echo $A' \
    '3
4
y
1'
check 'declare -g with a hidden readonly local' 'g() { local -r A=y; h; echo $A; }; h() { local A=3; declare -g A=8; echo $A; }; g; echo $A' \
    '3
y
8'
check_bash 'a prefix for a readonly local' 'h() { A=q local A=1; echo "$A"; }; g() { local -r A=y; h; }; g' \
    '1'

# A declaration that fails does not change the readonly local of a caller.
check 'a failed name reference over a readonly local' 'g() { local -r A=y; h; echo "g$A"; }; h() { local -n A=1bad; (A=7); }; g' \
    'gy'
check 'a name reference to itself over a readonly local' 'g() { local -r A=y; h; echo "g$A"; }; h() { local -n A=A; (A=7); }; g' \
    'gy'
check 'a failed array over a readonly local' 'g() { local -r A=y; h; echo "g$A"; }; h() { eval '\''local A=(${x!bad})'\''; (A=7); }; g' \
    'gy'
check 'an array value that writes to a readonly local' 'g() { local -r A=y; h; echo "g$A"; }; h() { local A=($((A=9))); echo "h$A"; }; g' \
    ''
check 'unset -n of a local over a readonly local' 'g() { local -r A=y; h; echo "g$A"; }; h() { local -n A=B; unset -n A; A=7; echo "h$A"; }; g' \
    'h7
gy'
check 'unset -n of a local in a nested function' 'g() { local -r A=y; h; echo "g$A"; }; h() { local -n A=B; i; (A=7); echo "h$A"; }; i() { unset -n A; }; g' \
    'hy
gy'
check 'unset -n keeps the name local' 'g() { local A=y; h; echo "g$A"; }; h() { local -n A=B; unset -n A; A=7; echo "h$A"; }; g; echo "[$A$B]"' \
    'h7
gy
[]'
check 'local -I of a readonly local' 'g() { local -r A=y; h; echo "g$A"; }; h() { local -I A; declare -p A; (A=8); echo "h$A"; }; g; A=1; echo $A' \
    'declare -r A="y"
hy
gy
1'
check 'local -I with a value over a readonly local' 'g() { local -r A=y; h; echo "g$A"; }; h() { local -I A=9; echo "$?h$A"; }; g' \
    '1hy
gy'
check_bash 'localvar_inherit over a readonly local' 'shopt -s localvar_inherit; g() { local -r A=y; h; echo "g$A"; }; h() { local A; (A=8); echo "h$A"; }; g' \
    'hy
gy'
for mode in posix sh; do
    check_mode "$mode" 'POSIX mode refuses a local over a readonly local' 'g() { local A=y; readonly A; h; echo "$A"; }; h() { local A=3; echo "$A"; }; g' \
        'y
y'
done

# Only a declaration builtin keeps its prefix. The prefix variable of eval ends with eval.
check 'export in command eval' 'A=0; A=5 command eval "export A=6"; declare -p A' \
    'declare -- A="0"'
check 'readonly in command eval' 'A=1 command eval "readonly A=2; export A=4; printenv A"; echo "[$A]"; A=3; echo $A' \
    '2
[]
3'
check 'export of a declared local in command eval' 'f() { declare -x B; B=w command eval "export B"; printenv B; }; f; echo "[${B-unset}]"' \
    '[unset]'
check 'a local in command eval' 'f() { A=x command eval "local A=3; export A"; printenv A; }; f; echo "[${A-unset}]"' \
    '[unset]'
check_bash 'export in eval' 'A=0; A=5 eval "export A=6; printenv A"; declare -p A' \
    '6
declare -- A="0"'
check_bash 'export without a value in eval' 'A=5 eval "export A"; echo "[${A-unset}]"; printenv A' \
    '[unset]'
check_bash 'readonly in eval' 'A=0; A=5 eval "readonly A=6"; A=1; declare -p A' \
    'declare -- A="1"'
check_bash 'export in source' 'A=0; A=5 . /dev/stdin <<<"export A=6"; declare -p A' \
    'declare -- A="0"'
check_bash 'export in eval in a function' 'A=0; f() { A=5 eval "export A=6"; echo $A; printenv A; }; f; declare -p A' \
    '0
declare -- A="0"'
check_bash 'a local in eval' 'f() { A=b eval "local A=3"; echo "$A"; }; A=5 f; echo "[${A-unset}]"' \
    '5
[unset]'
check_bash 'a local in eval hides an older local' 'f() { local A=1; A=b eval "local A=3; echo \$A"; declare -p A; }; f' \
    '3
declare -- A="1"'
check_bash 'a readonly local in eval' 'f() { A=b eval "local -r A=2"; A=4; declare -p A; }; A=5 f; A=1; echo $A' \
    'declare -x A="4"
1'
check_bash 'an integer local in eval' 'f() { A=b eval "local -i A=2+2"; A=4+4; declare -p A; }; A=5 f' \
    'declare -x A="4+4"'
check_bash 'a local array in eval' 'f() { A=b eval "local -a A=(1 2); local B=4"; declare -p A B; }; A=5 f' \
    'declare -x A="5"
declare -- B="4"'
check_bash 'a local name reference in eval' 'f() { A=b eval "local -n A=Z"; declare -p A; }; A=5 f' \
    'declare -x A="5"'
check 'another local in eval' 'f() { A=b eval "local -x B=2"; printenv B; }; f' \
    '2'
check_bash 'the environment after a local in eval' 'export A=0; f() { A=b eval "local A=3; printenv A"; printenv A; }; f; printenv A' \
    '3
0
0'
check_bash 'unset of a local in eval' 'f() { A=b eval "local A=3; unset A; echo [\$A]"; echo $A; }; A=5 f' \
    '[]
5'
check_bash 'unset of a local of eval in a nested function' 'f() { A=5 eval '\''local A=4; g; echo "<$A>"'\''; echo "($A)"; }; g() { unset A; echo "[$A]"; }; A=1 f' \
    '[1]
<1>
(1)'
check 'a declaration with a prefix in eval' 'f() { A=b eval '\''A=c local -r A; local B=2'\''; echo "($A$B)"; }; f; A=2; echo $A' \
    '(c2)
2'
check 'declare -x in eval keeps the last value' 'A=0; A=5 eval "declare -x A=6; A=7"; declare -p A' \
    'declare -x A="7"'
check 'declare -x in two levels of eval' 'A=0; A=4 eval '\''A=5 eval "declare -x A=6"; echo $A'\''; declare -p A' \
    '6
declare -x A="6"'
check 'declare -x of an array in eval' 'A=5 eval '\''declare -x A; A=(1 2)'\''; declare -p A' \
    'declare -ax A=([0]="1" [1]="2")'
check 'declare -r in command eval' 'A=0; A=5 command eval "declare -r A=6"; declare -p A' \
    'declare -rx A="6"'
check 'declare +x after declare -x in eval' 'A=0; A=4 eval '\''declare -x A=6; declare +x A'\''; declare -p A' \
    'declare -- A="6"'
check 'unset after declare -x in eval' 'A=0; A=4 eval '\''declare -x A=6; unset A; A=9; echo $A'\''; declare -p A' \
    '9
declare -- A="9"'
check_bash 'declare -x in a function in eval' 'A=0; f() { A=4 eval '\''declare -x A=6; echo $A'\''; echo $A; }; f; declare -p A' \
    '6
0
declare -- A="0"'
check 'export with the builtin command and eval' 'A=0; A=5 builtin eval "export A=6"; declare -p A' \
    'declare -x A="6"'
check 'export with the builtin command' 'A=0; A=5 builtin command export A; declare -p A' \
    'declare -x A="5"'

# A failed first assignment in a declaration does not leave a name reference with attributes.
check 'declare -gi with a reference without a target' 'declare -n V; declare -gi V=2+3; echo $?; declare -p V' \
    '1'
check 'declare -i with a reference without a target' 'declare -n V; declare -i V=W; echo $?; V=4+4; declare -p V' \
    '1
declare -- V="4+4"'
check 'declare -x with a reference without a target' 'declare -n V; declare -x V=2+3; echo $?; V=5; declare -p V' \
    '1
declare -- V="5"'
check 'declare with a valid first target' 'declare -n V; declare V=W; echo $?; W=3; echo $V; declare -p V' \
    '0
3
declare -n V="W"'
check 'declare with a valid target and a local reference' 'f() { local -n V; local V=W; W=3; echo $V; }; f; echo $W' \
    '3
3'
check 'local -i with a local reference without a target' 'f() { local -n V; local -i V=2+3; echo $?; declare -p V; }; f; echo "[${V-unset}]"' \
    '1
declare -n V
[unset]'
check 'declare continues with the next operand' 'declare -n V; declare -i V=2+3 U=4; echo $?; declare -p U' \
    '1
declare -i U="4"'
check 'readonly with a reference without a target' 'declare -n V; readonly V=2+3; echo $?; declare -p V' \
    '1
declare -n V'

# declare -a changes the variable behind its own prefix.
check 'declare -a with a value' 'A=1; A=x declare -a A=1+1; declare -p A' \
    'declare -a A=([0]="1+1")'
check 'command declare -a with a value' 'A=1; A=x command declare -a A=3; declare -p A' \
    'declare -a A=([0]="3")'
check 'declare with an element' 'A=1; A=x declare '\''A[2]=3'\''; declare -p A' \
    'declare -a A=([0]="1" [2]="3")'
check 'declare -a with an element' 'A=1; A=x declare -a '\''A[2]=3'\''; declare -p A' \
    'declare -a A=([0]="1" [2]="3")'
check 'declare -a with +=' 'A=1; A=x declare -a A+=3; declare -p A' \
    'declare -a A=([0]="13")'
check 'declare -a of an exported variable' 'export A=1; A=x declare -a A=3; declare -p A; echo "$(printenv A)"' \
    'declare -ax A=([0]="3")'
check 'declare -a of an old array' 'A=(1 2); A=x declare -a A=3; declare -p A' \
    'declare -a A=([0]="3" [1]="2")'
check 'declare -a without a value' 'A=1; A=x declare -a A; declare -p A' \
    'declare -- A="1"'
check 'declare -A with a value' 'A=1; A=x declare -A A=3; declare -p A' \
    'declare -- A="1"'
check 'declare -a without an old variable' 'A=x declare -a A=3; echo "[${A-unset}]"' \
    '[unset]'
check 'declare -a in a function with its own prefix' 'f() { A=x declare -a A=3; declare -p A; }; A=1; f; declare -p A' \
    'declare -ax A=([0]="3")
declare -- A="1"'
check 'another prefix of the same command stays' 'A=1 B=2; A=x B=y declare -a A=3; declare -p A B' \
    'declare -a A=([0]="3")
declare -- B="2"'

# A failed assignment does not stop the export of a readonly variable.
check 'export of a readonly variable' 'declare -r A=1; export A=2; echo $?; declare -p A; printenv A' \
    '1
declare -rx A="1"
1'
check 'export += of a readonly variable' 'declare -r A=1; export A+=2; echo $?; declare -p A' \
    '1
declare -rx A="1"'
check 'export of a readonly variable and another one' 'declare -r A=1; export A=2 B=3; echo $?; printenv A; printenv B' \
    '1
1
3'
check 'export -n of a readonly variable' 'declare -rx A=1; export -n A=2; echo $?; declare -p A' \
    '1
declare -r A="1"'
check 'export of a readonly local' 'f() { local -r A=1; export A=2; printenv A; }; f; echo "$(printenv A)"' \
    '1'
check 'export of a readonly array' 'declare -ar A=(1); export A=2; echo $?; declare -p A' \
    '1
declare -arx A=([0]="1")'
check 'export of a readonly variable without a value' 'declare -r A; export A=2; echo $?; declare -p A' \
    '1
declare -rx A'
check 'declare -x of a readonly variable' 'declare -r A=1; declare -x A=2; echo $?; declare -p A' \
    '1
declare -r A="1"'
check 'export through a reference to a readonly variable' 'declare -n V=A; declare -r A=1; export V=2; echo $?; declare -p A' \
    '1
declare -rx A="1"'

# A prefix gives a computed variable a plain value for the command.
check 'RANDOM in eval' 'RANDOM=5 eval '\''echo $RANDOM $RANDOM $((RANDOM+1)) "${RANDOM:0:1}"'\''' \
    '5 5 6 5'
check 'RANDOM in a function' 'g() { echo $RANDOM; }; f() { g; echo $RANDOM; RANDOM=7; echo $RANDOM; }; RANDOM=5 f' \
    '5
5
7'
check 'SECONDS in a function' 'f() { echo $SECONDS; SECONDS=90; echo $SECONDS; }; SECONDS=abc f; [ $SECONDS -lt 50 ]; echo $?' \
    'abc
90
0'
check 'SECONDS in eval' 'SECONDS=50 eval '\''echo $SECONDS'\''' \
    '50'
check 'LINENO and BASHPID in a function' 'f() { echo $LINENO $BASHPID; }; LINENO=77 BASHPID=5 f; [ $BASHPID = 5 ]; echo $? $LINENO' \
    '77 5
1 1'
check 'the clocks in a function' 'f() { echo $EPOCHSECONDS $EPOCHREALTIME $SRANDOM; }; EPOCHSECONDS=5 EPOCHREALTIME=6 SRANDOM=7 f; [ $EPOCHSECONDS = 5 ]; echo $?' \
    '5 6 7
1'
check 'the state of the shell in a function' 'f() { echo $BASH_SUBSHELL $HISTCMD $BASH_COMMAND "$DIRSTACK"; }; BASH_SUBSHELL=5 HISTCMD=3 BASH_COMMAND=c DIRSTACK=d f; echo $BASH_SUBSHELL' \
    '5 3 c d
0'
check 'unset shows the computed variable again' 'f() { unset EPOCHSECONDS; [ "$EPOCHSECONDS" -gt 5 ]; echo $?; }; EPOCHSECONDS=5 f' \
    '0'
check 'a local of a computed variable with a prefix' 'f() { local SECONDS; echo "[$SECONDS]"; }; SECONDS=70 f; [ $SECONDS -lt 50 ]; echo $?' \
    '[70]
0'
check 'two levels of prefixes' 'f() { SECONDS=60 g; echo $SECONDS; }; g() { echo $SECONDS; }; SECONDS=70 f; [ $SECONDS -lt 50 ]; echo $?' \
    '60
70
0'
check 'set lists the plain value' 'f() { set | grep "^SECONDS="; }; SECONDS=70 f' \
    'SECONDS=70'

# A listing does not show the prefix of its own command.
check_bash 'export -p with a prefix' 'export A=1; A=5 export -p | grep " A="' \
    'declare -x A="1"'
check_bash 'export -p with a new name' 'A=5 export -p | grep -c " A="' \
    '0'
check_bash 'command export -p with a prefix' 'A=5 command export -p | grep -c " A="' \
    '0'
check_bash 'export without operands' 'A=5 export | grep -c " A="' \
    '0'
check 'declare -x with a prefix' 'export A=1; A=5 declare -x | grep " A="' \
    'declare -x A="1"'
check 'declare -xp with a prefix' 'A=5 declare -xp | grep -c " A="' \
    '0'
check 'declare with a prefix' 'A=5 declare | grep -c "^A="' \
    '0'
check_bash 'set with a prefix' 'A=1; A=5 set | grep "^A="' \
    'A=1'
check 'readonly -p with a prefix' 'readonly B=1; A=5 readonly -p | grep -c " A="' \
    '0'
check 'declare -p NAME with a prefix' 'A=5 declare -p A' \
    'declare -x A="5"'
check_bash 'export -p in eval' 'A=5 eval "export -p" | grep " A="' \
    'declare -x A="5"'
check_bash 'export -p in a function' 'f() { export -p | grep " A="; }; A=5 f' \
    'declare -x A="5"'
check_bash 'the variable after a listing' 'A=1; A=5 declare -x >/dev/null; declare -p A; A=5 set >/dev/null; echo $A' \
    'declare -- A="1"
1'

# A persistent prefix uses the attributes of the variable.
check 'an integer with a prefix of export' 'declare -i V=1; V=2+3 export V; declare -p V; printenv V' \
    'declare -ix V="5"
5'
check 'an integer with a prefix of readonly' 'declare -i V=1; V=2+3 readonly V; echo $V' \
    '5'
check 'an integer with a prefix and a redirection' 'declare -i V=1; V=2+3 export V >/dev/null; echo $V' \
    '5'
check 'an integer local with a prefix of export' 'f() { local -i V=1; V=2+3 export V; declare -p V; }; f' \
    'declare -ix V="5"'
check 'an uppercase variable with a prefix of export' 'declare -u V=a; V=bc export V; declare -p V' \
    'declare -xu V="BC"'
check 'a bad integer with a prefix of export' 'declare -i V=1; V=1/0 export V; echo next' \
    ''

# The first target of a reference goes to the function that has the reference.
check 'a first target from a nested function' 'f() { local -n V; g; echo "[$V]"; }; g() { V=W; }; W=5; f' \
    '[5]'
check 'a first target with += from a nested function' 'f() { local -n V; g; echo "[$V]"; }; g() { V+=W; }; W=5; f' \
    '[5]'
check 'the declaration after a first target from a nested function' 'f() { local -n V; g; declare -p V; }; g() { V=W; }; f' \
    'declare -n V="W"'
check 'a first target from export in a nested function' 'f() { local -n V; g; echo "[$V]"; }; g() { export V=W; }; W=5; f' \
    '[5]'
check 'a first target from readonly in a nested function' 'f() { local -n V; g; echo "[$V]"; }; g() { readonly V=W; }; W=5; f' \
    '[5]'
check 'a first target from read in a nested function' 'f() { local -n V; g; echo "[$V]"; }; g() { read V <<<W; }; W=5; f' \
    '[5]'
check 'a first target from printf in a nested function' 'f() { local -n V; g; echo "[$V]"; }; g() { printf -v V W; }; W=5; f' \
    '[5]'
check 'an assignment after a first target from a nested function' 'f() { local -n V; g; V=9; echo "[$W]"; }; g() { V=W; }; f' \
    '[9]'
check 'a first target from two function levels' 'f() { local -n V; g; echo "[$V]"; }; g() { h; }; h() { V=W; }; W=5; f' \
    '[5]'
check 'a first target in the nearest reference' 'f() { local -n V; g; declare -p V; }; g() { local -n V; h; declare -p V; }; h() { V=W; }; f' \
    'declare -n V="W"
declare -n V'
check 'a first target that is a local of the nested function' 'f() { local -n V; g W; echo "$V"; }; g() { local W=2; V=$1; echo "$V"; }; W=5; f' \
    '2
5'
check 'a first target for an element from a nested function' 'f() { local -n V; g; V=7; echo "${A[*]}"; }; g() { V="A[1]"; }; A=(1 2); f' \
    '1 7'
check 'a first target for an exported local reference' 'f() { local -nx V; g; printenv V; }; g() { V=W; }; f' \
    'W'
check 'a first target for an exported global reference' 'declare -nx V; f() { V=W; }; f; declare -p V; printenv V' \
    'declare -nx V="W"
W'

# A prefix takes the place of a reference without a target.
check 'a prefix for a function and a local reference' 'f() { local -n V; V=Q g; declare -p V; }; g() { echo "[$V]"; V=W; echo "[$V]"; }; f' \
    '[Q]
[W]
declare -n V'
check 'a prefix for a function and a global reference' 'declare -n V; g() { echo "[$V]"; V=W; echo "[$V]"; }; V=Q g; declare -p V' \
    '[Q]
[W]
declare -n V'
check 'a prefix for a builtin and a reference' 'f() { local -n V; V=Q read V <<<W; declare -p V; }; f' \
    'declare -n V'
check 'a prefix for an integer reference' 'declare -in V; f() { V=1+1; echo $V; }; V=Q f; declare -p V' \
    '1+1
declare -in V'
check 'a prefix for declare -g and a reference' 'declare -n V; f() { declare -g V=W; echo "[$V]"; }; V=Q f; declare -p V' \
    '[Q]
declare -n V="W"'
check 'export with a target and a prefix for a reference' 'declare -n V; V=Q command export V=R; declare -p V; printenv V' \
    'declare -n V="R"'
check 'readonly with a target and a prefix for a reference' 'f() { local -n V; V=Q command readonly V=R; declare -p V; }; f' \
    'declare -n V="R"'
check 'export with a value that is not a target' 'declare -n V; V=Q command export V=1x; echo $?; declare -p V' \
    '1
declare -n V'
check 'readonly with a value that is not a target' 'declare -n V; V=Q command readonly V=1x; echo $?; declare -p V' \
    '1
declare -n V'
check 'export -n with a target and a prefix for a reference' 'declare -n V; V=Q command export -n V=R; echo $?; declare -p V' \
    '0
declare -n V="R"'
check 'two operands for a reference with a prefix' 'declare -n V; V=Q command export V=R V; declare -p V' \
    'declare -n V="R"'
check 'declare -x in eval with a prefix that is not a target' 'declare -n V; V=1x command eval "declare -x V"; declare -p V' \
    'declare -n V'
check 'declare -r in eval with a prefix that is not a target' 'declare -n V; V=1x command eval "declare -r V"; V=W; declare -p V' \
    'declare -n V="W"'
check 'declare -x in eval with a prefix for a reference' 'declare -n V; V=Q command eval "declare -x V"; declare -p V' \
    'declare -nx V="Q"'
check 'declare -g with a value that is not a target behind a prefix' 'declare -n V; f() { declare -g V=1x; echo $?; }; V=Q f; echo "${V-unset}"; declare -p V' \
    '1
unset'
check 'declare -gi behind a prefix for a reference' 'declare -n V; f() { declare -gi V=3; echo $?; }; V=Q f; declare -p V' \
    '1'
# export with a name reference and no value does not change the variable behind the prefix.
check 'export of a reference with its own prefix' 'declare -n V=W; W=1; V=x command export V; declare -p V W; printenv W' \
    'declare -n V="W"
declare -- W="1"'
check 'export of a reference with a prefix of the target' 'declare -n V=W; W=1; W=x command export V; declare -p W' \
    'declare -- W="1"'
check 'export of a reference to an exported variable' 'declare -n V=W; export W=1; V=x builtin export V; declare -p W; printenv W' \
    'declare -x W="1"
1'
check 'export of a reference to an unset variable' 'declare -n V=W; V=x command export V; echo "${W-unset}"' \
    'unset'
check 'export of a reference to a reference' 'declare -n V=W X=V; W=1; X=x command export X; declare -p W' \
    'declare -- W="1"'
check 'export of a reference to an array' 'declare -n V=A; A=(1 2); V=x command export V; declare -p A' \
    'declare -a A=([0]="1" [1]="2")'
check 'export of a reference to a local' 'f() { local W=1; local -n V=W; V=x command export V; declare -p W; }; f' \
    'declare -- W="1"'
check 'export of a reference to a local of the caller' 'f() { local W=1; local -n V=W; g; declare -p W; }; g() { V=x command export V; }; f' \
    'declare -- W="1"'
check 'export of a reference and of another prefix' 'declare -n V=W; W=1; V=x U=5 command export V U; declare -p W U' \
    'declare -- W="1"
declare -x U="5"'
check 'export of a reference and of its target' 'declare -n V=W; W=1; V=x command export V W; declare -p W' \
    'declare -x W="x"'
check_bash 'export of a reference without the builtin command' 'declare -n V=W; W=1; V=x export V; declare -p W' \
    'declare -- W="1"'

# An array takes the place of a reference without a target. An element needs declare.
check 'an array assignment to a reference' 'declare -n V; V=(1 2); echo $?; declare -p V' \
    '0
declare -a V=([0]="1" [1]="2")'
check 'an array assignment with += to a reference' 'declare -n V; V+=(1 2); echo $?; declare -p V' \
    '0
declare -a V=([0]="1" [1]="2")'
check 'declare of an array for a reference' 'declare -n V; declare V=(1 2); echo $?; declare -p V' \
    '0
declare -a V=([0]="1" [1]="2")'
check 'declare of an element for a reference' 'declare -n V; declare "V[1]=2"; echo $?; declare -p V' \
    '0
declare -a V=([1]="2")'
check 'declare += of an element for a reference' 'declare -n V; declare "V[1]+=2"; echo $?; declare -p V' \
    '0
declare -a V=([1]="2")'
check 'declare -i of an element for a reference' 'declare -n V; declare -i "V[1]=1+1"; echo $?; declare -p V' \
    '0
declare -ai V=([1]="2")'
check 'declare -g of an element for a reference' 'declare -n V; f() { declare -g "V[1]=2"; }; f; declare -p V' \
    'declare -a V=([1]="2")'
check 'declare of an element for a reference to a reference' 'declare -n V; declare -n R=V; declare "R[1]=2"; declare -p V R' \
    'declare -n V
declare -a R=([1]="2")'
check 'declare -a with a value for a reference' 'declare -n V; declare -a V=3; echo $?; declare -p V' \
    '0
declare -a V=([0]="3")'
check 'declare -A with a value for a reference' 'declare -n V; declare -A V=3; echo $?; declare -p V' \
    '0
declare -A V=([0]="3" )'
check 'declare -ga with a value for a reference' 'declare -n V; f() { declare -ga V=3; }; f; declare -p V' \
    'declare -a V=([0]="3")'
check 'readonly with an array for a reference' 'declare -n V; readonly V=(1 2); echo $?; declare -p V' \
    '0
declare -ar V=([0]="1" [1]="2")'
check 'export with an array for a reference' 'declare -n V; export V=(1 2); echo $?; declare -p V' \
    '0
declare -ax V=([0]="1" [1]="2")'
check 'export -n with an array for a reference' 'declare -n V; export -n V=(1 2); echo $?; declare -p V' \
    '0
declare -a V=([0]="1" [1]="2")'
check 'an array assignment to an exported reference' 'declare -nx V; V=(1 2); declare -p V' \
    'declare -ax V=([0]="1" [1]="2")'
check 'an array assignment through two references' 'declare -n V; declare -n R=V; R=(1 2); declare -p V R' \
    'declare -a V=([0]="1" [1]="2")
declare -n R="V"'
check 'an array assignment to a reference of a caller' 'f() { local -n V; g; declare -p V; }; g() { V=(1 2); }; f; echo "${V-unset}"' \
    'declare -a V=([0]="1" [1]="2")
unset'
check 'an array assignment to a global reference in a function' 'f() { V=(1 2); }; declare -n V; f; declare -p V' \
    'declare -a V=([0]="1" [1]="2")'
check 'mapfile with a local reference' 'f() { local -n V; mapfile -t V <<<W; declare -p V; }; f' \
    'declare -a V=([0]="W")'
check 'mapfile with a reference of a caller' 'f() { local -n V; g; declare -p V; }; g() { mapfile -t V <<<W; }; f' \
    'declare -a V=([0]="W")'
check 'read -a with a local reference' 'f() { local -n V; read -a V <<<"x y"; declare -p V; }; f' \
    'declare -a V=([0]="x" [1]="y")'
check 'read -a with a reference of a caller' 'f() { local -n V; g; declare -p V; }; g() { read -a V <<<"x y"; }; f' \
    'declare -a V=([0]="x" [1]="y")'
check 'an element assignment to a reference' 'declare -n V; V[1]=2; echo no' \
    ''
check 'an element assignment with += to a reference' 'declare -n V; V[1]+=2; echo no' \
    ''
check 'an element assignment to a reference in eval' 'declare -n V; eval "V[1]=2; echo no"; echo after; declare -p V' \
    'after
declare -n V'
check 'an element assignment to a reference in a subshell' 'declare -n V; (V[1]=2; echo no); echo $?' \
    '1'
check 'an element assignment through two references' 'declare -n V; declare -n R=V; R[1]=2; echo no' \
    ''
check 'a default value for an element of a reference' 'declare -n V; : ${V[1]=2}; echo no' \
    ''
check 'read with an element of a reference' 'declare -n V; read "V[1]" <<<W; echo $?; declare -p V' \
    '1
declare -n V'
check 'printf -v with an element of a reference' 'declare -n V; printf -v "V[1]" W; echo $?; declare -p V' \
    '1
declare -n V'
check 'arithmetic with an element of a reference' 'declare -n V; (( V[1]=2 )); echo $?; declare -p V' \
    '0
declare -n V'
check 'export of an array for a local reference' 'f() { local -n V; export V=(1 2); echo $?; declare -p V; }; f; declare -p V' \
    '0
declare -n V
declare -a V=([0]="1" [1]="2")'
check 'readonly of an array for a local reference' 'f() { local -n V; readonly V=(1 2); echo $?; declare -p V; }; f; declare -p V' \
    '0
declare -n V
declare -a V=([0]="1" [1]="2")'
check 'readonly of a reference without a target' 'declare -n V; readonly V; echo $?; declare -p V' \
    '0
declare -n V'
check 'declare -n with an array' 'declare -n V; declare -n V=(a b); echo $?; declare -p V' \
    '1
declare -a V=([0]="a" [1]="b")'
check 'declare -n of an array' 'a=(x y); declare -n a; echo $?; declare -p a' \
    '1
declare -a a=([0]="x" [1]="y")'
check 'declare -n of a map with a target' 'declare -A a=([k]=x); declare -n a=b; echo $?; declare -p a' \
    '1
declare -A a=([k]="x" )'
check 'local -n of a local array' 'f() { local a=(x y); local -n a=b; echo $?; declare -p a; }; f' \
    '1
declare -a a=([0]="x" [1]="y")'
check 'local -n with the name of a global array' 'a=(x y); f() { local -n a=b; a=3; }; f; declare -p a b' \
    'declare -a a=([0]="x" [1]="y")
declare -- b="3"'

check 'readonly -A of a map for a local reference' 'f() { local -n V; readonly -A V=([a]=1); declare -p V; }; f; declare -p V' \
    'declare -n V
declare -A V=([a]="1" )'
check 'export of an array for a reference of a caller' 'f() { local -n V; g; }; g() { export V=(1 2); }; f; declare -p V' \
    'declare -a V=([0]="1" [1]="2")'
check 'an array assignment with += to an exported reference' 'declare -nx V; V+=(1 2); declare -p V' \
    'declare -ax V=([0]="1" [1]="2")'
check 'declare of an element for an exported reference' 'declare -nx V; declare "V[1]=2"; declare -p V' \
    'declare -ax V=([1]="2")'
check 'mapfile -O with an exported reference' 'declare -nx V; mapfile -t -O 1 V <<<a; declare -p V' \
    'declare -ax V=([1]="a")'
check 'declare -a for an exported reference' 'declare -nx V; declare -a V=(1 2); declare -p V' \
    'declare -a V=([0]="1" [1]="2")'
check 'declare -a with a value for an integer reference' 'declare -in V; declare -a V=3; declare -p V' \
    'declare -a V=([0]="3")'
check 'declare -a with a value for a reference to a reference' 'declare -n V; declare -n R=V; declare -a R=3; declare -p V R' \
    'declare -n V
declare -a R=([0]="3")'
check 'declare -ga with an array for a reference to a reference' 'declare -n V; declare -n R=V; f() { declare -ga R=(1 2); }; f; declare -p V R' \
    'declare -n V
declare -a R=([0]="1" [1]="2")'
check 'declare -a for a reference to a reference' 'declare -n V; declare -n R=V; declare -a R; declare -p V R' \
    'declare -n V
declare -a R'
check 'declare -gA with a value behind a prefix' 'declare -n V; f() { declare -gA V=3; }; V=Q f; declare -p V' \
    'declare -A V=([0]="3" )'
check 'readonly of a reference with its own prefix' 'declare -n V; V=Q readonly V; V=Z; declare -p V' \
    'declare -nrx V="Q"'
check 'readonly of a reference with an invalid prefix' 'declare -n V; V=9x command readonly V; echo $?; declare -p V' \
    '0
declare -n V'
check 'readonly of a reference behind another reference with a prefix' 'declare -n V; declare -n U=V; V=Q command readonly U; declare -p V U' \
    'declare -n V
declare -n U="V"'
check 'readonly of a reference to a reference with its own prefix' 'declare -n V; declare -n U=V; U=Q command readonly U; declare -p V U' \
    'declare -n V
declare -n U="V"'
check 'readonly of a reference with a quoted prefix value' 'declare -n V; V=" Q " command readonly V; echo $?; declare -p V' \
    '0
declare -n V'
check 'mapfile -O with a reference of a caller' 'f() { local -n V; g; declare -p V; }; g() { mapfile -t -O 2 V <<<W; echo $?; }; f' \
    '0
declare -a V=([2]="W")'
check 'readarray -O with a reference two levels above' 'f() { local -n V; g; declare -p V; }; g() { h; }; h() { readarray -t -O 1 V <<<W; }; f' \
    'declare -a V=([1]="W")'
check 'mapfile -O with a local of a caller' 'f() { local V=x; g; declare -p V; }; g() { mapfile -t -O 1 V <<<W; }; f' \
    'declare -a V=([0]="x" [1]="W")'
check 'export += of an array for a local reference' 'f() { local -n V; g; export V+=(1 2); }; g() { declare -ga V=(8 9); }; f; declare -p V' \
    'declare -a V=([0]="1" [1]="2")'
check 'export of an array for a local reference to a reference' 'f() { local -n V; local -n R=V; export R=(1 2); }; f; declare -p R; echo "${V-unset}"' \
    'declare -a R=([0]="1" [1]="2")
unset'
check 'a new array target for a local reference' 'A=(1 2); B=(3 4); f() { local x; for x in A B; do local -n r=$x; echo "${r[0]}"; done; }; f' \
    '1
3'
check 'a new map target for a local reference' 'declare -A A=([k]=1) B=([k]=2); f() { local x; for x in A B; do declare -n r=$x; echo "${r[k]}"; done; }; f' \
    '1
2'
check 'a new local array target for a local reference' 'f() { local -a A=(1 2) B=(3 4); local -n r=A; local -n r=B; r[0]=9; declare -p A B; }; f' \
    'declare -a A=([0]="1" [1]="2")
declare -a B=([0]="9" [1]="4")'
check_bash 'export of an array behind two references with a prefix' 'declare -n V; declare -n R=V; V=Q export R=(1 2); declare -p V' \
    'declare -a V=([0]="1" [1]="2")'
check_bash 'export of an array through a reference with a prefix' 'V=(7 8); declare -n R=V; V=Q export R=(5 6); declare -p V' \
    'declare -a V=([0]="5" [1]="6")'
check 'export of an array behind two references in a function' 'declare -n V; declare -n R=V; f() { export R=(1 2); }; f; declare -p V R' \
    'declare -n V
declare -ax R=([0]="1" [1]="2")'
check 'readonly of an array for an exported reference in a function' 'declare -nx V; f() { readonly V=(1 2); }; f; declare -p V' \
    'declare -ar V=([0]="1" [1]="2")'

# The messages tell the user why a reference changed or why an assignment failed.
check_message() {
    for dialect in cjsh bash; do
        OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" -c "$1" 2>&1 >/dev/null </dev/null)
        case $OUT in
            *"$2"*)
                echo "PASS: message of $1 ($dialect)"
                TESTS_PASSED=$((TESTS_PASSED + 1)) ;;
            *)
                echo "FAIL: message of $1 ($dialect, got '$OUT')"
                TESTS_FAILED=$((TESTS_FAILED + 1)) ;;
        esac
    done
}
check_message 'declare -n V; V=(1 2)' 'warning: V: removing nameref attribute'
check_message 'declare -n V; declare "V[1]=2"' 'warning: V: removing nameref attribute'
check_message 'declare -n V; V[1]=2' 'name reference has no target'
check_message 'declare -n V; (( V[1]=2 ))' 'name reference has no target'
check_message 'declare -n V; readonly V' 'name reference has no target'
check_message 'a=(x y); declare -n a' 'a name reference cannot be an array'

check 'declare -n of an array with its own prefix' 'a=(1 2); a=Q declare -n a=b; echo $?; declare -p a' \
    '0
declare -a a=([0]="1" [1]="2")'
check 'local -n with its own prefix and the name of a global array' 'a=(1 2); f() { a=Q declare -n a=b; declare -p a; }; f' \
    'declare -nx a="b"'
check 'an array for a reference with its own prefix' 'declare -n V; V=Q declare V=(1 2); declare -p V' \
    'declare -a V=([0]="1" [1]="2")'
# export with a name reference and no value does not change the variable behind the prefix.
check 'export of a reference with its own prefix' 'declare -n V=W; W=1; V=x command export V; declare -p V W; printenv W' \
    'declare -n V="W"
declare -- W="1"'
check 'export of a reference with a prefix of the target' 'declare -n V=W; W=1; W=x command export V; declare -p W' \
    'declare -- W="1"'
check 'export of a reference to an exported variable' 'declare -n V=W; export W=1; V=x builtin export V; declare -p W; printenv W' \
    'declare -x W="1"
1'
check 'export of a reference to an unset variable' 'declare -n V=W; V=x command export V; echo "${W-unset}"' \
    'unset'
check 'export of a reference to a reference' 'declare -n V=W X=V; W=1; X=x command export X; declare -p W' \
    'declare -- W="1"'
check 'export of a reference to an array' 'declare -n V=A; A=(1 2); V=x command export V; declare -p A' \
    'declare -a A=([0]="1" [1]="2")'
check 'export of a reference to a local' 'f() { local W=1; local -n V=W; V=x command export V; declare -p W; }; f' \
    'declare -- W="1"'
check 'export of a reference to a local of the caller' 'f() { local W=1; local -n V=W; g; declare -p W; }; g() { V=x command export V; }; f' \
    'declare -- W="1"'
check 'export of a reference and of another prefix' 'declare -n V=W; W=1; V=x U=5 command export V U; declare -p W U' \
    'declare -- W="1"
declare -x U="5"'
check 'export of a reference and of its target' 'declare -n V=W; W=1; V=x command export V W; declare -p W' \
    'declare -x W="x"'
check_bash 'export of a reference without the builtin command' 'declare -n V=W; W=1; V=x export V; declare -p W' \
    'declare -- W="1"'

# Bash loses the written value in these cases. cjsh keeps it on purpose.
check 'declare -g of an element for a reference behind a prefix' 'declare -n V; f() { declare -g "V[1]=2"; }; V=Q f; declare -p V' \
    'declare -a V=([1]="2")'
check 'declare -ga with a value behind a prefix' 'declare -n V; f() { declare -ga V=3; }; V=Q f; declare -p V' \
    'declare -a V=([0]="3")'
check 'declare -r of an element for a reference' 'declare -n V; declare -r "V[1]=2"; declare -p V' \
    'declare -ar V=([1]="2")'
check 'declare of an element for a reference with its own prefix' 'declare -n V; V=Q declare "V[1]=2"; declare -p V' \
    'declare -a V=([1]="2")'
check 'declare -a with a value for a reference with its own prefix' 'declare -n V; V=Q declare -a V=3; declare -p V' \
    'declare -a V=([0]="3")'
check 'export keeps the value of a reference with its own prefix' 'declare -n V=W; W=1; V=2 command export V=3; declare -p W' \
    'declare -x W="3"'
check 'declare -g changes the array behind a prefix' 'A=(5 6); f() { declare -g A=7; echo $A; }; A=5 f; declare -p A' \
    '5
declare -a A=([0]="7" [1]="6")'
check 'declare -ax keeps its value behind its own prefix' 'A=1; A=x declare -ax A=3; declare -p A' \
    'declare -ax A=([0]="3")'
check 'a value for a local array keeps the other elements' 'f() { local -a A=(7 8); A=1 local A=3; declare -p A; }; f' \
    'declare -a A=([0]="3" [1]="8")'
check 'a readonly value for a local array' 'f() { local -a A=(7 8); A=1 local -r A=3; declare -p A; }; f' \
    'declare -ar A=([0]="3" [1]="8")'
check 'a value for a local associative array' 'f() { local -A A=([k]=v); A=1 local A=3; echo "${A[k]}${A[0]}"; }; f' \
    'v3'
check 'a value over the array of a caller' 'g() { local -a A=(7 8); f; declare -p A; }; f() { A=1 local A=3; echo "$A"; }; g' \
    '3
declare -a A=([0]="7" [1]="8")'
check 'declare of an element keeps an associative array' 'declare -A A=([k]=v); A=x declare "A[j]=3"; echo "${A[k]}${A[j]}"' \
    'v3'
check 'declare -ar keeps its value behind its own prefix' 'A=1; A=x declare -ar A=3; declare -p A' \
    'declare -ar A=([0]="3")'
check 'declare -ai evaluates its value behind its own prefix' 'A=1; A=x declare -ai A=1+1; declare -p A' \
    'declare -ai A=([0]="2")'
check 'declare keeps a local array behind its own prefix' 'f() { local -a A=(7 8); A=1 declare A; declare -p A; }; f' \
    'declare -a A=([0]="7" [1]="8")'
check 'declare keeps a local associative array behind its own prefix' 'f() { local -A A=([k]=v); A=1 declare A; declare -p A; }; f' \
    'declare -A A=([k]="v" )'
check 'an exported value for a local array' 'f() { local -a A=(7 8); A=1 declare -x A=3; declare -p A; }; f' \
    'declare -ax A=([0]="3" [1]="8")'
check 'declare -gi changes the array behind a prefix' 'A=(1 2); f() { declare -gi A=3+4; }; A=5 f; declare -p A' \
    'declare -ai A=([0]="7" [1]="2")'
check 'declare -g += changes the array behind a prefix' 'A=(1 2); f() { declare -g A+=7; }; A=5 f; declare -p A' \
    'declare -a A=([0]="17" [1]="2")'

# declare -g sets the clock or the generator, not a plain global.
check 'declare -g of a clock behind a prefix of a function' 'f() { declare -g SECONDS=90; echo $SECONDS; }; SECONDS=70 f; echo $((SECONDS>=90))' \
    '70
1'
check 'a value with += for a local array' 'f() { local -a A=(7 8); A=1 local A+=3; declare -p A; }; f' \
    'declare -a A=([0]="73" [1]="8")'
check 'an array value through a reference with its own prefix' 'declare -n V=W; W=1; V=x declare -a V=3; declare -p W' \
    'declare -a W=([0]="3")'
check 'declare -g of a clock with its own prefix' 'f() { SECONDS=70 declare -g SECONDS=90; echo $((SECONDS>=90)); }; f; echo $((SECONDS>=90))' \
    '1
1'
check 'declare -g of a clock in eval' 'SECONDS=70 command eval '\''declare -g SECONDS=90; echo $SECONDS'\''; echo $((SECONDS>=90))' \
    '70
1'
check 'declare -g of a clock with a local' 'f() { local SECONDS=3; declare -g SECONDS=90; echo $((SECONDS>=3)); }; SECONDS=70 f; echo $((SECONDS>=90))' \
    '1
1'
check 'declare -g of a clock with two prefixes' 'g() { declare -g SECONDS=90; echo $SECONDS; }; f() { SECONDS=60 g; echo $SECONDS; }; SECONDS=70 f; echo $((SECONDS>=90))' \
    '60
70
1'
check 'declare -g keeps a clock that the function does not change' 'f() { declare -g SECONDS; echo $SECONDS; }; SECONDS=50; SECONDS=70 f; echo $((SECONDS>=50 && SECONDS<70))' \
    '70
1'
check 'declare -gi of a clock' 'f() { declare -gi SECONDS=80+10; echo $SECONDS; }; SECONDS=70 f; echo $((SECONDS>=90))' \
    '70
1'
check 'export of a clock with its own prefix' 'SECONDS=70 export SECONDS=90; echo $((SECONDS>=90))' \
    '1'
check 'declare -g of the generator behind a prefix' 'f() { declare -g RANDOM=42; }; RANDOM=7 f; a=$RANDOM; RANDOM=42; [ $a = $RANDOM ]; echo $?' \
    '0'
check 'declare += gives a reference its first target' 'declare -n V; declare V+=W; echo $?; declare -p V' \
    '0
declare -n V="W"'
check 'declare += with an invalid first target' 'declare -n V; declare V+=1x; echo $?; declare -p V' \
    '1'
check 'declare -i += with a reference without a target' 'declare -n V; declare -i V+=W; echo $?; declare -p V' \
    '1'
check 'declare += without a value for a reference' 'declare -n V; declare V+=; echo $?; declare -p V' \
    '1'
check 'local += gives a reference its first target' 'f() { local -n V; local V+=W; echo $?; declare -p V; }; f' \
    '0
declare -n V="W"'
check 'export += gives a reference its first target' 'declare -n V; export V+=W; echo $?; declare -p V' \
    '0
declare -n V="W"'
check 'an assignment with += gives a reference its first target' 'declare -n V; V+=W; echo $?; declare -p V' \
    '0
declare -n V="W"'

# A child process prints the message of a failed declaration.
for mode in cjsh bash zsh; do
    for command in 'export V=1/0 | cat' 'V=1 declare -x V=1/0 | cat' 'V=1 readonly V=1/0 | cat' \
        'export V=1/0 >/dev/null & wait $!'; do
        OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c "declare -i V=1; $command; echo end" \
            2>&1 </dev/null)
        case "$(printf '%s' "$OUT" | tr 'A-Z\n' 'a-z ')" in
            *"division by zero"*"division by zero"*) RESULT="two messages" ;;
            *"division by zero"*end) RESULT=ok ;;
            *) RESULT="no message" ;;
        esac
        if [ "$RESULT" = ok ]; then
            echo "PASS: message of $command ($mode)"
            TESTS_PASSED=$((TESTS_PASSED + 1))
        else
            echo "FAIL: message of $command ($mode, $RESULT, got '$OUT')"
            TESTS_FAILED=$((TESTS_FAILED + 1))
        fi
    done
done

echo ""
echo "Prefix Locals Tests Summary:"
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"
if [ $TESTS_FAILED -eq 0 ]; then
    echo "PASS"
    exit 0
else
    echo "FAIL"
    exit 1
fi
