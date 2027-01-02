#!/usr/bin/env sh

# test_export.sh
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
echo "Test: builtin export..."
TEST_TMPDIR=$(mktemp -d "${TMPDIR:-/tmp}/cjsh-export.XXXXXX")
trap 'rm -rf "$TEST_TMPDIR"' EXIT INT TERM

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

OUTPUT=$("$CJSH_PATH" -c "export FOO=bar; printf \"\$FOO\"")
if [ "$OUTPUT" = "bar" ]; then
  pass_test "export builtin"
else
  fail_test "export builtin - expected 'bar', got '$OUTPUT'"
  exit 1
fi

OUTPUT=$("$CJSH_PATH" -c "LATE=ready; export LATE; /bin/sh -c 'echo \$LATE'")
if [ "$OUTPUT" = "ready" ]; then
  pass_test "export existing variable to child"
else
  fail_test "export existing variable to child (got '$OUTPUT')"
fi

OUTPUT=$("$CJSH_PATH" -c "export ERASE=gone; unset ERASE; /bin/sh -c 'echo \${ERASE:-unset}'")
if [ "$OUTPUT" = "unset" ]; then
  pass_test "unset removes exported variable"
else
  fail_test "unset removes exported variable (got '$OUTPUT')"
fi

if OUTPUT=$("$CJSH_PATH" --no-config -s <<'EOF'
export CJSH_SCOPED_EXPORT=outer
unset CJSH_NEW_EXPORT
scope() {
    declare -x CJSH_SCOPED_EXPORT=inner CJSH_NEW_EXPORT=new
    /bin/sh -c 'printf "%s:%s|" "$CJSH_SCOPED_EXPORT" "$CJSH_NEW_EXPORT"'
}
scope
/bin/sh -c 'printf "%s:%s|" "$CJSH_SCOPED_EXPORT" "${CJSH_NEW_EXPORT-unset}"'
scope_unset() {
    declare -x CJSH_SCOPED_EXPORT=inner CJSH_NEW_EXPORT=new
    unset CJSH_SCOPED_EXPORT CJSH_NEW_EXPORT
    /bin/sh -c 'printf "%s:%s|" "$CJSH_SCOPED_EXPORT" "${CJSH_NEW_EXPORT-unset}"'
}
scope_unset
/bin/sh -c 'printf "%s:%s" "$CJSH_SCOPED_EXPORT" "${CJSH_NEW_EXPORT-unset}"'
EOF
) && [ "$OUTPUT" = "inner:new|outer:unset|outer:unset|outer:unset" ]; then
    pass_test "local export restores the previous child environment on unset and return"
else
    fail_test "local export changed the child environment (got '$OUTPUT')"
fi

