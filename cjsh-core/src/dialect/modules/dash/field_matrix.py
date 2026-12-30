#!/usr/bin/env python3

# field_matrix.py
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


"""Compare adjacent expansions, quotes and positional parameters with different separators."""

from itertools import product
from pathlib import Path
from shlex import join, quote
import sys

from differential import compare_rows, summary


VALUES = ("", "a", " ", "  ", "a ", " b", ":", ":b", "a:", "a::b", "a : ", " :b", ": :b", "a:b ", r"\:", "*")
WORDS = (
    "$x$y", "A$x${y}B", '$x"$y"', '"$x"$y', '$x""$y', "$x${y:-:D:}", "${x:+$y}",
    "${x:+$x$y}", "${x:-$y}", '${x:-"$y"}', "${x:-:x:}", "$@", "$*", "$@:$*",
    "A$@B", '"$@"', '""$@""', "$x$@", '"$*"$@', "$@$y", "$@$@", "$x:$y",
)
SEPARATORS = ("IFS=' :'", "IFS=:", "IFS=' '", "IFS=", "unset IFS")


ARGUMENTS = (
    (), ("",), ("a",), ("", ""), ("a", ""), ("", "b"), ("a", "b"), ("a", "", "b"),
    (":a", "b:"), ("a b", "", "a : b"), (" ", " "), ("::", ":"), ("a:", ":b"),
    ("a:b", "c:d", "ef"), ("*", "?"), (r"a\:b", "c"), ("aa", "bb", "cc"),
)
OPERANDS = (
    "$@", "$*", '"$@"', '"$*"', 'X"$@"Y', "X$@Y", '"$@""$@"', '"$*"X"$@"', '"$@"X"$*"',
    '"$*"X$@', '"$@"$*', '$*"$@"', '"$@"${@+"$@"}', '${1-"$@"}', '${2+"$@"}', '${u-"$@"}',
    '${v:-"$@"}', '${x:+"$@"}', '"${u-$@}"', '"${u-"$@"}"', '"${v:-$@}"', '"${x:+$@}"',
    '${x+"a $@ b"}', '${x:+"a $* b"}', "L${u-$@}R", 'L"${u-$@}"R', '${1+"$@"}', '${1+"$*"}',
    "${u-:$@:}", '""$@', '$@""', '""$@""', '""$*""', '${u-""}$@v', 'v$@${u-""}',
)
PATTERNS = ("?", "*", "??", "a*", "*b", "a:b", "a b", "*:*", "[a-z]", r"\?", '"*"', "$x", '"$x"')
BEFORE = (
    '"$@"', '"${@}"', '"$*"', '"$@x"', '"$@@"', '"X$@"', '"$@""$@"', '"$@""$x"', '"$@"""',
    '"$@"y', '"$@"$u', '"$@"${u-}', '"$@"${u+yes}', '"${@#a}"', '"${@:-}"', '"${u-$@}"',
    '"${u-"$@"}"', '"${1+"$@"}"', '"${x+$@}"', '"$@$*"', '"$@:$@"',
)
CONDITIONAL = (
    '"${#@}"', '"${#*}"', '"${@}"', '"${@:-z}"', '"${@-}"', '"${@+}"', '"${@+yes}"',
    '"${@:+alt}"', '"${@:+$*}"', '"${@:-}"', '"${*:-z}"', '"${@#q}"', '"$@"${1+}',
    '"$@"${u#x}', '"$@"${3%?}', '"$@"${x:+}', '"$@"${x:-}', '"$@"${u:-}', '"$@"${u:+}',
)
AFTER = (
    "$x", "$u", "$@", "$*", "${x-}", "${x+}", "$x$y", '"$y"$x', '""$x', "X$x", "${u-$x}",
    '${u-""}$x', "${x:+x}$y",
)
SHOW = """show() { printf '%s:' "$#"; printf '<%s>' "$@"; echo; }
set -f
unset u
v=
y='a  : b'
"""


