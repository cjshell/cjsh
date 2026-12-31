# hash_cases.py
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


"""Check the command table, insertion order, and builtin output errors."""

CASES = {
    "hash removed tracked name": (
        'mkdir a b; ln -s /bin/true a/testcmd; PATH=a:b:$PATH; testcmd; '
        'rm a/testcmd; ln -s /bin/false b/testcmd; testcmd; echo "$?"; '
        'command -V testcmd; hash testcmd; command -V testcmd'
    ),
    "hash removed directory change": (
        'mkdir a b; ln -s /bin/true b/testcmd; PATH=a:b:$PATH; testcmd; '
        'rm b/testcmd; ln -s /bin/false a/testcmd; testcmd; echo "$?"; '
        'cd .; testcmd; echo "$?"; hash'
    ),
    "hash removed manual": (
        'mkdir a b; ln -s /bin/true b/testcmd; PATH=a:b:$PATH; hash testcmd; '
        'rm b/testcmd; ln -s /bin/false a/testcmd; testcmd; echo "$?"; hash'
    ),
    "hash removed relative": (
        'mkdir a b; ln -s /bin/true b/testcmd; PATH=a:b:$PATH; testcmd; '
        'rm b/testcmd; ln -s /bin/false a/testcmd; testcmd; echo "$?"; hash'
    ),
    "hash removed absolute": (
        'mkdir a b; ln -s /bin/true b/testcmd; PATH=$PWD/a:$PWD/b:$PATH; testcmd; '
        'rm b/testcmd; ln -s /bin/false a/testcmd; testcmd; echo "$?"; hash'
    ),
    "hash later replacement": (
        'mkdir a b; ln -s /bin/true a/testcmd; PATH=a:b:$PATH; testcmd; '
        'rm a/testcmd; ln -s /bin/false b/testcmd; testcmd; echo "$?"; hash'
    ),
    "hash bucket collision": "hash grep rm; hash",
    "hash reversed collision": "hash rm grep; hash",
    "hash replace collision": "hash grep rm; hash grep; hash",
    "hash multiple collisions": "hash uname du tail cat env uniq cksum grep rm; hash",
    "hash repeated execution": "hash grep rm; grep -q match /dev/null; hash",
    "hash after no-op chdir": "hash cat; cd .; hash; cat /dev/null; hash",
    "hash after failed chdir": "hash cat; cd absent; hash",
    "hash explicit refresh": "hash cat grep; cd .; type cat; hash; hash grep; hash",
    "hash tracked verbose": "hash cat; cd .; command -V cat; hash; command -v cat; hash",
    "hash relative PATH": "mkdir dir; hash -r; PATH=.:/usr/bin; hash cat; cd dir; hash; type cat; cat /dev/null; hash",
    "hash new executable": "mkdir dir; ln -s /bin/true dir/cat; PATH=.:/usr/bin; hash cat; cd dir; hash; cat /dev/null; hash",
    "hash redefine as function": "hash cat; cat() { :; }; hash; unset -f cat; hash",
    "hash unset absent function": "hash cat; unset -f cat; hash",
    "hash reset invalid option": "hash cat; hash -r -z; hash",
    "hash changed path": 'hash cat; PATH="$PATH:/extra"; hash',
    "hash same path": 'hash cat; PATH="$PATH"; hash',
    "hash closed output": "hash cat; hash >&-; echo $?",
    "type closed output": "type echo >&-; echo $?",
    "command closed output": "command -v echo >&-; echo $?",
    "pwd output error": "pwd >&-; echo $?",
    "trap closed output": "trap 'echo bye' 0; trap >&-; echo $?",
    "readonly closed output": "readonly x=1; readonly -p >&-; echo $?",
    "export closed output": "export -p >&-; echo $?",
    "set closed output": "set >&-; echo $?",
    "set options closed output": "set -o >&-; echo $?",
    "kill list closed output": "kill -l >&-; echo $?",
    "kill missing process": 'kill -0 2147483647; echo "$?"',
}


# After cd the reference checks preceding relative entries. An earlier absolute
# directory can acquire an executable without invalidating a cached selection.
for first in ("$PWD/a", "a"):
    for second in ("$PWD/b", "b"):
        for change, update in (
            ("add", "/bin/ln -s /bin/false a/x"),
            ("remove", "/bin/rm b/x"),
            ("replace", "/bin/rm b/x; /bin/ln -s /bin/false a/x"),
        ):
            for action in ("cd .", "cd .; hash x", "cd .; x | :"):
                CASES[f"hash refresh {first} {second} {change} {action}"] = (
                    "mkdir a b c; ln -s /bin/true b/x; ln -s /bin/false c/x; "
                    f"PATH={first}:{second}:$PWD/c:/bin; hash x; {update}; {action}; hash; "
                    "x; echo return=$?; hash; x; echo return=$?; hash"
                )
        for update in (":", "/bin/rm b/x"):
            for action in ("x", "x | cat", "command x", "command -v x", "type x", "hash x"):
                CASES[f"hash function refresh {first} {second} {update} {action}"] = (
                    "mkdir a b c; ln -s /bin/true b/x; ln -s /bin/false c/x; "
                    f"PATH={first}%func:{second}:$PWD/c:/bin; hash x; {update}; "
                    "echo 'x() { echo new; }' >a/x; cd .; hash; "
                    f"{action}; echo return=$?; hash; x; echo return=$?; hash"
                )


# Compare the script name as well as the lookup result and the hash listing.
for path in ("a/:/bin", "a//:/bin", "$PWD/a/:/bin", "./a/:/bin", ".:/bin", "./:/bin", ":/bin", ""):
    for operation in ("x", "hash x; x", "command -v x; x", "type x; x", "x | /bin/cat", "x; cd .; x"):
        CASES[f"hash script path {path!r} {operation}"] = (
            r"""mkdir a; printf '%s\n' '#!/bin/sh' 'echo "$0"' >x; chmod +x x; ln -s ../x a/x; """
            f"PATH={path}; {operation}; echo rc=$?; hash"
        )
