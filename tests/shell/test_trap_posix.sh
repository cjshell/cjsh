#!/usr/bin/env sh

# test_trap_posix.sh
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

if [ -n "$CJSH" ]; then 
    CJSH_PATH="$CJSH"
else 
    CJSH_PATH="$(cd "$(dirname "$0")/../../build" && pwd)/cjsh"
fi

echo "Test: POSIX trap command compliance..."

TESTS_PASSED=0
TESTS_FAILED=0

pass_test() {
    echo "PASS: $1"
    TESTS_PASSED=$((TESTS_PASSED + 1))
}

fail_test() {
    echo "FAIL: $1"
    TESTS_FAILED=$((TESTS_FAILED + 1))
}

OUT=$("$CJSH_PATH" -c "trap 'echo EXIT_TRAP' EXIT; echo test")
if ! echo "$OUT" | grep -q "EXIT_TRAP"; then
    echo "FAIL: EXIT signal by name"
    exit 1
fi

OUT=$("$CJSH_PATH" -c "trap 'echo ZERO_TRAP' 0; echo test")
if ! echo "$OUT" | grep -q "ZERO_TRAP"; then
    echo "FAIL: EXIT signal by number 0"
    exit 1
fi

"$CJSH_PATH" -c "trap 'echo ERROR' ERR" >/dev/null 2>&1
if [ $? -ne 0 ]; then
    echo "FAIL: ERR signal not accepted"
    exit 1
fi

"$CJSH_PATH" -c "trap 'echo DEBUG' DEBUG" >/dev/null 2>&1
if [ $? -ne 0 ]; then
    echo "FAIL: DEBUG signal not accepted"
    exit 1
fi

"$CJSH_PATH" -c "trap 'echo RETURN' RETURN" >/dev/null 2>&1
if [ $? -ne 0 ]; then
    echo "FAIL: RETURN signal not accepted"
    exit 1
fi

OUT=$("$CJSH_PATH" -c "trap 'echo exit' EXIT; trap 'echo err' ERR; trap")
if ! echo "$OUT" | grep -q "EXIT"; then
    echo "FAIL: trap listing doesn't show EXIT"
    exit 1
fi
if ! echo "$OUT" | grep -q "ERR"; then
    echo "FAIL: trap listing doesn't show ERR"
    exit 1
fi

"$CJSH_PATH" -c "trap 'echo test' EXIT; trap '' EXIT; trap" >/dev/null 2>&1
if [ $? -ne 0 ]; then
    echo "FAIL: removing trap with empty string"
    exit 1
fi

"$CJSH_PATH" -c "trap 'echo test' EXIT; trap - EXIT; trap" >/dev/null 2>&1
if [ $? -ne 0 ]; then
    echo "FAIL: removing trap with dash"
    exit 1
fi

"$CJSH_PATH" -c "trap 'echo usr1' USR1" >/dev/null 2>&1
if [ $? -ne 0 ]; then
    echo "FAIL: traditional USR1 signal"
    exit 1
fi

"$CJSH_PATH" -c "trap 'echo int' 2" >/dev/null 2>&1
if [ $? -ne 0 ]; then
    fail_test "signal number 2 (INT)"
    exit 1
else
    pass_test "signal number 2 (INT)"
fi

