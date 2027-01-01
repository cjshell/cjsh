#!/usr/bin/env python3

# test_portable.py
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


"""Replay selected command and startup fixtures on systems without the pinned Dash package."""

import argparse
from dataclasses import replace
import errno
import os
from pathlib import Path
import signal
import sys
import tempfile

import differential
import startup


def lookup_files(text, **extra):
    """Function lookup fixtures put the same script in two files."""
    script = (0o100644, text)
    return {"p": (0o40755, None), "in": script, "p/f": script, **extra}


# /usr/bin/dash 0.5.12-6ubuntu5 produced the status, output bytes and file metadata.
# The live suite uses the same scripts. Run this file with --reference to verify the records.
COMMANDS = {
    'EXIT after function': (5, b'global:5\n', b'', {}),
    'EXIT override': (17, b'before:12\n', b'', {}),
    'EXIT trap return explicit': (17, b'exit:17\n', b'', {}),
    'Read split and escape': (0, b'<one>\n<two:three\\x>\n', b'', {}),
    'alias extra invalid before clear':
        (0, b"2\nx='1'\n", b'dash: 1: unalias: Illegal option -z\n', {}),
    'alias extra repeated removal': (0, b'1\n', b'unalias: x not found\n', {}),
    'alias grammar loop do':
        (2, b'', b'dash: 2: Syntax error: "for" unexpected (expecting "do")\n', {}),
    'alias quote value':
        (0, b'a=\'a\'"\'"\'b\'\nb=\'c\'"\'\'"\'d\'\nc=\'last\'"\'"\nd=\'\'"\'"\'first\'\n', b'', {}),
    'arithmetic conditional delimiter':
        (2, b'', b'dash: 1: arithmetic expression: expecting \':\': "1 ? 2"\n', {}),
    'arithmetic error': (2, b'', b'dash: 1: arithmetic expression: division by zero: "1/0"\n', {}),
    'arithmetic exponent': (2, b'', b'dash: 1: arithmetic expression: expecting primary: "2**3"\n', {}),
    'arithmetic expression (1,2)':
        (2, b'', b'dash: 1: arithmetic expression: expecting \')\': "(1,2)"\n', {}),
    'arithmetic expression 0b': (2, b'', b'dash: 1: arithmetic expression: expecting EOF: "0b"\n', {}),
    'arithmetic expression 0b12':
        (2, b'', b'dash: 1: arithmetic expression: expecting EOF: "0b12"\n', {}),
    'arithmetic expression 0xffffffffffffffff+1': (0, b'-9223372036854775808:7:5\n', b'', {}),
    'arithmetic expression 18446744073709551616': (0, b'9223372036854775807:7:5\n', b'', {}),
    'arithmetic expression 1?1:1?3:2': (0, b'1:7:5\n', b'', {}),
    'arithmetic incomplete nested': (2, b'', b"dash: 2: Syntax error: Missing '))'\n", {}),
    'arithmetic octal digit': (2, b'', b'dash: 1: arithmetic expression: expecting EOF: "08"\n', {}),
    'arithmetic readonly': (2, b'', b'dash: 1: x: is read only\n', {}),
    'arithmetic separator before substitution': (
        2, b'', b'dash: 1: arithmetic expression: expecting EOF: "1;2"\n', {'out': (0o100644, b'seen\n')},
    ),
    'arithmetic separator in unused branch': (0, b'after\n', b'', {}),
    'arithmetic unpaired close before end':
        (2, b'', b'dash: 1: arithmetic expression: expecting EOF: "1)\n+ 2"\n', {}),
    'arithmetic variable': (2, b'', b'dash: 1: Illegal number: 1+2\n', {}),
    'array': (2, b'', b'dash: 1: Syntax error: "(" unexpected\n', {}),
    'backquote command list after if': (0, b'before\nleft\nafter\n', b'', {}),
    'backquote command list case terminator': (0, b'before\nleft\nafter\n', b'', {}),
    'backquote command list closing delimiter': (0, b'before\nleft\nafter\n', b'', {}),
    'backquote command list empty case': (0, b'before\n\nafter\n', b'', {}),
    'backquote command list in': (2, b'before\n', b'dash: 1: Syntax error: "in" unexpected\n', {}),
    'backquote command list two lines': (0, b'before\na b\nafter\n', b'', {}),
    'backquote command list unfinished quote':
        (2, b'before\n', b'dash: 1: Syntax error: Unterminated quoted string\n', {}),
    'bad fd': (0, b'2\n', b'dash: 1: 9: Bad file descriptor\n', {}),
    'builtin lookup': (
        0, (
            b'local is a special shell builtin\necho is a shell builtin\ntest is a shell builtin\n'
            b'printf is a shell builtin\nread is a shell builtin\nexport is a special shell builtin\n'
            b'. is a special shell builtin\nif is a shell keyword\n'
        ),
        b'',
        {},
    ),
    'case pattern repeat here': (0, b'ok\n', b'', {}),
    'case pattern repeat missing opening':
        (2, b'', b'dash: 1: Syntax error: end of file unexpected (expecting ")")\n', {}),
    'case pattern repeat newline after bar': (0, b'ok\n', b'', {}),
    'case pattern repeat newline pattern':
        (2, b'', b'dash: 2: Syntax error: word unexpected (expecting ")")\n', {}),
    'cd exports': (0, b'{cwd}/sub\n{cwd}\n{cwd}/sub\n', b'', {'sub': (0o40755, None)}),
    'cd local exports':
        (0, b'{cwd}/sub:{cwd}\n{cwd}/sub\n{cwd}\n{cwd}:\n{cwd}\n{cwd}/sub\n', b'', {'sub': (0o40755, None)}),
    'cd path slash empty': (0, b'//\n0://\n//\n', b'', {}),
    'cd path slash logical': (0, b'//dev\n0://dev\n//dev\n/dev\n', b'', {}),
    'cd path slash physical': (0, b'/dev\n0:/dev\n/dev\n/dev\n', b'', {}),
    'cd path slash repeated': (0, b'/dev\n0:/dev\n/dev\n', b'', {}),
    'cd path slash root': (0, b'//dev\n0://dev\n//dev\n', b'', {}),
    'cd previous': (0, b'{cwd}\n0:{cwd}:{cwd}/sub\n{cwd}\n', b'', {'sub': (0o40755, None)}),
    'cd previous readonly':
        (0, b'2:{cwd}:\n{cwd}\n', b'dash: 1: cd: OLDPWD: is read only\n', {'sub': (0o40755, None)}),
    'cd readonly PWD':
        (0, b'2:{cwd}:{cwd}\n{cwd}/sub\n', b'dash: 1: cd: PWD: is read only\n', {'sub': (0o40755, None)}),
    'chdir invalid option': (0, b'2\n', b'dash: 1: chdir: Illegal option -x\n', {}),
    'chdir missing': (0, b'2\n', b"dash: 1: chdir: can't cd to nowhere\n", {}),
    'closed multiline word': (2, b'', b'dash: 2: Syntax error: word unexpected\n', {}),
    'command current path nonexecutable':
        (0, b'127\n', b'dash: 1: foo: Permission denied\n', {'foo': (0o100644, b'')}),
    'command invalid local': (2, b'', b'dash: 1: err+: bad variable name\n', {}),
    'command line assignment second command': (127, b'', b'dash: 1: missing: not found\n', {}),
    'append assignment is a command name':
        (2, b'127:a\n', b'dash: 1: x+=b: not found\ndash: 1: x+=b: not found\ndash: 1: export: x+: bad variable name\n', {}),
    'command line assignment then expansion': (2, b'', b'dash: 2: x: unset\n', {}),
    'command line assignment with math':
        (2, b'', b'dash: 2: arithmetic expression: division by zero: "1/0"\n', {}),
    'command line builtin continued same prefix': (2, b'', b'dash: 2: set: Illegal option -q\n', {}),
    'command line command before nested':
        (127, b'', b'dash: 2: no_command: not found\ndash: 2: missing: not found\n', {}),
    'command line compound assignment inner':
        (127, b'', b'dash: 2: missing2: not found\ndash: 2: missing: not found\n', {}),
    'command line pipe first': (0, b'', b'dash: 2: missing: not found\n', {}),
    'command line pipe second': (127, b'', b'dash: 2: missing: not found\n', {}),
    'command line redir before multiline name':
        (127, b'', b'dash: 1: missing: not found\n', {'out': (0o100644, b'')}),
    'command line unknown multiline command': (127, b'', b'dash: 3: not_found: not found\n', {}),
    'continued before delimiter': (2, b'', b'dash: 2: Syntax error: ")" unexpected\n', {}),
    'continued in inside if': (2, b'', b'dash: 2: Syntax error: "in" unexpected\n', {}),
    'continued in twice': (2, b'', b'dash: 3: Syntax error: "in" unexpected\n', {}),
    'continued missing do': (2, b'', b'dash: 2: Syntax error: word unexpected (expecting "do")\n', {}),
    'continued then': (2, b'', b'dash: 2: Syntax error: "then" unexpected\n', {}),
    'continued word': (2, b'', b'dash: 2: Syntax error: word unexpected\n', {}),
    'diagnostic arithmetic carriage':
        (2, b'', b'dash: 1: arithmetic expression: expecting primary: " 1 +\r\n2 "\n', {}),
    'diagnostic backquote inner quote':
        (2, b'before\n', b'dash: 2: Syntax error: Unterminated quoted string\n', {}),
    'diagnostic case semicolon':
        (2, b'', b'dash: 1: Syntax error: ";" unexpected (expecting word)\n', {}),
    'diagnostic case terminator':
        (2, b'', b'dash: 1: Syntax error: ")" unexpected (expecting ";;")\n', {}),
    'diagnostic closed invalid parameters after backquote':
        (2, b'', b"dash: 1: Syntax error: Missing '}'\n", {}),
    'diagnostic empty command exec': (126, b'', b'dash: 1: exec: : Permission denied\n', {}),
    'diagnostic for newline': (2, b'', b'dash: 2: Syntax error: Bad for loop variable\n', {}),
    'diagnostic missing paren': (0, b'2\n', b'dash: 1: [: closing paren expected\n', {}),
    'diagnostic nested backquote two newlines': (2, b'', b"dash: 2: Syntax error: Missing '}'\n", {}),
    'diagnostic nested quote inside backquote': (2, b'', b"dash: 1: Syntax error: Missing '}'\n", {}),
    'diagnostic parameter colon at': (2, b'', b"dash: 1: Syntax error: Missing '}'\n", {}),
    'diagnostic redirection in dollar command':
        (0, b'first\n\nok\n', b'dash: 1: Syntax error: Bad fd number\n', {}),
    'diagnostic redirection in function':
        (2, b'before\n', b'dash: 4: Syntax error: Bad fd number\n', {}),
    'diagnostic unclosed parameter inside backquotes':
        (2, b'', b"dash: 1: Syntax error: Missing '}'\n", {}),
    'diagnostic word after subshell': (2, b'', b'dash: 1: Syntax error: word unexpected\n', {}),
    'echo stop': (0, b'leftend\n', b'', {}),
    'error bad expansion operator': (2, b'', b'dash: 1: Bad substitution\n', {}),
    'error boundary nested dot autoload type': (
        0, b'fafter=2\n',
        b'dash: 1: ./other: Syntax error: "then" unexpected\n',
        lookup_files(b'echo if then >other; . ./other\necho last >>events; f() { echo loaded; }\n', other=(0o100644, b'if then\n')),
    ),
    'error boundary parameter source handler': (
        0, b'catch=2\nafter=0\n',
        b'dash: 1: ./in: v: bad\n',
        lookup_files(b'echo ${v?bad}\necho last >>events; f() { echo loaded; }\n'),
    ),
    'error boundary syntax eval': (
        0, b'after=2\n',
        b'dash: 1: eval: Syntax error: "then" unexpected\n',
        lookup_files(b'if then\necho last >>events; f() { echo loaded; }\n'),
    ),
    'error missing case close':
        (2, b'', b'dash: 1: Syntax error: end of file unexpected (expecting ")")\n', {}),
    'error missing do': (2, b'', b'dash: 1: Syntax error: word unexpected (expecting "do")\n', {}),
    'error missing done':
        (2, b'', b'dash: 1: Syntax error: end of file unexpected (expecting "done")\n', {}),
    'error repeated redirection': (2, b'', b'dash: 1: Syntax error: redirection unexpected\n', {}),
    'error trap': (0, b'1\n', b'trap: ERR: bad trap\n', {}),
    'error unclosed arithmetic': (2, b'', b"dash: 1: Syntax error: Missing '))'\n", {}),
    'error unclosed double quote': (2, b'', b'dash: 1: Syntax error: Unterminated quoted string\n', {}),
    'export closed output': (0, b'1\n', b'dash: 1: export: export: I/O error\n', {}),
    'export invalid variable': (2, b'', b'dash: 1: export: bad-name: bad variable name\n', {}),
    'export local unset': (0, b'export v\ninner\na\n', b'', {}),
    'export readonly assignment': (2, b'', b'dash: 1: export: x: is read only\n', {}),
    'first token backquote assignment': (0, b'\n', b'dash: 2: missing: not found\n', {}),
    'first token function single': (127, b'', b'dash: 3: a\nb: not found\n', {}),
    'first token group argument': (127, b'', b'dash: 2: missing: not found\n', {}),
    'first token substitution substituted': (0, b'\n', b'dash: 2: cjsh_missing_ab: not found\n', {}),
    'flow break numeric explicit plus': (0, b'0\n', b'', {}),
    'flow break numeric signed zero': (2, b'', b'dash: 1: break: Illegal number: -0\n', {}),
    'flow dot directory': (0, b'0\n', b'', {}),
    'flow dot invalid option': (2, b'', b'dash: 1: .: Illegal option -f\n', {}),
    'flow dot large return': (0, b'518\n', b'', {'part': (0o100644, b'return 518\n')}),
    'flow dot no implicit current directory':
        (2, b'', b'dash: 1: .: part: not found\n', {'part': (0o100644, b'echo found\n')}),
    'flow dot no operand': (0, b'0\n', b'', {}),
    'flow exit implicit status': (1, b'', b'', {}),
    'flow return implicit status': (0, b'1\n', b'', {}),
    'flow return invalid number': (2, b'', b'dash: 1: return: Illegal number: bad\n', {}),
    'flow return numeric signed zero': (0, b'0\n', b'', {}),
    'for invalid variable': (2, b'', b'dash: 1: Syntax error: Bad for loop variable\n', {}),
    'for missing do at EOF':
        (2, b'', b'dash: 1: Syntax error: end of file unexpected (expecting "do")\n', {}),
    'function name': (2, b'', b'dash: 1: Syntax error: Bad function name\n', {}),
    'getopts bad name':
        (0, b'2:unset:2:\n0:a:2:\n', b'dash: 1: getopts: bad-name: bad variable name\n', {}),
    'getopts builtin function': (0, b'b:2\na:2\n', b'', {}),
    'getopts builtin missing silent': (0, b'0:2:::b\n', b'', {}),
    'getopts errors in group':
        (0, b'0:?:2:unset\n0:a:2:\n0:?:2:unset\n0:?:2:unset\n', b'Illegal option -z\nNo arg for -b option\n', {}),
    'getopts illegal local index': (2, b'', b'dash: 1: local: Illegal number: x\n', {}),
    'getopts invalid export': (2, b'', b'dash: 1: export: Illegal number: bad\n', {}),
    'getopts local index': (0, b'0:x:3:arg\n0:a:2:arg\n0:c:3:\n', b'', {}),
    'getopts no operands': (
        0, b'2\n2\n',
        b'dash: 1: getopts: Usage: getopts optstring var [arg...]\ndash: 1: getopts: Usage: getopts optstring var [arg...]\n',
        {},
    ),
    'getopts readonly argument error':
        (0, b'2:unset:1:old\n', b'Illegal option -z\ndash: 1: getopts: OPTARG: is read only\n', {}),
    'getopts readonly index':
        (0, b'2:unset:1:value\n', b'dash: 1: getopts: OPTIND: is read only\n', {}),
    'getopts readonly name':
        (0, b'2:old:3:val\n0:a:2\n', b'dash: 1: getopts: flag: is read only\n', {}),
    'getopts result in OPTIND': (0, b'2:unset:2:\n', b'dash: 1: getopts: Illegal number: a\n', {}),
    'getopts silent errors': (0, b'0:?:2:z\n0:a:2:\n0:::3:b\n0:?:3:b\n', b'', {}),
    'getopts unset index': (2, b'', b'dash: 1: unset: Illegal number: \n', {}),
    'getopts valid export': (0, b'0:3\n', b'', {}),
    'hash after path': (0, b'cat is /bin/cat\n/bin/cat\n', b'', {}),
    'in after function': (2, b'', b'dash: 1: Syntax error: "in" unexpected\n', {}),
    'in after semicolon': (2, b'', b'dash: 1: Syntax error: "in" unexpected\n', {}),
    'in alias substitution': (2, b'', b'dash: 2: Syntax error: "in" unexpected\n', {}),
    'in as variable': (0, b'1\n', b'', {}),
    'in assignment before': (127, b'', b'dash: 1: in: not found\n', {}),
    'in at case body': (2, b'', b'dash: 1: Syntax error: "in" unexpected\n', {}),
    'in continued': (2, b'', b'dash: 2: Syntax error: "in" unexpected\n', {}),
    'in redirection before': (127, b'', b'dash: 1: in: not found\n', {}),
    'in with escaped letter': (127, b'', b'dash: 1: in: not found\n', {}),
    'job name without control ambiguous': (0, b'2\n', b'dash: 1: wait: %?: ambiguous\n', {}),
    'job name without control empty substring': (0, b'11\n', b'', {}),
    'job name without control word': (0, b'2\n', b'dash: 1: wait: No such job: %exit\n', {}),
    'jobs builtin fg': (0, b'rc=2\n', b'dash: 1: fg: No current job\n', {}),
    'jobs default no control':
        (0, b'2\n[1] + Done(3)                    \n', b'dash: 1: fg: job (null) not created under job control\n', {}),
    'jobs fg invalid flag': (0, b'rc=2\n', b'dash: 1: fg: Illegal option -x\n', {}),
    'jobs fg missing': (0, b'rc=2\n', b'dash: 1: fg: No such job: %8\n', {}),
    'jobs foreground no control':
        (0, b'2\n[1] + Done(3)                    \n', b'dash: 1: fg: job %1 not created under job control\n', {}),
    'jobs invalid option': (0, b'rc=2\n', b'dash: 1: jobs: Illegal option -x\n', {}),
    'jobs job spec repeated':
        (0, b'[1] + Done(3)                    \n2\n', b'dash: 1: jobs: No such job: %1\n', {}),
    'jobs last flag': (0, b'0\n[1] + Done(7)                    \n', b'', {'out': (0o100644, b'')}),
    'jobs missing numeric': (0, b'rc=2\n', b'dash: 1: jobs: No such job: 42\n', {}),
    'jobs pipeline output': (0, b'[1] + Done                        |  | \n', b'', {}),
    'jobs retained empty middle slot':
        (0, b'[2] - Done(22)                   \n[3] + Done(33)                   \n', b'', {}),
    'jobs wait closed output': (0, b'1\n', b'dash: 1: jobs: jobs: I/O error\n', {}),
    'jobs wait failed name first': (0, b'2\n', b'dash: 1: wait: Illegal number: wrong\n', {}),
    'kill -s without signal': (0, b'rc=2\n', b'dash: 1: kill: No arg for -s option\n', {}),
    'kill -s without target': (
        0, b'rc=2\n',
        b'dash: 1: kill: Usage: kill [-s sigspec | -signum | -sigspec] [pid | job]... or\nkill -l [exitstatus]\n',
        {},
    ),
    'kill bad operand': (0, b'rc=2\n', b'dash: 1: kill: Illegal number: bad\n', {}),
    'kill bad option': (0, b'rc=2\n', b'dash: 1: kill: Illegal option -X\n', {}),
    'kill group current without monitor':
        (0, b'1\n0\n', b'dash: 1: kill: No such process\n\n', {'a': (0o10644, None)}),
    'kill invalid negative operand': (0, b'rc=2\n', b'dash: 1: kill: Illegal number: bad\n', {}),
    'kill last signal argument': (0, b'rc=0\n', b'', {}),
    'kill list separator': (0, b'TERM\nrc=0\n', b'', {}),
    'kill list status 129': (0, b'HUP\nrc=0\n', b'', {}),
    'kill signal name': (0, b'rc=2\n', b'dash: 1: kill: Illegal number: TERM\n', {}),
    'kill signal zero selector': (0, b'rc=0\n', b'', {}),
    'kill status zero': (0, b'rc=2\n', b'dash: 1: kill: invalid signal number or exit status: 0\n', {}),
    'kill unknown signal': (0, b'rc=2\n', b'dash: 1: kill: invalid signal number or name: BAD\n', {}),
    'kill unsupported EXIT':
        (0, b'rc=2\n', b'dash: 1: kill: invalid signal number or name: EXIT\n', {}),
    'line offset after here': (127, b'', b'dash: 2: missing: not found\n', {}),
    'line offset after here dash': (127, b'', b'dash: 1: missing: not found\n', {}),
    'line offset backquote bad filename':
        (2, b'', b'dash: 1: Bad substitution\ndash: 1: cannot create : Directory nonexistent\n', {}),
    'line offset backquote bad first expansion': (0, b'ok\n', b'dash: 1: Bad substitution\n', {}),
    'line offset bad append continued':
        (2, b'', b'dash: 1: Syntax error: redirection unexpected\n', {}),
    'line offset bad descriptor continued':
        (2, b'', b'dash: 2: Syntax error: redirection unexpected\n', {}),
    'line offset bad redirect continued':
        (2, b'', b'dash: 2: Syntax error: redirection unexpected\n', {}),
    'line offset continued output twice':
        (127, b'', b'dash: 3: missing: not found\n', {'out': (0o100644, b'')}),
    'line offset descriptor error write':
        (127, b'', b'', {'err': (0o100644, b'dash: 2: missing: not found\n')}),
    'line offset double pipe continued': (2, b'', b'dash: 1: Syntax error: "||" unexpected\n', {}),
    'line offset leading pipe continued': (2, b'', b'dash: 2: Syntax error: "|" unexpected\n', {}),
    'line offset multiple before out':
        (127, b'', b'dash: 3: missing: not found\n', {'out': (0o100644, b'')}),
    'line offset space after greater':
        (127, b'', b'dash: 1: missing: not found\n', {'out': (0o100644, b'')}),
    'line offset space before greater':
        (127, b'', b'dash: 2: missing: not found\n', {'out': (0o100644, b'')}),
    'line offset unused after quote': (127, b'', b'dash: 2: missing: not found\n', {}),
    'line offset unused arithmetic': (127, b'', b'dash: 1: missing: not found\n', {}),
    'line offset unused at continued after':
        (2, b'', b'dash: 3: Syntax error: Unterminated quoted string\n', {}),
    'line offset unused at syntax': (2, b'', b'dash: 1: Syntax error: ")" unexpected\n', {}),
    'line offset unused before command continued': (127, b'', b'dash: 2: missing: not found\n', {}),
    'line offset unused before dollar': (0, b'\n', b'dash: 1: missing: not found\n', {}),
    'line offset unused before next': (127, b'', b'dash: 2: missing: not found\n', {}),
    'line offset unused before next two': (127, b'', b'dash: 3: missing: not found\n', {}),
    'line offset unused before runtime': (127, b'', b'dash: 1: missing: not found\n', {}),
    'line offset unused before syntax': (2, b'', b'dash: 2: Syntax error: ")" unexpected\n', {}),
    'line offset unused command substitute': (0, b'\n', b'dash: 1: missing: not found\n', {}),
    'line offset unused function': (127, b'', b'dash: 1: missing: not found\n', {}),
    'line offset unused inside valid': (127, b'ok\n', b'dash: 2: missing: not found\n', {}),
    'line offset unused while': (127, b'', b'dash: 1: missing: not found\n', {}),
    'list boundary assignment pattern once': (0, b'<a:b><c:d><ef>*\n', b'', {}),
    'list boundary command pattern once': (0, b'<c>ran\n', b'', {'calls': (0o100644, b'ran\n')}),
    'list boundary trim quoted pattern': (0, b'1:<:a>', b'', {}),
    'list boundary trim quoted prefix': (0, b'2:<><>', b'', {}),
    'list boundary trim quoted suffix': (0, b'2:<:a><b:>', b'', {}),
    'list boundary trim star unset IFS': (0, b'2:<:a><b:>', b'', {}),
    'list boundary trim unset IFS': (0, b'1:<b:>', b'', {}),
    'local boundary autoload function mixed': (
        0, b'inner\nfunc:inner\nrc=0:caller:updated:\nupdated\nrc=0:outer:updated:\nupdated\n',
        b'',
        lookup_files(b'local v=inner; export v; printenv v; u=updated; export u; f() { echo "func:$v"; }\n'),
    ),
    'local boundary command eval top set':
        (0, b'got=inner\nrc=0:outer:outer:\n', b'', lookup_files(b'local v=inner; echo "got=$v"\n')),
    'local boundary command source function inherit': (
        0, b'got=caller\nend=new\nrc=0:caller:outer:\nrc=0:outer:outer:\n',
        b'',
        lookup_files(b'local v; echo "got=$v"; v=new; echo "end=$v"\n'),
    ),
    'local boundary command source top returned':
        (0, b'rc=14:outer:outer:\n', b'', lookup_files(b'local v=inner; return 14; echo after\n')),
    'local boundary hash top set':
        (0, b'got=inner\nrc=0:outer:outer:\n', b'', lookup_files(b'local v=inner; echo "got=$v"; f() { echo "func:$v"; }\n')),
    'local boundary query top local options':
        (0, b'opt=f\nf\nrc=0:outer:outer:\n', b'', lookup_files(b'local -; set -f; echo "opt=$-"; f() { echo "func:$v"; }\n')),
    'local boundary type top bad': (
        2, b'fran\n is a shell function\n',
        b'dash: 1: bad-x: bad variable name\n',
        lookup_files(b'local bad-x=1; echo ran; f() { echo "func:$v"; }\n'),
    ),
    'local command prefix': (0, b'0\nunset\n', b'', {}),
    'local deferred eval':
        (2, b'after\n', b'dash: 1: bad-name: bad variable name\n', {'lib': (0o100644, b':\nlocal bad-name=x\n:\n:\n')}),
    'local export state export x=one set -a local x; unset x':
        (0, b":unset\nhidden\nexport x\nset:one\none\nexport x='one'\n", b'', {}),
    'local export state readonly x set -a local x; g':
        (0, b':unset\nhidden\nexport x\nreadonly x\n:unset\nhidden\nreadonly x\n:unset\nhidden\nreadonly x\n', b'', {}),
    'local export state x=one set -a local x; readonly x':
        (0, b"set:one\nhidden\nreadonly x='one'\nset:one\nhidden\n", b'', {}),
    'local export visibility': (0, b"export a='ok'\n", b'', {}),
    'local invalid early return': (2, b'', b'dash: 1: a-b: bad variable name\n', {}),
    'local invalid name': (2, b'', b'dash: 1: local: bad-name: bad variable name\n', {}),
    'local outside function': (2, b'', b'dash: 1: local: not in a function\n', {}),
    'local readonly': (0, b'old\nold\n', b'', {}),
    'local readonly assignment': (2, b'', b'dash: 1: local: x: is read only\n', {}),
    'lookup paths': (0, b'/bin is /bin\n./ is ./\n/dev/null is /dev/null\n/dev/null\n', b'', {}),
    'misplaced fi': (2, b'', b'dash: 1: Syntax error: "fi" unexpected\n', {}),
    'missing dot': (2, b'', b'dash: 1: .: cannot open ./missing: No such file\n', {}),
    'no readonly functions': (2, b'', b'dash: 1: readonly: Illegal option -f\n', {}),
    'null parameter': (2, b'', b'dash: 1: x: parameter not set or null\n', {}),
    'option editor names': (0, b'EV\nV\nE\n', b'', {}),
    'option invalid switch': (2, b'', b'dash: 1: set: Illegal option -k\n', {}),
    'option storage': (
        0, (
            b'p\nCurrent option settings\nerrexit         off\nnoglob          off\nignoreeof       off\n'
            b'interactive     off\nmonitor         off\nnoexec          off\nstdin           off\n'
            b'xtrace          off\nverbose         off\nvi              off\nemacs           off\n'
            b'noclobber       off\nallexport       off\nnotify          off\nnounset         off\n'
            b'privileged      on\nnolog           off\ndebug           on\n\n'
        ),
        b'',
        {},
    ),
    'parameter colon newline': (2, b'', b"dash: 2: Syntax error: Missing '}'\n", {}),
    'parameter error': (2, b'', b'dash: 1: x: missing\n', {}),
    'parameter length newline': (2, b'', b"dash: 3: Syntax error: Missing '}'\n", {}),
    'parameter missing name newline': (2, b'', b"dash: 2: Syntax error: Missing '}'\n", {}),
    'parameter name continuation newline': (2, b'', b"dash: 3: Syntax error: Missing '}'\n", {}),
    'parameter nested incomplete outer': (2, b'', b"dash: 3: Syntax error: Missing '}'\n", {}),
    'parameter operator newline': (2, b'', b"dash: 2: Syntax error: Missing '}'\n", {}),
    'parameter value newline': (2, b'', b"dash: 3: Syntax error: Missing '}'\n", {}),
    'path absent diagnostic': (127, b'', b'dash: 1: exec: nonexistent_command: not found\n', {}),
    'path autoload current directory':
        (0, b'loaded\nf is a shell function\n', b'', {'f': (0o100644, b'f() { echo loaded; }\n')}),
    'path builtin first priority': (0, b'echo is a shell builtin\nprintf\n', b'', {}),
    'path builtin marker diagnostic':
        (127, b'127\n', b'dash: 1: missing_program: not found\ndash: 1: exec: missing_program: not found\n', {}),
    'path cache missing before': (
        0, b's=1\n',
        b'dash: 1: hash: missing_prog: not found\n',
        {'p': (0o40755, None), 'p/f': (0o100644, b'hash; f() { :; }\n')},
    ),
    'path cache right to left':
        (0, b'', b'', {'p': (0o40755, None), 'p/f': (0o100644, b'hash; f() { :; }\n')}),
    'path cache right to left reset':
        (0, b'', b'', {'p': (0o40755, None), 'p/f': (0o100644, b'hash -r; f() { :; }\n')}),
    'path command default absent': (0, b'cjsh_no_such_command: not found\n127\n', b'', {}),
    'path control command failure query': (
        0, b'after=2\n',
        b'dash: 1: command: missing_cmd: not found\ndash: 1: command: f not defined in p/f\n',
        {'p': (0o40755, None), 'p/f': (0o100644, b'missing_cmd\n')},
    ),
    'path control empty simple':
        (2, b'', b'dash: 1: f not defined in p/f\n', {'p': (0o40755, None), 'p/f': (0o100644, b'\n')}),
    'path control syntax type': (
        0, b'fafter=2\n',
        b'dash: 1: type: Syntax error: "then" unexpected\n',
        {'p': (0o40755, None), 'p/f': (0o100644, b'echo before; if then\n')},
    ),
    'path control zero exit pipeline':
        (0, b'', b'', {'p': (0o40755, None), 'p/f': (0o100644, b'exit 0\n')}),
    'path directory diagnostic':
        (126, b'', b'dash: 1: exec: localcmd: Permission denied\n', {'localcmd': (0o40755, None)}),
    'path embedded interpreter':
        (127, b'', b'dash: 1: exec: prog: not found\n', {'prog': (0o100755, b'#!/missing_interpreter\n')}),
    'path external before builtin': (0, b'echo is ./echo\n./echo\n', b'', {'echo': (0o100755, b'')}),
    'path function builtin explicit':
        (0, b'func:0\necho is a shell function\n', b'', {'p': (0o40755, None), 'p/echo': (0o100644, b'echo() { printf func; }\n')}),
    'path hash absent definition':
        (0, b'rc=2\n', b'dash: 1: hash: f not defined in p/f\n', {'p': (0o40755, None), 'p/f': (0o100644, b':\n')}),
    'path hash display': (
        0, b'./a\n./b\nb is a tracked alias for ./b\na\nb\nb is a tracked alias for b\n',
        b'',
        {'b': (0o100755, b''), 'a': (0o100755, b'')},
    ),
    'path hash invalid option': (0, b'rc=2\n', b'dash: 1: hash: Illegal option -z\n', {}),
    'path readonly prefix':
        (2, b'', b'dash: 1: v: is read only\n', {'p': (0o40755, None), 'p/fn': (0o100644, b'fn() { :; }\n')}),
    'preserve exit regular eval exec ./missing':
        (127, b'end:127\n', b'dash: 1: exec: ./missing: not found\n', {}),
    'printf dash dash': (0, b'-hello\n0\n', b'', {}),
    'printf double precision':
        (0, b'0.10000000000000001|0.20000000000000001|9007199254740992', b'', {}),
    'printf floating': (0, b'1.2 3.00e+00 1.23\n0\n', b'', {}),
    'printf hex floating': (0, b'0x1p+0 0X1P+00\n', b'', {}),
    'printf incomplete directive': (2, b'text ', b'dash: 1: printf: missing format character\n', {}),
    'printf integer suffix':
        (0, b'123:5\n1\n', b'dash: 1: printf: 123abc: not completely converted\n', {}),
    'printf missing format': (0, b'2\n', b'dash: 1: printf: usage: printf format [arg ...]\n', {}),
    'printf numeric before invalid':
        (2, b'header ', b'dash: 1: printf: xx: expected numeric value\ndash: 1: printf: %*k: invalid directive\n', {}),
    'printf option': (0, b'2:unset\n', b'dash: 1: printf: Illegal option -v\n', {}),
    'process substitution': (2, b'', b'dash: 1: Syntax error: "(" unexpected\n', {}),
    'pwd invalid option':
        (0, b'2\n2\n', b'dash: 1: pwd: Illegal option -x\ndash: 1: pwd: Illegal option --\n', {}),
    'pwd invalid readonly': (0, b'2\n', b'dash: 1: pwd: PWD: is read only\n', {'sub': (0o40755, None)}),
    'quoted variable values':
        (0, b'export v=\'\'"\'"\'a\'"\'\'"\'b\'"\'\'"\nv=\'\'"\'"\'a\'"\'\'"\'b\'"\'\'"\n', b'', {}),
    'read escaped last field': (0, b'<a>\n', b'', {}),
    'read invalid identifier diagnostic':
        (0, b'rc=2\n', b'dash: 1: read: bad-name: bad variable name\n', {}),
    'read invalid name': (0, b'2\n0\n', b'dash: 1: read: bad-name: bad variable name\n', {}),
    'read no argument': (0, b'2:unset\n', b'dash: 1: read: arg count\n', {}),
    'read optind local':
        (0, b'2:2\n1\n', b'dash: 1: read: Illegal number: bad\n', {'input': (0o100644, b'bad\n')}),
    'read option': (0, b'2\n', b'dash: 1: read: Illegal option -a\n', {}),
    'read prompt escaped remainder': (0, b'<a>\n', b'', {}),
    'read prompt input': (0, b'0:text\n', b'', {}),
    'read prompt missing': (0, b'2\n', b'dash: 1: read: No arg for -p option\n', {}),
    'readonly closed output': (0, b'1\n', b'dash: 1: readonly: readonly: I/O error\n', {}),
    'readonly listing ignores operands': (0, b'unset\n', b'', {}),
    'redirection token case after pipe newline':
        (2, b'', b'dash: 2: Syntax error: end of file unexpected (expecting ")")\n', {}),
    'redirection token missing case word':
        (2, b'', b'dash: 1: Syntax error: redirection unexpected (expecting word)\n', {}),
    'redirection token output followed by descriptor':
        (2, b'', b'dash: 1: Syntax error: redirection unexpected\n', {}),
    'redirection token output followed by descriptor continuation':
        (2, b'', b'dash: 2: Syntax error: redirection unexpected\n', {}),
    'redirection token output followed by descriptor quote':
        (0, b'', b'', {'err': (0o100644, b'\n'), '2': (0o100644, b'')}),
    'redirection token output followed by multi descriptor':
        (0, b'', b'', {'12': (0o100644, b''), 'err': (0o100644, b'\n')}),
    'restore local export set -a local -; local x; set +a':
        (0, b':unset\nhidden\nexport x\n:unset\nhidden\n', b'', {}),
    'restore local export set -a readonly x':
        (0, b':unset\nhidden\nexport x\nreadonly x\n:unset\nhidden\nexport x\nreadonly x\n', b'', {}),
    'restore local export set -a unset x':
        (0, b':unset\nhidden\nexport x\n:unset\nhidden\nexport x\n', b'', {}),
    'return': (4, b'', b'', {}),
    'set list after noglob': (
        0, (
            b'Current option settings\nerrexit         off\nnoglob          on\nignoreeof       off\n'
            b'interactive     off\nmonitor         off\nnoexec          off\nstdin           off\n'
            b'xtrace          off\nverbose         off\nvi              off\nemacs           off\n'
            b'noclobber       off\nallexport       off\nnotify          off\nnounset         off\n'
            b'privileged      off\nnolog           off\ndebug           off\nf\n'
        ),
        b'',
        {},
    ),
    'set named extension': (2, b'', b'dash: 1: set: Illegal option -o errexit_severity\n', {}),
    'set options closed output': (0, b'1\n', b'dash: 1: set: set: I/O error\n', {}),
    'shift': (2, b'', b"dash: 1: shift: can't shift that many\n", {}),
    'shift bad number': (2, b'', b'dash: 1: shift: Illegal number: x\n', {}),
    'shift octal looking': (0, b'0:0\n', b'', {}),
    'signal empty operand':
        (0, b'2\n1\n', b'dash: 1: kill: invalid signal number or name: \ntrap: : bad trap\n', {}),
    'signal list names': (0, b'first=0\nTERM\n', b'', {}),
    'test missing bracket': (0, b'2\n', b'dash: 1: [: missing ]\n', {}),
    'test negation comparison error': (0, b'2\n', b'dash: 1: test: Illegal number: !\n', {}),
    'test negation triple': (0, b'1\n0\n', b'', {}),
    'trace nested backquote': (0, b'after\n', b'+ :\n+sub echo after\n', {}),
    'trace nested final line': (
        0, b'first\nlast\n',
        b'dash: 1: Syntax error: end of file unexpected (expecting ")")\n+$(echo trace) echo first\n+trace echo last\n',
        {},
    ),
    'trace nested parameter': (
        0, b'after\n',
        b'dash: 1: Syntax error: end of file unexpected (expecting ")")\n+${x:-$(echo sub)} :\n+sub echo after\n',
        {},
    ),
    'trace without prompt before tracing': (0, b'one\ntwo\n', b'echo one\necho two\n', {}),
    'trap closed output': (0, b'1\nbye\n', b'dash: 1: trap: trap: I/O error\n', {}),
    'trap empty list': (0, b'0\n', b'', {}),
    'trap implicit exit EXIT direct return': (13, b'', b'', {}),
    'trap invalid number': (0, b'rc=1\n', b'trap: 9999: bad trap\n', {}),
    'trap list multiple operands': (0, b"trap -- ':' INT\ntrap -- ':' TERM\nrc=0\n", b'', {}),
    'trap list numeric reset': (0, b'rc=0\n', b'', {}),
    'trap list unsupported': (2, b'', b'dash: 1: trap: Illegal option -p\n', {}),
    'type alias':
        (0, b"hi is an alias for echo hello\nalias hi='echo hello'\nhi is an alias for echo hello\n", b'', {}),
    'type closed output': (0, b'1\n', b'dash: 1: type: type: I/O error\n', {}),
    'type multiple': (
        0, b'no_such_builtin: not found\necho is a shell builtin\nnonexistent_other: not found\ntrue is a shell builtin\n127\n',
        b'',
        {},
    ),
    'trim region absent command': (0, b'2:<0>:<absent>', b'', {}),
    'trim region long literal': (0, b'2:::4096', b'', {}),
    'trim region nested quotes': (0, b'<:a><123456><:a><123456><7890><7890>', b'', {}),
    'ulimit listing': (0, b'rc=0\ncoredump(blocks)     0\n0\n', b'', {}),
    'ulimit soft above hard':
        (0, b'2\n0\n', b'dash: 1: ulimit: error setting limit (Invalid argument)\n', {}),
    'umask extra class alone': (0, b'0\n0027\nu=rwx,g=rx,o=\n', b'', {}),
    'umask extra initial executable': (0, b'0\n0136\nu=rw,g=r,o=x\n', b'', {}),
    'umask extra multiple destinations': (0, b'0\n0222\nu=rx,g=rx,o=rx\n', b'', {}),
    'umask extra restore group': (0, b'0\n0027\nu=rwx,g=rx,o=\n', b'', {}),
    'umask extra second end marker': (0, b'0\n0027\nu=rwx,g=rx,o=\n', b'', {}),
    'umask extra single dash': (0, b'0\n0022\n', b'', {}),
    'umask invalid digit': (0, b'2\n0022\n', b'dash: 1: umask: Illegal number: 089\n', {}),
    'umask symbolic special': (0, b'2\n0022\n', b'dash: 1: umask: Illegal mode: g+s,o+t\n', {}),
    'umask unknown flag': (0, b'2\n', b'dash: 1: umask: Illegal option -z\n', {}),
    'unalias double dash': (0, b'0\n', b'alias: -- not found\n', {}),
    'unalias option all': (0, b'0\n', b'', {}),
    'unalias removes one': (0, b"x='one'\n0\n", b'', {}),
    'unexpected token case 22>':
        (2, b'', b'dash: 1: Syntax error: word unexpected (expecting "in")\n', {}),
    'unexpected token function if':
        (2, b'', b'dash: 1: Syntax error: word unexpected (expecting ")")\n', {}),
    'unexpected token loop 2>':
        (2, b'', b'dash: 1: Syntax error: redirection unexpected (expecting "do")\n', {}),
    'unexpected token pattern if':
        (2, b'', b'dash: 1: Syntax error: word unexpected (expecting ")")\n', {}),
    'unexpected token subshell fi':
        (2, b'', b'dash: 1: Syntax error: "fi" unexpected (expecting ")")\n', {}),
    'unexpected token substitution then':
        (2, b'', b'dash: 1: Syntax error: "then" unexpected (expecting ")")\n', {}),
    'unset bad name': (2, b'', b'dash: 1: unset: bad-name: bad variable name\n', {}),
    'unset invalid option': (2, b'', b'dash: 1: unset: Illegal option -n\n', {}),
    'unset readonly': (2, b'', b'dash: 1: unset: x: is read only\n', {}),
    'utility executable exec nonexecutable in path':
        (126, b'', b'dash: 1: exec: file: Permission denied\n', {'file': (0o100644, b'')}),
    'utility operand exec -': (127, b'', b'dash: 1: exec: -: not found\n', {}),
    'utility ulimit operand "-c \'\'"': (0, b'0\n0\n', b'', {}),
    "utility ulimit operand '-f 123 456'": (0, b'2\n0\n', b'dash: 1: ulimit: too many arguments\n', {}),
    "utility ulimit operand '-f hard'": (0, b'2\n0\n', b'dash: 1: ulimit: bad number\n', {}),
    'utility ulimit option Z': (0, b'2\n', b'dash: 1: ulimit: Illegal option -Z\n', {}),
    'wait missing previous': (0, b'rc=2\n', b'dash: 1: wait: No previous job\n', {}),
    'unset readonly command prefix': (0, b'2:foo\n', b'dash: 1: unset: y: is read only\n', {}),
    'words positional empty trim': (0, b'2:<>:<>\n', b'', {}),
    'words positional longest edge': (0, b'<>\n<>\n<a>\n<b>\n<c>\n', b'', {}),
    'words positional shortest edge': (0, b'<>\n<b>\n<c>\n<a>\n<b>\n<>\n<a>\n<>\n', b'', {}),
    'words prefix on list': (
        0, b'<abc>\n<b:*>\n<def>\n<abc>\n<b:*>\n<def>\n<abc>\n<b:*>\n<def>\n<abc>\n<>\n', b'', {},
    ),
    'words prefix past quoted bytes': (
        0, b'<456789>\n<56789>\n<56789>\n<23456789>\n<a:b>\n<0123456789>\n', b'', {},
    ),
    'words suffix past quoted bytes': (
        0, (
            b'<:a>\n<b:*>\n<012345678>\n<:a>\n<b:*>\n<012345>\n<:a>\n<b:*>\n<01234>\n'
            b'<:a>\n<b:*>\n<012345>\n<:a>\n<b:*>\n<012>\n'
        ), b'', {},
    ),
}


