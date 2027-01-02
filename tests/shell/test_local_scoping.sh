#!/usr/bin/env sh

# test_local_scoping.sh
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

echo "Test: local variable scoping..."
TEST_TMPDIR=$(mktemp -d "${TMPDIR:-/tmp}/cjsh-local.XXXXXX")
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

cat > "$TEST_TMPDIR/test_local1.sh" << 'EOF'
#!/bin/sh
test_func() {
    local VAR=inside
    echo "$VAR"
}
VAR=outside
test_func
echo "$VAR"
EOF
chmod +x "$TEST_TMPDIR/test_local1.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local1.sh")
EXPECTED="inside
outside"
if [ "$OUT" = "$EXPECTED" ]; then
    pass_test "local variable doesn't affect global scope"
else
    fail_test "local variable scoping (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local1.sh"

cat > "$TEST_TMPDIR/test_local2.sh" << 'EOF'
#!/bin/sh
GLOBAL=global_value
test_func() {
    local GLOBAL=local_value
    echo "$GLOBAL"
}
test_func
echo "$GLOBAL"
EOF
chmod +x "$TEST_TMPDIR/test_local2.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local2.sh")
EXPECTED="local_value
global_value"
if [ "$OUT" = "$EXPECTED" ]; then
    pass_test "local variable shadows global"
else
    fail_test "local variable shadowing (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local2.sh"

cat > "$TEST_TMPDIR/test_local3.sh" << 'EOF'
#!/bin/sh
test_func() {
    local VAR1=one VAR2=two VAR3=three
    echo "$VAR1 $VAR2 $VAR3"
}
test_func
EOF
chmod +x "$TEST_TMPDIR/test_local3.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local3.sh")
if [ "$OUT" = "one two three" ]; then
    pass_test "multiple local variables in one declaration"
else
    fail_test "multiple local variables (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local3.sh"

cat > "$TEST_TMPDIR/test_local4.sh" << 'EOF'
#!/bin/sh
OUTER=outer_value
test_func() {
    local OUTER
    OUTER=inner_value
    echo "$OUTER"
}
test_func
echo "$OUTER"
EOF
chmod +x "$TEST_TMPDIR/test_local4.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local4.sh")
EXPECTED="inner_value
outer_value"
if [ "$OUT" = "$EXPECTED" ]; then
    pass_test "local variable declaration without assignment"
else
    fail_test "local without assignment (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local4.sh"

cat > "$TEST_TMPDIR/test_local5.sh" << 'EOF'
#!/bin/sh
outer_func() {
    local VAR=outer
    inner_func() {
        local VAR=inner
        echo "inner: $VAR"
    }
    inner_func
    echo "outer: $VAR"
}
VAR=global
outer_func
echo "global: $VAR"
EOF
chmod +x "$TEST_TMPDIR/test_local5.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local5.sh")
EXPECTED="inner: inner
outer: outer
global: global"
if [ "$OUT" = "$EXPECTED" ]; then
    pass_test "local variables in nested functions"
else
    fail_test "nested function locals (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local5.sh"

cat > "$TEST_TMPDIR/test_local6.sh" << 'EOF'
#!/bin/sh
test_func() {
    local COUNT=0
    COUNT=$((COUNT + 1))
    echo "$COUNT"
}
test_func
test_func
EOF
chmod +x "$TEST_TMPDIR/test_local6.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local6.sh")
EXPECTED="1
1"
if [ "$OUT" = "$EXPECTED" ]; then
    pass_test "local variable resets between function calls"
else
    fail_test "local variable persistence (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local6.sh"

OUT=$("$CJSH_PATH" -c "local VAR=value" 2>&1)
if [ $? -ne 0 ]; then
    pass_test "local outside function fails appropriately"
else
    fail_test "local should fail outside function"
fi

cat > "$TEST_TMPDIR/test_local7.sh" << 'EOF'
#!/bin/sh
test_func() {
    local VAR=local_val
    export VAR
    sh -c 'echo "$VAR"'
}
test_func
EOF
chmod +x "$TEST_TMPDIR/test_local7.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local7.sh" 2>&1)
if [ "$OUT" = "local_val" ]; then
    pass_test "local variable can be exported to subshells"
else
    fail_test "local with export (got '$OUT', expected 'local_val')"
fi
rm -f "$TEST_TMPDIR/test_local7.sh"

cat > "$TEST_TMPDIR/test_local7b.sh" << 'EOF'
#!/bin/sh
test_func() {
    local VAR=local_val
    export VAR
}
VAR=global_val
test_func
echo "$VAR"
EOF
chmod +x "$TEST_TMPDIR/test_local7b.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local7b.sh" 2>&1)
if [ "$OUT" = "global_val" ]; then
    pass_test "exported local doesn't persist after function"
else
    fail_test "exported local persistence (got '$OUT', expected 'global_val')"
fi
rm -f "$TEST_TMPDIR/test_local7b.sh"

cat > "$TEST_TMPDIR/test_local8.sh" << 'EOF'
#!/bin/sh
test_func() {
    local VAR='hello world $TEST'
    echo "$VAR"
}
test_func
EOF
chmod +x "$TEST_TMPDIR/test_local8.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local8.sh")
if [ "$OUT" = 'hello world $TEST' ]; then
    pass_test "local variable with special characters"
else
    fail_test "local with special chars (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local8.sh"

cat > "$TEST_TMPDIR/test_local9.sh" << 'EOF'
#!/bin/sh
factorial() {
    local n=$1
    if [ "$n" -le 1 ]; then
        echo 1
    else
        local prev=$(factorial $((n - 1)))
        echo $((n * prev))
    fi
}
factorial 5
EOF
chmod +x "$TEST_TMPDIR/test_local9.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local9.sh")
if [ "$OUT" = "120" ]; then
    pass_test "local variables in recursive function"
