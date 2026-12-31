# flow_cases.py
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


"""Compare control flow, status propagation, and nested evaluation with Dash."""

# The reference can emit a different byte before the second echo on successive runs.
VARIABLE_TRACE = "set -x\necho 1\nunset PS4\necho 2\n"

CASES = {
    "trace without prompt before tracing": "unset PS4; set -x; echo one; echo two",
    "trace without prompt before first echo": "set -x\nunset PS4\necho one\necho two\n",
    "trace paired assignments": 'set -x; x=1 x=2; echo "$x"; readonly x=3',
    "trace paired assignment order": "PS4='+$x:'; set -x; x=1; x=2; echo after",
    "trace paired combined order": "PS4='+$x:'; set -x; x=1 x=2; x=3 echo current; echo after",
    "trace paired special prefix": "PS4='+$x:'; set -x; x=1 :; x=2 printf hi; echo after",
    "trace paired words": 'set -x; x="a b" z= d=$x; v=abc export z; echo "$x"',
    "trace paired substitution rhs": 'set -x; v=one v=two; a=$(echo hi) b=bb; echo ok',
    "trace paired readonly": 'set -x; readonly x=x; x=new; echo after',
    "trace paired arithmetic error": "PS4='+$((1/0)) '; set -x; echo one\necho after",
    "trace paired syntax expansion": "PS4='+${x '; set -x; echo one\necho after",
    "trace paired syntax command": "PS4='+$(x '; set -x; echo one\necho after",
    "trace nested command": "PS4='+$(echo trace) '\nset -x\necho ok\n",
    "trace nested flags": "PS4='+$(echo $-) '\nset -x\necho ok\n",
    "trace nested status": "PS4='+$(echo $?) '\nset -x\nfalse\necho $?\n",
    "trace nested parameter": "PS4='+${x:-$(echo sub)} '; set -x; :; echo after",
    "trace nested escaped": r"PS4='+\$(echo literal) '; set -x; :; echo after",
    "trace nested arithmetic": "PS4='+$(( $(echo 3) + 1 )) '; set -x; :; echo after",
    "trace nested backquote": "PS4='+`echo sub` '; set -x; :; echo after",
    "trace nested arithmetic only": "PS4='+$((1+2)) '; set -x; :; echo after",
    "trace nested newline": "PS4='+$(echo trace) '; set -x; echo first\n:; echo last",
    "trace nested last comment": "PS4='+$(echo trace) '; set -x; echo first; echo last; # end",
    "trace nested final line": "PS4='+$(echo trace) '; set -x; echo first; echo last",
    "persistent prefix redirected exec": 'x=y exec printenv x >out',
    "persistent prefix bare exec": 'x=y exec; echo "$x"; printenv x',
    "persistent prefix source": 'x=y . /dev/null; echo "$x"; printenv x',
    "persistent prefix redirected": 'x=y : >out; echo "$x"; printenv x',
    "persistent prefix local binding": 'f() { local x=local; x=y :; echo "$x"; printenv x; }; x=v; f; echo "$x"; printenv x',
    "persistent prefix redirected local": 'f() { local x=local; x=y : >out; echo "$x"; printenv x; }; x=v; f; echo "$x"; printenv x',
    "persistent prefix local declaration": 'f() { x=y local z=2; echo "$x"; printenv x; }; f; echo "$x"; printenv x',
    "persistent prefix two values": 'x=old; x=new y=$x :; echo "$x:$y"',
    "persistent prefix declaration operands": 'x=old; x=new readonly q=$x; echo "$q:$x"; printenv q x',
    "persistent prefix command": 'x=y command :; echo "$x"; printenv x',
    "persistent prefix readonly": 'x=y readonly a=b; echo "$x:$a"; printenv x a',
    "persistent prefix export": 'x=y export a=b; echo "$x:$a"; printenv x a',
    "persistent prefix colon": 'x=y :; echo "$x"; printenv x',
    "persistent prefix eval": 'x=y eval "printenv x"; echo "$x"; printenv x',
    "persistent prefix exported": 'export x=z; x=y readonly a=b; echo "$x:$a"; printenv x a',
    "persistent prefix allexport": 'set -a; x=y readonly a=b; echo "$x:$a"; printenv x a',
    "persistent prefix function": 'f() { echo "$x"; printenv x; }; x=y f; echo "${x-unset}"; printenv x',
    "persistent prefix exec": 'x=y exec printenv x',
    # Compound commands expose the status of the last command that ran.
    "flow and or left associativity": 'true || echo skipped && echo first; false && echo skipped || echo second',
    "flow empty branches": 'if false; then :; fi; echo "$?"; case x in y) false;; esac; echo "$?"',
    "flow skipped elif": 'if true; then false; elif echo skipped; then :; fi; echo "$?"',
    "flow condition list": 'if false; echo first; false; then echo skipped; else echo "$?"; fi',
    "flow while status": 'i=0; while [ "$i" = 0 ]; do i=1; false; done; echo "$?:$i"',
    "flow until status": 'i=0; until [ "$i" = 1 ]; do i=1; false; done; echo "$?:$i"',
    "flow empty for status": 'set --; false; for i; do echo skipped; done; echo "$?"',
    "flow pipeline state": 'v=outer; echo inner | read v; echo "$?:$v"',
    "flow pipeline return": 'f() { return 17; }; f | :; echo "$?"; : | f; echo "$?"',
    "flow pipeline negation": '! false | true; echo "$?"; ! true | false; echo "$?"',
    "flow group exit order": 'echo before >order; (echo child >>order; exit 7); echo "$?" >>order',

    # The context of a command controls whether a nonzero status stops the shell.
    "flow errexit or final": "set -e; false || false; echo after",
    "flow errexit and final": "set -e; true && false; echo after",
    "flow errexit and skipped": "set -e; true && false && echo skipped; echo after",
    "flow errexit brace list": "set -e; { false && echo skipped; }; echo after",
    "flow errexit subshell list": "set -e; (false && echo skipped); echo after",
    "flow errexit negated block": "set -e; ! { false; echo body; }; echo after",
    "flow errexit if body": "set -e; if true; then false; echo body; fi; echo after",
    "flow errexit if condition": "set -e; if false; true; then echo body; fi; echo after",
    "flow errexit loop condition": "set -e; while false; do echo skipped; break; done; echo after",
    "flow errexit loop body": "set -e; for x in once; do false; echo body; done; echo after",
    "flow errexit function call": "set -e; f() { false; echo body; }; f; echo after",
    "flow errexit function or": "set -e; f() { false; echo body; }; f || echo fallback; echo after",
    "flow errexit nested condition": (
        "set -e; f() { false; echo inner; }; g() { f; echo outer; }; "
        "if g; then echo yes; fi; false; echo after"
    ),
    "flow errexit function enables option": (
        'f() { set -e; false; echo body; }; f && echo yes; echo "$-"; false; echo after'
    ),
    "flow errexit failure at function end": (
        "set -e; f() { false && echo skipped; }; f; echo after"
    ),
    "flow errexit pipeline first": "set -e; false | true; echo after",
    "flow errexit pipeline last": "set -e; true | false; echo after",
    "flow errexit pipeline body": "set -e; { false; echo body; } | cat; echo after",
    "flow errexit negated pipeline": "set -e; ! true | true; echo after",
    "flow errexit substitution in test": 'set -e; v=$(false; echo body) || echo failed; echo "<$v>"',
    "flow errexit assignment argument": 'set -e; echo "$(false; echo body)"; echo after',
    "flow errexit eval condition": 'set -e; eval "false; echo inner" || echo fallback; echo after',
    "flow errexit source condition": (
        "set -e; echo 'false; echo inner' >part; . ./part || echo fallback; echo after"
    ),
    "flow errexit ignored missing command": (
        'set -e; missing_flow_utility || echo "$?"; echo after'
    ),
    "flow errexit nounset in test": (
        'set -eu; if echo "$missing"; then echo branch; fi; echo after'
    ),

    # Verify numeric conversion and the scope of exit and return.
    "flow exit implicit status": "false; exit; echo after",
    "flow exit negative": "exit -2; echo after",
    "flow exit wrap": "exit 513; echo after",
    "flow exit extra argument": "exit 11 12; echo after",
    "flow exit empty argument": 'exit ""; echo after',
    "flow exit invalid number": "exit bad; echo after",
    "flow exit leading zero": "exit 010",
    "flow exit inside function": "f() { exit 13; echo body; }; f || echo fallback; echo after",
    "flow return implicit status": 'f() { false; return; echo body; }; f; echo "$?"',
    "flow return negative": 'f() { return -3; }; f; echo "$?"',
    "flow return wrap": 'f() { return 514; }; f; echo "$?"',
    "flow return extra argument": 'f() { return 12 13; }; f; echo "$?"',
    "flow return invalid number": 'f() { return bad; }; f; echo "$?"',
    "flow return through group": (
        'f() { { return 17; echo group; }; echo body; }; f; echo "$?"'
    ),
    "flow return in subshell": (
        'f() { (return 17; echo sub); echo "sub=$?"; return 11; }; f; echo "top=$?"'
    ),
    "flow return through nested function": (
        'f() { return 9; }; g() { f; echo "$?"; return 8; }; g; echo "$?"'
    ),

    # Dot and eval can target the caller's loop. A function has its own loops.
    "flow break outside loop": 'false; break; echo "$?"',
    "flow continue outside loop": 'false; continue; echo "$?"',
    "flow break zero": "for i in a b; do break 0; echo body; done; echo after",
    "flow continue zero": "for i in a b; do continue 0; echo body; done; echo after",
    "flow break negative": "for i in a b; do break -1; echo body; done; echo after",
    "flow continue invalid": "for i in a b; do continue bad; echo body; done; echo after",
    "flow break extra argument": "for i in a b; do echo $i; break 1 2; echo body; done; echo after",
    "flow continue extra argument": "for i in a b; do echo $i; continue 1 2; echo body; done; echo after",
    "flow break nested": (
        'for i in a b; do for j in 1 2; do echo "$i$j"; break 2; done; echo body; done; echo "$?"'
    ),
    "flow continue nested": (
        'for i in a b; do for j in 1 2; do echo "$i$j"; continue 2; done; echo body; done; echo "$?"'
    ),
    "flow break excess levels": "for i in a b; do echo $i; break 3; echo body; done; echo after",
    "flow continue excess levels": "for i in a b; do echo $i; continue 3; echo body; done; echo after",
    "flow break function": "f() { break; echo fn; }; for i in a b; do echo $i; f; echo body; done",
    "flow continue function": "f() { continue; echo fn; }; for i in a b; do echo $i; f; echo body; done",
    "flow break subshell": 'for i in a b; do (echo "$i"; break; echo sub); echo body; done',
    "flow continue eval": 'for i in a b; do echo $i; eval "continue; echo eval"; echo body; done',
    "flow break sourced": (
        "echo 'break; echo sourced' >part; for i in a b; do echo $i; . ./part; echo body; done"
    ),

    # Dot commands and eval execute in the calling environment.
    "flow dot no operand": 'false; .; echo "$?"',
    "flow dot empty file": ': >part; false; . ./part; echo "$?"',
    "flow dot path search": (
        "mkdir dir; echo 'echo found; result=ok' >dir/part; "
        'PATH=dir; . part; echo "$?:$result"'
    ),
    "flow dot no implicit current directory": (
        "echo 'echo found' >part; PATH=/usr/bin:/bin; . part; echo after"
    ),
    "flow dot empty path element": "echo 'echo found' >part; PATH=:/usr/bin; . part; echo after",
    "flow dot arguments": (
        'set -- outer pair; echo \'echo "$0:$#:$*"; shift\' >part; '
        '. ./part inner; echo "$?:$#:$*"'
    ),
    "flow dot inside function": (
        'set -- top; echo \'echo "$#:$*"; set -- new; return 4\' >part; '
        'f() { . ./part inner; echo "$?:$#:$*"; }; f one two; echo "$#:$*"'
    ),
    "flow dot nested return": (
        "echo 'echo inner; return 9; echo skipped' >inner; "
        "echo '. ./inner; echo inner=$?; return 8; echo skipped' >outer; "
        '. ./outer; echo "outer=$?"'
    ),
    "flow dot exit": "echo 'exit 11' >part; . ./part; echo after",
    "flow dot syntax error": (
        "printf '%s\\n' 'echo first' 'if then' >part; . ./part; echo after"
    ),
    "flow dot prefix assignment": (
        'v=old; echo \'echo "$v"; v=inner\' >part; v=prefix . ./part; echo "$v"'
    ),
    "flow dot function definition": (
        "echo 'f() { echo body; return 7; }' >part; . ./part; f; echo $?"
    ),
    "flow eval empty": 'false; eval; echo "$?"; false; eval ""; echo "$?"',
    "flow eval arguments": 'v=before; eval "v=after;" echo \'"$v"\'; echo "$?:$v"',
    "flow eval prefix assignment": 'v=old; v=prefix eval \'echo "$v"; v=inner\'; echo "$v"',
    "flow eval return in function": (
        'f() { eval "return 7; echo inner"; echo body; }; f; echo "$?"'
    ),
    "flow eval syntax error": "eval 'echo inner; if then'; echo after",
    "flow eval nested status": """eval 'eval "false"; echo inner=$?; false'; echo outer=$?""",
    "flow eval positional change": 'set -- old; eval "set -- new pair"; echo "$#:$*"',

    "flow dot separator alone": ". --; echo status=$?",
    "flow dot empty name": '. ""; echo after',
    "flow dot directory": 'false; . ./; echo "$?"',
    "flow dot directory through path": "mkdir sub; PATH=.:/usr/bin; . sub; echo rc=$?",
    "flow dot explicit missing": ". ./missing; echo after",
    "flow dot file named option": "echo 'echo yes' > ./-f; PATH=.:/usr/bin; . -- -f",
    "flow dot invalid option": ". -f; echo after",
    "flow dot argument replaces caller": "set -- before; echo 'set -- after' >part; . -- ./part arg; echo $1",
    "flow exit ignored status error": "command exit bad; echo rc=$?",
    "flow return ignored status error": "command return bad; echo rc=$?",
    "flow break ignored level error": "command break bad; echo rc=$?",
    "flow errexit nested source": "echo 'false; echo yes' >part; set -e; if . ./part; then echo success; fi; echo done",
    "flow errexit substitution condition": "set -e; if v=$(false; echo yes); then echo unexpected; else echo no; fi; echo ok",
    "flow errexit source no option": "echo 'false; echo yes' >part; if . ./part; then echo success; fi; echo done",
    "flow exit trap large": "trap 'echo exit=$?' EXIT; exit 518",
    "flow return implicit large": 'f() { return 514; }; g() { f; return; }; g; echo "$?"',
    "flow exit after large return": "f() { return 514; }; trap 'echo seen=$?' EXIT; f; exit",
    "flow dot large return": "echo 'return 518' >part; . ./part; echo $?",
    "flow redirect nondirectory input": 'echo file >plain; cat <plain/file; echo "$?"',
    "flow redirect nondirectory append": 'echo file >plain; echo hi >>plain/file; echo "$?"',
    "flow redirect input self": 'echo yes 7<&7; echo "$?"',
}

