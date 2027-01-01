#!/bin/sh

# test_dollar_single_quotes.sh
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

# $'...' text in both dialects, as completion writes it for names with control bytes.
CJSH=${1:-./build/release/cjsh}
passed=0
failed=0
check() {
    name=$1 expected=$2 script=$3
    shift 3
    actual=$("$CJSH" --no-config --no-system-paths "$@" -c "$script")
    status=$?
    if [ "$status" -eq 0 ] && [ "$actual" = "$expected" ]; then
        passed=$((passed + 1))
    else
        printf 'FAIL: %s (status %s)\nexpected: <%s>\nactual: <%s>\n' "$name" "$status" "$expected" "$actual"
        failed=$((failed + 1))
    fi
}
tab=$(printf '\t')
for dialect in "" --posix; do
    label=${dialect:-native}
    check "$label: escapes" "a${tab}b" "printf '%s' \$'a\\tb'" $dialect
    check "$label: quote and bang as hex" "it's!" "printf '%s' \$'it\\x27s\\x21'" $dialect
    check "$label: escaped quote" "it's" "printf '%s' \$'it\\'s'" $dialect
    check "$label: joined with other quotes" 'pre"x"post' "printf '%s' 'pre'\$'\"x\"'post" $dialect
    check "$label: ANSI-C quoted suffix pattern" "$(printf 'a\na')" \
        "x=abc; printf '%s\\n' \${x%\$'b'*}; printf '%s\\n' \"\${x%\$'b'*}\"" $dialect
    check "$label: ANSI-C quoted prefix pattern" bc \
        "x=abc; printf '%s' \"\${x#\$'a'*}\"" $dialect
    check "$label: literal and active wildcards in a pattern" a \
        "x='ab*c'; printf '%s' \"\${x%%\$'b*'*}\"" $dialect
    check "$label: pattern on a numbered parameter" a \
        "set -- a b c d e f g h i abc; printf '%s' \"\${10%\$'b'*}\"" $dialect
    check "$label: control escape" "$(printf '\001z')" "printf '%s' \$'\\cAz'" $dialect
    check "$label: uppercase ESC escape" "$(printf '\033')" "printf '%s' \$'\\E'" $dialect
    check "$label: control backslash escape" "$(printf '\034')" "printf '%s' \$'\\c\\\\'" $dialect
    check "$label: control backslash followed by text" "$(printf '\034a')" "printf '%s' \$'\\c\\\\a'" $dialect
    check "$label: double quotes stay literal" "\$'x'" "printf '%s' \"\$'x'\"" $dialect
done
# Bash 3.2 is /bin/sh on macOS. It decodes $'...' of a here-document inside $( ), so functions
# print the texts.
# In "${name-word}", native and Bash modes decode $'...' in the word. GNU Bash 5.2 gave
# each expected result. Its POSIX mode and Dash keep the text, so POSIX mode does too.
operands_text() {
    cat <<'END'
w=1
printf '[%s]' "${u-$'a\tb'}" "${u:-$'a\tb'}" "${w+$'\x41'}" "${w:+$'\x41'}"
printf '[%s]' "${v=$'x\ny'}" "${v2:=$'x\ny'}" "$v" "$v2"
printf '[%s]' "${u:-a$'\x41'b"c"$'\x42'}" "${u:-${t:-$'\x41'}}" ${q:-$'a\tb'} "${u:-$'a  b'}"
printf '[%s]' "${z[@]:-$'\x41'}" "${u:-$(echo "${t:-$'\x42'}")}"
x="${u:-$'a\tb'}"; printf '[%s]' "$x"
f() { printf '[%s]' "${u:-$'f\tg'}"; }; eval "$(declare -f f)"; f
END
}
operands=$(operands_text)
decoded="[a${tab}b][a${tab}b][A][A][x
y][x
y][x
y][x
y][aAbcB][A][a${tab}b][a  b][A][B][a${tab}b][f${tab}g]"
mode_text() {
    cat <<'END'
f() {
    x="p${u:-$'\x41'}q"; local y="p${u:-$'\x41'}q"; : "${v:=$'\x41'}"
    printf '[%s]' "$x" "$y" "$v" "${u:-$'\x41'}"
}
set -o posix
f
printf '[%s]' "${u:-$'B'}"
END
}
literal_text() {
    cat <<'END'
printf '[%s]' "$'x'" "${u:-"$'q'"}" "${u:-\$'x'}" "${u:-'$'x''}"
cat <<E
${u:-$'x'} ${u:-"${t:-$'y'}"} $(printf '%s' "${u:-$'z'}")
E
END
}
literal=$(literal_text)
kept="[\$'x'][\$'q'][\$'x']['\$'x'']\$'x' \$'y' z"
for dialect in cjsh bash; do
    check "$dialect: quoted parameter operands" "$decoded" "$operands" --dialect "$dialect"
    check "$dialect: syntax check of quoted parameter operands" "" "$operands" --dialect "$dialect" -n
    check "$dialect: literal text in quotes and here-documents" "$kept" "$literal" --dialect "$dialect"
done
check "bash: a word list keeps the quoted operand" "\$'x'" "compgen -W '\"\${u:-\$'\\''x'\\''}\"'" --dialect bash
for dialect in cjsh bash; do
    check "$dialect: a continuation between the dollar sign and the quote" "[A][aAb][A][A][A]" \
        "printf '[%s]' \$\\
'\\x41' \"\${u:-a\$\\
'\\x41'b}\" \"\${u:-\$\\
'\\x41'}\" \${u:-\$\\
'\\x41'}; f() { printf '[%s]' \$\\
'\\x41'; }; eval \"\$(declare -f f)\"; f" --dialect "$dialect"
    check "$dialect: quoted operands with a brace, a backquote, or a quote" 'a}b a`b a'"'b" \
        "echo \"\${u:-\$'a\\x7db'} \${u:-\$'a\`b'} \${u:-\$'a\\'b'}\"" --dialect "$dialect"
    check "$dialect: error text in a quoted operand" "A" \
        "(: \"\${u:?\$'\\x41'}\") 2>&1 | sed 's/^.*u: \\(.\\).*/\\1/'" --dialect "$dialect"
done
check "zsh: other quoted contexts keep their result" "//n" \
    "a=(p q r); x=(\"\${a[\$'1']}\"); printf '%s/%s/' \"\$x\" \"\${a[\${u:-\$'1'}]}\"; (( \${u:-\$'1'} == 1 )) 2>/dev/null && echo y || echo n" --dialect zsh
# The parser decides, so set -o posix does not change a function that Bash mode read.
mode_script=$(mode_text)
check "bash: quoted operands after a change to POSIX mode" "[pAq][pAq][A][A][\$'B']" \
    "$mode_script" --dialect bash
for dialect in posix zsh; do
    check "$dialect: quoted parameter operands stay literal" "\$'x'/\$'y'" \
        "printf '%s/%s' \"\${u:-\$'x'}\" \"\${v=\$'y'}\"" --dialect "$dialect"
done
check "native: suffix patterns in array assignments and subscripts" a \
    "x=abc; arr=(\"\${x%\$'b'*}\"); other=(abc); printf '%s' \"\${other[0]%\$'b'*}\"; [ \"\${arr[0]}\" = a ] || echo failed"
for dialect in "" --posix; do
    check "${dialect:-native}: \$\$ before a quote" same "x=\$\$'y'; [ \"\$x\" = \"\$\$y\" ] && echo same" $dialect
done
printf 'CJSH_TEST_COUNTS passed=%s failed=%s skipped=0\n' "$passed" "$failed"
[ "$failed" -eq 0 ]