else
    fail_test "recursive function locals (got '$OUT', expected 120)"
fi
rm -f "$TEST_TMPDIR/test_local9.sh"

# An empty name must not stop the loop over operands.
OUT=$(perl -e 'alarm 5; exec @ARGV' "$CJSH_PATH" -c 'f() { local "" "=foo" ok=1; echo "rc=$? ok=$ok"; }; f' 2>/dev/null)
if [ "$OUT" = "rc=1 ok=1" ]; then
    pass_test "local rejects empty names and continues"
else
    fail_test "local with an empty name (got '$OUT')"
fi

cat > "$TEST_TMPDIR/test_local10.sh" << 'EOF'
#!/bin/sh
readonly GLOBAL=readonly_val
test_func() {
    local GLOBAL=local_val
    echo "$GLOBAL"
}
test_func 2>/dev/null
echo "$GLOBAL"
EOF
chmod +x "$TEST_TMPDIR/test_local10.sh"

# Bash refuses to shadow a readonly variable with local.
OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local10.sh" 2>/dev/null)
EXPECTED="readonly_val
readonly_val"
if [ "$OUT" = "$EXPECTED" ]; then
    pass_test "local cannot shadow readonly variable"
else
    fail_test "local readonly shadowing (got '$OUT', expected '$EXPECTED')"
fi
rm -f "$TEST_TMPDIR/test_local10.sh"

cat > "$TEST_TMPDIR/test_local11.sh" << 'EOF'
#!/bin/sh
test_func() {
    local VAR=value
    echo "before: $VAR"
    unset VAR
    echo "after: $VAR"
}
test_func
EOF
chmod +x "$TEST_TMPDIR/test_local11.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local11.sh")
EXPECTED="before: value
after: "
if [ "$OUT" = "$EXPECTED" ]; then
    pass_test "local variable can be unset"
else
    fail_test "local unset (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local11.sh"

cat > "$TEST_TMPDIR/test_local12.sh" << 'EOF'
#!/bin/sh
test_func() {
    local VAR=
    echo "empty: '$VAR'"
}
test_func
EOF
chmod +x "$TEST_TMPDIR/test_local12.sh"

OUT=$("$CJSH_PATH" "$TEST_TMPDIR/test_local12.sh")
if [ "$OUT" = "empty: ''" ]; then
    pass_test "local variable with empty value"
else
    fail_test "local empty value (got '$OUT')"
fi
rm -f "$TEST_TMPDIR/test_local12.sh"

