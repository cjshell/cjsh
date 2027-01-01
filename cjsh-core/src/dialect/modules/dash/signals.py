# signals.py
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


"""Compare noninteractive traps, self-directed signals, and jobs with Dash."""

CASES = {
    # macOS can lose the end of a FIFO. A job therefore waits for a line.
    "kill group current without monitor": 'mkfifo a; read x <a & kill -0 %%; echo "$?"; echo >a; wait %%; echo "$?"',
    "kill group previous without monitor": 'mkfifo a b; read x <a & read x <b & kill -0 %-; echo "$?"; echo >a; echo >b; wait',
    "kill group multiple targets": 'mkfifo a; read x <a & kill -0 %1 "$$"; echo "$?"; echo >a; wait',
    # Exit actions
    "EXIT status at EOF": "trap 'echo at-exit:$?' EXIT; false",
    "EXIT explicitly": "trap 'echo explicit:$?' 0; exit 27",
    "EXIT override": "trap 'echo before:$?; exit 17' EXIT; exit 12",
    "EXIT failure": "trap 'echo before:$?; false' EXIT; exit 12",
    "EXIT replacement": "trap 'echo old' EXIT; trap 'echo new' 0",
    "EXIT reset": "trap 'echo wrong' 0; trap - EXIT; echo after",
    "EXIT empty": "trap '' EXIT; trap",
    "EXIT after function": "f(){ local v=local; trap 'echo $v:$?' EXIT; return 5; }; v=global; f",
    "EXIT after errexit": "set -e; trap 'echo stopped:$?' 0; false; echo unreachable",
    "EXIT exit trap error": 'trap \'echo exit:$?\' EXIT; set -u; echo "$MISSING"',
    "EXIT on exec": "trap 'echo wrong' EXIT; exec /bin/true",
    "EXIT in child": "trap 'echo parent:$?' EXIT; (trap 'echo child:$?' EXIT; exit 7); echo $?",
    "EXIT subshell": "trap 'echo parent:$?' EXIT; (echo child); echo after",
    "EXIT in substitution": 'v=$(trap \'echo child:$?\' EXIT; echo data; false); echo "$?:$v"',
    "EXIT on top-level return": "trap 'echo returned:$?' EXIT; return 29",
    "EXIT trap after false": "trap 'false; return' EXIT; exit 17",
    "EXIT trap return explicit": "trap 'echo exit:$?; return 6' EXIT; exit 17",
    "EXIT trap in function": "f(){ false; return; }; trap 'f; echo f:$?; return' EXIT; exit 15",
    "EXIT explicit return before code": "trap 'return 6; echo lost' EXIT; false",
    "signal trap return status": "trap 'return 6; echo lost' USR1; kill -USR1 $$; echo after",
    "signal trap return default": "trap 'return; echo lost' USR1; kill -USR1 $$; echo after",
    "EXIT empty return": "trap 'echo entered:$?; return' 0; exit 9",

    # Trap arguments and inherited actions
    "trap empty list": 'trap; echo $?',
    "trap list multiple": "trap 'echo term' TERM; trap 'echo bye' EXIT; trap '' INT; trap",
    "trap list with quote": 'trap "echo \'quoted word\'" EXIT; trap',
    "trap list reset": "trap ':' INT TERM; trap - INT; trap",
    "trap list numeric": "trap ':' 0 1 2 15; trap 1 2; trap",
    "trap list in child": "trap ':' INT; trap '' TERM; (trap); trap",
    "trap list saved": 'trap \'echo term\' TERM; saved=$(trap); echo "<$saved>"; trap',
    "trap list in substitution": 'trap \':\' TERM; echo "<$(trap; :)>"',
    "trap list multiple operands": "trap ':' 2 TERM; trap --; echo rc=$?",
    "trap list unsupported": 'trap -p; echo after',
    "trap list signal names": 'trap -l; echo after',
    "trap dash alone": 'trap -; echo rc=$?',
    "trap dash with separator": 'trap --; echo ok',
    "trap operand after error": 'trap "x" INT OTHER TERM; echo rc=$?; trap',
    "trap reset EXIT": 'trap "ignored" 0; trap 0; trap',
    "trap digit prefix": 'trap "2bad" INT; echo rc=$?; trap',
    "trap named option after separator": 'trap -- "-p" INT; trap',
    "trap through command": 'command trap -l; echo rc=$?',
    "trap no action": 'trap INT; echo rc=$?',
    "trap no signal": "trap 'echo bad'; echo rc=$?",
    "trap lowercase name": "trap ':' term; echo rc=$?; trap",
    "trap prefixed name": "trap ':' SIGTERM; echo rc=$?; trap",
    "trap invalid number": "trap ':' 9999; echo rc=$?; trap",
    "trap debug name": "trap 'echo wrong' DEBUG; echo rc=$?; trap",
    "trap multiple invalid conditions": "trap ':' BAD TERM OTHER; echo rc=$?; trap",
    "trap reset number": "trap ':' INT; trap 2; echo rc=$?; trap",
    "trap numeric action": 'trap 42 INT; echo rc=$?; trap',
    "trap ignore uncatchable": "trap '' KILL STOP; echo rc=$?; trap",
    "trap list numeric reset": "trap ':' INT HUP; trap 1 INT; echo rc=$?; trap",
    "trap list quoted content": 'trap "echo \'\'" TERM; trap',
    "trap exit child cleared": "trap ':' EXIT; trap '' INT; (trap); trap",
    "trap ERR single": 'trap ERR; echo rc=$?',
    "trap simple condition": "trap ':' TERM; trap TERM; echo rc=$?; trap",
    "trap clean command substitution": 'trap \'\' TERM; saved=$(trap); echo "<$saved>"; trap',
    "trap with -- separator": "trap -- ':' INT; trap; trap -- - INT; trap",
    "trap bad with -- separator": 'trap -- -p; echo rc=$?',
    "trap lowercase EXIT": "trap 'echo exited' exit; echo rc=$?; trap",
    "trap reset multiple": "trap ':' INT TERM; trap INT TERM; echo rc=$?; trap",
    "trap force EXIT status": "f(){ trap 'echo exit:$?' 0; return 18; }; f; echo rc=$?; exit 17",
    "trap real-time numbers": "trap ':' 31 32 33 34 42 64 65; trap",
    "trap real-time names": "trap ':' RTMIN RTMAX; trap",
    "trap real-time reset": "trap ':' 15; trap 42 INT; trap",
    "trap uncatchable actions": "trap ':' KILL STOP; trap; trap - KILL STOP; trap",
    "trap numeric spacing": "trap ':' ' 2'; echo rc=$?; trap",
    "trap signal with leading zeros": "trap ':' 00015; trap",
    "trap real-time spelling": "trap ':' rtmin+1 RTMAX-1 RTMIN+001; echo rc=$?; trap",

    # Signal delivery
    "trap self signal": 'trap \'echo action:$?\' USR1; kill -USR1 "$$"; echo after:$?',
    "trap self ignored": 'trap \'\' USR1; kill -USR1 "$$"; echo after:$?',
    "trap self repeated": 'n=0; trap \'n=$((n+1))\' USR1; kill -USR1 $$; kill -USR1 $$; echo "$n"',
    "trap self nested": (
        "trap 'echo b' USR2; "
        "trap 'echo a; kill -USR2 $$; echo c' USR1; kill -USR1 $$; echo after"
    ),
    "trap self inside function": (
        'v=global; '
        'trap \'echo "$v:$1"\' USR1; f(){ local v=local; kill -USR1 "$$"; }; f arg; echo $v'
    ),
    "trap self exit": 'trap \'echo end:$?\' 0; trap \'exit 37\' TERM; kill -TERM "$$"; echo bad',
    "trap self signal failure": 'trap \'false\' USR1; kill -USR1 "$$"; echo status=$?',
    "trap reset self signal": 'trap \'echo bad\' TERM; trap - TERM; kill -TERM "$$"; echo bad',
    "trap raw TERM": 'trap \'echo exited\' 0; kill -TERM "$$"; echo bad',
    "trap raw INT": 'trap \'echo exited\' 0; kill -INT "$$"; echo bad',
    "trap signal after ignore": 'trap \'\' USR1; trap \'echo caught\' USR1; kill -USR1 "$$"; echo rc=$?',
    "trap signal sets state": 'v=old; trap \'v=new\' USR1; kill -USR1 "$$"; echo "$?:$v"',
    "trap self ignored HUP": 'trap \'\' HUP; kill -HUP "$$"; echo rc=$?',
    "trap raw HUP": 'trap \'echo exited\' 0; kill -HUP "$$"; echo bad',
    "trap real-time first": 'trap "echo first" RTMIN; kill -RTMIN "$$"; echo status=$?',
    "trap real-time last": 'trap "echo last" RTMAX; kill -s RTMAX "$$"; echo status=$?',
    "trap real-time offset": 'trap "echo mid" RTMIN+1; kill -s RTMIN+1 "$$"; echo status=$?',
    "trap ignored real-time": 'trap "" RTMAX-1; kill -s RTMAX-1 "$$"; echo status=$?',

    # Signal selection and diagnostics
    "kill zero self": 'kill -0 "$$"; echo rc=$?',
    "kill selector self": 'trap \'echo caught\' TERM; kill -s TERM "$$"; echo rc=$?',
    "kill signal name": 'kill -l TERM; echo rc=$?',
    "kill signal number": 'kill -l 15; echo rc=$?',
    "kill status number": 'kill -l 143; echo rc=$?',
    "kill status zero": 'kill -l 0; echo rc=$?',
    "kill invalid signal name": 'kill -l NO_SUCH_SIGNAL; echo rc=$?',
    "kill list multiple": 'kill -l 2 15; echo rc=$?',
    "kill list prefixed": 'kill -l SIGTERM; echo rc=$?',
    "kill invalid signal number": 'kill -l 9999; echo rc=$?',
    "kill no operand": 'kill; echo rc=$?',
    "kill -s without signal": 'kill -s; echo rc=$?',
    "kill -s without target": 'kill -s INT; echo rc=$?',
    "kill unknown signal": 'kill -s BAD; echo rc=$?',
    "kill bad operand": 'kill -0 bad; echo rc=$?',
    "kill missing job": 'kill -0 %1; echo rc=$?',
    "kill bad option": 'kill -X; echo rc=$?',
    "kill list option": 'kill -L; echo rc=$?',
    "kill list status 128": 'kill -l 128; echo rc=$?',
    "kill list status 129": 'kill -l 129; echo rc=$?',
    "kill list negative number": 'kill -l -2; echo rc=$?',
    "kill list decimal plus": 'kill -l +2; echo rc=$?',
    "kill list status high": 'kill -l 255; echo rc=$?',
    "kill list empty argument": "kill -l ''; echo rc=$?",
    "kill lowercase signal": 'trap \'echo caught\' TERM; kill -s term "$$"; echo rc=$?',
    "kill prefixed signal": 'trap \'echo caught\' TERM; kill -s SIGTERM "$$"; echo rc=$?',
    "kill numeric signal": 'trap \'echo caught\' TERM; kill -s 15 "$$"; echo rc=$?',
    "kill signal zero selector": 'kill -s 0 "$$"; echo rc=$?',
    "kill end of options": 'kill -0 -- "$$"; echo rc=$?',
    "kill signal list": 'kill -l',
    "kill real-time numbers": (
        'kill -l 31; kill -l 32; kill -l 33; kill -l 34; kill -l 42; kill -l 64; kill -l 65'
    ),
    "kill numeric signal with leading zeros": 'kill -000 "$$"; echo rc=$?',
    "kill attached signal argument": 'kill -s0 "$$"; echo rc=$?',
    "kill last signal argument": 'kill -s TERM -s0 "$$"; echo rc=$?',
    "kill first argument error": 'kill -s BAD -x; echo rc=$?',
    "kill unsupported signal option": 'kill -n 0 "$$"; echo rc=$?',
    "kill invalid leading signal": 'kill -SIGTERM "$$"; echo rc=$?',
    "kill unsupported EXIT": 'kill -s EXIT "$$"; echo rc=$?',
    "kill invalid option number": 'kill -9999 "$$"; echo rc=$?',
    "kill signal separator": 'kill -s 0 -- "$$"; echo rc=$?',
    "kill invalid option after signal": 'kill -s 0 -0 "$$"; echo rc=$?',
    "kill invalid negative operand": 'kill -0 -bad; echo rc=$?',
    "kill leading and trailing spaces": 'kill -0 " $$ "; echo rc=$?',
    "kill invalid job before invalid pid": 'kill -0 %1 bad; echo rc=$?',
    "kill status with leading zeros": 'kill -l 00145; echo rc=$?',
    "kill status with spaces": 'kill -l " 2 "; echo rc=$?',
    "kill list repeated": 'kill -ll 2; echo rc=$?',
    "kill list separator": 'kill -l -- 15; echo rc=$?',
    "kill list negative after separator": 'kill -l -- -2; echo rc=$?',
    "kill list overflow": 'kill -l 2147483648; echo rc=$?',
    "kill list mixed flags": 'kill -s 0 -l "$$"; echo rc=$?',
    "kill list mixed flags no operands": 'kill -l -s TERM; echo rc=$?',
    "kill invalid real-time name": 'kill -s RTMIN+0; echo rc=$?',
    "kill real-time name": 'kill -s rtmin+1; echo rc=$?',

    # Wait status and job lifetime
    "wait unknown after pid": 'exit 7 & wait "$!" "$$"; echo rc=$?',
    "wait unknown after success": 'exit 0 & wait "$!" "$$"; echo rc=$?',
    "wait unknown before pid": 'exit 7 & wait "$$" "$!"; echo rc=$?',
    "wait zero after pid": 'exit 7 & wait "$!" 0; echo rc=$?',
    "wait missing and valid": 'exit 7 & wait "$$" "$!" "$$"; echo rc=$?',
    "wait bad job after pid": 'exit 7 & wait "$!" %99; echo rc=$?',
    "wait invalid after pid": 'exit 7 & wait "$!" bad; echo rc=$?',
    "wait known then unknown": 'exit 0 & wait "$!"; wait "$$"; echo rc=$?',
    "wait empty": 'wait; echo rc=$?',
    "wait no child": 'wait "$$"; echo rc=$?',
    "wait pid zero": 'wait 0; echo rc=$?',
    "wait malformed operand": 'wait nosuch; echo rc=$?',
    "wait invalid option": 'wait -n; echo rc=$?',
    "wait nonnumeric pid suffix": 'wait 12x; echo rc=$?',
    "wait missing job": 'wait %1; echo rc=$?',
    "wait missing current": 'wait %%; echo rc=$?',
    "wait no monitor": '(exit 23) & wait "$!"; echo rc=$?',
    "wait job id": '(exit 17) & wait %1; echo rc=$?',
    "wait current": '(exit 18) & wait %%; echo rc=$?',
    "wait repeated": '(exit 31) & p=$!; wait "$p"; echo first=$?; wait "$p"; echo second=$?',
    "wait duplicate operand": '(exit 33) & p=$!; wait "$p" "$p"; echo rc=$?',
    "wait all then pid": '(exit 25) & p=$!; wait; echo all=$?; wait "$p"; echo pid=$?',
    "wait two in order": '(exit 11) & a=$!; (exit 22) & b=$!; wait "$a" "$b"; echo rc=$?',
    "wait two reversed": '(exit 11) & a=$!; (exit 22) & b=$!; wait "$b" "$a"; echo rc=$?',
    "wait subshell": '(exit 7) & p=$!; (wait "$p"; echo child=$?); wait "$p"; echo parent=$?',
    "wait pipeline": 'false | true & wait "$!"; echo left=$?; true | false & wait "$!"; echo right=$?',
    "wait child ignored": 'trap \'\' CHLD; (exit 39) & wait "$!"; echo rc=$?',
    "wait then jobs": '(exit 4) & wait "$!"; jobs; echo rc=$?',
    "wait then jobs pid": (
        '(exit 4) & wait "$!"; '
        'jobs -p >pid; echo rc=$?; read p <pid; test "$p" = "$!"; echo same=$?; : >pid'
    ),
    "wait end of options": '(exit 17) & wait -- "$!"; echo rc=$?',
    "wait list invalid middle": '(exit 17) & p=$!; wait 0 bad "$p"; echo first=$?; wait "$p"; echo next=$?',
    "wait disabled monitor": 'set +m; (exit 11) & wait "$!"; echo rc=$?',
    "wait missing previous": 'wait %-; echo rc=$?',
    "wait operand after separator": 'wait -- -n; echo rc=$?',
    "wait pid after jobs": '(exit 7) & p=$!; wait "$p"; jobs; wait "$p"; echo rc=$?',
    "wait twice after later job": '(exit 25) & p=$!; wait "$p"; (exit 26) & wait "$!"; wait "$p"; echo rc=$?',
    "wait duplicate sequential": '(exit 21) & p=$!; wait "$p"; wait "$p"; jobs; jobs; echo rc=$?',
    "wait all then jobs": '(exit 11) & wait; jobs; jobs; echo rc=$?',
    "wait after jobs pid": (
        '(exit 27) & wait "$!"; jobs -p >out; read p <out; test "$p" = "$!"; '
        'echo match=$?; : >out; jobs; wait "$!"; echo rc=$?'
    ),
    "wait after jobs long": (
        '(exit 5) & wait "$!"; jobs -l >out; read a b pid state cmd <out; '
        'test "$pid" = "$!"; echo "same=$? $a $b $state $cmd"; : >out; jobs; wait "$!"; echo rc=$?'
    ),
    "wait after jobs invalid option": '(exit 4) & wait "$!"; jobs -n; jobs; wait "$!"; echo rc=$?',

    # Job selection and diagnostics
    "jobs empty": 'jobs; echo rc=$?; jobs -l; echo rc=$?; jobs -p; echo rc=$?',
    "jobs no operand flags": 'jobs -r; echo rc=$?; jobs -s; echo rc=$?',
    "jobs missing": 'jobs %1; echo rc=$?',
    "jobs invalid option": 'jobs -x; echo rc=$?',
    "jobs builtin fg": 'fg; echo rc=$?',
    "jobs builtin bg": 'bg; echo rc=$?',
    "jobs monitor without terminal": 'set -m; echo "$?:$-"; set +m; echo "$?:$-"',
    "jobs listing twice": 'true & wait "$!"; jobs; jobs; echo rc=$?',
    "jobs missing numeric": 'jobs 42; echo rc=$?',
    "jobs bad operand": 'jobs unknown; echo rc=$?',
    "jobs fg missing": 'fg %8; echo rc=$?',
    "jobs bg missing": 'bg %8; echo rc=$?',
    "jobs fg invalid flag": 'fg -x; echo rc=$?',
    "jobs bg invalid flag": 'bg -x; echo rc=$?',
    "jobs list change": 'jobs -n; echo rc=$?',
    "jobs flags combined": 'jobs -lp; echo rc=$?',
    "jobs monitor explicit": 'set -o monitor; echo "$-"; set +o monitor',
    "jobs stop after first invalid name": 'jobs %1 %2; echo "$?"',
    "jobs wait stop after first invalid name": 'wait %2 %3; echo "$?"',
    "jobs wait reject force": 'wait -f; echo "$?"',
    "jobs wait reject variable": 'wait -p var; echo "$?"',
    "jobs wait nonchild followed by job": '(exit 8) & wait 0 "$!"; echo "$?"',
    "jobs wait by id twice": '(exit 3) & wait "$!"; wait %1; echo "$?"; jobs',
    "jobs wait after builtin": '(exit 3) & p=$!; wait "$p"; echo hi; wait "$p"; echo "$?"; jobs',
    "jobs wait after external": '(exit 3) & p=$!; wait "$p"; cat /dev/null; wait "$p"; echo "$?"; jobs',
    "jobs wait after pipeline": '(exit 3) & p=$!; wait "$p"; true | true; wait "$p"; echo "$?"; jobs',
    "jobs wait after substitution": '(exit 3) & p=$!; wait "$p"; v=$(echo x); wait "$p"; echo "$?"; jobs',
    "jobs wait after subshell": '(exit 3) & p=$!; wait "$p"; (true); wait "$p"; echo "$?"; jobs',
    "jobs wait after group": '(exit 3) & p=$!; wait "$p"; { true; }; wait "$p"; echo "$?"; jobs',
    "jobs wait after pid list": '(exit 3) & p=$!; wait "$p"; jobs -p >/dev/null; wait "$p"; echo "$?"; jobs',
    "jobs wait after sequential": '(exit 3) & p=$!; wait "$p"; (exit 5) & wait "$!"; wait "$p"; echo "$?"; jobs',
    "jobs foreground no control": '(exit 3) & wait "$!"; fg %1; echo "$?"; jobs',
    "jobs background negate false": '! false & echo launched=$?; wait "$!"; echo waited=$?',
    "jobs background negate true": '! true & echo launched=$?; wait "$!"; echo waited=$?',
    "jobs background negate pipeline": '! : | false & echo launched=$?; wait "$!"; echo waited=$?',
    "jobs background negated list": '! false && echo yes & wait "$!"',
    "jobs background no control": '(exit 3) & wait "$!"; bg %1; echo "$?"; jobs',
    "jobs default no control": '(exit 3) & wait "$!"; fg; echo "$?"; jobs',
    "jobs bare id": '(exit 3) & wait "$!"; jobs 1; echo "$?"; jobs',
    "jobs completed reverse order": '(exit 4) & a=$!; (exit 5) & b=$!; wait; jobs; jobs',
    "jobs repeated individual waits": '(exit 4) & a=$!; (exit 5) & b=$!; wait; wait "$a"; echo "$?"; wait "$b"; echo "$?"; jobs',
    "jobs explicit separator": 'fg -- %42; echo rc=$?; bg -- %42; echo rc=$?',
    "jobs wait unknown pid then child": '(exit 8) & wait "$$" "$!"; echo "$?"',
    "jobs wait positive signed pid": 'wait +42; echo "$?"',
    "jobs wait negative number": 'wait -- -5; echo "$?"',
    "jobs wait overflow": 'wait 99999999999; echo "$?"',
    "jobs wait plus operand": 'wait +; echo "$?"',
    "jobs wait failed name first": '(exit 4) & wait wrong %2; echo "$?"; wait',
    "jobs wait percent then next": '(exit 4) & wait % %42; echo "$?"',
    "jobs wait closed output": '(exit 5) & wait; jobs >&-; echo "$?"; jobs',
    "jobs job spec repeated": '(exit 3) & wait; jobs %1 %1; echo "$?"',
    "jobs reversed flags": '(exit 7) & wait; jobs -pl >out; read a b pid state cmd <out; [ "$pid" = "$!" ]; echo "$?" "$a" "$b" "$state" "$cmd"; : >out; jobs',
    "jobs last flag": '(exit 7) & wait; jobs -lp >out; read p <out; [ "$p" = "$!" ]; echo "$?"; : >out; jobs',
    "jobs kill completed": '(exit 9) & wait; kill -0 %1; echo "$?"; jobs',
    "jobs kill unknown": 'kill -0 %42; echo "$?"',
    "jobs wait parent": '(exit 27) & p=$!; (wait; echo child=$?); wait "$p"; echo rc=$?',
}