# A subshell lists the parent's EXIT trap but runs only one that it sets itself.
for dialect in "" --posix; do
    OUT=$("$CJSH_PATH" $dialect -c 'trap "echo EXIT" EXIT; (true); echo mid; (trap); (trap "echo inner" EXIT; :)' 2>&1)
    if [ "$OUT" = "mid
trap -- 'echo EXIT' EXIT
inner
EXIT" ]; then
        pass_test "subshells do not run the parent's EXIT trap $dialect"
    else
        fail_test "subshell EXIT trap $dialect (got '$OUT')"
    fi
done

if OUT=$("$CJSH_PATH" --no-config --posix -c "trap ':' USR1; trap -p") &&
    printf '%s\n' "$OUT" | grep -Fxq 'trap -- - EXIT' &&
    printf '%s\n' "$OUT" | grep -Fxq 'trap -- - TERM' &&
    printf '%s\n' "$OUT" | grep -Fxq "trap -- ':' USR1"; then
    pass_test "POSIX trap -p lists both default and configured actions"
else
    fail_test "POSIX trap -p returned '$OUT'"
fi

if OUT=$("$CJSH_PATH" --no-config -c "trap ':' DEBUG RETURN; trap --") &&
    printf '%s\n' "$OUT" | grep -Fxq "trap -- ':' DEBUG" &&
    printf '%s\n' "$OUT" | grep -Fxq "trap -- ':' RETURN"; then
    pass_test "trap -- prints reusable DEBUG and RETURN actions"
else
    fail_test "trap -- returned '$OUT'"
fi

if OUT=$("$CJSH_PATH" --no-config -c 'trap --help') &&
    printf '%s\n' "$OUT" | grep -Fq 'Usage: trap'; then
    pass_test "trap --help lists its usage"
else
    fail_test "trap --help returned '$OUT'"
fi

for dialect in "" "--posix" "--dialect bash"; do
    label=${dialect:-native}
    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c 'trap "echo trapped \$?" USR1; sh -c "kill -s USR1 $$; sleep 0.3; echo child; exit 3"; echo "after $?"' 2>&1)
    if [ "$OUT" = "child
trapped 3
after 3" ]; then
        pass_test "a trap action waits for the foreground command ($label)"
    else
        fail_test "a trap action waits for the foreground command ($label, got '$OUT')"
    fi

    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c 'trap "echo trapped \$?" USR1; sh -c "kill -s USR1 $$; exit 2" | cat; x=$(kill -s USR1 $$; exit 4); echo "after $?"' 2>&1)
    if [ "$OUT" = "trapped 0
trapped 4
after 4" ]; then
        pass_test "a trap action sees the status of the complete command ($label)"
    else
        fail_test "a trap action sees the status of the complete command ($label, got '$OUT')"
    fi

    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c 'trap "test \$? -gt 128 && echo above" USR1; (sleep 0.3; kill -s USR1 $$) & wait; test $? -gt 128 && echo after' 2>&1)
    if [ "$OUT" = "above
after" ]; then
        pass_test "wait returns before the trap action ($label)"
    else
        fail_test "wait returns before the trap action ($label, got '$OUT')"
    fi

    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c 'trap "(exit 1); return" USR1; f() { (kill -s USR1 $$; exit 2); echo not-reached; }; f; echo "status $?"' 2>&1)
    if [ "$OUT" = "status 2" ]; then
        pass_test "return in a trap action uses the status from before the action ($label)"
    else
        fail_test "return in a trap action uses the status from before the action ($label, got '$OUT')"
    fi

    # The trap of another signal runs inside a trap action.
    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c '
        trap "(exit 7); kill -USR2 \$\$; echo \"outer \$?\"" USR1
        trap "echo \"inner \$?\"; false" USR2
        kill -USR1 $$; echo "after $?"
        trap "sh -c \"kill -USR2 \$\$\"; echo external" USR1
        kill -USR1 $$
        trap "kill -USR2 \$\$; echo not-reached" USR1; trap "exit 4" USR2; trap "echo \"exit \$?\"" EXIT
        kill -USR1 $$; echo not-reached' 2>&1)
    if [ "$OUT" = "inner 0
outer 0
after 0
inner 0
external
exit 4" ]; then
        pass_test "the trap of another signal runs inside a trap action ($label)"
    else
        fail_test "the trap of another signal runs inside a trap action ($label, got '$OUT')"
    fi

    # A signal that arrives in its own action starts that action again.
    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c '
        n=0
        trap "n=\$((n+1)); if [ \$n -lt 4 ]; then kill -USR1 \$\$; fi; echo \"leave \$n\"" USR1
        kill -USR1 $$; echo "after $n"
        trap "kill -WINCH \$\$; echo winch" WINCH; kill -WINCH $$; echo end' 2>&1)
    if [ "$OUT" = "leave 4
leave 4
leave 4
leave 4
after 4
winch
end" ]; then
        pass_test "a signal starts its own action again, but not WINCH ($label)"
    else
        fail_test "a signal starts its own action again, but not WINCH ($label, got '$OUT')"
    fi

    # cjsh stops the script with an error.
    status=0
    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c '
        trap "echo exit-trap" EXIT
        trap "kill -USR1 \$\$; echo not-reached" USR1; kill -USR1 $$; echo not-reached' 2>&1) ||
        status=$?
    if [ "$status" -eq 1 ] && [ "$OUT" = "cjsh: runtime error: trap: maximum nesting depth exceeded
exit-trap" ]; then
        pass_test "trap actions that nest without end stop the script ($label)"
    else
        fail_test "trap actions that nest without end stop the script ($label, got $status '$OUT')"
    fi

    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c '
        for name in HUP INT QUIT ALRM TERM; do trap "echo $name" $name; done
        (kill -TERM $$; kill -ALRM $$; kill -QUIT $$; kill -INT $$; kill -HUP $$); echo done' 2>&1)
    if [ "$OUT" = "HUP
INT
QUIT
ALRM
TERM
done" ]; then
        pass_test "pending trap actions run in signal number order ($label)"
    else
        fail_test "pending trap actions run in signal number order ($label, got '$OUT')"
    fi

    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c '
        trap "echo \"chld \$?\"" CHLD; (exit 5); echo "s=$?"
        n=0; trap "n=\$((n+1))" CHLD; (exit 0); (exit 0); x=$( (exit 0) ); trap - CHLD; (exit 0)
        echo "n=$n"
        trap "echo chld; (exit 9)" CHLD; (exit 4); echo "s=$?"
        trap "echo chld; kill -USR1 \$\$" CHLD; trap "echo usr1" USR1; (exit 0); echo done
        trap "echo chld; exit 6" CHLD; (exit 0); echo not-reached' 2>&1) && status=0 || status=$?
    if [ "$status" -eq 6 ] && [ "$OUT" = "chld 5
s=5
n=3
chld
s=4
chld
usr1
done
chld" ]; then
        pass_test "the CHLD action runs after a child process ends ($label)"
    else
        fail_test "the CHLD action runs after a child process ends ($label, got $status '$OUT')"
    fi

    # The shell keeps its SIGCHLD handler, so it can still wait for child processes.
    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c '
        trap "" CHLD; (exit 3); echo "s=$?"; (exit 4) & wait $!; echo "w=$?"
        x=$(/bin/echo text); echo "$x"; /bin/echo a | /bin/cat
        trap - CHLD; (exit 2); echo "s=$?"; (exit 7) & wait $!; echo "w=$?"' 2>&1)
    if [ "$OUT" = "s=3
w=4
text
a
s=2
w=7" ]; then
        pass_test "an ignored CHLD does not stop the wait for child processes ($label)"
    else
        fail_test "an ignored CHLD does not stop the wait for child processes ($label, got '$OUT')"
    fi

    # POSIX mode stops wait when it must wait longer. As in Bash, the other
    # dialects run the action and continue.
    # shellcheck disable=SC2086
    OUT=$("$CJSH_PATH" --no-config $dialect -c '
        stopped=$((128 + $(kill -l CHLD)))
        trap "echo chld" CHLD
        (exit 3) & wait $!; echo "w=$?"
        sleep 0.2 >/dev/null 2>&1 & sleep 0.7 >/dev/null 2>&1 & wait
        [ "$?" -eq "$stopped" ] && echo stopped || echo complete' 2>&1)
    if [ "$dialect" = "--posix" ]; then
        expected="chld
w=3
chld
stopped"
    else
        expected="chld
w=3
chld
chld
complete"
    fi
    if [ "$OUT" = "$expected" ]; then
        pass_test "wait and the CHLD action ($label)"
    else
        fail_test "wait and the CHLD action ($label, got '$OUT')"
    fi
done

# cjsh stops runaway signal trap recursion in zsh mode too and still runs its EXIT trap.
status=0
OUT=$("$CJSH_PATH" --no-config --dialect zsh -c '
    trap "echo exit-trap" EXIT
    trap "kill -USR1 \$\$; echo not-reached" USR1; kill -USR1 $$; echo not-reached' 2>&1) ||
    status=$?
if [ "$status" -eq 1 ] && [ "$OUT" = "cjsh: runtime error: trap: maximum nesting depth exceeded
exit-trap" ]; then
    pass_test "cjsh trap nesting guard stops runaway USR1 recursion (--dialect zsh)"
else
    fail_test "cjsh trap nesting guard failed (--dialect zsh, got $status '$OUT')"
fi

# An EXIT trap sees the function in which the shell exits, as in Bash. Each row gives the result of
# native and Bash modes, then the result of the other dialects.
while IFS='~' read -r name script expected others; do
    for dialect in cjsh bash posix dash zsh; do
        # A build can omit the Dash module.
        "$CJSH_PATH" --no-config --dialect "$dialect" -c : 2>/dev/null || continue
        case $dialect in cjsh | bash) want=$expected ;; *) want=$others ;; esac
        OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" -c "
            trap 'echo \"\$? \$1 \$#\"' EXIT; set -- main
            $script" 2>/dev/null)
        if [ "$OUT" = "$want" ]; then
            pass_test "EXIT trap parameters: $name ($dialect)"
        else
            fail_test "EXIT trap parameters: $name ($dialect) produced '$OUT'"
        fi
    done
done <<'EOF'
exit in a function~f() { exit 3; }; f arg x~3 arg 2~3 main 1
exit in a nested function~g() { exit 4; }; f() { g x y z; }; f arg~4 x 3~4 main 1
exit in eval~f() { eval "exit 5"; }; f arg x~5 arg 2~5 main 1
exit after shift~f() { shift; exit 6; }; f arg x~6 x 1~6 main 1
exit in a loop~f() { for i in 1 2; do while :; do exit 7; done; done; }; f arg x~7 arg 2~7 main 1
set -e in a function~set -e; f() { false; echo no; }; f arg x~1 arg 2~1 main 1
set -e in a nested function~set -e; g() { false; }; f() { g q; echo no; }; f arg x~1 q 1~1 main 1
set -e after a function~set -e; f() { return 8; }; f arg x~8 main 1~8 main 1
exit in a signal action~f() { kill -USR1 $$; :; }; trap "exit 9" USR1; f arg x~9 arg 2~9 main 1
exit outside a function~f() { :; }; f arg x; exit 2~2 main 1~2 main 1
the end of the script~f() { :; }; f arg x~0 main 1~0 main 1
EOF
for dialect in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" -c "
        trap 'echo \"\$1 \$#\"' EXIT; set -- main
        set -u; f() { echo \$nope; }; f arg x" 2>/dev/null)
    INNER=$("$CJSH_PATH" --no-config --dialect "$dialect" -c '
        v=global; f() { local v=inner; exit; }; trap "echo \"\$v \${FUNCNAME[0]-none}\"" EXIT; f
        ' 2>/dev/null)
    SUBSHELL=$("$CJSH_PATH" --no-config --dialect "$dialect" -c '
        f() { exit 3; }; set -- main; (trap "echo \$1 \$#" EXIT; f arg x); echo "$? $1"; f' 2>/dev/null)
    if [ "$OUT" = "main 1" ] && [ "$INNER" = "inner f" ] && [ "$SUBSHELL" = "arg 2
3 main" ]; then
        pass_test "EXIT trap context after set -u, with local variables, and in a subshell ($dialect)"
    else
        fail_test "EXIT trap context ($dialect) produced '$OUT' '$INNER' '$SUBSHELL'"
    fi
done

TRAP_TMP=$(mktemp -d) || exit 1
trap 'rm -rf "$TRAP_TMP"' EXIT
printf '%s\n' 'f() { local v=in; exit 3; }' '[ "$1" != call ] || f arg x' '[ "$1" != end ] || exit 4' \
    > "$TRAP_TMP/source"
check_exit_context() {
    printf '%s\n' 'v=global' "trap 'echo \"\$? \$1 \$# \$v \${FUNCNAME[*]-none}\" >&2' EXIT" \
        "$2" > "$TRAP_TMP/script"
    for dialect in cjsh bash; do
        OUT=$(cd "$TRAP_TMP" && "$CJSH_PATH" --no-config --dialect "$dialect" script main 2>&1)
        if [ "$OUT" = "$3" ]; then
            pass_test "EXIT trap context: $1 ($dialect)"
        else
            fail_test "EXIT trap context: $1 ($dialect) produced '$OUT'"
        fi
    done
}
check_exit_context "a function of a script file" 'g() { local v=g; exit 3; }; f() { g x y; }; f arg' \
    '3 x 2 g g f main'
check_exit_context "the main part of a script file" 'f() { local v=in; }; f arg; exit 2' '2 main 1 global none'
check_exit_context "a function of a sourced file" '. ./source call' '3 arg 2 in f source main'
check_exit_context "a sourced file with its own parameters" '. ./source end b c' '4 end 3 global none'
check_exit_context "a signal that ends the shell" 'f() { local v=in; kill -TERM $$; :; }; f arg' \
    '143 arg 1 in f main'
check_exit_context "a function in an in-process substitution" \
    'f() { local v=in; exit 3; }; x=${ f a b; }' '3 a 2 in f main'
check_exit_context "nested functions in an in-process substitution" \
    'g() { local v=g; exit 4; }; f() { local v=in; x=${ local q=1; g z; }; }; f a b' '4 z 1 g g f main'
check_exit_context "an in-process substitution with a local variable" \
    'f() { local v=in; x=${ local v=sub; exit 3; }; }; f a b' '3 a 2 sub f main'
check_exit_context "an exit hook that exits after the main part" \
    'cjshexit() { local v=hook; exit 7; }; exit 2' '2 main 1 global none'
check_exit_context "an exit hook that exits after a function" \
    'cjshexit() { local v=hook; exit 7; }; f() { local v=in; exit 2; }; f a b' '2 a 2 in f main'

# A function that inherits the DEBUG trap runs it once more before its body, as in Bash.
check_debug() {
    printf '%s\n' "$2" > "$TRAP_TMP/script"
    for dialect in cjsh bash; do
        OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" "$TRAP_TMP/script" 2>&1)
        if [ "$OUT" = "$3" ]; then
            pass_test "DEBUG trap: $1 ($dialect)"
        else
            fail_test "DEBUG trap: $1 ($dialect) produced '$OUT'"
        fi
    done
}
check_debug "nested functions with set -T" 'set -T
trap '\''echo "$BASH_COMMAND|${FUNCNAME[0]#main}|$LINENO|$1"'\'' DEBUG
g() { : g; }
f()
{
  g x
}

f y' 'f y||9|
f y|f|5|y
g x|f|6|y
g x|g|3|x
: g|g|3|x'
check_debug "no inheritance without set -T" 'trap '\''echo "$BASH_COMMAND"'\'' DEBUG
f() { :; }
f' 'f'
check_debug "no run for a later function after a function sets the trap" 'f() { trap '\''[ "$BASH_COMMAND" != g ] || echo "D g"'\'' DEBUG; }
g() { echo body; }
f
g' 'D g
body'
check_debug "a nonzero status at the function entry skips the body" 'shopt -s extdebug
trap '\''[ "$BASH_COMMAND" != "f a" ] || [ "${FUNCNAME[0]}" != f ]'\'' DEBUG
f() { echo body; }
f a; echo "status $?"
f b; echo "status $?"' 'status 1
body
status 0'
check_debug "the skipped call gets the status of the action" 'shopt -s extdebug
h() { [ "$BASH_COMMAND:${FUNCNAME[1]}" != "f a:f" ] || return 42; }
trap h DEBUG
f() { echo body; }
f a; echo "status $?"' 'status 42'
check_debug "return in the action does not end the caller" 'shopt -s extdebug
trap '\''[ "$BASH_COMMAND:${FUNCNAME[0]}" != "f a:f" ] || return 7'\'' DEBUG
f() { echo body; }
g() { f a; echo "in g $?"; }
g; echo "after g $?"
f a; echo "status $?"' 'in g 7
after g 0
status 7'
check_debug "return in the action runs the RETURN trap, and a skipped call does not" 'shopt -s extdebug
trap "echo RET" RETURN
trap '\''case "$n:$BASH_COMMAND:${FUNCNAME[0]}" in ":f a:f") n=1; return 3 ;; "1:f b:f") n=2; false ;; esac'\'' DEBUG
f() { echo body; }
f a; echo "status $?"
f b; echo "status $?"' 'RET
status 3
status 1'
check_debug "a function as the action" 'set -T
h() { echo "h $BASH_COMMAND"; }
trap h DEBUG
f() { :; }
f' 'h f
h f
h :'
OUT=$("$CJSH_PATH" --no-config --dialect zsh -c 'trap "echo D" DEBUG; f() { :; }; f' 2>&1)
if [ "$OUT" = "D
D
D" ]; then
    pass_test "DEBUG trap: Zsh mode has no run for the function entry"
else
    fail_test "DEBUG trap: Zsh mode produced '$OUT'"
fi

# A function starts without the ERR trap of its caller, but it runs a trap that it sets. The expected
# output comes from Bash 5.3.20.
while IFS='~' read -r script want; do
    for dialect in cjsh bash; do
        OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" -c "$script" 2>/dev/null | tr '\n' ',')
        if [ "$OUT" = "$want" ]; then
            pass_test "ERR trap in a function: $script ($dialect)"
        else
            fail_test "ERR trap in a function: $script ($dialect, got '$OUT', expected '$want')"
        fi
    done
done <<'EOF'
f() { trap "echo ERR" ERR; false; echo after; }; f~ERR,after,
f() { trap "echo ERR" ERR; false; echo after; }; f; g() { false; :; }; g; false~ERR,after,ERR,
set -E; f() { trap "echo ERR" ERR; false; echo after; }; f~ERR,after,
trap "echo OUT" ERR; f() { false; echo after; }; f~after,
f() { trap "echo ERR" ERR; }; f; false~ERR,
f() { trap "echo ERR" ERR; g; echo f; }; g() { false; echo g; }; f~g,f,
f() { g; false; echo f; }; g() { trap "echo ERR" ERR; false; echo g; }; f; h() { false; echo h; }; h; false~ERR,g,ERR,f,h,ERR,
f() { g; h; echo f; }; h() { false; echo h; }; g() { trap "echo ERR" ERR; }; f~h,f,
f() { trap "echo ERR" ERR; (false; echo sub); x=$(false; echo sub); echo $x; }; f~sub,sub,
f() { trap "echo ERR" ERR; eval false; echo after; }; f~ERR,ERR,after,
trap "echo OUT" ERR; f() { trap "echo IN" ERR; false; }; f; false~IN,IN,IN,
trap "echo OUT" ERR; f() { trap - ERR; false; echo after; }; f; false; trap -p ERR~after,OUT,trap -- 'echo OUT' ERR,
trap "echo OUT" ERR; f() { trap "" ERR; false; }; f; false; trap -p ERR~trap -- '' ERR,
trap "echo OUT" ERR; f() { trap | grep -c OUT; }; f || :~0,
trap "echo OUT" ERR; f() { set -E; false; echo after; }; f; false~after,OUT,
trap "echo OUT" ERR; set -E; f() { set +E; false; echo f; }; f; false~OUT,f,OUT,
trap "echo OUT" ERR; f() { trap "false; echo ret" RETURN; }; f; false~ret,OUT,
trap "echo OUT" ERR; f() { trap "echo IN" ERR; }; f & wait; false~OUT,
trap "false; echo x" EXIT; trap "echo OUT" ERR; f() { exit 3; }; f~x,
trap "false; echo x" EXIT; f() { trap "echo IN" ERR; exit 3; }; f~IN,x,
f() { trap "echo ERR" ERR; return 3; }; f; echo "n $?"~n 3,
f() { trap "echo ERR" ERR; return 3; }; f; f; echo "n $?"~ERR,n 3,
f() { trap "echo ERR" ERR; false; }; f; f; false~ERR,ERR,ERR,ERR,
f() { trap "echo ERR" ERR; g; }; g() { trap "echo G" ERR; false; }; f; false~G,G,G,
eval 'trap "echo ERR" ERR; false'; false~ERR,ERR,
set -e; f() { trap "echo ERR" ERR; false; echo after; }; f; echo no~ERR,
f() { if [ $1 = 0 ]; then false; echo base; else trap "echo ERR$1" ERR; f $(($1-1)); false; fi; }; f 2~base,ERR1,ERR1,ERR1,
EOF

# exit, return, shift, break and continue with too many operands end the shell for -c. A script file
# and standard input continue at the next line. The expected output comes from Bash 5.3.20. The rows
# with a DEBUG, ERR, or USR1 trap come from Bash 5.2.21, with the status 2 of Bash 5.3.20 in place
# of 1. A DEBUG trap that stays set ends the EXIT trap of Bash 5.2.21. cjsh runs the complete EXIT
# trap.
check_abandoned_input() {
    printf '%s\n' "trap 'echo \"\$? \$A \$1 \${FUNCNAME[0]-none}\"' EXIT; A=0; set -- main" "$1" \
        'echo "next $?"' > "$TRAP_TMP/abandoned"
    for dialect in cjsh bash; do
        for form in command file input; do
            want=$3
            case $form in
                command)
                    want=$2
                    OUT=$(cd "$TRAP_TMP" && "$CJSH_PATH" --no-config --dialect "$dialect" \
                        -c "$(cat abandoned)" 2>/dev/null) ;;
                file)
                    OUT=$(cd "$TRAP_TMP" && "$CJSH_PATH" --no-config --dialect "$dialect" \
                        ./abandoned 2>/dev/null) ;;
                input)
                    OUT=$(cd "$TRAP_TMP" && "$CJSH_PATH" --no-config --dialect "$dialect" \
                        < abandoned 2>/dev/null) ;;
            esac
            OUT=$(printf '%s' "$OUT" | tr '\n' ',')
            if [ "$OUT" = "$want" ]; then
                pass_test "too many operands: $1 ($dialect $form)"
            else
                fail_test "too many operands: $1 ($dialect $form, got '$OUT', expected '$want')"
            fi
        done
    done
}
printf '%s\n' 'exit 1 2; echo no' 'echo no' > "$TRAP_TMP/too-many"
printf '%s\n' 'return 1 2; echo no' 'echo no' > "$TRAP_TMP/return-many"
dropped='next 2,0 0 main none'
while IFS='~' read -r script command others; do
    check_abandoned_input "$script" "$command" "${others:-$dropped}"
done <<'EOF'
exit 1 2; echo no~1 0 main none
f() { return 1 2; echo no; }; f~1 0 main none
f() { shift 1 2; echo no; }; f a b~1 0 main none
for i in 1 2; do break 1 2; echo no; done~1 0 main none
for i in 1 2; do continue 1 2; echo no; done~1 0 main none
f() { return -- 1 2; }; f || echo no; echo no~1 0 main none
shift 1 2 || echo no; echo no~1 0 main none
for i in 1 2; do break 0 2; echo no; done~1 0 main none
for i in 1 2; do continue -1 2; echo no; done~1 0 main none
return 1 2; echo no~1 0 main none
shift -1 2; echo no~1 0 main none
f() { shift abc 2; echo "$? $#"; }; f a b~2 2,next 0,0 0 main none~2 2,next 0,0 0 main none
shift 99999999999 2; echo no~1 0 main none
f() { (shift 1 2); echo "sub $?"; }; f~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
(trap "echo no" USR1; eval "shift 1 2"); echo "sub $?"~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
: | { shift 1 2; }; echo "sub $?"~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
f() { shift 1 2; }; : | f; echo "sub $?"~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
{ shift 1 2; } & wait $!; echo "sub $?"~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
(exit 1 2) & wait $!; echo "sub $?"~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
: | shift 1 2; echo "sub $?"~sub 1,next 0,0 0 main none~sub 1,next 0,0 0 main none
shift 1 2 & wait $!; echo "sub $?"~sub 1,next 0,0 0 main none~sub 1,next 0,0 0 main none
v=$( (shift 1 2) ); echo "sub $?"~sub 1,next 0,0 0 main none~sub 1,next 0,0 0 main none
(v=$(shift 1 2); echo "sub $?")~sub 1,next 0,0 0 main none~sub 1,next 0,0 0 main none
(trap "shift 1 2; echo no" EXIT; exit 7); echo "sub $?"~sub 1,next 0,0 0 main none~sub 7,next 0,0 0 main none
(trap "exit 1 2; echo no" EXIT; exit 7); echo "sub $?"~sub 1,next 0,0 0 main none~sub 7,next 0,0 0 main none
trap '(shift 1 2); echo "in $?"' EXIT; (exit 7)~next 7,in 0~next 7,in 0
trap '(shift 1 2); echo "in $?"; : | shift 1 2; echo "in $?"' EXIT; exit 7~in 7,in 7~in 7,in 7
trap '(trap "shift 1 2" EXIT; exit 3); echo "in $?"' EXIT; exit 7~in 3~in 3
trap '(trap "exit 1 2" EXIT; exit 3); echo "in $?"' EXIT; exit 7~in 3~in 3
trap '(trap "(shift 1 2); echo in \$?" EXIT; exit 3); echo "in $?"' EXIT; exit 7~in 3,in 3~in 3,in 3
(trap '(trap "shift 1 2" EXIT; exit 3); echo "in $?"' EXIT; exit 7); echo "sub $?"~in 1,sub 7,next 0,0 0 main none~in 3,sub 7,next 0,0 0 main none
shift " 1 " 2; echo no~1 0 main none
shift $'1\n' 2; echo no~1 0 main none
f() { return $'1\r' 2; echo no; }; f; echo no~1 0 main none
for i in 1; do break $' 1 \v\f' 2; echo no; done; echo no~1 0 main none
f() { return $'3\r'; }; f; echo "sub $?"~sub 3,next 0,0 0 main none~sub 3,next 0,0 0 main none
f() { return "1 " 2; echo no; }; f; echo no~1 0 main none
for i in 1; do break "1 " 2; echo no; done; echo no~1 0 main none
for i in 1; do continue " 1 "; echo no; done; echo "sub $?"~sub 0,next 0,0 0 main none~sub 0,next 0,0 0 main none
f() { return "3 "; }; f; echo "sub $?"~sub 3,next 0,0 0 main none~sub 3,next 0,0 0 main none
shift "" 2; echo "$?"~2,next 0,0 0 main none~2,next 0,0 0 main none
return abc 2; echo "$?"~2,next 0,0 0 main none~2,next 0,0 0 main none
command shift 1 2; echo no~1 0 main none
while break 1 2; do echo no; done; echo no~1 0 main none
f() { for i in 1; do continue 1 2; done; echo no; }; f; echo no~1 0 main none
eval "shift 1 2; echo no"; echo no~1 0 main none
. ./return-many; echo no~1 0 main none
trap "echo no" ERR; shift 1 2~1 0 main none
trap "shift 1 2; echo no" USR1; kill -USR1 $$; echo no~1 0 main none
(shift 1 2; echo no); echo "sub $?"~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
v=$(f() { return 1 2; }; f; echo no); echo "<$v> $?"~<> 1,next 0,0 0 main none~<> 1,next 0,0 0 main none
(for i in 1; do break 1 2; done; echo no); echo "sub $?"~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
f() { local A=8; exit 1 2; echo no; }; f x; echo no~1 0 main none
f() { A=8; exit 1 2; echo no; }; A=5 f x; echo no~1 0 main none
eval "exit 1 2; echo no"; echo no~1 0 main none
. ./too-many; echo no~1 0 main none
command exit 1 2; echo no~1 0 main none
exit 1 2 || echo no; echo no~1 0 main none
! exit 1 2; echo no~1 0 main none
if exit 1 2; then echo no; else echo no; fi~1 0 main none
for i in 1 2; do exit 1 2; echo no; done; echo no~1 0 main none
set -e; exit 1 2; echo no~1 0 main none
trap "exit 1 2; echo no" USR1; kill -USR1 $$; echo no~1 0 main none
trap "echo no" ERR; exit 1 2~1 0 main none
f() { trap "echo no" RETURN; exit 1 2; }; f~1 0 main none
trap "echo no" RETURN; . ./too-many~1 0 main none
(exit 1 2; echo no); echo "sub $?"~sub 1,next 0,0 0 main none~sub 2,next 0,0 0 main none
v=$(exit 1 2; echo no); echo "<$v> $?"~<> 1,next 0,0 0 main none~<> 1,next 0,0 0 main none
trap "echo trap; exit 1 2; echo no" EXIT; (exit 5)~next 5,trap~next 5,trap
trap "trap - DEBUG; echo D; exit 1 2; echo no" DEBUG; echo no; echo no~D,1 0 main none~D,next 2,0 0 main none
set -e; trap "trap - DEBUG; exit 1 2" DEBUG; false; echo no~1 0 main none
trap "trap - DEBUG; exit 1 2" DEBUG; for i in 1 2; do echo no; done; echo no~1 0 main none
trap "trap - DEBUG; exit 1 2" DEBUG; for ((i = 0; i < 2; i++)); do echo no; done; echo no~1 0 main none
trap "trap - DEBUG; exit 1 2" DEBUG; case x in x) echo no ;; esac; echo no~1 0 main none
trap "trap - DEBUG; exit 1 2" DEBUG; v=1; echo no~1 0 main none
f() { trap "trap - DEBUG; exit 1 2" DEBUG; false; echo no; }; f; echo no~1 0 main none
trap "echo D; exit 1 2" DEBUG; echo no~D,1 0 main none~D,D,D,2 0 main none
v=$(trap "echo clean" EXIT; exit 1 2; echo no); echo "$v"~clean,next 0,0 0 main none~clean,next 0,0 0 main none
{ trap "echo clean" EXIT; exit 1 2; echo no; } | cat~clean,next 0,0 0 main none~clean,next 0,0 0 main none
{ trap "echo clean" EXIT; exit 1 2; echo no; } & wait~clean,next 0,0 0 main none~clean,next 0,0 0 main none
cat <(trap "echo clean" EXIT; exit 1 2; echo no)~clean,next 0,0 0 main none~clean,next 0,0 0 main none
trap "echo E; exit 1 2" ERR; false; echo no~E,1 0 main none~E,next 2,0 0 main none
trap "exit 1 2; echo no" ERR; false; echo no~1 0 main none
trap "echo T; exit 1 2; echo no" USR1; v=$(kill -USR1 $$); echo no; echo no~T,1 0 main none~T,next 2,0 0 main none
EOF
# An error that ends the script does not stop the loops of the EXIT trap. The output comes from Bash.
printf '%s\n' "trap 'for i in 1 2; do echo \$i; done; case x in x) echo case ;; esac' EXIT" \
    ': ${nope?bad}' 'echo no' > "$TRAP_TMP/line-error"
for dialect in cjsh bash; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" "$TRAP_TMP/line-error" 2>/dev/null |
        tr '\n' ',')
    if [ "$OUT" = "1,2,case," ]; then
        pass_test "a loop in the EXIT trap runs after an expansion error ($dialect)"
    else
        fail_test "a loop in the EXIT trap after an expansion error ($dialect, got '$OUT')"
    fi
done
# In a subshell that an EXIT trap started, a usage error ends with $? at the start of the last trap
# action. That action can run, or can be complete. The expected output comes from Bash 5.3.20.
while IFS='~' read -r script want_zero want_seven; do
    for status in 0 7; do
        [ "$status" -eq 0 ] && want=$want_zero || want=$want_seven
        printf '%s\n' "trap '$script; echo \"in \$?\"' EXIT" "(exit $status)" > "$TRAP_TMP/action"
        for dialect in cjsh bash; do
            OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" "$TRAP_TMP/action" 2>/dev/null)
            OUT="$OUT,$("$CJSH_PATH" --no-config --dialect "$dialect" \
                -c "$(cat "$TRAP_TMP/action")" 2>/dev/null)"
            if [ "$OUT" = "in $want,in $want" ]; then
                pass_test "usage error in a subshell of an EXIT trap: $script ($status, $dialect)"
            else
                fail_test "usage error in a subshell of an EXIT trap: $script ($status, $dialect, got '$OUT', expected '$want')"
            fi
        done
    done
done <<'EOF'
(trap "shift 1 2" ERR; false)~1~1
(trap "return 1 2" ERR; false)~1~1
(trap "exit 1 2" ERR; false)~1~1
(trap "shift 1 2" ERR; (exit 5))~5~5
(trap "shift 1 2" ERR; false; echo no)~1~1
(trap "f" ERR; f() { shift 1 2; }; false)~1~1
( (trap "shift 1 2" ERR; false) )~1~1
x=$(trap "shift 1 2" ERR; false)~1~1
(trap "shift 1 2" ERR; false) & wait $!~1~1
(trap "shift 1 2" USR1; kill -USR1 $BASHPID)~0~0
(trap "return 1 2" USR1; kill -USR1 $BASHPID)~0~0
(trap "shift 1 2" DEBUG; true)~0~0
(trap : ERR; (exit 5); shift 1 2)~5~5
(trap : ERR; (exit 5); (exit 4); shift 1 2)~4~4
(trap : USR1; (exit 5); kill -USR1 $BASHPID; (exit 6); shift 1 2)~0~0
trap : ERR; (exit 5); (shift 1 2)~5~5
(shift 1 2)~0~7
(return 1 2)~0~7
(f() { shift 1 2; }; f)~0~7
(trap "shift 1 2" EXIT; exit 3)~3~3
EOF
# The action of another trap does not end the EXIT trap. Bash 5.2.21 prints nothing for these scripts.
while IFS= read -r script; do
    printf '%s\n' "$script" > "$TRAP_TMP/cleanup"
    for dialect in cjsh bash; do
        OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" "$TRAP_TMP/cleanup" 2>/dev/null)
        OUT="$OUT,$("$CJSH_PATH" --no-config --dialect "$dialect" -c "$script" 2>/dev/null)"
        if [ "$OUT" = "clean,clean" ]; then
            pass_test "EXIT trap runs completely: $script ($dialect)"
        else
            fail_test "EXIT trap runs completely: $script ($dialect, got '$OUT')"
        fi
    done
done <<'EOF'
trap "false; echo clean" EXIT; trap "exit 1 2" ERR; false
trap "f; echo clean" EXIT; f() { trap "exit 1 2" RETURN; :; }; :
trap "kill -USR1 $$; echo clean" EXIT; trap "exit 1 2; echo no" USR1; :
trap "trap \"exit 1 2\" DEBUG; echo clean" EXIT; :
v=$(trap "false; echo clean" EXIT; trap "exit 1 2" ERR; :); echo "$v"
trap "kill -USR1 $$; echo clean" EXIT; trap "shift 1 2; echo no" USR1; :
trap "f; echo clean" EXIT; f() { trap "return 1 2" RETURN; :; }; :
trap "false; echo clean" EXIT; trap "for i in 1; do break 1 2; done" ERR; false
EOF
for script in 'shift 99999999999' 'shift 4294967297 2'; do
    "$CJSH_PATH" --no-config --dialect posix -c "$script" > /dev/null 2>&1
    STATUS=$?
    if [ "$STATUS" -eq 2 ]; then
        pass_test "a POSIX shell rejects the operand of $script"
    else
        fail_test "a POSIX shell returned $STATUS for $script"
    fi
done
STATUS=0
"$CJSH_PATH" --no-config -c 'trap "exit 1 2; echo no" EXIT; exit 5' > /dev/null 2>&1 || STATUS=$?
if [ "$STATUS" -eq 5 ]; then
    pass_test "exit with too many operands in the EXIT trap keeps the exit status"
else
    fail_test "exit with too many operands in the EXIT trap returned $STATUS"
fi
OUT=$(printf '%s\n' 'exit 1 2; echo no' 'echo "next $?"' 'exit 3' |
    "$CJSH_PATH" --no-config -i 2>/dev/null | tr -d '\r' | grep -c -e '^no$' -e '^next 2$')
if [ "$OUT" -eq 1 ]; then
    pass_test "exit with too many operands drops the line of an interactive shell"
else
    fail_test "exit with too many operands in an interactive shell ($OUT lines)"
fi

for script in 'shift 1 2' 'f() { return 1 2; }; f' 'for i in 1; do break 1 2; done' \
    'for i in 1; do continue 1 2; done'; do
    OUT=$(printf '%s\n' "$script; echo no" 'echo "next $?"' 'exit 3' |
        "$CJSH_PATH" --no-config -i 2>/dev/null | tr -d '\r' | grep -c -e '^no$' -e '^next 2$')
    if [ "$OUT" -eq 1 ]; then
        pass_test "too many operands drop the line of an interactive shell: $script"
    else
        fail_test "too many operands in an interactive shell: $script ($OUT lines)"
    fi
done

# The function ends before the EXIT trap after an invalid status. A trap action that runs exit does
# not run again for the commands of the EXIT trap. The expected output comes from Bash 5.3.20.
# With set -e, Bash drops the local variable but keeps the parameters. cjsh ignores set -e here.
while IFS='~' read -r script expected expected_status; do
    for dialect in cjsh bash; do
        STATUS=0
        OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" -c "
            trap 'echo \"\$? \$A \$1 \${FUNCNAME[0]-none}\"' EXIT; A=0; set -- main
            $script" 2>/dev/null) || STATUS=$?
        OUT=$(printf '%s' "$OUT" | tr '\n' ',')
        if [ "$OUT" = "$expected" ] && [ "$STATUS" -eq "$expected_status" ]; then
            pass_test "EXIT trap after: $script ($dialect)"
        else
            fail_test "EXIT trap after: $script ($dialect) gave $STATUS '$OUT'"
        fi
    done
done <<'EOF'
f() { local A=8; exit abc; }; f x~2 0 main none~2
set -e; f() { local A=8; exit abc; }; f x~2 0 main none~2
f() { local A=8; exit 3; }; f x~3 8 x f~3
f() { trap "exit 4" DEBUG; :; }; f~4 0  f~4
f() { local A=8; trap "echo D; exit 4" DEBUG; :; }; f x~D,4 8 x f~4
trap "echo D; exit 4" DEBUG; :; echo no~D,4 0 main none~4
trap "false; echo T" EXIT; trap "echo E; exit 4" ERR; false; echo no~E,T~4
trap "f; echo T" EXIT; f() { trap "echo R2" RETURN; :; }; g() { trap "echo R" RETURN; exit; }; g~R2,T~0
trap "f; echo T" EXIT; set -T; f() { :; }; g() { trap "echo R" RETURN; exit; }; g~R,T~0
trap "f; echo T" EXIT; f() { trap "echo R; exit 4" RETURN; :; }; f; echo no~R,T~4
EOF
OUT=$("$CJSH_PATH" --no-config -c 'trap "echo T" EXIT; trap "echo D" DEBUG; :' 2>/dev/null | tr '\n' ',')
if [ "$OUT" = "D,D,T," ]; then
    pass_test "a DEBUG trap without exit still runs for the EXIT trap"
else
    fail_test "DEBUG trap and EXIT trap produced '$OUT'"
fi

while IFS='|' read -r script expected_status diagnostic; do
    status=0
    OUT=$("$CJSH_PATH" --no-config -c "$script" 2>&1) || status=$?
    if [ "$status" -eq "$expected_status" ] && printf '%s\n' "$OUT" | grep -Fq -- "$diagnostic"; then
        pass_test "$script reports $diagnostic"
    else
        fail_test "$script returned $status with output '$OUT'"
    fi
done <<'EOF'
trap -l TERM|2|-l accepts no operands
trap -p CJSH_UNKNOWN_SIGNAL|1|invalid signal specification
EOF

echo ""
echo "POSIX Trap Tests Summary:"
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"
if [ $TESTS_FAILED -eq 0 ]; then
    echo "PASS"
    exit 0
else
    echo "FAIL"
    exit 1
fi