OUT=$("$CJSH_PATH" --no-config -c '
    readonly ro_arr=keep
    f() {
        local ro_arr= "(" a b ")" ok=1
        echo "rc=$? ok=$ok ro=$ro_arr"
    }
    f
' 2>/dev/null)
if [ "$OUT" = "rc=1 ok=1 ro=keep" ]; then
    pass_test "local skips readonly array assignment and continues"
else
    fail_test "local readonly array assignment (got '$OUT')"
fi

ERR=$("$CJSH_PATH" --no-config -c 'f() { local 1bad= "(" a b ")"; }; f' 2>&1)
if [ "$?" -eq 1 ] && printf '%s\n' "$ERR" | grep -Fq 'invalid variable name: 1bad'; then
    pass_test "local rejects invalid array variable name"
else
    fail_test "local invalid array variable name (got '$ERR')"
fi

ERR=$("$CJSH_PATH" --no-config -c 'f() { local -a "arr=(a; b)"; }; f' 2>&1)
if [ "$?" -eq 1 ] && printf '%s\n' "$ERR" | grep -Fq 'arr: unexpected token'; then
    pass_test "local rejects an operator in the text of an array"
else
    fail_test "local unclosed array assignment (got '$ERR')"
fi

ERR=$("$CJSH_PATH" --no-config -c 'f() { local arr=([@]=val); }; f' 2>&1)
if [ "$?" -eq 1 ] && printf '%s\n' "$ERR" | grep -Fq 'cannot assign to non-numeric index'; then
    pass_test "local rejects invalid array element assignment"
else
    fail_test "local invalid array element assignment (got '$ERR')"
fi

# A local that shadows an exported variable is exported.
OUT=$("$CJSH_PATH" --no-config -c 'export Y=1; f() { local Y=2; printenv Y; }; f; printenv Y
g() { local Y; printenv Y; Y=3; printenv Y; }; g; printenv Y' 2>&1)
if [ "$OUT" = "$(printf '2\n1\n1\n3\n1')" ]; then
    pass_test "a local that shadows an exported variable goes to child processes"
else
    fail_test "local shadowing an exported variable (got '$OUT')"
fi

# As in bash, a local array hides the exported variable, also from a called function.
OUT=$("$CJSH_PATH" --no-config -c 'export P=1; child() { sh -c "echo \${P-unset}"; }
a() { local -a P=(q); child; }; a; child
b() { local -A P=([k]=q); child; }; b; child
c() { local -a P; child; P[2]=q; child; }; c; child
d() { local P=x; child; P=(q); child; }; d; child
e() { local P=(q); g; child; }; g() { local P=z; child; }; e; child' 2>&1 | tr '\n' ' ')
if [ "$OUT" = "unset 1 unset 1 1 unset 1 x unset 1 z unset 1 " ]; then
    pass_test "a local array hides an exported variable from child processes"
else
    fail_test "local array shadowing an exported variable (got '$OUT')"
fi

# As in bash, a local that loses the export attribute does not get it back.
OUT=$("$CJSH_PATH" --no-config -c 'export P=1; child() { sh -c "echo \${P-unset}"; }
a() { local P=2; unset P; P=3; child; }; a
b() { local P=2; export -n P; child; P=3; child; }; b
c() { local P=2; declare +x P; P=3; child; export P; child; }; c; child' 2>&1 | tr '\n' ' ')
if [ "$OUT" = "1 1 1 1 3 1 " ]; then
    pass_test "unset, export -n, and declare +x stop the export of a local"
else
    fail_test "unexported local (got '$OUT')"
fi

check_global_export() {
    OUT=$("$CJSH_PATH" --no-config --dialect "$1" -c "$3" 2>&1)
    STATUS=$?
    if [ "$STATUS" -eq 0 ] && [ "$OUT" = "$4" ]; then
        pass_test "declare -gx $2 in $1"
    else
        fail_test "declare -gx $2 in $1 (status $STATUS, expected '$4', got '$OUT')"
    fi
}

for dialect in cjsh bash; do
    check_global_export "$dialect" "sets or preserves the hidden global" '
        unset MODE SAVED KEEP
        MODE=original
        export SAVED=original
        KEEP=original
        child() { printenv MODE; printenv SAVED; printenv KEEP; }
        configure() {
            local MODE=temporary SAVED=temporary KEEP=temporary
            declare -gx MODE=final SAVED=final KEEP || return 1
            echo "inside=$MODE,$SAVED,$KEEP"
            child
        }
        configure || exit 1
        echo "outside=$MODE,$SAVED,$KEEP"
        child
    ' "$(printf '%s\n' inside=temporary,temporary,temporary final temporary original \
        outside=final,final,original final final original)"

    check_global_export "$dialect" "exports through bare locals and keeps assigned locals" '
        export MODE=old EMPTY=old VALUE=old
        child() { sh -c "echo \${MODE-unset},\${EMPTY-unset},\${VALUE-unset}"; }
        inner() {
            local MODE EMPTY= VALUE
            declare -gx MODE=final EMPTY=final VALUE=final || return 1
            echo "${MODE-unset},${EMPTY-unset},${VALUE-unset}"
            child
        }
        outer() {
            local MODE EMPTY VALUE=outer
            inner || return 1
            child
            MODE=later
            child
        }
        outer || exit 1
        child
    ' "$(printf '%s\n' unset,,unset final,,outer final,final,outer later,final,outer final,final,final)"

    check_global_export "$dialect" "and declare -g +x leave assigned locals exported" '
        export MODE=old SAVED=old EMPTY=old VALUE=old
        child() { sh -c "echo \${MODE-unset},\${SAVED-unset},\${EMPTY-unset},\${VALUE-unset}"; }
        inner() {
            local MODE SAVED EMPTY= VALUE
            declare -gx SAVED=final || return 1
            declare -g +x MODE=final SAVED EMPTY=final VALUE=final || return 1
            child
        }
        outer() {
            local MODE SAVED EMPTY VALUE=outer
            inner || return 1
            child
        }
        outer || exit 1
        echo "$MODE,$SAVED,$EMPTY,$VALUE"
        child
    ' "$(printf '%s\n' unset,unset,,outer unset,unset,unset,outer \
        final,final,final,final unset,unset,unset,unset)"

    check_global_export "$dialect" "preserves nested exports and an unset global" '
        unset MODE LATER
        inner() {
            local -x MODE=inner LATER=temporary
            declare -gx MODE+=final LATER || return 1
            printenv MODE
        }
        outer() {
            local -x MODE=outer
            inner || return 1
            printenv MODE
        }
        outer || exit 1
        echo "$MODE,${LATER-unset}"
        printenv MODE
        declare -p LATER
        LATER=assigned
        printenv LATER
    ' "$(printf 'inner\nouter\nfinal,unset\nfinal\ndeclare -x LATER\nassigned')"
done

# As in bash, declare -g +x changes the hidden global, and a reference exports its target name.
OUT=$("$CJSH_PATH" --dialect=bash --no-config -c 'export P=1 Q=1; child() { sh -c "echo \${P-unset}\${Q-unset}"; }
a() { local P=2; declare -g +x P; child; }; a; child
b() { local -n Q=R; child; unset -n Q; child; }; b; child
c() { local Q=2; export -n Q; declare -p Q; }; c' 2>&1 | tr '\n' ' ')
if [ "$OUT" = '21 unset1 unsetR unset1 unset1 declare -- Q="2" ' ]; then
    pass_test "declare -g +x, a reference, and declare -p use the export of each scope"
else
    fail_test "export attribute of each scope (got '$OUT')"
fi

OUT=$("$CJSH_PATH" --no-config -c 'f() { local -a P+=(x); echo "${#P[@]}:${P[0]}"; }; f' 2>&1)
if [ "$OUT" = "1:x" ]; then
    pass_test "an append creates a local array without an empty element"
else
    fail_test "append to a new local array (got '$OUT')"
fi

OUT=$("$CJSH_PATH" --no-config -c 'uname >/dev/null
f() { local PATH=/nonexistent; uname >/dev/null 2>&1 && echo found || echo notfound; }; f
g() { local PATH; PATH=/nonexistent; uname >/dev/null 2>&1 && echo found || echo notfound; }; g
uname >/dev/null && echo restored' 2>&1)
if [ "$OUT" = "$(printf 'notfound\nnotfound\nrestored')" ]; then
    pass_test "a local PATH changes command lookup"
else
    fail_test "local PATH command lookup (got '$OUT')"
fi

# Bash 5.3 gives the same output for each of these cases.
check_readonly_local() {
    OUT=$("$CJSH_PATH" --no-config -c "$2" 2>/dev/null)
    if [ "$OUT" = "$3" ]; then
        pass_test "$1"
    else
        fail_test "$1 (expected '$3', got '$OUT')"
    fi
}

check_readonly_local "readonly on a local variable ends with its function" \
    'f() { local r=1; readonly r; echo "$r"; }; f; f; r=2; echo "$r"' "$(printf '1\n1\n2')"
check_readonly_local "readonly NAME=VALUE assigns a local variable" \
    'r=0; f() { local r; readonly r=1; echo "$r"; }; f; f; echo "$r"' "$(printf '1\n1\n0')"
check_readonly_local "readonly marks the local variable of a caller" \
    'g() { readonly r=7; }; f() { local r=1; g; echo "$r"; (r=2); echo "$r"; }; f; r=3; echo "$r"' \
    "$(printf '7\n7\n3')"
check_readonly_local "readonly marks a local array" \
    'f() { local -a r=(1 2); readonly r; echo "${r[@]}"; }; f; f; r=3; echo "$r"' \
    "$(printf '1 2\n1 2\n3')"
check_readonly_local "a repeated readonly keeps the scope of a local variable" \
    'f() { local r=1; readonly r; readonly r; }; f; r=2; echo "$r"' "2"
check_readonly_local "readonly in a function without a local variable stays global" \
    'f() { readonly r=1; }; f; (r=2); echo "$r"' "1"
check_readonly_local "readonly follows a nameref" \
    'declare -n ref=x; readonly ref=1; (x=2; echo "$x"); echo "$x"' "$(printf '1\n1')"

# Deep in-process recursion preserves locals, positional parameters, dynamic scope, and return values.
OUT=$("$CJSH_PATH" --no-config -c '
result=0
seen_outer=
sum_in_process() {
    local n=$1
    local tag="frame-$n"
    shift
    local rest_count=$#
    if [ "$n" -eq 1 ]; then
        seen_outer=$outer_local
        result=$((result + n))
        return 7
    fi
    sum_in_process $((n - 1)) "$@" "$n"
    local child_rc=$?
    if [ "$tag" != "frame-$n" ] || [ "$rest_count" -ne $((60 - n)) ] || [ "$child_rc" -ne 7 ]; then
        echo "MISMATCH:$n:$tag:$rest_count:$child_rc"
        return 1
    fi
    result=$((result + n))
    return "$child_rc"
}
outer() {
    local outer_local="from-outer"
    sum_in_process 60
    echo "rc=$? sum=$result seen=$seen_outer"
}
outer
' 2>&1)
if [ "$OUT" = "rc=7 sum=1830 seen=from-outer" ]; then
    pass_test "deep in-process recursion preserves locals, arguments, and return status"
else
    fail_test "deep in-process recursion failed (got '$OUT')"
fi

OUT=$("$CJSH_PATH" --no-config -c '
is_even() {
    local n=$1
    if [ "$n" -eq 0 ]; then
        return 0
    fi
    is_odd $((n - 1))
}
is_odd() {
    local n=$1
    if [ "$n" -eq 0 ]; then
        return 1
    fi
    is_even $((n - 1))
}
is_even 40; e40=$?
is_even 41; e41=$?
is_odd 41; o41=$?
echo "$e40 $e41 $o41"
' 2>&1)
if [ "$OUT" = "0 1 0" ]; then
    pass_test "mutual in-process function recursion unwinds cleanly"
else
    fail_test "mutual in-process function recursion failed (got '$OUT')"
fi

# A prefix assignment to a function is a variable of that function. declare -g changes the
# global behind it. Each block prints one line for each observation.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
child() { /bin/sh -c "echo \"$1=\${V-unset}\""; }
V=original
f() { declare -g V=global; echo "inside=$V"; child inside-child; }
V=prefix f
echo "outside=$V"; child outside-child

unset V; V=original
f() { declare -gx V=global; echo "x-inside=$V"; child x-inside-child; }
V=prefix f
echo "x-outside=$V"; child x-outside-child

unset V; V=original
f() { local V=local; declare -g V=global; echo "local-inside=$V"; child local-child; }
V=prefix f
echo "local-outside=$V"; child local-outside-child

unset V
f() { declare -g V=global; echo "unset-inside=$V"; }
V=prefix f
echo "unset-outside=$V"; child unset-outside-child

unset V; V=original
g() { declare -g V=global; echo "nested-g=$V"; child nested-child; }
f() { g; echo "nested-f=$V"; V=inner g; echo "nested-f=$V"; }
V=prefix f
echo "nested-outside=$V"; child nested-outside-child

unset V; V=original
f() { echo "plain-inside=$V"; V=changed; }
V=prefix f
echo "plain-outside=$V"
' 2>&1)
    EXPECTED="inside=prefix
inside-child=prefix
outside=global
outside-child=unset
x-inside=prefix
x-inside-child=prefix
x-outside=global
x-outside-child=global
local-inside=local
local-child=local
local-outside=global
local-outside-child=unset
unset-inside=prefix
unset-outside=global
unset-outside-child=unset
nested-g=prefix
nested-child=prefix
nested-f=prefix
nested-g=inner
nested-child=inner
nested-f=prefix
nested-outside=global
nested-outside-child=unset
plain-inside=prefix
plain-outside=original"
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "declare -g changes the global behind a prefix assignment ($mode)"
    else
        fail_test "declare -g behind a prefix assignment ($mode, got '$OUT')"
    fi

    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
V=base
f() { declare -g V+=A; declare -g V+=B; echo "$V"; }
V=p f; declare -p V
unset V; V=7
f() { declare -gi V=V+1; declare -g V+=V+1; echo "$V"; }
V=1 f; V+=1; declare -p V
unset V; V=(a b)
f() { declare -ga V+=(c "$V"); echo "$V"; }
V=p f; declare -p V
unset V
f() { declare -gai V=([V]=V+1 V+2); echo "$V"; }
V=1 f; declare -p V
unset V
f() { declare -gA V=([k]=v); declare -ga "W=(\$W x)"; echo "$V$W"; }
V=p W=q f; declare -p V W
unset V; V=base; R=base
f() { declare -gr R=new; R=changed; echo "$R"; declare -g R=again || echo "rc=$?"; } 2>/dev/null
R=p f; declare -p R
export V=base
f() { declare -g +x V; printenv V; }
V=p f; declare -p V
unset V
f() { declare -g V; echo "$V"; }
V=p f; declare -p V
unset V; W=w
f() { declare -gn V=W; echo "$V"; }
V=p f; echo "$V"; unset -n V
unset V; V=base; declare -n ref=V
f() { declare -g ref=new; echo "$V"; }
V=p f; echo "$V"
V=p declare -g V=builtin; echo "$V"
unset -n ref; export V=base
f() { local V; V=p g; printenv V; }
g() { declare -g V=new; printenv V; }
f
f() { declare -g V=new; unset V; echo "$V"; }
V=p f
' 2>&1)
    EXPECTED='p
declare -- V="baseAB"
1
declare -i V="5"
p
declare -a V=([0]="a" [1]="b" [2]="c" [3]="p")
1
declare -ai V=([1]="2" [2]="3")
pq
declare -A V=([k]="v" )
declare -a W=([0]="q" [1]="x")
changed
rc=1
declare -r R="new"
p
declare -- V="base"
p
declare -- V
p
w
p
new
builtin
p
new
new'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "declare -g keeps types and attributes behind a prefix assignment ($mode)"
    else
        fail_test "declare -g types behind a prefix assignment ($mode, got '$OUT')"
    fi

    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
V=o; f() { declare -g "V[1]=x"; echo "$V"; }
V=p f; declare -p V
unset V; V=(a b c); f() { declare -g "V[V]=x"; declare -g "V[0]+=y"; echo "${V[@]}"; }
V=2 f; declare -p V
unset V; declare -A V=([k]=a); f() { declare -g "V[k]=x" "V[\$V]=z"; echo "$V"; }
V=p f; echo "${#V[@]} ${V[k]} ${V[p]}"
unset V; declare -ai V=(1 2); f() { declare -g "V[1]+=V+1"; echo "$V"; }
V=5 f; declare -p V
unset V; V=o; V=p eval "declare -g V=n; export V"; declare -p V; printenv V
unset V; V=o; V=p eval "declare -g V=n; export V=z"; declare -p V
unset V; V=o; V=p eval "export V; declare -g V=n"; declare -p V; printenv V
unset V; V=o; V=p eval "export V=z; declare -g V+=n"; declare -p V
unset V; f() { declare -gA "V[a b]=x"; }; V=2 f; echo "${#V[@]} ${V[a b]}"
unset V; V=(a); f() { declare -ga "V[V]=x"; }; V=2 f; declare -p V
g() { local V=local; declare -g V=n; echo "$V"; }
unset V; V=o; V=p eval "export V; g"; declare -p V
unset V; V=o; V=p eval "export V=z; g"; printenv V
g() { local V=local; declare -g V+=n; echo "$V"; }
unset V; V=o; V=p eval "export V=z; g"; declare -p V
V=o; V=p eval "declare -g V=n; readonly V"; declare -p V
' 2>&1)
    EXPECTED='p
declare -a V=([0]="o" [1]="x")
2
declare -a V=([0]="ay" [1]="b" [2]="x")
p
2 x z
5
declare -ai V=([0]="1" [1]="8")
declare -x V="n"
n
declare -x V="z"
declare -x V="n"
n
declare -x V="zn"
1 x
declare -a V=([0]="a" [2]="x")
local
declare -x V="n"
local
n
local
declare -x V="zn"
declare -rx V="n"'
    if [ "$mode" = bash ]; then
        # Bash 5.3 does not keep the prefix variable of eval after export or readonly.
        EXPECTED='p
declare -a V=([0]="o" [1]="x")
2
declare -a V=([0]="ay" [1]="b" [2]="x")
p
2 x z
5
declare -ai V=([0]="1" [1]="8")
declare -- V="n"
declare -- V="n"
declare -- V="n"
declare -- V="on"
1 x
declare -a V=([0]="a" [2]="x")
local
declare -- V="n"
local
local
declare -- V="on"
declare -- V="n"'
    fi
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "declare -g reaches elements and combines with export behind a prefix ($mode)"
    else
        fail_test "declare -g elements or export behind a prefix ($mode, got '$OUT')"
    fi
done

# An error, readonly, and the command path also apply to the global behind a prefix.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
(f() { declare -gi V=1+; }; V=1 f; echo bad)
(f() { declare -gai V=("1+"); }; V=1 f; echo bad)
(f() { declare -gr V=5; }; V=1 f; V=2 && echo bad)
(f() { declare -gr V; }; V=o; V=1 f; V=2 && echo bad)
V=o; f() { declare -g V+=x; echo "$V"; }; V=p f; echo "$V"
unset V; declare -A V=([k]=a); f() { declare -g V=([k]=b [$V]=c); echo "$V"; }; V=p f; echo "${V[k]}${V[p]}"
PATH=/bin:/usr/bin; f() { declare -g PATH=/usr/bin; echo "$PATH"; type sh >/dev/null; echo $?; }
PATH=/bin f; echo "$PATH"
' 2>/dev/null)
    EXPECTED='p
ox
p
bc
/bin
0
/usr/bin'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "declare -g reports errors and keeps readonly behind a prefix ($mode)"
    else
        fail_test "declare -g errors or readonly behind a prefix ($mode, got '$OUT')"
    fi
done

# declare -g names the global scope, so a local nameref of the same name does not apply.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
child() { /bin/sh -c "echo \"child=\${V-unset}:\${W-unset}\""; }
reset() { unset -n V W; unset V W Z; W=target; }
f() { local -n V=W; declare -g V=global; echo "inside=$V"; child; }
reset; f; echo "W=$W"; declare -p V; child
f() { local -n V=W; declare -gx V=global; echo "inside=$V"; child; }
reset; f; echo "W=$W"; declare -p V; child
f() { local -n V=W; declare -g V+=A; declare -g V+=B; echo "inside=$V"; }
reset; V=base; f; echo "W=$W V=$V"
g() { declare -g V=global; echo "callee=$V"; }
f() { local -n V=W; g; echo "caller=$V"; }
reset; V=base; f; echo "W=$W V=$V"
f() { declare -g V=global; echo "inside=$V"; }
reset; declare -n V=W; f; echo "W=$W"; declare -p V
f() { local -n V=Z; declare -g V=global; echo "inside=$V"; }
reset; Z=other; declare -n V=W; f; echo "W=$W Z=$Z"
f() { local -n W=Z; declare -g V=global; echo "inside=$W"; }
reset; Z=other; declare -n V=W; f; echo "W=$W Z=$Z"
f() { local -n V; declare -g V=W; }
reset; f; declare -p V W
f() { local -n V=W; declare -gi V=2+5; }
reset; f; declare -p V W
f() { local -n V=W; declare -ga V=(a b); declare -g V+=(c); declare -ga "V+=(d)"; }
reset; f; declare -p V W
f() { local -n V=W; declare -gA V=([k]=v); }
reset; f; declare -p V W
f() { local -n V=W; declare -g V=new; echo "inside=$V"; }
reset; V=base; V=prefix f; echo "W=$W V=$V"
f() { local -n V=W; declare -g "V[1]=x"; }
reset; V=(a b); W=(c d); f; declare -p V W
' 2>&1)
    EXPECTED='inside=target
child=unset:unset
W=target
declare -- V="global"
child=unset:unset
inside=target
child=global:unset
W=target
declare -x V="global"
child=global:unset
inside=target
W=target V=baseAB
callee=target
caller=target
W=target V=global
inside=global
W=global
declare -n V="W"
inside=other
W=global Z=other
inside=other
W=global Z=other
declare -- V="W"
declare -- W="target"
declare -i V="7"
declare -- W="target"
declare -a V=([0]="a" [1]="b" [2]="c" [3]="d")
declare -- W="target"
declare -A V=([k]="v" )
declare -- W="target"
inside=target
W=target V=new
declare -a V=([0]="a" [1]="x")
declare -a W=([0]="c" [1]="d")'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "declare -g does not write through a local nameref ($mode)"
    else
        fail_test "declare -g with a local nameref ($mode, got '$OUT')"
    fi
done

# A global nameref to an element changes the global behind a prefix. A coprocess still uses a
# visible nameref for its process ID.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
declare -A m=([k]=1); declare -n V="m[k]"; f() { declare -g V=x; echo "$m"; }; m=pre f; declare -p m
a=(a b c); declare -n W="a[1]"; f() { declare -g W=x; echo "$a"; }; a=pre f; declare -p a
f() { local -n COPROC_PID=X; coproc { cat; }; echo "${X:+set} ${COPROC_PID:+set}"; kill "$!"; }
f 2>/dev/null; echo "${X:+set} ${COPROC_PID-unset}"
' 2>&1)
    EXPECTED='pre
declare -A m=([k]="x" )
pre
declare -a a=([0]="a" [1]="x" [2]="c")
set set
set unset'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "a global nameref to an element works behind a prefix ($mode)"
    else
        fail_test "declare -g with a nameref to an element, or coproc ($mode, got '$OUT')"
    fi
done

# An error in the value that export or readonly keeps ends the command. Native mode keeps the prefix
# of a special builtin, so "command" makes both modes use a temporary prefix.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
(declare -i V=1; V=1 command export V=1/0; echo bad); echo "$?"
(declare -i V=1; V=1 command readonly V=1/0; echo bad); echo "$?"
(declare -i V=1; V=1/0 command export V; echo bad); echo "$?"
(f() { local -i V=1; V=1 command export V=1/0; echo bad; }; f; echo bad); echo "$?"
(declare -i V=5; V=1 command export V=V+1; echo bad); echo "$?"
(declare -i V=1; V=1 declare -x V=1/0; echo bad); echo "$?"
declare -i V=5; V=1 command export V=2+3; declare -p V
V=1 command readonly V=V2+4; declare -p V
' 2>/dev/null)
    EXPECTED='1
1
1
1
1
1
declare -ix V="5"
declare -irx V="4"'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "an integer error behind a prefix ($mode)"
    else
        fail_test "an integer error behind a prefix ($mode, got '$OUT')"
    fi
done

# export -n and declare +x show a child process the value from before the prefix.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
export A=0
k() { /bin/sh -c "echo \${A-unset}"; }
g() { export -n A; k; }
f() { local A=1; A=5 g; }; f; A=5 g; k
g() { declare +x A; k; }; f; A=5 g; k
g() { local A; export -n A; k; }; A=5 g
g() { export -n A; A=6; k; declare -p A; echo "${A@a}"; export A; k; }; A=5 g; declare -p A
g() { export -n A; A=(1 2); k; }; A=5 g; declare -p A
h() { export -n A; k; }; g() { A=6 h; k; }; A=5 g
h() { k; local A=3; k; }; g() { export -n A; h; A=7 k; k; }; A=5 g
A=5 command eval "export -n A; k; export A=6; k"; A=0
h() { export -n A; declare -g A=9; k; }; g() { export -n A; A=6 h; k; }; A=5 g; declare -p A
h() { declare -g A=8; k; }; g() { export -n A; local -x A=3; h; }; A=5 g; declare -p A
B=old; g() { export -n B; /bin/sh -c "echo \${B-unset}"; }; B=5 g; declare -p B
' 2>&1)
    EXPECTED='1
0
0
1
0
0
0
0
declare -- A="6"

6
declare -x A="0"
0
declare -x A="0"
5
5
0
0
7
0
0
6
9
9
declare -x A="9"
3
declare -x A="8"
unset
declare -- B="old"'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "export -n behind a prefix ($mode)"
    else
        fail_test "export -n behind a prefix ($mode, got '$OUT')"
    fi
done

# A declaration without -n changes the target of a nameref.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
declare -n V=W
f() { declare -gi V=2+3; declare -gx V; }; f; declare -p V W; unset W
for flag in i x l u r; do
    (f() { declare "-g$flag" V; }; f; declare -p V W)
    (f() { declare "-g$flag" V=Ab; }; f; declare -p V W)
    (f() { declare "-g$flag" W=Ab; }; f; declare -p W)
done
declare -ixl V=4; declare -p V W; declare +i +x V; f() { declare -g +l V; }; f; declare -p V W; unset W
f() { declare -gi V=(1+1 2+2); }; f; declare -p V W; unset W
f() { local -n R=L; declare -i R=2+3; declare -p R L; }; f; echo "${L-unset}"
f() { local V=own; declare -i V=1+1; declare -p V; }; f; declare -p V
declare -n E="a[1]"; a=(1 2); f() { declare -gi E=3+4; }; f; declare -p E a
readonly W=ro; declare -i V 2>/dev/null; echo "$?"; declare -p W
' 2>&1)
    EXPECTED='declare -n V="W"
declare -ix W="5"
declare -n V="W"
declare -i W
declare -n V="W"
declare -i W="0"
declare -i W="0"
declare -n V="W"
declare -x W
declare -n V="W"
declare -x W="Ab"
declare -x W="Ab"
declare -n V="W"
declare -l W
declare -n V="W"
declare -l W="ab"
declare -l W="ab"
declare -n V="W"
declare -u W
declare -n V="W"
declare -u W="AB"
declare -u W="AB"
declare -n V="W"
declare -r W
declare -n V="W"
declare -r W="Ab"
declare -r W="Ab"
declare -n V="W"
declare -ixl W="4"
declare -n V="W"
declare -- W="4"
declare -n V="W"
declare -ai W=([0]="2" [1]="4")
declare -n R="L"
declare -i L="5"
unset
declare -i V="2"
declare -n V="W"
declare -n E="a[1]"
declare -ai a=([0]="1" [1]="7")
1
declare -r W="ro"'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "the attributes of a nameref target ($mode)"
    else
        fail_test "the attributes of a nameref target ($mode, got '$OUT')"
    fi
done

# An inner prefix of a declaration leaves the prefix of the function behind the new local.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
k() { /bin/sh -c "echo \${A-unset}"; }
f() { export -n A; A=b declare -x A=3; declare -p A; A=4; k; }; A=5 f
f() { export -n A; A=b command declare -x A=3; echo "${A@a}"; }; A=5 f
f() { A=b declare -x A=3; export -n A; k; export A; k; }; A=5 f
export A=0
f() { A=b local A; export -n A; k; }; A=5 f; k
f() { A=b declare -x A=3; export -n A; g; }; g() { k; export -n A; k; }; A=5 f; k
' 2>&1)
    EXPECTED='declare -x A="3"
4
x
5
3
5
0
5
5
0'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "export after a declaration with its own prefix ($mode)"
    else
        fail_test "export after a declaration with its own prefix ($mode, got '$OUT')"
    fi
done

# declare -g uses the readonly attribute of the global, not of a local.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
W=9
for flag in -i -l -u -x +i +x +r; do
    (f() { local -r W=1; declare -g "$flag" W; echo "$? $W"; }; f; declare -p W)
done
(f() { local -r W=1; declare -ga W=(1 2); echo "$? $W"; }; f; declare -p W)
(declare -n V=W; f() { local -r W=1; declare -gi V=2+3; echo "$? $W"; }; f; declare -p W)
(f() { local W=l; declare -gr W=7; W=2; echo "$W"; declare -p W; declare -g W=3; echo "$?"; }; f; declare -p W)
(declare -n V=W; f() { local W=l; declare -gr V; W=2; echo "$W"; }; f; declare -p W)
(f() { local W=l; declare -gr W; g; echo "$W"; }; g() { local W=k; W=m; echo "$W"; }; f; declare -p W)
(f() { local W=l; declare -gr W; g; echo "$W"; }; g() { unset W; echo "$W"; }; f; declare -p W)
(f() { local W=l; W=2 g; W=4; echo "$W"; }; g() { declare -gr W; W=3; echo "$W"; }; f; declare -p W)
(f() { local W=l; declare -gr W; W=2 g; echo "$W"; }; g() { declare -g W=8; echo "$? $W"; }; f; declare -p W)
readonly W; f() { declare -gi W; echo "$?"; declare -gl W; echo "$?"; declare -gu W; echo "$?"; }; f; declare -p W
' 2>/dev/null)
    EXPECTED='0 1
declare -i W="9"
0 1
declare -l W="9"
0 1
declare -u W="9"
0 1
declare -x W="9"
0 1
declare -- W="9"
0 1
declare -- W="9"
0 1
declare -- W="9"
0 1
declare -a W=([0]="1" [1]="2")
0 1
declare -i W="5"
2
declare -- W="2"
1
declare -r W="7"
2
declare -r W="9"
m
l
declare -r W="9"
9
9
declare -r W="9"
3
4
declare -r W="9"
1 2
l
declare -r W="9"
1
1
1
declare -r W="9"'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "a readonly global behind a local ($mode)"
    else
        fail_test "a readonly global behind a local ($mode, got '$OUT')"
    fi
done

# A local inherits the export attribute of a variable without a scalar value.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
k() { /bin/sh -c "echo \${A-unset}"; }
export A; f() { local A=2; echo "${A@a}"; k; }; f; k
A=(1 2); f; k
' 2>&1)
    EXPECTED='x
2
unset
x
2
unset'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "the export of a variable without a value ($mode)"
    else
        fail_test "the export of a variable without a value ($mode, got '$OUT')"
    fi
done

# Native mode keeps the prefix of a special builtin, and lists only the exported variables.
OUT=$("$CJSH_PATH" --no-config -c '
export A=0
f() { export -n A; export -p | grep " A="; A=b :; declare -p A; A=c; /bin/sh -c "echo \$A"; export -p | grep " A="; }; A=5 f
')
EXPECTED='declare -x A="b"
c
export A='"'c'"
if [ "$OUT" = "$EXPECTED" ]; then
    pass_test "the list of exports in native mode"
else
    fail_test "the list of exports in native mode (got '$OUT')"
fi

# A prefix of eval is an outer value for a function that eval runs.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
k() { /bin/sh -c "echo \${A-unset}"; }
f() { local A=3; export -n A; k; }
A=5 command eval f
export A=0
A=5 command eval f
g() { A=6 command eval f; k; }; A=5 g
A=6 command eval "A=5 f"; A=6 command eval "B=5 f"
h() { A=7 command declare -x A=3; export -n A; k; }; A=5 command eval h
' 2>&1)
    EXPECTED='5
5
6
5
6
6
5'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "export -n in a function that eval runs ($mode)"
    else
        fail_test "export -n in a function that eval runs ($mode, got '$OUT')"
    fi
done

# A local array behind a prefix does not change the outer declaration.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
export A
f() { A=9; local A=(3); }; A=5 f; declare -p A
f() { local -r A=(3 4); }; A=5 command eval "f; declare -x A"; declare -p A
' 2>&1)
    EXPECTED='declare -x A
declare -x A="5"'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "a local array behind a prefix ($mode)"
    else
        fail_test "a local array behind a prefix ($mode, got '$OUT')"
    fi
done

# Expanding a later assignment must leave the local array visible after the command.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
show() { echo "$A:$B:$C"; }
nested() { A=5 B=6 C=7 show; }
f() {
    local A=1
    A=(2 3)
    A=5 true
    echo "[$A]"
    A=5 B=6 true
    echo "[$A]"
}
caller() {
    local -a A=(2 3)
    nested
    echo "[$A] [${A[1]}]"
}
g() {
    local -a A=(2 3)
    A=5 B=$A /bin/sh -c "echo \$B"
    echo "[$A] [${A[1]}]"
}
h() {
    local -A A=([0]=zero [key]=value)
    A=5 B=6 true
    echo "[$A] [${A[key]}]"
}
f
caller
g
h
' 2>&1)
    EXPECTED='[2]
[2]
5:6:7
[2] [3]
5
[2] [3]
[zero] [value]'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "a local array after multiple prefix assignments ($mode)"
    else
        fail_test "a local array after multiple prefix assignments ($mode, got '$OUT')"
    fi
done

# export and readonly change a local that eval declares, not the prefix of eval.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
k() { /bin/sh -c "echo \${A-unset}"; }
for action in "readonly A" "export A" "readonly A=9" "export A=9" "declare -x A"; do
    f() { A=x command eval "local A=3; $action; echo \$A; k"; }; f; echo "${A-unset}"
done
' 2>&1)
    EXPECTED='3
3
unset
3
3
unset
9
9
unset
9
9
unset
3
3
unset'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "export of a local that eval declares ($mode)"
    else
        fail_test "export of a local that eval declares ($mode, got '$OUT')"
    fi
done

# A stage of a pipeline and a background job keep the variable behind the prefix.
for mode in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
k() { /bin/sh -c "echo \${A-unset}"; }
export A=0
f() { export -n A; k; }; A=5 f | cat; true | A=5 f; A=5 f & wait
f() { declare +x A; k; }; A=5 f | cat
g() { export -n A; k; }; f() { local A=1; A=5 g | cat; }; f
f() { declare -p A; declare -g A=8; echo $A; unset A; echo $A; }; A=5 f | cat
' 2>&1)
    EXPECTED='0
0
0
0
1
declare -x A="5"
5
8'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "a prefix in a forked stage ($mode)"
    else
        fail_test "a prefix in a forked stage ($mode, got '$OUT')"
    fi
done

# The shell variables of a forked stage contain the prefix.
for mode in cjsh bash posix sh; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
k() { /bin/sh -c "echo \${A-unset}"; }
A=1; x=a:b
f() { echo $A; k; }; A=5 f | cat; A=5 f & wait; echo $A
A=5 eval "echo \$A; export A=3; k" | cat
g() { set -- $x; echo $#; }; IFS=: g | cat
' 2>&1)
    EXPECTED='5
5
5
5
1
5
3
2'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "the value of a prefix in a forked stage ($mode)"
    else
        fail_test "the value of a prefix in a forked stage ($mode, got '$OUT')"
    fi
done

# POSIX mode does not set a variable that has no value.
for mode in posix sh; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$mode" -c '
k() { /bin/sh -c "echo \${A-unset}"; }
A=7 command eval "unset A; export A; k"; k; echo ${A-unset}
A=7 command eval "unset A; readonly A; k"; k
' 2>&1)
    EXPECTED='unset
unset
unset
unset
unset'
    if [ "$OUT" = "$EXPECTED" ]; then
        pass_test "export after unset behind a prefix ($mode)"
    else
        fail_test "export after unset behind a prefix ($mode, got '$OUT')"
    fi
done

echo ""
echo "Local Variable Scoping Tests Summary:"
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"
if [ $TESTS_FAILED -eq 0 ]; then
    echo "PASS"
    exit 0
else
    echo "FAIL"
    exit 1
fi
