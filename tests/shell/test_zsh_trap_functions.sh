#!/usr/bin/env sh

# test_zsh_trap_functions.sh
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

if [ -n "$CJSH" ]; then
    CJSH_PATH="$CJSH"
else
    CJSH_PATH="$(cd "$(dirname "$0")/../../build" && pwd)/cjsh"
fi

echo "Test: Zsh trap functions..."

if ! "$CJSH_PATH" --no-config --dialect zsh -c : 2>/dev/null; then
    echo "SKIP: this build has no Zsh module"
    exit 0
fi

TESTS_PASSED=0
TESTS_FAILED=0

# The expected results come from the zshmisc manual of Zsh 5.9 and its test C03traps.
check() {
    status=0
    OUT=$("$CJSH_PATH" --no-config --dialect zsh -c "$3" 2>&1) || status=$?
    if [ "$OUT" = "$4" ] && [ "$status" -eq "$2" ]; then
        echo "PASS: $1"
        TESTS_PASSED=$((TESTS_PASSED + 1))
    else
        echo "FAIL: $1 returned $status with '$OUT'"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

# The number of USR1 depends on the system.
{ sh -c 'kill -USR1 $$'; ENDED=$?; } 2>/dev/null
USR1=$((ENDED - 128))

check "a signal runs its function" 0 'TRAPUSR1() { echo "got $1 $#"; }; kill -USR1 $$; echo after' "got $USR1 1
after"
check "TRAPEXIT runs at the end" 3 'TRAPEXIT() { echo "bye $1 $?"; }; echo a; (exit 3)' 'a
bye 0 3'
check "TRAPZERR runs after a failure" 1 'TRAPZERR() { echo "error $?"; }; false; true; false || true; (exit 1)' 'error 1
error 1'
check "TRAPDEBUG runs before each command" 0 'TRAPDEBUG() { echo debug; }; echo a; unfunction TRAPDEBUG; echo b' 'debug
a
debug
b'
check "the function has its own parameters" 0 'TRAPUSR1() { set -- x y; }; set -- a b; kill -USR1 $$; echo $*' 'a b'

check "return 0 continues and keeps the status" 0 \
    'TRAPUSR1() { return 0; }; f() { kill -USR1 $$; echo in; }; f; echo after' 'in
after'
check "a failed last command does not interrupt" 0 'TRAPUSR1() { false; }; kill -USR1 $$; echo after' 'after'
check "return with a nonzero status stops the shell with that status" 5 \
    'TRAPUSR1() { return 5; }; TRAPEXIT() { echo "bye $?"; return 9; }
    for i in 1 2; do kill -USR1 $$; echo no; done; echo no' 'bye 5'
check "a nonzero return also stops eval" 5 'TRAPUSR1() { return 5; }; eval "kill -USR1 \$\$; echo no"; echo no' ''
check "return can copy the default action" 130 \
    'TRAPINT() { echo caught; return $((128 + $1)); }; kill -INT $$; echo no' 'caught'
check "TRAPZERR can stop a subshell" 0 \
    'f() { TRAPZERR() { echo trap; return 42; }; false; echo no; }; (f); echo "status $?"' 'trap
status 42'
check "TRAPDEBUG can stop the shell" 6 'TRAPDEBUG() { return 6; }; echo no' ''
check "an always block runs after an interrupt" 0 \
    'TRAPUSR1() { return 5; }; { kill -USR1 $$; echo no } always { echo always; TRY_BLOCK_ERROR=0 }; echo after' 'always
after'
check "an always block keeps the status of an interrupt" 5 \
    'TRAPUSR1() { return 5; }; { kill -USR1 $$; echo no } always { echo always $?; }; echo no' 'always 5'
check "an interrupt stops eval in an always construct" 5 \
    'TRAPUSR1() { return 5; }; { eval "kill -USR1 \$\$; echo no"; echo no } always { echo always $?; }; echo no' 'always 5'
check "exit in an always list replaces the status of an interrupt" 3 \
    'TRAPUSR1() { return 5; }; { kill -USR1 $$ } always { exit 3 }; echo no' ''
check "commands after a handled interrupt run as usual" 0 \
    'TRAPUSR1() { return 5; }; { kill -USR1 $$ } always { TRY_BLOCK_ERROR=0 }
    f() { trap "echo exit" EXIT; eval "echo a; echo b"; }; f; (exit 4); echo $?' 'a
b
exit
4'
# The signal arrives in different commands. Nothing after it can run.
while IFS= read -r command; do
    check "an interrupt in an always construct: $command" 5 \
        "TRAPZERR() { echo no; }; TRAPUSR1() { return 5; }; { $command
echo no } always { echo always \$?; }; echo no" 'always 5'
    check "an interrupt: $command" 5 "TRAPUSR1() { return 5; }; $command
