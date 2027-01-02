#!/usr/bin/env sh

# test_reference_declarations.sh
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

# Targets and attributes of name reference declarations, and persistent prefixes of a local. The
# expected results come from GNU Bash 5.3.20, with --posix for the native prefix cases.
TESTS_PASSED=0
TESTS_FAILED=0

# check_mode MODE NAME SCRIPT EXPECTED. Compare the standard output of SCRIPT.
check_mode() {
    OUT=$(env -i PATH="$PATH" "$CJSH_PATH" --no-config --dialect "$1" -c "$3" 2>/dev/null </dev/null)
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

# A new local reference does not take its target from the variable that it hides.
for command in 'local -n a' 'declare -n a' 'typeset -n a'; do
    check "$command ignores an outer value" \
        "a=x; f() { $command; a=Q; declare -p a; }; f; declare -p a x" 'declare -n a="Q"
declare -- a="x"'
    check "$command ignores a value of a caller" \
        "g() { local a=x; f; declare -p a; }; f() { $command; declare -p a; }; g" 'declare -n a
declare -- a="x"'
done
check 'a new local reference has no value' \
    'a=x; x=5; f() { local -n a; echo "[$a]"; }; f' '[]'
check 'a new local reference ignores an outer reference' \
    'declare -n a=x; f() { local -n a; declare -p a; }; f; declare -p a' 'declare -n a
declare -n a="x"'
check 'local -n uses the value of a local of this function' \
    'f() { local a=V; local -n a; declare -p a; }; f' 'declare -n a="V"'
check 'local -I -n inherits the value' \
    'a=x; f() { local -I -n a; declare -p a; }; f' 'declare -n a="x"'
check_mode bash 'localvar_inherit gives a local reference its target' \
    'shopt -s localvar_inherit; a=x; f() { local -n a; declare -p a; a=5; }; f; declare -p x' \
    'declare -n a="x"
declare -- x="5"'
check 'unset -n keeps the outer value' \
    'a=x; f() { local -n a; a=Q; unset -n a; a=W; declare -p a; }; f; declare -p a' 'declare -- a="W"
declare -- a="x"'
check 'the attributes of a local reference do not change the caller' \
    'g() { local a=x; f; declare -p a; }; f() { local -nu a=v; declare -p a; }; g' \
    'declare -nu a="V"
declare -- a="x"'
check 'declare -gn uses the global value' \
    'a=x; f() { local a=y; declare -gn a; declare -p a; }; f; declare -p a' 'declare -- a="y"
declare -n a="x"'

# += appends to the target.
check '+= appends to a target' 'declare -n r=V; declare -n r+=Q; declare -p r' 'declare -n r="VQ"'
check '+= appends to the target of a local' \
    'f() { local -n r=V; local -n r+=Q; declare -p r; }; f' 'declare -n r="VQ"'
check '+= appends to a value' 'r=V; declare -n r+=Q; declare -p r' 'declare -n r="VQ"'
check '+= in a new local starts without a target' \
    'r=V; f() { local -n r+=Q; declare -p r; }; f' 'declare -n r="Q"'
check '+= with declare -g' \
    'declare -n a=x; f() { local a=q; declare -gn a+=y; }; f; declare -p a' 'declare -n a="xy"'
check '+= adds a subscript' \
    'declare -n r=V; declare -n r+="[1]"; r=5; declare -p V' 'declare -a V=([1]="5")'
check 'an assignment uses the appended target' \
    'declare -n r=V; declare -n r+=Q; r=2; declare -p VQ; declare -p V || echo none' \
    'declare -- VQ="2"
none'
check '+= with an invalid result keeps the target' \
    'declare -n r=V; declare -n r+=" x"; echo $?; declare -p r' '1
declare -n r="V"'
check '+= without text keeps the target' \
    'declare -n r=V; declare -n r+=; echo $?; declare -p r' '0
declare -n r="V"'
check 'an empty value keeps the target' \
    'declare -n r=V; declare -n r=; echo $?; declare -p r' '1
declare -n r="V"'
check 'an empty value for a new local' \
    'a=x; f() { local -n a=; echo $?; declare -p a; }; f' '1
declare -- a'

# A new reference drops the attributes that change a value.
for option in i l u c; do
    check "declare -n removes -$option" \
        "declare -$option r; declare -n r=V; declare -p r" 'declare -n r="V"'
    check "declare -n without a value removes -$option" \
        "declare -$option r; declare -n r; r=(1 2); declare -p r" \
        'declare -a r=([0]="1" [1]="2")'
done
check 'unset -n after an integer' \
    'declare -i r; declare -n r=V; unset -n r; r=1+1; declare -p r' 'declare -- r="1+1"'
check 'declare -n keeps the export attribute' \
    'declare -ix r; declare -n r=V; declare -p r' 'declare -nx r="V"'
check 'declare -n with an invalid target keeps the integer' \
    'declare -i r=3; declare -n r; echo $?; declare -p r' '1
declare -i r="3"'
check 'declare -ni refuses a value' 'declare -ni r=V; echo $?; declare -p r || echo none' '1
none'
check 'declare -ni refuses a value for a variable' \
    'r=5; declare -ni r=V; echo $?; declare -p r' '1
declare -i r="5"'
check 'declare -ni refuses a value for a reference' \
    'declare -n r=V; declare -ni r=W; echo $?; declare -p r' '1
declare -in r="V"'
check 'local -ni refuses a value' \
    'a=x; f() { local -ni a=V; echo $?; declare -p a; }; f; declare -p a' '1
declare -i a
declare -- a="x"'
check 'declare -nl changes the target' 'declare -nl r=V; declare -p r' 'declare -nl r="v"'
check 'declare -nl changes an appended target' \
    'declare -n r=V; declare -nl r+=W; declare -p r' 'declare -nl r="vw"'
check 'declare -nu changes the first target' \
    'declare -nu r; r=v; declare -p r' 'declare -nu r="V"'

# declare -p prints the prefix variable.
for command in 'declare -p r' 'typeset -p r' 'command declare -p r' 'declare -p -- r'; do
    check "$command behind a prefix" \
        "declare -n r; r=y $command; declare -p r" 'declare -x r="y"
declare -n r'
done
check 'declare -p behind a prefix of a local reference' \
    'f() { local -n r; r=y declare -p r; declare -p r; }; f' 'declare -x r="y"
declare -n r'

# A persistent prefix changes and exports the local.
for command in ':' 'eval :' ': >/dev/null' 'export W=1' '. /dev/null'; do
    check_mode cjsh "a prefix of a local before $command" \
        "f() { local V=7; V=8 $command; declare -p V; }; f; declare -p V || echo none" \
        'declare -x V="8"
none'
    check_mode bash "a prefix of a local before $command" \
        "f() { local V=7; V=8 $command; declare -p V; }; f; declare -p V || echo none" \
        'declare -- V="7"
none'
done
check 'the global keeps its value and attributes' \
    'V=G; f() { local V=7; V=8 :; }; f; declare -p V; printenv V || echo none' 'declare -- V="G"
none'
check 'an exported global keeps its value' \
    'export V=G; f() { local V=7; V=8 :; }; f; declare -p V; printenv V' 'declare -x V="G"
G'
check_mode cjsh 'a prefix of a local of a caller' \
    'g() { V=8 :; }; f() { local V=7; g; printenv V; }; f; declare -p V || echo none' '8
none'
check_mode cjsh 'a prefix of a local array' \
    'f() { local -a V=(1 2); V=8 eval "printenv V"; printenv V; declare -p V; }; f; printenv V || echo none' \
    '8
declare -ax V=([0]="8" [1]="2")
none'
check_mode cjsh 'a prefix of an array that the command removes' \
    'export V=G; g() { V=8 unset V; }; f() { local -a V=(1 2); g; }; f; printenv V' 'G'
check_mode cjsh 'a prefix of an array before an export' \
    'g() { V=8 eval "unset V; export V=5"; }; f() { local -a V=(1 2); g; }; f; printenv V' '5'
check_mode cjsh 'two prefixes of an array' \
    'f() { local -a V=(1 2); V=8 eval "V=9 :; printenv V"; printenv V || echo none; }; f' '9
none'
check_mode cjsh 'two assignments to an array in one prefix' \
    'f() { local -a V=(1 2); V=8 V=9 : >/dev/null; printenv V || echo none; echo "${V[@]}"; }; f' \
    'none
9 2'
check_mode cjsh 'a prefix of a local integer' \
    'f() { local -i V=7; V=8+1 :; declare -p V; }; f; declare -p V || echo none' \
    'declare -ix V="9"
none'
check_mode posix 'a prefix of a local in POSIX mode' \
    'f() { local V=7; V=8 :; echo "$V"; }; f; echo "[$V]"; printenv V || echo none' '8
[]
none'
check_mode cjsh 'a prefix without a local stays' \
    'f() { V=8 :; }; f; declare -p V' 'declare -x V="8"'
check_mode cjsh 'a prefix with a redirection exports the variable' \
    'V=8 : >/dev/null; declare -p V' 'declare -x V="8"'

# A persistent prefix gives a reference its first target after the command.
# check_reference COMMAND EXPECTED. Run COMMAND behind a prefix of a reference without a target.
check_reference() {
    check_mode cjsh "a prefix of a reference before $1" \
        "declare -n r; r=y $1; declare -p r || echo none" "$2"
}
check_reference ':' 'declare -nx r="y"'
check_reference ': >/dev/null' 'declare -nx r="y"'
check_reference 'eval "r=z"' 'declare -nx r="z"'
check_reference 'eval "declare -n r=q"' 'declare -nx r="q"'
check_reference 'eval "readonly r"' 'declare -nrx r="y"'
# Bash also keeps the attributes of the reference here.
check_reference 'eval "r=(1 2)"' 'declare -a r=([0]="1" [1]="2")'
check_reference 'eval "declare -a r=(1 2)"' 'declare -a r=([0]="1" [1]="2")'
check_mode cjsh 'a prefix of a local reference' \
    'f() { local -n r; r=y :; declare -p r; }; f; declare -p r || echo none' 'declare -nx r="y"
none'
check_mode cjsh 'unset in eval removes the prefix and the reference' \
    'declare -n r; r=y eval "unset r"; declare -p r || echo none' 'none'


echo ""
echo "Reference Declarations Tests Summary:"
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"
if [ $TESTS_FAILED -eq 0 ]; then
    echo "PASS"
    exit 0
else
    echo "FAIL"
    exit 1
fi
