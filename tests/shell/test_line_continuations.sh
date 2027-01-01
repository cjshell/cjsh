#!/usr/bin/env sh

# test_line_continuations.sh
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

# Verifies that cjsh preserves POSIX line-continuation semantics

if [ -n "$CJSH" ]; then
    CJSH_PATH="$CJSH"
else
    CJSH_PATH="$(cd "$(dirname "$0")/../../build" && pwd)/cjsh"
fi

if [ ! -x "$CJSH_PATH" ]; then
    echo "FAIL: cjsh binary not found at $CJSH_PATH"
    exit 1
fi

echo "Test: line continuations"

TESTS_PASSED=0
TESTS_FAILED=0

pass_test() {
    TESTS_PASSED=$((TESTS_PASSED + 1))
    echo "PASS: $1"
}

fail_test() {
    TESTS_FAILED=$((TESTS_FAILED + 1))
    echo "FAIL: $1"
    exit 1
}

# 1. Basic continuation in -c scripts
OUT=$("$CJSH_PATH" -c 'printf "%s" "foo" \
"bar"')
if [ "$OUT" = "foobar" ]; then
    pass_test "basic printf continuation"
else
    fail_test "basic printf continuation (got '$OUT')"
fi

# 2. A backslash before blanks quotes a blank and is not a continuation, as in
# Bash 5.3. The next line is a new command.
OUT=$("$CJSH_PATH" -c 'printf "%s" "left" \    
"right"' 2>/dev/null)
if [ "$OUT" = "left " ]; then
    pass_test "backslash before trailing spaces"
else
    fail_test "backslash before trailing spaces (got '$OUT')"
fi

# 3. Continuations inside script files (mirrors regression case)
TMP_SCRIPT=$(mktemp)
cat <<'EOF' >"$TMP_SCRIPT"
#!/usr/bin/env cjsh
set -eu
PROGRESS_STEP=2
count=0
while [ "${count}" -lt "${PROGRESS_STEP}" ]; do
    printf 'tick %d/%d' \
        "${count}" "${PROGRESS_STEP}"
    printf '\n'
    count=$((count + 1))
done
EOF
chmod +x "$TMP_SCRIPT"
FILE_OUT=$("$CJSH_PATH" "$TMP_SCRIPT")
rm -f "$TMP_SCRIPT"
EXPECTED=$(cat <<'EOF'
tick 0/2
tick 1/2
EOF
)
if [ "$FILE_OUT" = "$EXPECTED" ]; then
    pass_test "continuation in script file"
else
    fail_test "continuation in script file (got '$FILE_OUT')"
fi

SCRIPT='set -e
fo\
o\
=\
b\
ar
printf "%s\n" "$foo"
fo\
o="two words" printenv foo'
for mode in --no-config '--no-config --posix'; do
    if OUT=$("$CJSH_PATH" $mode -c "$SCRIPT" 2>&1) &&
        [ "$OUT" = "$(printf 'bar\ntwo words')" ]; then
        pass_test "assignment with line continuations ($mode)"
    else
        fail_test "assignment with line continuations ($mode) produced '$OUT'"
    fi
done

# A backslash-newline inside a parameter name joins the name, as in Bash and Dash.
# Bash 3.2 is /bin/sh on macOS. It joins the lines of a here-document inside $( ), so functions
# print the texts.
script_text() {
    cat <<'SCRIPT_END'
x=old
xc=new
xcd=newer
set -- one
echo $x\
c "$x\
c" "${unset:-$x\
c}"
v=$x\
c; echo "$v"
echo $x\
c\
d $x\
\
c "$x\
\
c"
echo $x\
-c $x\
"q" $x\
 end
echo $1\
0 "$1\
0"
cat <<E
$x\
c
E
cat <<"E"
$x\
c
E
echo '$x\
c'
SCRIPT_END
}
SCRIPT=$(script_text)
expected_text() {
    cat <<'EXPECTED_END'
new new new
new
newer new new
old-c oldq old end
one0 one0
new
$x\
c
$x\
c
EXPECTED_END
}
EXPECTED=$(expected_text)
for mode in --no-config '--no-config --posix' '--no-config --dialect bash' '--no-config --dialect sh'; do
    if OUT=$("$CJSH_PATH" $mode -c "$SCRIPT" 2>&1) && [ "$OUT" = "$EXPECTED" ]; then
        pass_test "parameter names with line continuations ($mode)"
    else
        fail_test "parameter names with line continuations ($mode) produced '$OUT'"
    fi
    if OUT=$("$CJSH_PATH" $mode -n -c "$SCRIPT" 2>&1) && [ -z "$OUT" ]; then
        pass_test "syntax check of continued parameter names ($mode)"
    else
        fail_test "syntax check of continued parameter names ($mode) produced '$OUT'"
    fi
done

# In Zsh mode, every digit of a bare positional number belongs to the number.
OUT=$("$CJSH_PATH" --no-config --dialect zsh -c 'x=old; xc=new; set -- a b c d e f g h i ten
echo $x\
c "$1\
0"' 2>&1)
if [ "$OUT" = "new ten" ]; then
    pass_test "Zsh parameter names with line continuations"
else
    fail_test "Zsh parameter names with line continuations produced '$OUT'"
fi

# Expansion of a word list keeps the continuation outside the name. A command
# substitution in the list joins the name. Bash 5.2 gives the same result.
OUT=$("$CJSH_PATH" --no-config --dialect bash -c 'x=old; xc=new; list='\''$x\
c $(echo $x\
c)'\''; compgen -W "$list"' 2>&1)
if [ "$OUT" = "$(printf 'oldc\nnew')" ]; then
    pass_test "parameter names in a word list"
else
    fail_test "parameter names in a word list produced '$OUT'"
fi

echo ""
echo "Line Continuation Tests Summary:"
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"

if [ $TESTS_FAILED -eq 0 ]; then
    exit 0
else
    exit 1
fi
