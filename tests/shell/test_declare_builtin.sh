#!/usr/bin/env sh

# test_declare_builtin.sh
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

echo "Test: declare/typeset builtin behavior..."

TESTS_PASSED=0
TESTS_FAILED=0

pass_test() {
    echo "PASS: $1"
    TESTS_PASSED=$((TESTS_PASSED + 1))
}

fail_test() {
    echo "FAIL: $1"
    TESTS_FAILED=$((TESTS_FAILED + 1))
}

run_expect_output() {
    desc=$1
    cmd=$2
    expected=$3

    out=$("$CJSH_PATH" -c "$cmd" 2>/dev/null)
    status=$?

    if [ "$status" -eq 0 ] && [ "$out" = "$expected" ]; then
        pass_test "$desc"
    else
        fail_test "$desc (status=$status, out=$out, expected=$expected)"
    fi
}

run_expect_fail() {
    desc=$1
    cmd=$2
    pattern=$3

    out=$("$CJSH_PATH" -c "$cmd" 2>&1)
    status=$?

    if [ "$status" -ne 0 ] && printf "%s" "$out" | grep -Fq -- "$pattern"; then
        pass_test "$desc"
    else
        clean_out=$(printf "%s" "$out" | tr '\n' ' ')
        fail_test "$desc (status=$status, out=$clean_out)"
    fi
}

run_expect_contains() {
    desc=$1
    cmd=$2
    pattern=$3

    out=$("$CJSH_PATH" -c "$cmd" 2>&1)
    status=$?

    if [ "$status" -eq 0 ] && printf "%s" "$out" | grep -Fq -- "$pattern"; then
        pass_test "$desc"
    else
        clean_out=$(printf "%s" "$out" | tr '\n' ' ')
        fail_test "$desc (status=$status, out=$clean_out)"
    fi
}

run_expect_output "declare sets scalar values" 'declare VAR_DECL=hello; printf "%s" "$VAR_DECL"' "hello"

run_expect_output "typeset aliases declare" 'typeset VAR_TYPESET=works; printf "%s" "$VAR_TYPESET"' "works"

run_expect_output "declare defaults to local scope inside functions" \
    'VALUE=outer; f() { declare VALUE=inner; echo "$VALUE"; }; f; echo "$VALUE"' \
    "inner
outer"

run_expect_output "declare -g updates global scope inside functions" \
    'VALUE=outer; f() { declare -g VALUE=inner; }; f; printf "%s" "$VALUE"' \
    "inner"

run_expect_output "declare -x exports values to child processes" \
    "declare -x DECLARE_EXPORT=ready; /bin/sh -c 'printf \"%s\" \"\$DECLARE_EXPORT\"'" \
    "ready"

run_expect_output "declare +x removes export while keeping shell value" \
    "declare -x DECLARE_KEEP=value; declare +x DECLARE_KEEP; printf '%s|' \"\$DECLARE_KEEP\"; /bin/sh -c 'printf \"%s\" \"\${DECLARE_KEEP:-unset}\"'" \
    "value|unset"

run_expect_fail "declare -r enforces readonly assignments" \
    "declare -r DECLARE_RO=one; DECLARE_RO=two" \
    "readonly variable"

run_expect_output "declare -a creates indexed arrays" \
    "declare -a ARR_DECL=(zero one two); printf '%s' \"\${ARR_DECL[1]}\"" \
    "one"

run_expect_output "declare -a scalar assignment populates index zero" \
    "declare -a ARR_SCALAR=alpha; printf '%s' \"\${ARR_SCALAR[0]}\"" \
    "alpha"

run_expect_output "declare -a supports indexed assignment" \
    "declare -a ARR_INDEXED; ARR_INDEXED[3]=three; printf '%s' \"\${ARR_INDEXED[3]}\"" \
    "three"

run_expect_output "declare creates associative elements in their selected scope" \
    'declare -A profile[tone]=outer
f() {
    declare -A profile[tone]=inner
    printf "%s|" "${profile[tone]}"
}
f
printf "%s" "${profile[tone]}"' \
    'inner|outer'

run_expect_output "declare creates local indexed elements without changing the global variable" \
    'value=outer
f() {
    declare -a value[4]=inner
    printf "%s|" "${value[4]}"
}
f
printf "%s" "$value"' \
    'inner|outer'

