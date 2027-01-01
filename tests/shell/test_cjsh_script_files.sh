#!/usr/bin/env sh

# test_cjsh_script_files.sh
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

echo "Test: .cjsh files behave as regular scripts..."

TMP_DIR="$(mktemp -d)"
cleanup() {
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

SCRIPT_PATH="$TMP_DIR/test_script.cjsh"

cat <<'EOF' > "$SCRIPT_PATH"
echo "script executed"
EOF

OUT=$("$CJSH_PATH" -c "source \"$SCRIPT_PATH\"")
if [ "$OUT" != "script executed" ]; then
    echo "FAIL: sourcing .cjsh script (got '$OUT')"
    exit 1
else
    echo "PASS: sourcing .cjsh script"
fi

OUT=$("$CJSH_PATH" "$SCRIPT_PATH")
if [ "$OUT" != "script executed" ]; then
    echo "FAIL: explicit cjsh script invocation (got '$OUT')"
    exit 1
else
    echo "PASS: explicit cjsh script invocation"
fi

SOURCE_PARAMS_PATH="$TMP_DIR/source_params.cjsh"
cat <<'EOF' > "$SOURCE_PARAMS_PATH"
printf "%s|%s|%s|%s\n" "$0" "$#" "$1" "$2"
EOF

OUT=$("$CJSH_PATH" -c "set -- one two; source \"$SOURCE_PARAMS_PATH\"")
if [ "$OUT" != "$CJSH_PATH|2|one|two" ]; then
    echo "FAIL: source preserves caller parameters (got '$OUT')"
    exit 1
else
    echo "PASS: source preserves caller parameters"
fi

OUT=$("$CJSH_PATH" -c "set -- one two; . \"$SOURCE_PARAMS_PATH\"")
if [ "$OUT" != "$CJSH_PATH|2|one|two" ]; then
    echo "FAIL: dot preserves caller parameters (got '$OUT')"
    exit 1
else
    echo "PASS: dot preserves caller parameters"
fi

# A filename or shebang cannot grant execute permission.
printf '#!/usr/bin/env cjsh\necho unexpected\n' > "$TMP_DIR/with_shebang"
chmod 644 "$SCRIPT_PATH" "$TMP_DIR/with_shebang"
for FILE in "$SCRIPT_PATH" "$TMP_DIR/with_shebang"; do
    for COMMAND in "'$FILE'" "exec '$FILE'" "command '$FILE'" "out=\$('$FILE')" ": | '$FILE'"; do
        "$CJSH_PATH" --no-config -c "$COMMAND" >/dev/null 2>&1
        STATUS=$?
        if [ "$STATUS" -ne 126 ]; then
            echo "FAIL: $COMMAND without execute permission returned $STATUS"
            exit 1
        fi
    done
done
echo "PASS: direct commands require execute permission"

COMMAND_SCRIPT_PATH="$TMP_DIR/command_dispatch.cjsh"
for FIRST_LINE in '#!/bin/sh' ''; do
    printf '%s\n' "$FIRST_LINE" > "$COMMAND_SCRIPT_PATH"
    cat <<'EOF' >> "$COMMAND_SCRIPT_PATH"
if command -v cjshopt >/dev/null; then
    echo unexpected-cjsh
fi
printf '%s\n' "$0" "$#" "$1" "$2"
exit 7
EOF
    chmod +x "$COMMAND_SCRIPT_PATH"
    OUT=$("$CJSH_PATH" --no-config -c "\"$COMMAND_SCRIPT_PATH\" 'two words' ''; printf 'caller status: %s\\n' \$?" 2>&1)
    EXPECTED=$(printf '%s\n' "$COMMAND_SCRIPT_PATH" 2 "two words" "" "caller status: 7")
    if [ "$OUT" != "$EXPECTED" ]; then
        echo "FAIL: .cjsh command with first line '$FIRST_LINE' (got '$OUT')"
        exit 1
    fi
done
echo "PASS: the shebang and /bin/sh fallback preserve arguments and exit status"

# A short interpreter path keeps the shebang within the system limit.
ln -s "$CJSH_PATH" "$TMP_DIR/cjsh"
SCRIPT="$TMP_DIR/dialect"
printf '#!%s/cjsh --dialect=bash\ncjshopt dialect status\n' "$TMP_DIR" > "$SCRIPT"
chmod +x "$SCRIPT"
for COMMAND in "'$SCRIPT'" "exec '$SCRIPT'" "'$SCRIPT' | cat" "echo \$('$SCRIPT')"; do
    OUT=$("$CJSH_PATH" --no-config -c "$COMMAND" 2>&1)
    if [ "$OUT" != "bash" ]; then
        echo "FAIL: $COMMAND discarded the shebang argument (got '$OUT')"
        exit 1
    fi
done
echo "PASS: a cjsh shebang preserves its dialect argument"
