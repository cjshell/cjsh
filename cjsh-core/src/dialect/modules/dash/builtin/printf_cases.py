# printf_cases.py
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


"""Compare printf directives, argument types and diagnostics with Dash."""

CASES = {
    "printf help option": "printf --help",
    "printf end of options": "printf --",
    "printf option boundary": "printf -; printf -- --; printf +x",
    "printf positional argument": "printf '%2$s %1$s' left right",
    "printf positional width": "printf '%*2$d' 5 3",
    "printf grouping flag": """printf "%'d" 1234""",
    "printf incomplete directive": "printf 'text %05.3' 12",
    "printf invalid percent": "printf '%5%'",
    "printf numeric before invalid": "printf 'header %*k' xx",
    "printf dynamic precision": "printf '<%.*s>' -3 abc 1 xyz",
    "printf repeated signed arguments": "printf '<%+d>' 077 -32 +10 0x10",
    "printf repeated unsigned arguments": "printf '<%u>' -1 075 0xff",
    "printf leading and trailing space": "printf '<%d>' ' ' '  1' '   1 '",
    "printf numeric range and suffix": "printf '%d %u' 99999999999999999999999x 99999999999999999999999",
    "printf double precision": "printf '%.17g|%.17g|%.17g' 0.1 0.2 9007199254740993",
    "printf double range": "printf '%g|%g|%g' 1e400 1e-400 1e400x",
    "printf quoted multibyte": """printf '%d|%d|%f' "'é" "'雪" "'ø" """,
    "printf UTF-8 bytes": """LC_ALL=C.UTF-8; printf '%d|%d|%f' "'é" "'雪" "'ø" """,
    "printf next command": r"""printf '%g' --; printf '%g' 2; echo "$?" """,
    "printf format stop escape": r"printf 'a\cb %b tail' 'a\cb'",
    "printf stopped padded field": r"printf '<%5b> tail' 'ab\cx' ignored",
    "printf decoded precision": r"printf '<%.4b>' 'a\0000b\tcd'",
    "printf numeric error then invalid directive": 'v=$(printf "%d:%q" bad ignored); echo "$?:$v"',
    "printf invalid in pipeline": "printf 'head %q' abc | cat",
    "printf invalid in substitution": 'x=$(printf "head %q" abc); echo "$?:$x"',
}
