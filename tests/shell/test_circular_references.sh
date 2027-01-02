#!/usr/bin/env sh

# test_circular_references.sh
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

# Two or three name references that lead back to the first one. The expected results come from GNU
# Bash 5.3.20.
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

# check_local COMMAND EXPECTED. Run COMMAND in a function with a cycle, then print the global.
check_local() {
    check "two local references: $1" \
        "f() { local -n a=b b=a; $1; echo \"s=\$?\"; }; f; declare -p a" "s=0
$2"
    check "three local references: $1" \
        "f() { local -n a=b b=c c=a; $1; echo \"s=\$?\"; }; f; declare -p a" "s=0
$2"
    check "references of a caller: $1" \
        "g() { $1; echo \"s=\$?\"; }; f() { local -n a=b b=a; g; }; f; declare -p a" "s=0
$2"
}

check_local 'a=(1 2)' 'declare -a a=([0]="1" [1]="2")'
check_local 'a+=(1)' 'declare -a a=([0]="1")'
check_local 'read -ra a <<<"1 2"' 'declare -a a=([0]="1" [1]="2")'
check_local 'mapfile -t a <<<x' 'declare -a a=([0]="x")'
check_local 'a=1' 'declare -- a="1"'
check_local 'a+=1' 'declare -- a="1"'
check_local 'a[2]=1' 'declare -a a=([2]="1")'
check_local 'a[2]+=1' 'declare -a a=([2]="1")'
check_local 'printf -v a %s x' 'declare -- a="x"'
check_local 'printf -v "a[1]" %s x' 'declare -a a=([1]="x")'
check_local 'read a <<<x' 'declare -- a="x"'
check_local 'let a=3' 'declare -- a="3"'
check_local '(( a[1]=3 ))' 'declare -a a=([1]="3")'
check_local ': ${a:=5}' 'declare -- a="5"'
check_local 'for a in x y; do :; done' 'declare -- a="y"'
check_local 'export a=3' 'declare -x a="3"'
check_local 'export a' 'declare -x a'
check_local 'export a=(1 2)' 'declare -ax a=([0]="1" [1]="2")'
check_local 'readonly a=3' 'declare -r a="3"'
check_local 'readonly a' 'declare -r a'
check_local 'readonly a=(1 2)' 'declare -ar a=([0]="1" [1]="2")'
check_local 'declare -ga a=(3)' 'declare -a a=([0]="3")'

# check_global COMMAND EXPECTED. An array takes the place of a global reference.
check_global() {
    check "two global references: $1" \
        "declare -n a=b b=a; $1; echo \"s=\$?\"; declare -p a b" "s=0
$2
declare -n b=\"a\""
    check "three global references: $1" \
        "declare -n a=b b=c c=a; $1; echo \"s=\$?\"; declare -p a b c" "s=0
$2
declare -n b=\"c\"
declare -n c=\"a\""
}

check_global 'a=(1 2)' 'declare -a a=([0]="1" [1]="2")'
check_global 'a+=(1)' 'declare -a a=([0]="1")'
check_global 'read -ra a <<<"1 2"' 'declare -a a=([0]="1" [1]="2")'
check_global 'a[2]=1' 'declare -a a=([2]="1")'
check 'two arrays behind global references' \
    'declare -n a=b b=a; b=(3 4); a=(1 2); declare -p a b' 'declare -n a="b"
declare -a b=([0]="1" [1]="2")'

# A scalar cannot take the place of a global reference, so the command fails.
check 'a scalar through global references' \
    'declare -n a=b b=a; (a=1) || echo failed; declare -p a b' 'failed
declare -n a="b"
declare -n b="a"'
check 'read through global references' \
    'declare -n a=b b=a; read a <<<1; echo "s=$?"; declare -p a' 's=1
declare -n a="b"'
check 'a loop through global references' \
    'declare -n a=b b=a; for a in x y; do echo body; done; echo "s=$?"; declare -p a' 's=1
declare -n a="b"'

check 'the values of a cycle are readable' \
    'f() { local -n a=b b=a; a=1; echo "$a ${a:-d} ${#a} $((a+1))"; a=(1 2 3)