echo no" ''
done <<'EOF'
x=$(kill -USR1 $$)
x=$(sh -c "kill -USR1 $$")
x=(a $(kill -USR1 $$))
x=$(kill -USR1 $$) true
f() { trap "echo no" EXIT; kill -USR1 $$; echo no; }; f
f() { TRAPEXIT() { eval "echo no"; }; kill -USR1 $$; echo no; }; f
for i in 1 $(kill -USR1 $$); do echo no; done
for i in 1 2; do kill -USR1 $$; echo no; done
while kill -USR1 $$; do echo no; break; done
case $(kill -USR1 $$)a in a) echo no ;; esac
if kill -USR1 $$; then echo no; else echo no; fi
! kill -USR1 $$ && echo no || echo no
{ kill -USR1 $$; echo no; } always { :; }
EOF
check "an always construct can end an interrupt in eval" 0 \
    'TRAPZERR() { return 6; }; { eval "false
echo no"; echo no } always { TRY_BLOCK_ERROR=0 }; echo after' 'after'
check "TRAPZERR runs before ERR_EXIT" 1 'setopt errexit; TRAPZERR() { echo trap; }; false; echo no' 'trap'

check "an empty function ignores the signal, also in programs" 0 \
    'TRAPUSR1() {}; kill -USR1 $$; echo after; sh -c "kill -USR1 \$\$; echo child"' 'after
child'
check "unfunction removes the trap" "$ENDED" 'TRAPUSR1() { echo no; }; unfunction TRAPUSR1; trap; kill -USR1 $$; echo no' ''
check "unset -f removes the trap" 0 'TRAPZERR() { echo no; }; unset -f TRAPZERR; false; echo after' 'after'
check "a function replaces a list trap" 0 'trap "echo list" USR1; TRAPUSR1() { echo func; }; kill -USR1 $$; trap' 'func
TRAPUSR1 () {
	echo func
}'
check "a list trap replaces a function" 0 \
    'TRAPUSR1() { echo func; }; trap "echo list" USR1; kill -USR1 $$; trap; functions TRAPUSR1; echo $?' "list
trap -- 'echo list' USR1
1"
check "trap - removes a function" "$ENDED" 'TRAPUSR1() { echo no; }; trap - USR1; functions TRAPUSR1; kill -USR1 $$; echo no' ''
check "a second definition replaces the first one" 0 \
    'TRAPUSR1() { echo one; }; TRAPUSR1() { echo two; }; kill -USR1 $$; :' 'two'

check "TRAPEXIT in a function runs when the function returns" 0 \
    'f() { TRAPEXIT() { echo "in $?"; }; g() { TRAPEXIT() { echo inner; }; }; g; echo mid; return 3; }
    TRAPEXIT() { echo out; }; f; echo "status $?"' 'inner
mid
in 3
status 3
out'
check "trap - EXIT in a function keeps the trap of the caller" 0 \
    'f() { TRAPEXIT() { echo one; }; g() { trap - EXIT; }; g; echo mid; }; f; functions TRAPEXIT; :' 'mid
one'
check "TRAPEXIT in a function can stop the shell" 4 'f() { TRAPEXIT() { return 4; }; return 3; }; f || echo no; echo no' ''
check "exit in a function runs its TRAPEXIT before the one of the caller" 3 \
    'f() { TRAPEXIT() { echo in; return 9; }; g; }; g() { exit 3; }; TRAPEXIT() { echo out; }; f; echo no' 'in
out'
check "exit in a function runs its list trap" 3 \
    'f() { trap "echo in" EXIT; exit 3; }; trap "echo out" EXIT; f; echo no' 'in