CASES.update({
    "jobs hole": "(exit 11) & (exit 22) & wait %1; (exit 33) & wait; jobs",
    "jobs two holes": "(exit 11) & (exit 22) & (exit 33) & wait %2 %1; (exit 44) & wait; jobs",
    "jobs child list": '(exit 7) & p=$!; (jobs -p | wc -l); wait "$p"; echo $?',
    "jobs child redirect": 'true & (jobs -p >count; wc -l <count; : >count); wait',
    "jobs child lookup": '(exit 7) & p=$!; (jobs %1; echo $?); wait "$p"; echo $?',
    "jobs child create": '(exit 7) & p=$!; ((exit 8) & wait; jobs); wait "$p"; echo $?',
    "jobs child substitution": '(exit 7) & p=$!; v=$(jobs -p | wc -l); echo "$v"; wait "$p"; echo $?',
    "jobs child pipeline": '(exit 7) & p=$!; jobs -p | wc -l; wait "$p"; echo $?',
    "jobs child wait": '(exit 7) & p=$!; (wait %1; echo $?); wait "$p"; echo $?',
})

CASES.update({
    "jobs reused middle": "(exit 11) & (exit 22) & (exit 33) & wait %2; (exit 44) & (exit 55) & wait; jobs",
    "jobs pipeline status": 'true | false & p=$!; wait "$p"; echo result=$?; jobs',
    "jobs pipeline status last": 'false | true & p=$!; wait "$p"; echo result=$?; jobs',
    "jobs pipeline first pid": (
        'true | false & p=$!; wait "$p"; jobs -p >out; read first <out; '
        '[ "$p" = "$first" ]; echo $?; : >out'
    ),
    "jobs pipeline long": (
        'true | false | true & p=$!; wait "$p"; jobs -l >out; '
        """awk '{ print length($0), substr($0, 1, 6), substr($0, 34) }' out; : >out"""
    ),
    "jobs pipeline output": 'true | false | true & wait; jobs; jobs',
    "jobs pipeline repeated": '(exit 3) | (exit 6) & wait; jobs -p >/dev/null; jobs; jobs',
})

