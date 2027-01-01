#!/usr/bin/env sh

# test_export.sh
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