out'
check "exit in TRAPEXIT changes the status" 8 'f() { TRAPEXIT() { exit 8; }; exit 3; }; f; echo no' ''
check "ERR_EXIT in a function runs its TRAPEXIT" 1 \
    'setopt errexit; f() { TRAPEXIT() { echo in $?; }; false; echo no; }; TRAPEXIT() { echo out; }; f' 'in 1
out'
check "LOCAL_TRAPS restores the function of the caller" 0 \
    'TRAPUSR1() { echo out; }; f() { setopt localtraps; TRAPUSR1() { echo in; }; kill -USR1 $$; }; f
    kill -USR1 $$; functions TRAPUSR1' 'in
out
TRAPUSR1 () {
	echo out
}'
check "LOCAL_TRAPS restores a function that the callee removes" 0 \
    'TRAPZERR() { echo trap; }; f() { setopt localtraps; unfunction TRAPZERR; false; echo end; }; f; false; :' 'end
trap'
check "LOCAL_TRAPS removes a function that the callee defines" 0 \
    'f() { setopt localtraps; TRAPUSR1() { :; }; }; f; functions TRAPUSR1; trap; :' ''
check "without LOCAL_TRAPS, the trap stays" 0 'f() { TRAPUSR1() { echo in; }; }; f; kill -USR1 $$; echo after' 'in
after'

check "a subshell keeps a signal function but does not run TRAPEXIT" 0 \
    'TRAPUSR1() { echo got; }; TRAPEXIT() { echo bye; }; (sh -c "kill -USR1 \$PPID"; :; echo sub); echo main' 'got
sub
main
bye'
check "other traps do not run ZERR and EXIT functions" 0 \
    'f() { TRAPEXIT() { echo no; }; }; TRAPZERR() { echo no; }; TRAPUSR1() { false; f; echo got; }; kill -USR1 $$; :' 'got'
check "names without a condition are ordinary" 0 \
    'TRAP() { :; }; TRAPFOO() { :; }; TRAP10() { echo ten; }; TRAPSIGUSR1() { :; }; trap; TRAP10' 'ten'

AUTOLOAD_DIR=$(mktemp -d) || exit 1
trap 'rm -rf "$AUTOLOAD_DIR"' EXIT
echo 'echo "loaded $1"' > "$AUTOLOAD_DIR/TRAPEXIT"
echo 'TRAPUSR1() { echo "loaded $1"; }' > "$AUTOLOAD_DIR/TRAPUSR1"
printf '%s\n' 'kill -USR1 $$' 'echo no' > "$AUTOLOAD_DIR/source"
export AUTOLOAD_DIR
check "an interrupt stops a sourced file in an always construct" 5 \
    'TRAPUSR1() { return 5; }; { source $AUTOLOAD_DIR/source; echo no } always { echo always $?; }; echo no' 'always 5'
check "an autoloaded TRAPEXIT runs when its function returns" 0 \
    'fpath=($AUTOLOAD_DIR); f() { autoload -Uz TRAPEXIT; echo in; }; f; functions TRAPEXIT; echo after' 'in
loaded 0
after'
check "an autoloaded function handles a signal" 0 \
    'fpath=($AUTOLOAD_DIR); autoload -Uz TRAPUSR1; kill -USR1 $$; kill -USR1 $$; :' "loaded $USR1
loaded $USR1"

for dialect in cjsh bash posix; do
    OUT=$("$CJSH_PATH" --no-config --dialect "$dialect" -c '
        TRAPEXIT() { echo no; }; TRAPZERR() { echo no; }; TRAPUSR1() { echo "call $#"; }
        false; TRAPUSR1; trap; kill -USR1 $$; echo no' 2>/dev/null)
    status=$?
    if [ "$OUT" = "call 0" ] && [ "$status" -eq "$ENDED" ]; then
        echo "PASS: trap function names are ordinary in $dialect mode"
        TESTS_PASSED=$((TESTS_PASSED + 1))
    else
        echo "FAIL: trap function names in $dialect mode returned $status with '$OUT'"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
done

echo ""
echo "Passed: $TESTS_PASSED"
echo "Failed: $TESTS_FAILED"
if [ $TESTS_FAILED -eq 0 ]; then
    echo "PASS"
    exit 0
fi
echo "FAIL"
exit 1