for sig in ("SIGTERM", "SIGHUP", "SIGINT", "SIGPIPE", "SIGRTMIN", "SIGRTMAX"):
    child = f'''python3 -c "import signal, os; os.kill(os.getpid(), signal.{sig})"'''
    for label, expression in (
        ("direct", child), ("first", f"{child} | true"), ("last", f"true | {child}"),
        ("substitution", f"x=$({child})"), ("background", f'{child} & wait "$!"'),
    ):
        CASES[f"signal child {label} {sig}"] = expression + "; echo status=$?"
        if sig in ("SIGPIPE", "SIGINT"):
            default = expression.replace("os.kill(", f"signal.signal(signal.{sig}, signal.SIG_DFL); os.kill(")
            CASES[f"signal child default {label} {sig}"] = default + "; echo status=$?"
    if sig in ("SIGRTMIN", "SIGRTMAX"):
        number = sig[3:]
        CASES[f"signal child ignored {sig}"] = f'trap "" {number}; {child}; echo $?'
        CASES[f"signal child trapped {sig}"] = f'trap "echo caught" {number}; {child}; echo $?'
        CASES[f"signal child exec {sig}"] = f'trap "" {number}; exec {child}'

CASES.update({
    "jobs child keeps pid": 'true & p=$!; (test "$!" = "$p"; echo match=$?); wait',
    "jobs child nested wait": '(exit 6) & p=$!; (wait "$p"; echo $?); wait "$p"; echo $?',
    "jobs last slot after removal": '(exit 8) & (exit 9) & (exit 7) & wait %2; (exit 5) & wait; jobs %2; jobs',
})

