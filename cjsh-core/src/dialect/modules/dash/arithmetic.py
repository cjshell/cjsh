# arithmetic.py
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


"""Compare integer syntax, variable reads and assignment order with Dash."""

from itertools import product
from pathlib import Path
import sys

from differential import compare_rows, summary


CASES = {
    "arithmetic signs": 'x=2; y=3; echo "$((--x)):$((x--y)):$((x++y)):$x:$y"',
    "arithmetic postfix": 'x=2; echo "$((x++))"; echo "$x"',
    "arithmetic empty": 'echo "$(( ))"',
    "arithmetic comma": 'echo "$((1,2))"',
    "arithmetic subscript": 'echo "$((value[1]))"',
    "arithmetic invalid target": 'echo "$(((x)=2))"',
    "arithmetic octal digit": 'echo "$((08))"',
    "arithmetic nested invalid literal": 'echo "$(((08)))"',
    "arithmetic conditional delimiter": 'echo "$((1 ? 2))"',
    "arithmetic bases": 'echo "$((010)):$((0xFF)):$((0b1010))"',
    "arithmetic literal range": 'echo "$((9223372036854775808)):$((0xffffffffffffffff))"',
    "arithmetic variable range": 'v=9223372036854775808; echo "$((v))"',
    "arithmetic variable minimum": 'v=-9223372036854775808; echo "$((v))"',
    "arithmetic variable bases": 'a=+010; b=" -0x10 "; c=0b11; echo "$((a)):$((b)):$((c))"',
    "arithmetic empty variable": 'a="  "; b=; echo "$((a+b))"',
    "arithmetic variable sign": 'a=--2; echo "$((a))"',
    "arithmetic expanded variable": 'v=1+2; echo "$(($v*3))"',
    "arithmetic expanded error": 'v=2; echo "$(($v / 0))"',
    "arithmetic nounset": 'set -u; echo "$((x)):$((x+=2)):$x"',
    "arithmetic precedence": 'echo "$((2+3*4<<1)):$((7&3^2|1)):$((1?2:3?4:5))"',
    "arithmetic short circuit": (
        'v=bad; x=2; echo "$((0&&v)):$((1||1/0)):$((1?x=3:(x=4))):$x"'
    ),
    "arithmetic assignment order": 'x=2; echo "$((x+=(x=3))):$x:$((x+(x=4))):$x"',
    "arithmetic assignment before read": 'x=bad; echo "$((x+=x=3)):$x"',
    "arithmetic readonly": 'readonly x=2; echo "$((x=3))"; echo after',
}


def script(expression):
    return f'x=7; y=5; v=bad; r=$(({expression})); echo "$r:$x:$y"'


# Keep errors and short circuits in separate processes so that a failure can end the shell.
for expression in (
    "(x)", "(x)=2", "++x", "x++", "--x", "x--", "x**2", "2**3**2", "x+=", "x%=", "1?2", ":",
    "a:b", "x?y:", "x?:3", "(x=2)=3", "x ? x=3:y=4", "x?x=3:y+=4", "1 && 1/0", "0&&x/0", "v/0",
    "1||v", "0?1/0:2", "0?x++:2", "1?2:3/0", "v=2", "v+=1", "v=v=2", "x + v + (v=3)",
    "v || (v=2)", "(1,2)", "64#x", "08", "0x", "0b", "09+1", "0b12", "1 2", "++", "1+", "-1>>-1",
    "-1<<1", "1<<64", "-1<<64", "x>>=64", "-9223372036854775808/-1", "-9223372036854775808%-1",
    "0xffffffffffffffff+1", "0x10000000000000000", "18446744073709551615",
    "18446744073709551616", "9223372036854775808+1", "1?1:1?3:2", "0?1:0?3:2", "x=1?2:x=3",
    "0?x=3:y=4", "1,2", "x[0]", "1&&", "((2))", "x===y", "!~1", "x?", "x<<=y+=1",
    "1 && (x=3) || (x=4)", "1 ? (x=2) : (v=1)", "1 ? 0?2:3 : 4",
):
    CASES[f"arithmetic expression {expression}"] = script(expression)


def compare(binary, reference):
    operators = "+ - * / % >> << < <= > >= == != & ^ | && ||".split()
    assignments = "= += -= *= /= %= >>= <<= &= |= ^=".split()
    values = ("x", "y", "(x=3)", "(x+=2)", "(y=2)")
    operands = ("y", "(x=2)", "(y=3)", "(x+=y)", "0?3:4", "x=3", "x+=2", "x<3?1:2")
    conditions = ("0", "1", "x", "x==7", "x!=7")
    selected = ("x+=3", "(x=2)", "(y=2)", "0?1:2", "x?2:3")
    alternate = ("(x=3)", "(y=3)", "x?4:3", "0?4:2")
    prefixes = ("-", "+", "!", "~", "--", "++", "!!", "-~", "!-", "~~", "-+")
    atoms = ("0", "1", "x", "(x+y)", "007", "0x1f", "0b011")
    groups = {
        "precedence": [f"x {a} y {b} 2" for a, b in product(operators, repeat=2)],
        "side effects": [f"{a} {op} {b}" for a, op, b in product(values, operators, values)],
        "assignment": [f"x {op} {b}" for op, b in product(assignments, operands)],
        "conditional": [f"{a}?{b}:{c}" for a, b, c in product(conditions, selected, alternate)],
        "unary": [a + b for a, b in product(prefixes, atoms)],
    }
    failures = total = 0
    for label, expressions in groups.items():
        batch = "\n".join(map(script, expressions))
        failures += compare_rows(binary, reference, label, batch, expressions)
        total += len(expressions)
    return failures, total


if __name__ == "__main__":
    sys.exit(summary(*compare(Path(sys.argv[1]).resolve(), "/usr/bin/dash")))