for _builtin in ("break", "continue", "return", "exit"):
    for _name, _value in (("double dash", "-- 33"), ("whitespace", '" 42 "'),
                          ("signed zero", "-0"), ("explicit plus", "+42"),
                          ("hexadecimal", "0x12"), ("maximum", "2147483647"),
                          ("overflow", "2147483648")):
        _command = f"{_builtin} {_value}"
        if _builtin == "return":
            _command = f"f() {{ {_command}; }}; f"
        CASES[f"flow {_builtin} numeric {_name}"] = _command + '; echo "$?"'

# The caller must distinguish a fatal script error, a command status, and an explicit exit.
for label, body in (
    ("syntax", "if then"),
    ("parameter", "echo ${v?bad}"),
    ("arithmetic", "echo $((1 / 0))"),
    ("readonly", "readonly a; a=x"),
    ("nounset", "set -u; echo $absent"),
    ("missing", "missing_program"),
    ("return two", "return 2"),
    ("exit zero", "exit 0"),
    ("exit two", "exit 2"),
    ("errexit", "set -e; false"),
    ("nested eval", 'eval "if then"'),
    ("nested dot", "echo if then >other; . ./other"),
    ("nested command", 'command eval "if then"; echo resumed'),
    ("ordinary status", "false"),
):
    for via, invocation in (
        ("eval", 'command eval "$(cat in)"'),
        ("source", "command . ./in"),
        ("outer eval", """command eval '. ./in'"""),
        ("source handler", "command . ./in || echo catch=$?"),
        ("nested source", "command command . ./in"),
        ("autoload", "f"),
        ("autoload query", "command -v f"),
        ("autoload type", "type f"),
    ):
        CASES[f"error boundary {label} {via}"] = (
            f"mkdir p; printf '%s\\n' '{body}' 'echo last >>events; f() {{ echo loaded; }}' >in; "
            f"cp in p/f; PATH=p%func:/bin; {invocation}; echo after=$?"
        )

