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