def compare_commands(binary, reference, label, commands, variables, arguments, initial=""):
    """Keep each script below the host argument limit and the timeout on debug builds."""
    body = "\n".join(commands)
    failures = total = 0
    batch = max(1, 6000 // (len(commands) * len(variables)))
    for start in range(0, len(arguments), batch):
        group = arguments[start:start + batch]
        calls = "\n".join("act " + join(args) for args in group)
        script = SHOW + initial + "\n"
        script += f"act() {{\n{body}\n}}\nfor x in {join(variables)}; do\n{calls}\ndone\n"
        rows = list(product(variables, group, commands))
        failures += compare_rows(binary, reference, f"{label} {initial} at {start}", script, rows)
        total += len(rows)
    return failures, total


def compare_lists(binary, reference):
    """Compare list boundaries before splitting, after pattern removal and in assignments."""
    patterns = (
        "${" + name + op + pattern + "}"
        for name, op, pattern in product(("@", "*"), ("#", "##", "%", "%%"), PATTERNS)
    )
    cases = [
        style.format(word) for word, style in product(OPERANDS, ("show {}", "show L{}R", 'a={}; show "$a"'))
    ]
    styles = ("show {}", 'show "{}"', 'show L"{}"R', 'a={}; show "$a"', 'a="{}"; show "$a"')
    cases.extend(style.format(word) for word, style in product(patterns, styles))
    adjacent = [f"show {before}{after}" for before, after in product(BEFORE, AFTER)]
    conditional = [f"show {before}{after}" for before, after in product(CONDITIONAL, AFTER)]
    single = (("a",), (" ",), (":",), ("",), ("a", ""), ("a", "b"), ("a", "", "b"))
    values = ("", " ", "a b", "a  b", " a : b ", "::")
    arguments = ((), ("",), ("", ""), ("a", ""), ("", "b"), ("a", "b"), ("a", "", "b"),
                 (" a ", " b "), ("a:", ":b"), (" ", " "))
    failures = total = 0
    for label, commands, variables, params in (
        ("list", cases, ("*",), ARGUMENTS),
        ("adjacent", adjacent, values, arguments),
        ("conditional", conditional, values, single),
    ):
        for initial in SEPARATORS:
            failed, count = compare_commands(binary, reference, label, commands, variables, params, initial)
            failures += failed
            total += count
    return failures, total


def compare_reverse_patterns(binary, reference):
    """Vary quoted punctuation in the first, middle and last arguments."""
    punctuation = "!*?[=~:/-]\\"
    arguments = [("a" + ch + "b", "ijklmnop") for ch in punctuation + "^;,."]
    arguments.extend(("abc", ch + "b", "de") for ch in punctuation)
    arguments.extend(product(
        ("", ":", "*", "[", "a?", "a:b", "ab", "abcd", "?bc", "a bc"),
        ("", " ", ":", "a:b", "b:", "b", "?", "::", r"\*", "b*b", "cd:abc:d:abcde"),
        ("", "a"),
    ))
    arguments.extend((("abc", ":a", "bc*", "def"), ("a:", "12 xyz", "zzzzzzzzz"), *ARGUMENTS[1:]))
    patterns = PATTERNS + (
        "abc", "?b", "*a*", "*c", r"\*", r"\:", r"\\", "a?", "a", "*b*", "[abc]", "x?",
        "*ab", "[!a]", "???", "b", "b*", "a:bcd", "ab??", "", "a-b", "?*", "*?", "*z?",
        "z*", '"?"', '"a"', '":"', '"b"',
    )
    commands = ['show "${@' + op + pattern + '}"' for op, pattern in product(("##", "%", "#", "%%"), patterns)]
    return compare_commands(binary, reference, "quoted list patterns", commands, ("*",), arguments)


def compare_positional(binary, reference):
    """Check default and alternative words with different lists of positional parameters."""
    parameters = ((), ("",), ("", ""), ("", "", ""), ("a", ""), ("", "b"), ("a", "b"), (" ", " "), (":", ":"))
    styles = ("{}", '"{}"', 'v={}; set -- "$v"', 'x{}z', '"x{}z"')
    rows = list(product(parameters, ("*", "@"), (":-", ":+", "-", "+"), styles))
    show = r"""printf '%d:' "$#"; printf '<%s>' "$@"; echo"""
    commands = []
    for args, name, operator, style in rows:
        word = style.format("${" + name + operator + "Z}")
        if not word.startswith("v="):
            word = "set -- " + word
        commands.append(f"set -- {join(args)}; {word}; {show}")
    failures = 0
    for initial in SEPARATORS:
        script = initial + "\n" + "\n".join(commands)
        failures += compare_rows(binary, reference, "positional " + initial, script, rows)
    return failures, len(rows) * len(SEPARATORS)


def compare(binary, reference):
    rows = list(product(VALUES, VALUES, WORDS))
    values = " ".join(map(quote, VALUES))
    commands = "\n".join("show " + word for word in WORDS)
    failures = 0
    for initial in SEPARATORS:
        script = f"""set -f
show() {{ printf '%s:' "$#"; printf '<%s>' "$@"; echo; }}
{initial}
for x in {values}; do
    for y in {values}; do
        set -- "$x" "$y"
        {commands}
    done
done
"""
        failures += compare_rows(binary, reference, initial, script, rows)
    total = len(rows) * len(SEPARATORS)
    for check in (compare_positional, compare_lists, compare_reverse_patterns):
        failed, count = check(binary, reference)
        failures += failed
        total += count
    return failures, total


if __name__ == "__main__":
    sys.exit(summary(*compare(Path(sys.argv[1]).resolve(), "/usr/bin/dash")))