# Set PS1 for the interactive cases that would otherwise print a different prompt for root.
FIXED_PROMPT = {
    "job marks -im newest active",
    "job marks -im oldest active",
    "recover assignment parameter command",
    "recover stdin option",
    "return after false",
}

# Dash uses the system signal description and starts the command in column 34.
STOPPED = f"[1] + {signal.strsignal(signal.SIGSTOP):<27}".encode()

# Startup records list additions to the initial files. Each input file must retain its mode and bytes.
STARTUP = {
    'read before a command on standard input': (0, b'\n', b'dash: 2: input: not found\n', {}),
    'descriptor limit stdin subshell 3': (0, b'child\nafter\n', b'', {}),
    'descriptor limit stdin closed output 18': (
        1, b'', b'dash: 1: echo: echo: I/O error\ndash: 2: echo: echo: I/O error\n', {}),
    'descriptor limit stdin three stages 6': (0, b'hello\nafter\n', b'', {}),
    'descriptor limit stdin argument 4': (2, b'', b'dash: 1: Pipe call failed\n', {}),
    'descriptor limit command trap 4': (2, b'bye\n', b'dash: 1: Pipe call failed\n', {}),
    'explicit modes before reusable query': (
        0, (
            b'set -o errexit\nset -o noglob\nset -o ignoreeof\nset +o interactive\nset -o monitor\n'
            b'set -o noexec\nset +o stdin\nset -o xtrace\nset -o verbose\nset -o vi\nset -o emacs\n'
            b'set -o noclobber\nset -o allexport\nset -o notify\nset -o nounset\nset -o privileged\n'
            b'set -o nolog\nset -o debug\nzero=<dash> argc=0 flags=<s>\n'
        ),
        b'',
        {},
    ),
    'inherited invalid index': (2, b'', b'sh: 0: Illegal number: bad\n', {}),
    'inherited zero index': (0, b'1\n', b'', {}),
    'job marks -im newest active': (
        0, b'',
        b'$ $ [2] - Done(2)                    exit 2\n[1] - Done(1)                    exit 1\n$ [3] + Done                       read x 0<fifo\n$ \n',
        {'fifo': (0o10644, None)},
    ),
    'job marks -im oldest active': (
        0, b'',
        b'$ $ [3] + Done(2)                    exit 2\n[2] + Done(1)                    exit 1\n$ [1] + Done                       read x 0<fifo\n$ \n',
        {'fifo': (0o10644, None)},
    ),
    'job marks -m all': (
        0, b'',
        b'[3] + Done(3)                    exit 3\n[2] + Done(2)                    exit 2\n[1] + Done(1)                    exit 1\n',
        {},
    ),
    'job marks -m reuse': (
        0, b'',
        (
            b'[3] + Done(3)                    exit 3\n[1] - Done(1)                    exit 1\n'
            b'[1] + Done(4)                    exit 4\n[2] + Done                       read x 0<fifo\n'
        ),
        {'fifo': (0o10644, None)},
    ),
    'job text and or': (0, b'', b'[1] + Done                       (false && : || :)\n', {}),
    'job text case':
        (0, b'', b'[1] + Done                       case a in a) :;; b) false;; esac\n', {}),
    'job text descriptor variable':
        (2, b'', b'dash: 2: Syntax error: Bad fd number\n[1] + Done(2)                    : 2>&0\n', {}),
    'job text escapes': (0, b'', b'[1] + Done                       : \' " * a b a\\b $ ` ;\n', {}),
    'job text function': (0, b'', b'[1] + Done                       f() { ... }\n', {}),
    'job text if': (0, b'', b'[1] + Done                       if true; then :; else :; fi\n', {}),
    'job text implicit words':
        (0, b'', b'[1] + Done                       for i in "${@}"; do :; done\n', {}),
    'job text negated pipe': (0, b'', b'[1] + Done                       !: | false\n', {}),
    'job text quoted loop':
        (0, b'a b\nc\n', b'[1] + Done                       for i in "a b" c; do echo "${i}"; done\n', {}),
    'job text quotes':
        (0, b'', b'[1] + Done                       : "` \\\\\\$ * #. ! ^ | & > < ( ) { }" "\\\'\\t"\n', {}),
    'job text redirected group': (0, b'', b'[1] + Done                       :; (:); :\n', {}),
    'job text redirection':
        (0, b'', b'[1] + Done                       : 0</dev/null 2>&1 1>/dev/null 9>&/\n', {}),
    'job text substitutions': (
        2, b'',
        (
            b'dash: 1: arithmetic expression: expecting primary: "  * 3 "\n'
            b'[1] + Done(2)                    : "${v}" "$(...)" $(...) $((1+2)) $(( ${x} * 3 ))\n'
        ),
        {},
    ),
    'job text until': (0, b'', b'[1] + Done                       until true; do echo; done\n', {}),
    'job text while': (0, b'', b'[1] + Done                       while false; do echo; done\n', {}),
    'missing command': (2, b'', b'dash: 0: -c requires an argument\n', {}),
    'missing file': (2, b'', b'dash: 0: cannot open absent: No such file\n', {}),
    'option editors': (0, b'flags=<EV>\n', b'', {}),
    'option query after flag': (
        0, (
            b'Current option settings\nerrexit         on\nnoglob          on\nignoreeof       on\n'
            b'interactive     on\nmonitor         on\nnoexec          on\nstdin           on\n'
            b'xtrace          on\nverbose         on\nvi              on\nemacs           on\n'
            b'noclobber       on\nallexport       on\nnotify          on\nnounset         on\n'
            b'privileged      on\nnolog           on\ndebug           on\nzero=<dash> argc=0 flags=<se>\n'
        ),
        b'',
        {},
    ),
    'option unknown': (2, b'', b'dash: 0: Illegal option -o no-such-option\n', {}),
    'option without name': (2, b'', b'dash: 0: Illegal option -o \n', {}),
    'partial option listing': (
        0, (
            b'Current option settings\nerrexit         on\nnoglob          off\nignoreeof       on\n'
            b'interactive     on\nmonitor         on\nnoexec          on\nstdin           on\n'
            b'xtrace          on\nverbose         on\nvi              on\nemacs           on\n'
            b'noclobber       on\nallexport       on\nnotify          on\nnounset         on\n'
            b'privileged      on\nnolog           on\ndebug           on\nzero=<dash> argc=0 flags=<se>\n'
        ),
        b'',
        {},
    ),
    'pending return assignment -sc': (0, b'', b'', {}),
    'pending return calls -sc': (0, b'first\nfirst\nsecond\nextra\ntail\n', b'', {}),
    'job name -m ambiguous': (0, b'2\n', b'dash: 1: wait: %true: ambiguous\n', {}),
    'job name -m later stage': (0, b'2\n', b'dash: 1: wait: No such job: %?exit\n', {}),
    'job name -m words': (0, b'11\n', b'', {}),
    'recover assignment nounset trap': (2, b'exit:0:ok\n', b'dash: 1: u: parameter not set\n', {}),
    'recover assignment parameter command':
        (0, b'recovered=good\ndone\n', b"dash: 0: can't access tty; job control turned off\ndash: 1: u: bad\n$ $ $ \n", {}),
    'recover command read':
        (0, b'line1\nline3\n', b"dash: 0: can't access tty; job control turned off\n", {}),
    'recover stdin option':
        (2, b'line1\n', b"dash: 0: can't access tty; job control turned off\n$ $ dash: 2: set: Illegal option -o wrong\n$ \n", {}),
    'return after false':
        (0, b'first-1\n', b"dash: 0: can't access tty; job control turned off\n$ ", {}),
    'reusable option listing': (
        0, (
            b'set -o errexit\nset -o noglob\nset -o ignoreeof\nset -o interactive\nset -o monitor\n'
            b'set -o noexec\nset -o stdin\nset -o xtrace\nset -o verbose\nset -o vi\nset -o emacs\n'
            b'set -o noclobber\nset -o allexport\nset -o notify\nset -o nounset\nset -o privileged\n'
            b'set -o nolog\nset -o debug\nzero=<dash> argc=0 flags=<s>\n'
        ),
        b'',
        {},
    ),
    'script directory': (0, b'', b'', {}),
    'startup exec command search':
        (127, b'', b"dash: 0: can't access tty; job control turned off\ndash: 1: exec: missing_cjsh_command: not found\n", {}),
    'startup expansion parameter undefined with home':
        (0, b'main\n', b"dash: 0: can't access tty; job control turned off\ndash: 0: missing: bad\n", {}),
    'startup file command failure': (
        0, b'first\nnext\nmain=0\n',
        b"dash: 0: can't access tty; job control turned off\ndash: 2: no_such_command: not found\n",
        {},
    ),
    'startup file descriptor':
        (0, b'main=2\n', b"dash: 0: can't access tty; job control turned off\ndash: 1: .: 3: "
         + os.fsencode(os.strerror(errno.EMFILE)) + b"\n", {}),
    'startup file nested syntax': (
        0, b'main=2\n',
        b'dash: 0: can\'t access tty; job control turned off\ndash: 2: ./bad: Syntax error: newline unexpected (expecting ")")\n',
        {},
    ),
    'startup status open backquote': (
        0, b'result=2 x=\nassigned=0 x=\n',
        b"custom: 0: can't access tty; job control turned off\ncustom: 1: Syntax error: EOF in backquote substitution\n",
        {},
    ),
    'startup status open parameter': (
        0, b'result=2 x=\nassigned=0 x=\n',
        b"custom: 0: can't access tty; job control turned off\ncustom: 1: Syntax error: Missing '}'\n",
        {},
    ),
    'stopped job -m bg disabled':
        (0, b'[1] sh -c "kill -s STOP \\"\\$\\$\\"; exit 17"\n', STOPPED + b'sh -c "kill -s STOP \\"\\$\\$\\"; exit 17"\n', {}),
    'stopped job -m fg disabled': (
        2, b'sh -c "kill -s STOP \\"\\$\\$\\"; exit 17"\n',
        STOPPED + b'sh -c "kill -s STOP \\"\\$\\$\\"; exit 17"\ndash: 2: fg: Cannot set tty process group (Bad file descriptor)\n',
        {},
    ),
    'stopped job -m resume': (
        0, b'pid=\n',
        STOPPED + b'sh -c "kill -s STOP \\"\\$\\$\\"; exit 17"\n[1] + Done(17)                   sh -c "kill -s STOP \\"\\$\\$\\"; exit 17"\n',
        {},
    ),
    'vi': (0, b'flags=<V>\n', b'', {}),
    'working directory repeated slash':
        (0, b'{cwd}///\n{cwd}///\n{cwd}///dir\n', b'', {'dir': (0o40755, None)}),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--reference", action="store_true", help="Run the reference executable directly.")
    args = parser.parse_args()
    binary = args.binary.resolve()
    flags = [] if args.reference else ["--dialect", "dash"]
    scripts = differential.collect_cases()
    failures = total = skipped = 0
    for records in (COMMANDS, STARTUP):
        for name, (status, stdout, stderr, files) in records.items():
            with tempfile.TemporaryDirectory(prefix="cjsh-dash-portable-") as tmp:
                root = Path(tmp).resolve() / "work"
                if records is COMMANDS:
                    root.mkdir()
                    result = differential.run(binary, flags, scripts[name], "command", root)
                else:
                    case = startup.CASES[name]
                    if not args.reference and differential.needs_descriptors(case.descriptor_limit):
                        print(f"SKIP {name} leaves too few descriptors for sanitizers.")
                        skipped += 1
                        continue
                    if name in FIXED_PROMPT:
                        case = replace(case, env={**case.env, "PS1": "$ "})
                    initial = {path: (0o100600, data) for path, data in case.files.items()}
                    files = initial | files
                    result = startup.run(binary, flags, case, root)
                expected = status, stdout.replace(b"{cwd}", os.fsencode(root)), stderr, files
                failures += differential.report(name, expected, result)
                total += 1
    print(f"CJSH_TEST_COUNTS passed={total - failures} failed={failures} skipped={skipped}")
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