if OUTPUT=$("$CJSH_PATH" --no-config -c '
target=value
inspect() {
    declare -n ref=target
    unset -n ref
    printf "%s|%s" "$target" "${ref-unset}"
}
inspect
' 2>&1) && [ "$OUTPUT" = "value|unset" ]; then
    pass_test "unset -n clears a local reference while preserving its target"
else
    fail_test "unset -n changed the local reference target (got '$OUTPUT')"
fi

while IFS='|' read -r script diagnostic; do
    STATUS=0
    OUTPUT=$("$CJSH_PATH" --no-config -c "$script" 2>&1) || STATUS=$?
    if [ "$STATUS" -eq 1 ] && printf '%s\n' "$OUTPUT" | grep -Fq -- "$diagnostic"; then
        pass_test "$script reports $diagnostic"
    else
        fail_test "$script returned $STATUS with output '$OUTPUT'"
    fi
done <<'EOF'
export ''|invalid identifier
unset ''|invalid name
unset 'array['|invalid name
unset 'array[]'|invalid name
unset 'bad-name[2]'|invalid name
protect() { :; }; readonly -f protect; unset -f -- protect|protect: readonly function
EOF

for command in export unset; do
    if OUTPUT=$("$CJSH_PATH" --no-config -c "$command --help") &&
        printf '%s\n' "$OUTPUT" | grep -Fq "Usage: $command "; then
        pass_test "$command lists its usage"
    else
        fail_test "$command --help returned '$OUTPUT'"
    fi
done

"$CJSH_PATH" -c "export \$0=blah && echo RUN" >"$TEST_TMPDIR/export_readonly_test.out" 2>&1
EXPORT_STATUS=$?
if [ $EXPORT_STATUS -ne 0 ] && ! grep -q "RUN" "$TEST_TMPDIR/export_readonly_test.out" && \
   grep -q "readonly variable" "$TEST_TMPDIR/export_readonly_test.out"; then
  pass_test "export rejects special parameter assignment"
else
  fail_test "export rejects special parameter assignment"
fi

"$CJSH_PATH" -c "export \$0" >"$TEST_TMPDIR/export_readonly_noassign.out" 2>&1
EXPORT_STATUS=$?
if [ $EXPORT_STATUS -ne 0 ] && grep -q "readonly variable" "$TEST_TMPDIR/export_readonly_noassign.out"; then
  pass_test "export rejects special parameter name"
else
  fail_test "export rejects special parameter name"
fi

for mode in --dialect=cjsh --posix; do
    OUTPUT=$("$CJSH_PATH" --no-config "$mode" -s <<'EOF'
SECRET=value
export LITERAL='$SECRET'
export QUOTES='"literal"'
/bin/sh -c 'printf "%s:%s" "$LITERAL" "$QUOTES"'
EOF
    )
    STATUS=$?
    if [ "$STATUS" -eq 0 ] && [ "$OUTPUT" = '$SECRET:"literal"' ]; then
        pass_test "export preserves literal value bytes ($mode)"
    else
        fail_test "export changes literal value bytes ($mode, status=$STATUS, out='$OUTPUT')"
    fi
done

OUTPUT=$("$CJSH_PATH" -s <<'EOF'
eval && unset && eval -- "readonly RO=value" && export RO && /bin/sh -c 'printf "%s" "$RO"'
EOF
)
if [ "$?" -eq 0 ] && [ "$OUTPUT" = value ]; then
    pass_test "eval and unset accept no operands and export accepts a readonly name"
else
    fail_test "eval, unset, or readonly export failed"
fi

for mode in --dialect=cjsh --posix; do
    OUTPUT=$("$CJSH_PATH" --no-config "$mode" -s <<'EOF'
unset CJSH_DEFERRED CJSH_CANCELLED CJSH_AUTO
export CJSH_DEFERRED CJSH_CANCELLED
/bin/sh -c 'printf "%s:" "${CJSH_DEFERRED-unset}"'
unset CJSH_CANCELLED
CJSH_CANCELLED=hidden
CJSH_DEFERRED=assigned
set -a
CJSH_AUTO=automatic
set +a
CJSH_AUTO=retained
/bin/sh -c 'printf "%s:%s:%s" "$CJSH_DEFERRED" "$CJSH_AUTO" "${CJSH_CANCELLED-unset}"'
EOF
    )
    if [ "$?" -eq 0 ] && [ "$OUTPUT" = "unset:assigned:retained:unset" ]; then
        pass_test "export and allexport preserve assignment attributes ($mode)"
    else
        fail_test "export or allexport lost an assignment attribute ($mode, got '$OUTPUT')"
    fi
done

# An assignment updates a name that is in the process environment, whether it was
# inherited or placed there by export or declare -x. Other names stay private.
OUTPUT=$(CJSH_INHERITED=old "$CJSH_PATH" -c 'CJSH_INHERITED=new; CJSH_PRIVATE=1; export CJSH_LATE=a; CJSH_LATE=b; unset CJSH_LATE; CJSH_LATE=c; declare -x CJSH_DECL=d; CJSH_DECL=e; /bin/sh -c "printf %s:%s:%s:%s \"\$CJSH_INHERITED\" \"\${CJSH_PRIVATE-unset}\" \"\${CJSH_LATE-unset}\" \"\$CJSH_DECL\""' 2>&1)
if [ "$OUTPUT" = "new:unset:unset:e" ]; then
    pass_test "assignments update only names in the process environment"
else
    fail_test "process environment mirror (got '$OUTPUT')"
fi

# A name is ASCII only, so a UTF-8 locale must not make a Latin-1 byte a letter.
OUTPUT=$(LC_ALL=en_US.UTF-8 "$CJSH_PATH" -c "$(printf 'export \351=1')" 2>&1)
STATUS=$?
case "$OUTPUT" in *"invalid identifier"*) MATCHED=1 ;; *) MATCHED=0 ;; esac
if [ "$STATUS" -ne 0 ] && [ "$MATCHED" -eq 1 ]; then
    pass_test "export rejects a non-ASCII name in a UTF-8 locale"
else
    fail_test "export accepted a non-ASCII name (got '$OUTPUT')"
fi

for mode in "" --posix "--dialect bash"; do
    OUTPUT=$(HOME=/h "$CJSH_PATH" --no-config $mode -c "v='x y'; command printf '%s|' a=\$v t=~; echo; exec printf '%s|' b=\$v")
    # Bash in default mode expands a tilde after = in each word.
    tilde='~'
    [ "$mode" = "--dialect bash" ] && tilde=/h
    if [ "$OUTPUT" = "$(printf 'a=x|y|t=%s|\nb=x|y|' "$tilde")" ]; then
        pass_test "command and exec split the operands of an ordinary utility (${mode:-native})"
    else
        fail_test "command printf a=\$v returned '$OUTPUT' (${mode:-native})"
    fi
done

