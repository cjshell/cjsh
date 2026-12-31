# utility_cases.py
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


"""Check utility lookup, literal operands, and resource limits in a disposable shell."""

import shlex


CASES = {
    "utility hidden name": "command -v fc; echo $?; command -V fc; echo $?; fc; echo $?",
    "utility external name": "mkdir bin; ln -s /bin/echo bin/fc; PATH=bin; type fc; fc ok",
    "utility exec current": "exec; echo ok",
    "utility exec file": "exec /bin/echo value; echo skipped",
    "utility exec search": "exec echo --helpful 123; echo skipped",
    "utility exec directory": "exec .; echo skipped",
    "utility exec missing path": "exec ./missing; echo skipped",
    "utility exec no permission": "echo echo >file; exec ./file; echo skipped",
    "utility exec bad interpreter": "echo '#!/no/such/interpreter' >file; chmod +x file; exec ./file",
    "utility exec command prefix": "command exec missing; echo skipped",
    "utility exec substitution": 'v=$(exec /bin/echo word); echo "$?:$v"',
    "utility exec redirect": "exec >file; echo changed; exec 1>&-",
    "utility exec prefix environment": "v=kept exec /usr/bin/printenv v",
    "utility exec exported": "export v=kept; exec /usr/bin/printenv v",
    "utility eval double dash": "eval -- 'echo skipped'; echo $?",
    "utility eval long option": "eval --dialect bash echo ok; echo $?",
    "utility limit lower": "ulimit -Sf 160; echo $?; ulimit -Sf; ulimit -Hf",
    "utility limit default": "ulimit 128; echo $?; ulimit -Sf; ulimit -Hf",
    "utility limit last selector": "ulimit -fs -f 160; echo $?; ulimit",
    "utility limit conflict": "ulimit -f 128; ulimit -Hf 64; echo $?; ulimit -Hf",
    "utility limit invalid soft": "ulimit -f 128; ulimit -Sf unlimited; echo $?; ulimit",
    "utility limit mode order": "ulimit -f 128; ulimit -HSf 64; echo $?; ulimit -SHf; ulimit -HSf",
    "utility limit leading zero": "ulimit -f 00128; echo $?; ulimit",
}

for name in (
    ": . [ alias bg break cd command continue echo eval exec exit export false fg getopts "
    "hash jobs kill local printf pwd read readonly return set shift test times trap true type "
    "ulimit umask unalias unset wait builtin help bind bindkey fc history let function source "
    "typeset shopt print time select [[ ]] coproc disown dirs enable logout mapfile popd "
    "pushd suspend declare whence zmodload compgen which restart quit autoload getopt"
).split():
    CASES[f"utility lookup {name}"] = f"type {shlex.quote(name)}; echo $?"

for name in ("times", "exec", "true", "false", ":", "eval"):
    for arg in ("--", "-z", "--help", "ignored", "-a", "-l", "-c", "-"):
        redirect = " >/dev/null" if name == "times" else ""
        CASES[f"utility operand {name} {arg}"] = f"{name} {arg}{redirect}; echo $?"

for opt in ("", "-", "--", "--help", "--all", "-Ha", "-Sa", "-an", "-HS", "-SH", "-n -s",
            "-a 123", "-f 123 456", "-f -- -1", "-f -1", "-f +1", "-f 0x10", "-f 42k",
            "-f hard", "-f soft", "-f Unlimited", "-f unlimited", "-f ignored",
            "-c ''", "-c 1844674407370955161600", "-f ' 1'", "-f '1 '"):
    CASES[f"utility ulimit operand {opt!r}"] = f"ulimit {opt}; echo $?; ulimit -c"

for flag in "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ":
    CASES[f"utility ulimit option {flag}"] = f"ulimit -{flag}; echo $?"

for command in ("export", "readonly"):
    for operand in ("a", "a=new"):
        CASES[f"utility temporary {command} {operand}"] = (
            f'a=old; a=temp command {command} b=other {operand}; echo "$a:$b"; '
            'printenv a; a=after; echo "$a"'
        )
        CASES[f"utility function prefix {command} {operand}"] = (
            f'a=old; f() {{ {command} {operand}; echo "$a"; printenv a; }}; '
            'a=temp f; echo "$a"; printenv a; a=after; echo "$a"'
        )

for name, script in {
    "absent": "./missing",
    "substitution": "x=$(./missing)",
    "directory": "mkdir dir; ./dir",
    "search directory": "mkdir dir; PATH=. dir",
    "no permission": ": >file; ./file",
    "missing interpreter": "echo '#!/no/such/interpreter' >file; chmod +x file; ./file",
    "search bad interpreter": "echo '#!/no/such/interpreter' >file; chmod +x file; PATH=. file",
    "not a directory": ": >file; ./file/x",
    "nonexecutable": "echo 'echo nope' >script1; PATH=. script1",
    "binary": r"printf '\000xyz' >binary; chmod +x binary; ./binary",
    "plain": """echo 'echo "$0:$1"' >plain; chmod +x plain; ./plain "a b" """,
    "plain search": """echo 'echo "$0:$1"' >plain; chmod +x plain; PATH=. plain one""",
    "plain exec": """echo 'echo "$0:$1"' >plain; chmod +x plain; exec ./plain one""",
}.items():
    CASES[f"utility executable {name}"] = f"{script}; echo $?"

for name, command in {
    "absent path": "unset PATH; cat /dev/null",
    "permanent path": ": >file; PATH=.; file",
    "permanent directory": "mkdir dir; PATH=.; dir",
    "plain current": """echo 'echo "$0:$1"' >plain; chmod +x plain; PATH= plain arg""",
    "plain with dash": """echo 'echo "$0:$1"' >./-x; chmod +x ./-x; PATH=. -x arg""",
    "link": "ln -s missing link; ./link",
    "cycle": "ln -s link link; ./link",
    "cycle in path": "ln -s link link; PATH=. link",
    "exec cycle": "ln -s link link; exec ./link",
    "exec directory in path": "mkdir dir; PATH=. exec dir",
    "exec nonexecutable in path": ": >file; PATH=. exec file",
    "exec nondirectory": "exec /dev/null/child",
    "binary in path": r"printf '\000xyz' >binary; chmod +x binary; PATH=. binary",
}.items():
    CASES[f"utility executable {name}"] = f"{command}; echo $?"