echo "${a[1]} ${a[@]:1:2} ${!a[@]} ${#a[@]}"; [[ -v a[1] ]]; echo $?; }; f' '1 1 1 2
2 2 3 0 1 2 3
0'
check 'each name of a cycle selects its own global variable' \
    'a=1; b=2; f() { local -n a=b b=a; a=3; echo "$a $b"; }; f; echo "$a $b"' '3 2
3 2'
check 'a local of a caller keeps its value' \
    'g() { local a=outer; f; echo "$a"; }; f() { local -n a=b b=a; a=(5 6); }; g; declare -p a' 'outer
declare -a a=([0]="5" [1]="6")'
check 'a cycle assigns an associative array' \
    'declare -A a=([z]=1); f() { local -n a=b b=a; a=([k]=v); a[j]=w; }; f
echo "${a[k]} ${a[j]} ${#a[@]}"' 'v w 2'
check 'a cycle appends to an associative array' \
    'declare -A a=([z]=1); f() { local -n a=b b=a; a+=([k]=v); }; f; echo "${a[z]} ${a[k]}"' '1 v'
check 'a cycle uses the integer attribute of the global' \
    'declare -i a=1; f() { local -n a=b b=a; a=1+1; }; f; declare -p a' 'declare -i a="2"'
check 'a cycle replaces a global reference with an array' \
    'declare -n a=zz; f() { local -n a=b b=a; a=(5 6); }; f; declare -p a' \
    'declare -a a=([0]="5" [1]="6")'
check 'a cycle gives an empty global reference its target' \
    'declare -n a; f() { local -n a=b b=a; a=Q; }; f; declare -p a' 'declare -n a="Q"'
check 'export -n ends the export of the global' \
    'export a=1; f() { local -n a=b b=a; export -n a; }; f; declare -p a' 'declare -- a="1"'
check 'a child process gets the exported global' \
    'f() { local -n a=b b=a; export a=3; a=4; }; f; /bin/sh -c "echo \$a"' '4'

# A readonly global keeps its value.
for command in 'a=4' 'a=(4 5)' 'read -a a <<<4' 'read a <<<4' 'unset "a[0]"'; do
    check "a readonly global: $command" \
        "f() { local -n a=b b=a; declare -gar a=(3); ($command; exit \$?) || echo failed; }; f; declare -p a" \
        'failed
declare -ar a=([0]="3")'
done

# A local declaration does not change the global variable.
for command in 'declare a=3' 'local a+=3' 'declare -i a=3'; do
    check "a local declaration in a cycle: $command" \
        "a=1; f() { local -n a=b b=a; $command; echo \"s=\$?\"; }; f; declare -p a" 's=1
declare -- a="1"'
done

check 'unset removes the reference and keeps the global' \
    'a=1; f() { local -n a=b b=a; unset a; a=2; }; f; declare -p a' 'declare -- a="1"'
check 'unset removes an element of the global' \
    'a=(1 2); f() { local -n a=b b=a; unset "a[1]"; echo "s=$?"; }; f; declare -p a' 's=0
declare -a a=([0]="1")'
check 'unset removes a key of the global' \
    'declare -A a=([k]=1 [j]=2); f() { local -n a=b b=a; unset "a[k]"; }; f; declare -p a' \
    'declare -A a=([j]="2" )'
check 'unset -n ends the cycle' \
    'f() { local -n a=b b=a; unset -n a; a=(1 2); declare -p a; }; f; declare -p a || echo none' \
    'declare -a a=([0]="1" [1]="2")
none'

# A cycle through an array element has no variable.
for command in 'a=5' 'a=(5 6)' 'a[2]=5' 'b=5' 'read a <<<5' 'read -a a <<<5'; do
    check "a cycle through an element: $command" \
        "f() { local -n a='b[1]' b=a; ($command; exit \$?) || echo failed; }; f; declare -p a b || echo none" \
        'failed
none'
done