for mode in "" --posix; do
    OUTPUT=$(HOME=/h "$CJSH_PATH" --no-config $mode -c "v='x y'; command export a=\$v b=~; command -- readonly c=\$v; echo \"\$a|\$b|\$c\"")
    if [ "$OUTPUT" = "x y|/h|x y" ]; then
        pass_test "command keeps the declaration rules of export and readonly (${mode:-native})"
    else
        fail_test "command export a=\$v returned '$OUTPUT' (${mode:-native})"
    fi
done

OUTPUT=$("$CJSH_PATH" --no-config --dialect bash -c '
    declare -n n=v
    v=1
    n+=2 env | grep -E "^(n|v)=" | sort
    n=2 env | grep -E "^(n|v)=" | sort
    n=2 n+=3 env | grep -E "^(n|v)=" | sort
    f() { printf "in:%s:%s\n" "$v" "$n"; }
    n+=2 f
    printf "after:%s\n" "$v"
    declare -n p=q
    declare -n q=w
    w=a
    p+=b env | grep -E "^(p|q|w)=" | sort
' 2>&1)
EXPECTED="v=12
v=2
v=23
in:12:12
after:1
w=ab"
if [ "$OUTPUT" = "$EXPECTED" ]; then
    pass_test "temporary prefix assignments resolve namerefs for external commands and functions"
else
    fail_test "nameref temporary prefix assignments returned '$OUTPUT'"
fi

# export assigns by the normal rules of the destination, and the child gets the stored value.
for mode in cjsh bash; do
    OUTPUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
child() { /bin/sh -c "eval echo \"$1=\\\${$1-unset}\""; }
declare -i JOBS=3; export JOBS+=4; echo "$JOBS"; child JOBS
export JOBS=2+4; echo "$JOBS"; child JOBS
f() { local -i n=3; export n=2+4; echo "$n"; child n; export n+=1+1; echo "$n"; child n; }
f; child n
f() { local n=a; export n+=b; echo "$n"; child n; }
f; child n
declare -u u=one; export u=two; echo "$u"; child u; export u+=x; echo "$u"; child u
f() { local -l l; export l=ABC; echo "$l"; child l; }
f; child l
export -n JOBS+=4; echo "$JOBS"; child JOBS
' 2>&1)
    EXPECTED='7
JOBS=7
6
JOBS=6
6
n=6
8
n=8
n=unset
ab
n=ab
n=unset
TWO
u=TWO
TWOX
u=TWOX
abc
l=abc
l=unset
10
JOBS=unset'
    if [ "$OUTPUT" = "$EXPECTED" ]; then
        pass_test "export applies variable attributes ($mode)"
    else
        fail_test "export with variable attributes ($mode, got '$OUTPUT')"
    fi

    OUTPUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
names() { /bin/sh -c "echo \"MODE=\${MODE-unset} ref=\${ref-unset}\""; }
MODE=old; declare -n ref=MODE; export ref=new; echo "$MODE"; names
export ref+=er; echo "$MODE"; names
export -n ref; names
export ref; names
export -n ref=private; echo "$MODE"; names
unset -n ref; unset MODE
f() { local -n ref=MODE; export ref=global; names; }
MODE=old; f; echo "$MODE"; names
unset MODE
f() { local MODE=old; local -n ref=MODE; export ref=local; echo "$MODE"; names; }
f; names
declare -i MODE=1; declare -n ref=MODE; export ref+=2; echo "$MODE"; names
unset -n ref; unset MODE
declare -n ref=MODE; export ref; declare -p MODE ref; MODE=later; names
unset -n ref; unset MODE
declare -n ref; export ref=MODE; declare -p ref; names
unset -n ref
a=(1 2); declare -n ref="a[1]"; export ref=x 2>/dev/null; declare -p a; names
unset -n ref; readonly RO=1; declare -n ref=RO
export ref=2 2>/dev/null; echo "$? $RO"
declare -n x=y y=x; export x=5 2>/dev/null; echo "$?"
export x ok=1 2>/dev/null; echo "$? $ok"; export -n x 2>/dev/null; echo "$?"
for target in "a[-5]" "a[@]"; do
    unset -n ref; declare -n ref="$target"
    export ref=5 after=ok 2>/dev/null; echo "$? $after"; unset after
done
declare -i bad=1; eval "export bad=1/0" 2>/dev/null
declare -p bad
' 2>&1)
    EXPECTED='new
MODE=new ref=unset
newer
MODE=newer ref=unset
MODE=unset ref=unset
MODE=newer ref=unset
private
MODE=unset ref=unset
MODE=global ref=unset
global
MODE=global ref=unset
local
MODE=local ref=unset
MODE=unset ref=unset
3
MODE=3 ref=unset
declare -x MODE
declare -n ref="MODE"
MODE=later ref=unset
declare -n ref="MODE"
MODE=unset ref=unset
declare -a a=([0]="1" [1]="x")
MODE=unset ref=unset
1 1
1
0 1
0
1 ok
1 ok
declare -i bad="1"'
    if [ "$OUTPUT" = "$EXPECTED" ]; then
        pass_test "export resolves namerefs ($mode)"
    else
        fail_test "export through a nameref ($mode, got '$OUTPUT')"
    fi
done

# Only the failed operand of export loses its value.
for mode in cjsh bash; do
    OUTPUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
child() { /bin/sh -c "echo \"child=\${$1-unset}\""; }
readonly ra=(1 2); declare -n ref="ra[0]"; export ref=5 after=ok; echo "$? ${ra[0]} $after"
unset -n ref; readonly RO=1; declare -n ref=RO; export -n ref=2 after=ok2; echo "$? $RO $after"
export -n RO+=2 after=ok3; echo "$? $RO $after"
unset -n ref; a=(1); declare -n ref="a[1/0]"; (export ref=5; echo bad); echo "$? ${#a[@]}"
unset -n ref; declare -n ref="a[0]"; export ref; echo $?; export -n ref; echo $?
b=1; export b; export -n b=5; echo "$b"; child b; export -n b+=6; echo "$b"
f() { local L=1; export L+=2; echo "$L"; child L; export -n L=9; echo "$L"; child L; }; f
export -n Q+=7; echo "$Q"; child Q; export 1x; echo $?
' 2>/dev/null)
    EXPECTED="1 1 ok
1 1 ok2
1 1 ok3
1 1
0
0
5
child=unset
56
12
child=12
9
child=unset
7
child=unset
1"
    if [ "$OUTPUT" = "$EXPECTED" ]; then
        pass_test "a failed export assignment keeps the other operands ($mode)"
    else
        fail_test "failed export assignments ($mode, got '$OUTPUT')"
    fi
done

# The attributes that a function gives to the prefix variable of its call end with the call.
# The expected output comes from Bash 5.3.20.
for mode in cjsh bash; do
    OUTPUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
c() { declare -p A; /bin/sh -c "echo \"child=\${A-unset}\""; }
reset() { unset A; A=0; }
reset; f() { export A=8; echo "in=$A"; /bin/sh -c "echo \"child=\${A-unset}\""; }; A=5 f; c; A=1; c
reset; f() { export A; }; A=5 f; c
reset; f() { declare -x A=8; echo "in=$A"; }; A=5 f; c
reset; g() { export A=8; }; f() { g; echo "f=$A"; }; A=5 f; c
reset; f() { A=6 g; echo "f=$A"; /bin/sh -c "echo \"child=\${A-unset}\""; }; A=5 f; c
reset; f() { local A=1; A=5 g; echo "f=$A"; declare -p A; /bin/sh -c "echo \"child=\${A-unset}\""; }; f; c
reset; f() { local -x A=1; A=5 g; echo "f=$A"; declare -p A; /bin/sh -c "echo \"child=\${A-unset}\""; }; f; c
unset A; f() { export A=8; }; A=5 f; echo "${A-unset}"; A=3; c
reset; export A; f() { export A=8; }; A=5 f; c; A=2; c
reset; export A; f() { export -n A; }; A=5 f; c; A=2; c
reset; f() { A=8; }; A=5 f; c
reset; f() { :; }; A=5 f; c
reset; f() { unset A; }; A=5 f; c
reset; f() { declare -gx A=9; }; A=5 f; c
unset A; A=(1 2); f() { export A=8; }; A=5 f; c
B=0; f() { readonly B=8; echo "in=$B"; }; B=5 f; B=1; declare -p B
B=0; f() { readonly B; }; B=5 f; B=1; declare -p B
B=0; g() { readonly B=8; }; f() { g; echo "f=$B"; }; B=5 f; B=1; declare -p B
B=0; f() { local B=1; B=5 g; echo "f=$B"; B=2; echo "f=$B"; }; f; B=4; declare -p B
B=0; f() { local B=1; readonly B; echo "$B"; }; B=5 f; B=4; declare -p B
unset B; f() { readonly B=8; }; B=5 f; B=1; declare -p B
C=0; f() { declare -gr C=9; }; C=5 f; (C=1 && echo bad); echo "$C"
readonly R=1; f() { :; }; R=5 f; (R=2 && echo bad); echo "$R"
' 2>/dev/null)
    EXPECTED='in=8
child=8
declare -- A="0"
child=unset
declare -- A="1"
child=unset
declare -- A="0"
child=unset
in=8
declare -- A="0"
child=unset
f=8
declare -- A="0"
child=unset
f=5
child=5
declare -- A="0"
child=unset
f=1
declare -- A="1"
child=unset
declare -- A="0"
child=unset
f=1
declare -x A="1"
child=1
declare -- A="0"
child=unset
unset
declare -- A="3"
child=unset
declare -x A="0"
child=0
declare -x A="2"
child=2
declare -x A="0"
child=0
declare -x A="2"
child=2
declare -- A="0"
child=unset
declare -- A="0"
child=unset
declare -- A="0"
child=unset
declare -x A="9"
child=9
declare -a A=([0]="1" [1]="2")
child=unset
in=8
declare -- B="1"
declare -- B="1"
f=8
declare -- B="1"
f=1
f=2
declare -- B="4"
1
declare -- B="4"
declare -- B="1"
9
1'
    if [ "$OUTPUT" = "$EXPECTED" ]; then
        pass_test "a prefix variable loses export and readonly when the function returns ($mode)"
    else
        fail_test "export or readonly of a prefix variable in a function ($mode, got '$OUTPUT')"
    fi
done

# A prefix hides the locals of the callers, so an export in the function does not change them or
# the exported global behind them. The expected output comes from Bash 5.3.20.
for mode in cjsh bash; do
    OUTPUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
k() { /bin/sh -c "echo \"k=\${A-unset}\""; }
export A=0; f() { local A=1; A=5 g; k; echo $A; }; g() { A=8; k; }; f; k; declare -p A
export A=0; f() { local A=1; A=5 g; k; }; g() { export A=8; k; }; f; k; declare -p A
export A=0; f() { local A=1; A=5 g; k; }; g() { export -n A; }; f; k; declare -p A
export A=0; f() { local A; A=5 g; k; }; g() { export -n A; A=7; }; f; k; declare -p A
export A=0; f() { local A=1; A=5 g; k; }; g() { unset A; k; }; f; k; declare -p A
export A=0; f() { local A=1; A=5 g; k; }; g() { declare -g A=3; k; }; f; k; declare -p A
export A=0; f() { local A=1; A=5 g; k; }; g() { A=8; declare -g A=3; A=9; k; }; f; k; declare -p A
export A=0; f() { local A=1; A=5 g; k; }; g() { declare -g +x A; k; }; f; k; declare -p A
export A=0; f() { local A=1; A=5 g; k; }; g() { local A=2; export A; k; A=3; }; f; k; declare -p A
export A=0; f() { local A=1; h; k; }; h() { local A=2; A=5 g; k; }; g() { A=8; A=6 i; k; }; i() { export A=9; k; }; f; k; declare -p A
export A=0; f() { local A=1; export -n A; A=5 g; k; }; g() { A=8; k; }; f; k; declare -p A
export -n A; A=0; f() { local A=1; export A; A=5 g; k; }; g() { export A=8; k; }; f; k; declare -p A
export -n A; A=0; f() { local A=1; A=5 g; k; }; g() { declare -gx A=8; k; }; f; k; declare -p A
export A=0; f() { local A=1 B=2; A=5 B=6 g; k; }; g() { unset A; export -n B; k; }; f; k; declare -p A
A=0; export A; f() { export -n A; set -o posix; }; A=5 f; set +o posix; A=3; k
export -n A; A=0; f() { export A=8; set -o posix; }; A=5 f; set +o posix; A=3; k
unset A; export A; f() { A=8; }; A=5 f; declare -p A; k
' 2>/dev/null)
    EXPECTED='k=8
k=1
1
k=0
declare -x A="0"
k=8
k=1
k=0
declare -x A="0"
k=1
k=0
declare -x A="0"
k=0
k=0
declare -x A="0"
k=1
k=1
k=0
declare -x A="0"
k=5
k=1
k=3
declare -x A="3"
k=9
k=1
k=3
declare -x A="3"
k=5
k=1
k=unset
declare -- A="0"
k=2
k=1
k=0
declare -x A="0"
k=9
k=8
k=2
k=1
k=0
declare -x A="0"
k=8
k=0
k=0
declare -x A="0"
k=8
k=1
k=unset
declare -- A="0"
k=5
k=8
k=8
declare -x A="8"
k=1
k=1
k=0
declare -x A="0"
k=3
k=unset
declare -x A
k=unset'
    if [ "$OUTPUT" = "$EXPECTED" ]; then
        pass_test "a prefix keeps the exports of its callers ($mode)"
    else
        fail_test "exports of the callers behind a prefix ($mode, got '$OUTPUT')"
    fi
done

# An array assignment to the prefix variable ends with the call, also for a builtin.
# The expected output comes from Bash 5.3.20.
for mode in cjsh bash; do
    OUTPUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
c() { declare -p A 2>/dev/null || echo unset; /bin/sh -c "echo \"child=\${A-unset}\""; }
f() { A=(1 2); }
A=0; A=5 f; c
A=0; f2() { A=(1 2); export A; }; A=5 f2; c
unset A; A=5 f; c
export A=0; A=5 f; c
unset A; A=0; g() { local A=(1 2); A+=(3); echo "${A[*]}"; }; A=5 g; c
g() { A[3]=x; echo "${A[*]}"; }; A=5 g; c
g() { A+=(1 2); echo "${A[*]}"; }; A=5 g; c
g() { A=(1); A=6 f; echo "${A[*]}"; }; A=5 g; c
g() { A=(1 2); unset A; }; A=5 g; c
g() { read -r -a A <<< "x y"; echo "${A[*]}"; }; A=5 g; c
A=5 read -r -a A <<< "x y"; c
h() { local A=3; A=5 f; c; }; h; c
h() { local -a A=(7); A=5 f; c; }; h; c
g() { declare -ga A=(1 2); }; A=5 g; c
unset A; A=(7 8); A=5 f; c
unset A; declare -A A=([k]=v); A=5 f; c
unset A; A=0; g() { unset A; A=(1 2); }; A=5 g; c
' 2>/dev/null)
    EXPECTED='declare -- A="0"
child=unset
declare -- A="0"
child=unset
unset
child=unset
declare -x A="0"
child=0
1 2 3
declare -- A="0"
child=unset
5 x
declare -- A="0"
child=unset
5 1 2
declare -- A="0"
child=unset
1
declare -- A="0"
child=unset
declare -- A="0"
child=unset
x y
declare -- A="0"
child=unset
declare -- A="0"
child=unset
declare -- A="3"
child=unset
declare -- A="0"
child=unset
declare -a A=([0]="7")
child=unset
declare -- A="0"
child=unset
declare -a A=([0]="1" [1]="2")
child=unset
declare -a A=([0]="7" [1]="8")
child=unset
declare -A A=([k]="v" )
child=unset
declare -a A=([0]="1" [1]="2")
child=unset'
    if [ "$OUTPUT" = "$EXPECTED" ]; then
        pass_test "an array assignment to a prefix variable ends with the call ($mode)"
    else
        fail_test "array assignments to a prefix variable ($mode, got '$OUTPUT')"
    fi
done

OUTPUT=$("$CJSH_PATH" --no-config --dialect bash -c 'A=0; A=5 eval "A=(1 2)"; declare -p A' 2>/dev/null)
if [ "$OUTPUT" = 'declare -- A="0"' ]; then
    pass_test "an array assignment in a prefixed eval ends with the command in Bash mode"
else
    fail_test "array assignment in a prefixed eval (got '$OUTPUT')"
fi

# As in Bash 5.3.20, the EXIT trap sees the prefix variables of a function that runs exit.
# After set -e or an expansion error, it sees the old variables.
check_exit_prefix() {
    OUTPUT=$("$CJSH_PATH" --no-config --dialect "$1" -c '
trap '"'"'echo "$? ${A[*]-unset} $(/bin/sh -c "echo \${A-unset}")"'"'"' EXIT
'"$3" 2>/dev/null)
    if [ "$OUTPUT" = "$2" ]; then
        pass_test "EXIT trap behind a prefix: $3 ($1)"
    else
        fail_test "EXIT trap behind a prefix: $3 ($1, expected '$2', got '$OUTPUT')"
    fi
}
for mode in cjsh bash; do
    check_exit_prefix "$mode" '0 8 8' 'A=0; f() { A=8; exit; }; A=5 f'
    check_exit_prefix "$mode" '3 5 5' 'A=0; f() { exit 3; }; A=5 f'
    check_exit_prefix "$mode" '0 1 2 unset' 'A=0; f() { A=(1 2); exit; }; A=5 f'
    check_exit_prefix "$mode" '3 1 2 unset' 'unset A; f() { A=(1 2); exit 3; }; A=5 f'
    check_exit_prefix "$mode" '0 6 6' 'A=0; f() { local A=1; A=6 g; }; g() { exit; }; f'
    check_exit_prefix "$mode" '0 7 7' 'A=0; f() { A=6 g; A=7; exit; }; g() { :; }; A=5 f'
    check_exit_prefix "$mode" '1 0 unset' 'A=0; f() { A=8; set -e; false; }; A=5 f'
    check_exit_prefix "$mode" '1 0 unset' 'A=0; f() { A=(1 2); set -e; false; }; A=5 f'
    check_exit_prefix "$mode" '3 8 8' 'A=0; f() { A=8; set -e; exit 3; }; A=5 f'
    check_exit_prefix "$mode" '2 0 unset' 'A=0; f() { A=8; exit abc; }; A=5 f'
    check_exit_prefix "$mode" '2 0 unset' 'A=0; f() { A=(1 2); exit abc; }; A=5 f'
    check_exit_prefix "$mode" '127 0 unset' 'A=0; f() { A=8; : "${Z?}"; }; A=5 f'
done
# An unset in the EXIT trap removes the prefix variable and shows the previous variable again.
while IFS='~' read -r action script expected; do
    for mode in cjsh bash; do
        OUTPUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c "trap '$action' EXIT; $script" 2>/dev/null |
            tr '\n' ',')
        if [ "$OUTPUT" = "$expected" ]; then
            pass_test "unset in the EXIT trap behind a prefix: $script ($mode)"
        else
            fail_test "unset in the EXIT trap behind a prefix: $script ($mode, got '$OUTPUT')"
        fi
    done
done <<'EOF'
unset A; echo "${A-unset}"~A=0; f() { A=8; exit; }; A=5 f~0,
unset A; echo "${A-unset}"~f() { A=8; exit; }; A=5 f~unset,
unset A; echo "${A-unset}"; unset A; echo "${A-unset}"~A=0; f() { exit; }; g() { A=6 f; }; A=5 g~5,0,
unset A; echo "${A[*]}"~A=(1 2); f() { A=8; exit; }; A=5 f~1 2,
h() { unset A; echo "h=$A"; }; h; echo "$A"~A=0; f() { exit; }; A=5 f~h=0,0,
echo "$A"; A=9; unset A; /bin/sh -c "echo \${A-unset}"~export A=0; f() { exit; }; A=5 f~5,0,
unset B; echo "$A ${B-unset}"~A=0; B=1; f() { exit; }; A=5 B=6 f~5 1,
EOF
check_exit_prefix bash '0 0 unset' 'A=0; A=5 eval "A=8; exit"'
check_exit_prefix bash '127 8 8' 'A=0; f() { A=8; exec no-such-command; }; A=5 f'

# unset of element 0 of a prefix variable shows the previous variable again, as unset NAME does.
# The expected output comes from Bash 5.3.20. In the native mode, unset "NAME[0]" keeps a scalar.
OUTPUT=$("$CJSH_PATH" --no-config --dialect bash -c '
c() { echo "$? $(declare -p A 2>/dev/null || echo unset) $(/bin/sh -c "echo \${A-unset}")"; }
f() { unset "A[0]"; c; }
A=0; A=5 f; c
export A=0; A=5 f; c
unset A; A=5 f; c
A=(7 8); A=5 f; c
unset A; A=0; g() { A=6 f; c; f; }; A=5 g; c
h() { local A=3; A=5 f; c; }; h; c
g() { declare -n r=A; unset "r[0]"; c; }; A=5 g; c
g() { A=(1 2); unset "A[0]"; c; }; A=5 g; c
g() { unset "A[1]"; c; }; A=5 g; c
A=5 eval "unset \"A[0]\"; c"; c
g() { unset "A[0]"; A=(1 2); }; A=5 g; c
' 2>/dev/null)
EXPECTED='0 declare -- A="0" unset
0 declare -- A="0" unset
0 declare -x A="0" 0
0 declare -x A="0" 0
0 unset unset
0 unset unset
0 declare -a A=([0]="7" [1]="8") unset
0 declare -a A=([0]="7" [1]="8") unset
0 declare -x A="5" 5
0 declare -x A="5" 5
0 declare -- A="0" unset
0 declare -- A="0" unset
0 declare -- A="3" unset
0 declare -- A="3" unset
0 declare -- A="0" unset
0 declare -- A="0" unset
0 declare -- A="0" unset
0 declare -ax A=([1]="2") unset
0 declare -- A="0" unset
1 declare -x A="5" 5
0 declare -- A="0" unset
0 declare -- A="0" unset
0 declare -- A="0" unset
0 declare -a A=([0]="1" [1]="2") unset'
if [ "$OUTPUT" = "$EXPECTED" ]; then
    pass_test "unset of element 0 shows the variable behind a prefix (bash)"
else
    fail_test "unset of element 0 behind a prefix (bash, got '$OUTPUT')"
fi
OUTPUT=$("$CJSH_PATH" --no-config -c '
A=0; f() { unset "A[@]"; echo "${A-unset}"; }; A=5 f; g() { unset "A[0]"; echo "$A"; }; A=5 g' 2>/dev/null)
if [ "$OUTPUT" = "0
5" ]; then
    pass_test "unset of all elements shows the variable behind a prefix (cjsh)"
else
    fail_test "unset of all elements behind a prefix (cjsh, got '$OUTPUT')"
fi

# printf -v, let, getopts and wait -p write their results also to the variable behind a prefix.
# The expected output comes from Bash 5.3.20.
for mode in cjsh bash; do
    OUTPUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
c() { echo "$? $(declare -p A 2>/dev/null || echo unset) $(/bin/sh -c "echo \${A-unset}")"; unset A; }
A=0; A=5 printf -v A x; c
A=0; A=5 let A+=3 A+=1; c
A=0; A=5 printf -v "A[1]" x; c
A=0; A=5 let "A[1]=3"; c
A=0; i=1; A=5 printf -v "A[i++]" x; echo "$i"; c
A=5 printf -v A x; c
A=5 let A=3; c
export A=0; A=5 printf -v A x; c
A=(7 8); A=5 printf -v "A[1]" x; c
A=(7 8); A=5 let A=3; c
A=0; A=5 getopts a A -a; c
A=0; OPTIND=1; OPTARG=z; OPTARG=q getopts a: A -a v; echo "$OPTARG"; c
A=0; A=5 wait -p A; c
A=0; (exit 3) & A=5 wait -p A "$!"; echo "$?"; [ "$A" = "$!" ] && echo pid; unset A
A=0; A=5 command printf -v A x; c
A=0; A=5 printf -v A x >/dev/null; c
A=0; f() { local A=2; A=5 printf -v A x; echo "$A"; }; f; c
A=0; f() { A=5 let A=3; echo "$A"; }; A=6 f; c
A=0; f() { printf -v A x; echo "$A"; }; A=5 f; c
A=0; A=5 read -r A <<< x; c
A=0; A=5 let B=A+1; echo "$B"; c
A=5 printf -v "A[1]" x; c
A=5 let "A[1]=3" A=7; c
A=5 let A=7 "A[1]=3"; c
export A; A=5 printf -v "A[1]" x; c
declare -i A=0; i=1; A=5 printf -v A "i++"; echo "$i"; c
declare -ai A=(1 2); i=1; A=5 printf -v "A[1]" "i+=2"; echo "$i"; c
declare -A A=([k]=v); A=5 let A=3; c
declare -i A=0; f() { local A=2; A=5 printf -v A x; echo "$A"; A=5 printf -v A 1+1; echo "$A"; }; f; c
declare -i A=0; f() { local A=2; A=5 getopts ab A -b; echo "$A"; A=5 let A=3+1; echo "$A"; }; OPTIND=1; f; c
A=0; f() { local -i A=2; i=1; A=5 printf -v A "i++"; echo "$A $i"; }; f; c
' 2>/dev/null)
    EXPECTED='0 declare -- A="x" unset
0 declare -- A="9" unset
0 declare -a A=([0]="0" [1]="x") unset
0 declare -a A=([0]="0" [1]="3") unset
2
0 declare -a A=([0]="0" [1]="x") unset
0 declare -- A="x" unset
0 declare -- A="3" unset
0 declare -x A="x" x
0 declare -a A=([0]="7" [1]="x") unset
0 declare -a A=([0]="3" [1]="8") unset
0 declare -- A="a" unset
v
0 declare -- A="a" unset
0 unset unset
3
pid
0 declare -- A="x" unset
0 declare -- A="x" unset
x
0 declare -- A="0" unset
3
0 declare -- A="0" unset
x
0 declare -- A="0" unset
0 declare -- A="0" unset
6
0 declare -- A="0" unset
0 unset unset
0 unset unset
0 declare -a A=([0]="7" [1]="3") unset
0 declare -ax A=([1]="x") unset
2
0 declare -i A="1" unset
3
0 declare -ai A=([0]="1" [1]="3") unset
0 declare -A A=([0]="3" [k]="v" ) unset
x
1+1
0 declare -i A="0" unset
b
4
0 declare -i A="0" unset
1 2
0 declare -- A="0" unset'
    if [ "$OUTPUT" = "$EXPECTED" ]; then
        pass_test "results of builtins stay after a prefix ($mode)"
    else
        fail_test "results of builtins after a prefix ($mode, got '$OUTPUT')"
    fi
done
OUTPUT=$("$CJSH_PATH" --no-config --dialect bash -c 'A=0; A=5 eval "printf -v A x"; echo "$A"')
if [ "$OUTPUT" = 0 ]; then
    pass_test "the prefix of eval does not keep the results of its commands (bash)"
else
    fail_test "results in a prefixed eval (bash, got '$OUTPUT')"
fi
# Bash 5.3.20 replaces the old associative array with an indexed array here. cjsh keeps its data.
OUTPUT=$("$CJSH_PATH" --no-config -c 'declare -A A=([k]=v); A=5 printf -v "A[k]" x; declare -p A')
if [ "$OUTPUT" = 'declare -A A=([k]="v" )' ]; then
    pass_test "an element result behind a prefix keeps an associative array"
else
    fail_test "associative array behind a prefix (got '$OUTPUT')"
fi
# POSIX mode restores the old value, as before.
OUTPUT=$("$CJSH_PATH" --no-config --posix -c 'A=0; A=5 getopts a A -a; echo "$A"')
if [ "$OUTPUT" = 0 ]; then
    pass_test "POSIX mode restores the variable of getopts after a prefix"
else
    fail_test "getopts behind a prefix in POSIX mode (got '$OUTPUT')"
fi

echo ""
echo "Export Tests Summary:"
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"
if [ $TESTS_FAILED -eq 0 ]; then
    echo "PASS"
    exit 0
else
    echo "FAIL"
    exit 1
fi
