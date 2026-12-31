# umask_cases.py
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


"""Compare file creation masks and symbolic permission changes with Dash."""

import shlex


def change(operand, initial="027"):
    return f"umask {initial}; umask -- {shlex.quote(operand)}; echo $?; umask; umask -S"


CASES = {
    "umask extra repeat symbolic flag": "umask -S -S; echo $?",
    "umask extra clustered symbolic flag": "umask -SS 027; echo $?; umask",
    "umask extra clustered print flag": "umask -Sp; echo $?; umask",
    "umask extra no mode after end": "umask --; echo $?",
    "umask extra option after end": change("-S"),
    "umask extra second end marker": change("--"),
    "umask extra negative option": "umask -022; echo $?; umask",
    "umask extra single dash": "umask -; echo $?; umask",
    "umask extra long option": "umask --help; echo $?; umask",
    "umask extra options after mode": "umask 027 --help -S; echo $?; umask",
    "umask extra closed output": "umask >&-; echo $?; umask -S >&-; echo $?; umask 027 >&-; echo $?; umask",
    "umask extra large number": change("12345670123456701234567012345670"),
    "umask extra truncated prefix": change("10000"),
    "umask extra invalid prefix": change("80022"),
    "umask extra signed number": change("+022"),
    "umask extra invalid suffix": change("022u"),
    "umask extra leading space": change(" 022"),
    "umask extra trailing space": change("022 "),
    "umask extra numeric with operator": change("0=rw"),
    "umask extra copy with read": change("u-gr"),
    "umask extra copy after write": change("o=wg"),
    "umask extra combined copies": change("a+ugo"),
    "umask extra repeated copies": change("a=gg"),
    "umask extra multiple destinations": change("uo=og"),
    "umask extra copy initial": change("u-g,g-u"),
    "umask extra restore group": change("g=u,g=g"),
    "umask extra initial executable": change("a-x,o+X"),
    "umask extra initially nonexecutable": change("u=x,g+X", "111"),
    "umask extra remove conditional": change("o+x-X", "777"),
    "umask extra multiple operators": change("u-w+x=r"),
    "umask extra empty operators": change("u--x"),
    "umask extra repeated classes": change("uuu-r"),
    "umask extra class alone": change("ug"),
    "umask extra final class": change("u-w,g"),
    "umask extra incomplete first class": change("u,g+x"),
    "umask extra trailing comma": change("u=wx,"),
    "umask extra empty clause": change("u=wx,,g+x"),
    "umask extra leading comma": change(",u=wx"),
    "umask extra ignored setid": change("u+s,g=s"),
    "umask extra sticky": change("u+t"),
    "umask extra invalid copy": change("a=a"),
    "umask extra set mask after error": "umask 027; umask bad; echo $?; umask 002; umask",
    "umask extra copy file modes": "umask 027; umask g=u,o=g; : >created; mkdir dir; umask",
}