# A job that starts without job control has no command text. An empty substring still matches it.
for label, command in {
    "word": "wait %exit",
    "substring": "wait '%?11'",
    "empty substring": "wait '%?'",
    "kill": "kill -0 %exit",
    "listed": "jobs %exit",
    "foreground": "fg %exit",
    "background": "bg %exit",
}.items():
    CASES[f"job name without control {label}"] = f"exit 11 & {command}; echo $?"
CASES["job name without control ambiguous"] = "exit 11 & exit 12 & wait '%?'; echo $?"

_child_term = '''python3 -c "import signal, os; os.kill(os.getpid(), signal.SIGTERM)"'''
for label, script in {
    "wait all": f"{_child_term} & wait; echo $?",
    "wait after all": f'{_child_term} & p=$!; wait; echo $?; wait "$p"; echo $?',
    "wait twice": f'{_child_term} & p=$!; wait "$p"; wait "$p"; echo $?',
    "wait job": f"{_child_term} & wait %1; echo $?; jobs",
    "wait first stage": f'{_child_term} | true & wait "$!"; echo $?',
    "wait last stage": f'true | {_child_term} & wait "$!"; echo $?',
    "both stages": f"{_child_term} | {_child_term}; echo $?",
}.items():
    CASES[f"signal child {label}"] = script