run_expect_output "a bare local declaration shadows the global value" \
    'value=outer; f() { declare value; printf "<%s>|" "$value"; }; f; printf "%s" "$value"' \
    '<>|outer'

run_expect_output "declare appends associative elements without losing a scalar value" \
    'a=original; declare -A a+=([key]=added); printf "%s|%s" "${a[0]}" "${a[key]}"' \
    'original|added'

run_expect_output "a joined associative array preserves empty values" \
    'declare -A a=([a]="" [b]=word [c]=""); joined="${a[*]}"; printf "<%s>" "$joined"' \
    '< word >'

run_expect_output "declare prints scalar values with reusable quoting" \
    "declare text=\"one'two\"; saved=\$(declare -p text); unset text; eval \"\$saved\"; printf '%s' \"\$text\"" \
    "one'two"

run_expect_contains "declare -p prints declaration format" \
    "declare PRINT_ME=value; declare -p PRINT_ME" \
    "declare"

run_expect_output "declare -f prints a definition that the shell can read again" \
    "f_declare_builtin() { echo a;  echo b; }; eval \"\$(declare -f f_declare_builtin)\"; declare -f f_declare_builtin; f_declare_builtin" \
    'f_declare_builtin () 
{ 
    echo a;
    echo b
}
a
b'

run_expect_output "declare -fr without a name lists the readonly functions and changes none" \
    "f_open() { echo one; }; f_ro() { :; }; readonly -f f_ro; declare -Fr; f_open() { echo two; }; f_open" \
    'declare -fr f_ro
two'

run_expect_output "declare -fr marks functions readonly" \
    "f_ro() { echo one; }; declare -fr f_ro; f_ro() { echo two; } 2>/dev/null; code=\$?; f_ro; printf 'code:%s' \"\$code\"" \
    "one
code:1"

# Bash 5.3 prints a named variable with any attributes, and ignores -g with -p.
run_expect_output "declare -p with a name ignores the attribute filter and -g" \
    "g=global; f() { local g=local; declare -pr g; declare -pg g; declare -pg | grep '^declare -- g='; }; f" \
    'declare -- g="local"
declare -- g="local"
declare -- g="local"'

run_expect_output "declare -F with a name prints only the name" \
    "f_named() { :; }; declare -F f_named; declare -F f_named f_missing; printf 'code:%s\\n' \"\$?\"; declare -pF f_named; declare -F | grep f_named" \
    'f_named
f_named
code:1
declare -f f_named
declare -f f_named'

# Except where a comment says otherwise, GNU Bash 5.3.20 gives these results.
run_both_modes() {
    for mode in cjsh bash; do
        OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c "$2" 2>/dev/null)
        if [ "$OUT" = "$3" ]; then
            pass_test "$1 ($mode)"
        else
            fail_test "$1 ($mode, got '$OUT', expected '$3')"
        fi
    done
}

run_both_modes "a declaration without -A splits the words of a key and value list" \
    'x="a b"; declare -A m=([key]=v); declare m=(k $x); echo "${#m[@]}:${m[k]}:${m[b]-unset}"
     typeset m=($x c); echo "${#m[@]}:${m[a]}:${m[c]-unset}"; set -- p q r; declare m=("$@")
     echo "${#m[@]}:${m[p]}:${m[r]-unset}"; declare m=(k "$x" {1..2}); echo "${#m[@]}:${m[k]}:${m[1]}"' \
    '2:a:
2:b:
2:q:
2:a b:2'
run_both_modes "local, export, readonly and declare -g also split the words" \
    'x="a b"; f() { local -A m=([key]=v); local m=(k $x); echo "${m[k]}:${m[b]-unset}"; }; f
     declare -A e=([key]=v) g=([key]=v) r=([key]=v); export e=(k $x); echo "${e[k]}:${e[b]-unset}"
     f() { declare -g g=(k $x); }; f; echo "${g[k]}:${g[b]-unset}"
     readonly r=(k $x); echo "${r[k]}:${r[b]-unset}"' \
    'a:
a:
a:
a:'
run_both_modes "an assignment, declare -A or a key in brackets does not split the words" \
    'x="a b"; declare -A m=([key]=v); m=(k $x); declare -p m; declare -A m=(k $x); declare -p m
     declare m=([k]=$x); declare -p m; readonly -A m=(k $x); declare -p m' \
    'declare -A m=([k]="a b" )
