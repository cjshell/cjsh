# read_cases.py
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


"""Exercise input consumption and the final field of read."""

CASES = {
    "read optind rejected": r"""printf 'first bad last\n' | { read a OPTIND b; echo "$?:$a:$OPTIND:${b-unset}"; }""",
    "read optind eof": 'read OPTIND </dev/null; echo "$?:$OPTIND"',
    "read optind valid": r"""set -- -ab; getopts ab opt; printf '1\n' >input; read OPTIND <input; getopts ab opt; echo "$?:$opt:$OPTIND" """,
    "read optind global value": 'OPTIND=3; echo bad >input; read OPTIND <input; echo "$?:$OPTIND"',
    "read optind local": 'f() { local OPTIND=2; read OPTIND <input; echo "$?:$OPTIND"; }; echo bad >input; f; echo "$OPTIND"',
    "read optind readonly": 'readonly OPTIND=2; echo bad >input; read OPTIND <input; echo "$?:$OPTIND"',
    "read optind preserve cluster": 'set -- -ab; getopts ab x; echo bad >input; read OPTIND <input; echo "$?:$OPTIND"; getopts ab x; echo "$?:$x:$OPTIND"',
    "read optind prefix": 'set -- -a -b; OPTIND=2; OPTIND=1 true; getopts ab x; echo "$x:$OPTIND"',
    "read optind exit": """trap 'echo "$OPTIND"' EXIT; OPTIND=2; OPTIND=bad; echo after""",
    "read long option": 'echo data | { read --help; echo "$?"; read x; echo "$?:$x"; }',
    "read missing after separator": 'echo data | { read -r --; echo "$?"; read x; echo "$?:$x"; }',
    "read unsupported no argument": 'read -n </dev/null; echo "$?"',
    "read dash operand": 'echo data | { read -; echo "$?"; read x; echo "$?:$x"; }',
    "read empty operand": """echo data | { read ''; echo "$?"; read x; echo "$?:$x"; }""",
    "read after option terminator": 'echo data | { read -- -r; echo "$?"; read x; echo "$?:$x"; }',
    "read assignment operands": 'echo "hi text" | { read a= x=ignored; echo "$?:$a:$x"; }',
    "read malformed assignment": (
        'echo "hi text" | { read a bad-name=ignored; echo "$?:$a"; read x; echo "$?:$x"; }'
    ),
    "read closed descriptor": 'x=old; y=old; read x y <&-; echo "$?:<$x>:<$y>"',
    "read directory descriptor": 'x=old; read x <.; echo "$?:<$x>"',
    "read escaped last field": r"""printf '%s\n' 'a:\q' | { IFS=: read x; echo "<$x>"; }""",
    "read escaped final operand": (
        r"""printf '%s\n' 'x:a:\q' | { IFS=: read x y; echo "<$x>:<$y>"; }"""
    ),
    "read escaped final spaces": (
        r"""printf '%s\n' 'a:b: \q  ' | { IFS=' :' read x; echo "<$x>"; }"""
    ),
    "read escaped followed by data": (
        r"""printf '%s\n' 'a:\q: b ' | { IFS=' :' read x; echo "<$x>"; }"""
    ),
    "read escaped raw remainder": (
        r"""printf '%s\n' 'a:\q' | { IFS=: read -r x; printf '<%s>\n' "$x"; }"""
    ),
    "read null byte": r"""printf 'a\000b c\n' | { read x y; echo "$?:<$x>:<$y>"; }""",
    "read readonly after assignment": (
        'readonly y=old; echo "a b" | { read x y; echo "$?:$x:$y"; read z; echo "$?:$z"; }'
    ),
}