for label, call in (
    ("plain", "f"),
    ("inner", "wrapper() { f; echo outer; }; wrapper"),
    ("named source", "source() { . ./lib; echo name; }; source"),
    ("named main", "main() { . ./lib; echo name; }; main"),
    ("command", "f() { command . ./lib; echo after; }; f"),
    ("eval", """f() { eval '. ./lib'; echo after; }; f"""),
    ("nested file", "echo '. ./lib' >more; f() { . ./more; echo next; }; f"),
    ("return", "f() { . ./lib; return 3; }; f"),
    ("exit", "f() { . ./lib; exit 7; }; f"),
    ("multiline", "f() {\n . ./lib\n echo top\n}\nf"),
    ("last action", "f() {\n . ./lib\n}\nf"),
    ("next function", "g() {\n echo nested\n}\nf() {\n . ./lib\n g\n}\nf"),
    ("next file", """printf '%s\\n' : : 'echo other' >more; f() {\n . ./lib\n . ./more\n}\nf"""),
):
    CASES[f"local deferred {label}"] = (
        "printf '%s\\n' : 'local bad-name=x' : : >lib; f() { . ./lib; echo inside; }; "
        + call + "; echo outside"
    )

for operation in ("exec ./missing", "exit 0", "exit 2", "exit 7", "exec /", "set -e; false"):
    for label, command in (
        ("regular eval", f"command eval '{operation}'"),
        ("outer eval", f"command eval 'eval \"{operation}\"'"),
        ("regular source", f"echo '{operation}' >lib; command . ./lib"),
        ("query", f"mkdir p; echo '{operation}' >p/f; PATH=p%func:/bin; command -v f"),
        ("type", f"mkdir p; echo '{operation}' >p/f; PATH=p%func:/bin; type f"),
    ):
        CASES[f"preserve exit {label} {operation}"] = (
            "trap 'echo end:$?' EXIT; " + command + "; echo leaked"
        )
