# getopts_cases.py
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


"""Compare getopts state, assignment order and diagnostics with Dash."""

_SHOW = 'echo "$?:${flag-unset}:${OPTIND-unset}:${OPTARG-unset}"'

CASES = {
    "getopts no parameters": f'set --; getopts ab: flag; {_SHOW}',
    "getopts preserved argument": f'OPTARG=old; getopts a flag; {_SHOW}',
    "getopts no argument": f'OPTARG=old; getopts a flag -a; {_SHOW}; getopts a flag -a; {_SHOW}',
    "getopts argument words": (
        'set -- -b "two words" -b "" -b -- -btext tail; '
        f'while getopts b: flag; do {_SHOW}; done; {_SHOW}'
    ),
    "getopts cluster": (
        'set -- -aabarg -ab value tail; '
        f'while getopts ab: flag; do {_SHOW}; done; {_SHOW}'
    ),
    "getopts double dash": (
        'set -- -a -- -a tail; '
        f'while getopts a flag; do {_SHOW}; done; {_SHOW}; getopts a flag; {_SHOW}'
    ),
    "getopts nonoption": (
        f'for arg in - +a word ""; do set -- "$arg" -a; getopts a flag; {_SHOW}; done'
    ),
    "getopts unknown": f'OPTERR=0; OPTARG=old; getopts ab: flag -z; {_SHOW}',
    "getopts missing": f'OPTARG=old; getopts ab: flag -b; {_SHOW}',
    "getopts silent errors": (
        'set -- -za -b; '
        f'while getopts :ab: flag; do {_SHOW}; done; {_SHOW}'
    ),
    "getopts errors in group": (
        'set -- -zab; '
        f'while getopts ab: flag; do {_SHOW}; done; {_SHOW}'
    ),
    "getopts punctuation": (
        'set -- -: -? --a; '
        f'while getopts ":?-a" flag; do {_SHOW}; done; {_SHOW}'
    ),
    "getopts colon after argument": (
        f'getopts a: flag -:; {_SHOW}; OPTIND=1; getopts a:: flag -:; {_SHOW}'
    ),
    "getopts reset": (
        f'set -- -ab -c; getopts abc flag; {_SHOW}; OPTIND=1; getopts abc flag; {_SHOW}; '
        f'OPTIND=2; getopts abc flag; {_SHOW}'
    ),
    "getopts numeric index": (
        'set -- -a -b; for i in 0 1 2 3 4 20 +2 02 " 2 "; do '
        f'OPTIND=$i; getopts ab flag; {_SHOW}; done'
    ),
    "getopts arithmetic index": (
        f'set -- -ab -c -d; getopts abcd flag; : "$((OPTIND=3))"; getopts abcd flag; {_SHOW}'
    ),
    "getopts index prefix": (
        f'set -- -ab -c; getopts abc flag; OPTIND=1 getopts abc flag; {_SHOW}; '
        f'getopts abc flag; {_SHOW}'
    ),
    "getopts export index": (
        f'set -- -ab -c; getopts abc flag; export OPTIND=2; getopts abc flag; {_SHOW}'
    ),
    "getopts illegal local index": 'f() { local OPTIND=x; echo bad; }; f; echo after',
    "getopts illegal prefix index": 'OPTIND=x getopts ab flag -a; echo after',
    "getopts overflow index": 'OPTIND=2147483648; echo after',
    "getopts illegal index": 'OPTIND=x; echo after',
    "getopts negative index": 'OPTIND=-1; echo after',
    "getopts unset index": 'unset OPTIND; echo after',
    "getopts command unset index": (
        f'set -- -ab -c; getopts abc flag; command unset OPTIND; {_SHOW}; '
        f'getopts abc flag; {_SHOW}'
    ),
    "getopts positional replacement": (
        f'set -- -ab; getopts ab flag; set -- -xy; {_SHOW}; getopts xy flag; {_SHOW}'
    ),
    "getopts shift": (
        f'set -- -ab -c; getopts abc flag; shift 0; getopts abc flag; {_SHOW}; '
        f'shift; getopts abc flag; {_SHOW}'
    ),
    "getopts explicit list": f'set -- -z; getopts ab: flag -b val; {_SHOW}; echo "$1"',
    "getopts explicit cluster": (
        f'getopts abc flag -a; {_SHOW}; getopts abc flag -abc; {_SHOW}; '
        f'getopts abc flag -c -a; {_SHOW}'
    ),
    "getopts private cursor": (
        'set -- -abc; getopts abc flag; echo "${GETOPTS_POS-unset}"; '
        f'GETOPTS_POS=1; getopts abc flag; {_SHOW}; echo "$GETOPTS_POS"'
    ),
    "getopts nounset": 'set -u; getopts a flag -a; echo "$flag:$OPTARG:$OPTIND"',
    "getopts function": (
        f'set -- -ab -c; getopts abc flag; f() {{ getopts xy flag; {_SHOW}; '
        f'getopts xy flag; {_SHOW}; }}; f -x -y; {_SHOW}; getopts abc flag; {_SHOW}'
    ),
    "getopts local index": (
        f'set -- -ab -c; getopts abc flag; f() {{ local OPTIND=1 flag; '
        f'getopts x: flag; {_SHOW}; }}; f -x arg; {_SHOW}; getopts abc flag; {_SHOW}'
    ),
    "getopts inherited index": (
        f'set -- -ab -c; getopts abc flag; f() {{ local OPTIND; {_SHOW}; '
        f'getopts xy flag; {_SHOW}; }}; f -x -y; {_SHOW}; getopts abc flag; {_SHOW}'
    ),
    "getopts subshell": (
        f'set -- -ab; getopts ab flag; (getopts ab flag; {_SHOW}); getopts ab flag; {_SHOW}'
    ),
    "getopts no operands": 'getopts; echo "$?"; getopts a; echo "$?"',
    "getopts help operand": 'getopts --help; echo "$?"',
    "getopts bad name": (
        f'set -- -ab; getopts ab bad-name; {_SHOW}; getopts ab flag; {_SHOW}'
    ),
    "getopts bad name and unknown option": f'getopts a 1bad -z; {_SHOW}',
    "getopts name suffix": f'getopts a flag=suffix -a; {_SHOW}',
    "getopts result in OPTARG": f'getopts a: OPTARG -a val; {_SHOW}',
    "getopts result in OPTIND": f'getopts a OPTIND -a; {_SHOW}',
    "getopts numeric result in OPTIND": (
        f'getopts 3ab OPTIND -3ab -c; {_SHOW}; getopts 3ab flag -3ab -c; {_SHOW}'
    ),
    "getopts readonly name": (
        f'readonly flag=old; getopts a: flag -a val; {_SHOW}; '
        'getopts ab other -ab; echo "$?:$other:$OPTIND"'
    ),
    "getopts readonly index": f'readonly OPTIND; getopts a: flag -a value; {_SHOW}',
    "getopts readonly argument": f'readonly OPTARG=old; getopts a flag -a; {_SHOW}',
    "getopts readonly argument at end": f'readonly OPTARG=old; getopts a flag; {_SHOW}',
    "getopts readonly argument error": f'readonly OPTARG=old; getopts a flag -z; {_SHOW}',
}

for declaration in ("export", "readonly"):
    for prefix in ("", "command ", "OPTIND=1 command "):
        CASES[f"getopts invalid {prefix}{declaration}"] = (
            f'OPTIND=2; {prefix}{declaration} first=ok OPTIND=bad last=wrong; '
            'echo "$?:$OPTIND:$first:${last-unset}"; OPTIND=4; echo "$OPTIND"'
        )
        CASES[f"getopts valid {prefix}{declaration}"] = (
            f'OPTIND=2; {prefix}{declaration} OPTIND=3; echo "$?:$OPTIND"'
        )