declare -A m=([k]="a b" )
declare -A m=([k]="a b" )
declare -Ar m=([k]="a b" )'
run_both_modes "a word with the form of an element does not split in a key and value list" \
    'y="c d"; declare -A m=([key]=v); declare m=(k [j]=$y); echo "${#m[@]}:${m[k]}"
     declare m=(k v [j]=$y w); echo "${#m[@]}:${m["[j]=c d"]}"
     declare m=(k v [j]+=$y w); echo "${#m[@]}:${m["[j]+=c d"]}"
     declare m=(k [$y]=1); echo "${m[k]}"; f() { local -A l=([key]=v); local l=(k [j]=$y); echo "${l[k]}"; }; f
     declare m=(k z=$y); echo "${#m[@]}:${m[k]}"
     cd "$(mktemp -d)" && : >j=q.txt; declare m=(k [j]=*.txt); echo "${m[k]}"; rm j=q.txt; rmdir "$PWD"' \
    '1:[j]=c d
2:w
2:w
[c d]=1
[j]=c d
2:z=c
[j]=*.txt'
# Bash reads the array from before the assignment for +=, so it stores only q and loses "a b".
run_both_modes "+= in an associative array list adds to the value from the same list" \
    'declare -A m; m=([a b]="a b" [a b]+=q); declare -p m' 'declare -A m=(["a b"]="a bq" )'
run_both_modes "+= in an associative array list adds to the old value of the key" \
    'declare -A m=([x]=1 [y]=2); m=([x]+=q [z]+=w); echo "${m[x]}:${m[y]}:${m[z]}"
     declare -A m=([x]+=r); echo "${m[x]}:${m[z]-unset}"; declare m=([x]+=s); echo "${m[x]}"
     m=([x]=t [x]+=u); echo "${m[x]}"; m+=([x]+=v); echo "${m[x]}"; export m=([x]+=w); echo "${m[x]}"
     declare -n r=m; r=([x]+=x); echo "${m[x]}"; readonly m=([x]+=y); echo "${m[x]}"
     declare -Ai i=([k]=1); i=([k]+=2 [n]+=3); echo "${i[k]}:${i[n]}"
     declare -Au u=([k]=a); u=([k]+=b); echo "${u[k]}"' \
    '1q::w
1qr:unset
1qrs
tu
tuv
tuvw
tuvwx
tuvwxy
3:3
AB'
# Bash adds each value to the old one, so it stores 1r and loses q.
run_both_modes "two += for one key in an associative array list add both values" \
    'declare -A m=([x]=1); m=([x]+=q [x]+=r); declare -p m; m+=([x]+=s [x]+=t); echo "${m[x]}"' \
    'declare -A m=([x]="1qr" )
1qrst'
run_both_modes "+= in an associative array list uses the array that the assignment changes" \
    'declare -A m=([x]=1); f() { local -A m=([x]+=l); echo "${m[x]}"; m=([x]+=q); echo "${m[x]}"; }; f
     g() { declare -gA m=([x]+=g); m=([x]+=h); }; g; echo "${m[x]}"; h() { m=7 g; }; h; echo "${m[x]}"
     a=(1 2); a=([0]+=q); echo "${a[*]}"' \
    'l
lq
1gh
1ghg
q'
OUT=$("$CJSH_PATH" --no-config --dialect zsh -c 'typeset -A m=([x]=1); m=([x]+=q); echo "$m[x]"' 2>&1)
if [ "$OUT" = q ]; then
    pass_test "+= in a Zsh associative array list does not read the old value"
else
    fail_test "+= in a Zsh associative array list (got '$OUT')"
fi
run_both_modes "+= in a new associative array adds to the value from the same list" \
    'declare -A m=([x]=1 [x]+=2); echo "${m[x]}"' '12'
run_both_modes "readonly NAME+=VALUE uses the integer attribute" \
    'declare -i n=7; readonly n+=5; declare -p n
     declare -ai a=(7 8); readonly a+=5; declare -p a;  declare -i l=7; f() { local -i l=3; readonly l+=5*1; echo $l; }; f; echo $l
     declare -u u=a; readonly u+=b; s=7; readonly s+=5; readonly new+=5; echo $u $s $new' \
    'declare -ir n="12"
declare -air a=([0]="12" [1]="8")
8
7
AB 75 5'

echo ""
echo "Declare Builtin Tests Summary:"
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"
if [ $TESTS_FAILED -eq 0 ]; then
    echo "PASS"
    exit 0
else
    echo "FAIL"
    exit 1
fi