for label, command in {
    "all then pipeline": "wait; true | true",
    # Job 3 can still run after this wait. Each foreground command lets the shell collect it.
    "wait twice then foreground": "p=$!; wait %1 %2; while kill -0 $p 2>/dev/null; do cat /dev/null; done; "
                                  "cat /dev/null; cat /dev/null",
    "middle slot": "wait %2 %3; (exit 4) & wait",
    "lowest occupied": "wait %3; (exit 4) & wait",
    "empty lower slot": "wait; jobs %1; (exit 4) & wait",
    "empty middle slot": "wait; jobs %2; cat /dev/null",
    "all then substitution": "wait; v=$(echo x)",
    "all then subshell": "wait; (true)",
}.items():
    CASES[f"jobs retained {label}"] = f"(exit 11) & (exit 22) & (exit 33) & {command}; jobs"

# A child keeps the implicit exit status of its parent's trap.
for label, action in {
    'group': '(false; exit); echo group:$?',
    'nested group': '((exit 2); exit); echo group:$?',
    'group in group': '((false; exit); echo group:$?)',
    'group return': 'f(){ false; return; }; (f); echo group:$?',
    'group explicit': '(false; exit 17); echo group:$?',
    'command substitution': 'x=$(false; exit); echo substitution:$?',
    'substitution group': 'x=$( (exit 3); exit); echo substitution:$?',
    'nested substitution': 'x=$(y=$(false; exit); echo $?:$y); echo substitution:$?:$x',
    'pipeline': 'echo | { false; exit; }; echo pipeline:$?',
    'background': '{ false; exit; } & wait $!; echo status:$?',
    'group trap': '(trap "echo in-child:\\$?" EXIT; false; exit); echo group:$?',
    'group replacement': '(trap "exit" EXIT; exit 9); echo group:$?',
    'function': 'f(){ false; exit; }; f',
    'function group': 'f(){ (false; exit); echo fn:$?; }; f',
    'explicit': 'false; exit 7',
    'direct': 'false; exit',
    'return': '(false; return); echo group:$?',
    'direct return': 'false; return',
}.items():
    for event, run in (("INT", "(exit 1)\nkill -INT $$"), ("EXIT", "exit 13")):
        CASES[f"trap implicit exit {event} {label}"] = f"trap '{action}' {event}\n{run}"