check 'export does not change the global behind a cycle through an element' \
    "a=secret; f() { local -n a='b[0]' b=a; export a; echo \"s=\$?\"; }; f; declare -p a" 's=0
declare -- a="secret"'
check 'export does not change the global behind a longer cycle through an element' \
    "a=secret; f() { local -n a='b[0]' b=c c=a; export a; }; f; declare -p a" 'declare -- a="secret"'
check 'export -n does not change the global behind a cycle through an element' \
    "export a=1; f() { local -n a='b[0]' b=a; export -n a; }; f; declare -p a" 'declare -x a="1"'

# readonly -a and readonly -A change the variable that a reference selects.
check_local 'readonly -a a=(1 2)' 'declare -ar a=([0]="1" [1]="2")'
check_local 'readonly -A a=([k]=1)' 'declare -Ar a=([k]="1" )'
check 'readonly -a appends to the global' \
    'a=(9); f() { local -n a=b b=a; readonly -a a+=(1 2); }; f; declare -p a' \
    'declare -ar a=([0]="9" [1]="1" [2]="2")'
check 'readonly -a with references of a caller' \
    'g() { readonly -a a=(1); }; f() { local -n a=b b=a; g; }; f; declare -p a' \
    'declare -ar a=([0]="1")'
check 'readonly -a and readonly -A with both names of a cycle' \
    'f() { local -n a=b b=a; readonly -a a=(1); readonly -A b=([k]=1); }; f; declare -p a b' \
    'declare -ar a=([0]="1")
declare -Ar b=([k]="1" )'
check 'readonly -a through a reference without a cycle' \
    'f() { local -n a=b; readonly -a a=(1 2); }; f; declare -p b' \
    'declare -ar b=([0]="1" [1]="2")'
check 'readonly -a without a value through a reference' \
    'f() { local -n a=b; readonly -a a; }; f; declare -p b' 'declare -r b'
check 'readonly does not change the array of an element that a reference selects' \
    "f() { local -n a='b[0]'; readonly a; echo \"s=\$?\"; }; f; declare -p b || echo none" 's=0
none'
# Bash also removes the value of the global here.
check 'an array of export does not change the global behind a cycle through an element' \
    "a=1; f() { local -n a='b[0]' b=a; export a=(3); echo \"s=\$?\"; }; f; declare -p a" 's=0
declare -- a="1"'
check 'readonly -a appends to the value of a local of a caller' \
    'f() { readonly -a a+=(1 2); }; g() { local a=5; f; declare -p a; }; g' \
    'declare -ar a=([0]="5" [1]="1" [2]="2")'
check 'readonly -a appends to a local of a caller through a reference' \
    'f() { local -n r=a; readonly -a r+=(1 2); }; g() { local a=5; f; declare -p a; }; g' \
    'declare -ar a=([0]="5" [1]="1" [2]="2")'
check 'readonly -A appends to the value of a local of a caller' \
    'f() { readonly -A a+=([k]=1); }; g() { local a=5; f; echo "${a[0]} ${a[k]}"; }; g' '5 1'
check 'readonly -a appends to the value of a local' \
    'f() { local a=5; readonly -a a+=(1 2); declare -p a; }; f' \
    'declare -ar a=([0]="5" [1]="1" [2]="2")'
check 'declare -a does not keep the value of a local' \
    'f() { local a=5; declare -a a+=(1 2); declare -p a; }; f' \
    'declare -a a=([0]="1" [1]="2")'
check 'readonly -a changes a local of a caller' \
    'g() { readonly -a a=(1 2); }; f() { local a=1; g; declare -p a; }; f; declare -p a || echo none' \
    'declare -ar a=([0]="1" [1]="2")
none'

# shellcheck disable=SC2016 # The test shell expands these words.
check 'an expansion cannot assign through a global cycle' \
    'declare -n a=b b=a; (: ${a:=5}; echo lost) || echo failed' 'failed'

echo ""
echo "Circular References Tests Summary:"
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"
if [ $TESTS_FAILED -eq 0 ]; then
    echo "PASS"
    exit 0
else
    echo "FAIL"
    exit 1
fi
