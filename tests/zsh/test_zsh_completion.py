#!/usr/bin/env python3

# test_zsh_completion.py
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

"""Compare Zsh completion records with a reference shell and recorded results."""

from __future__ import annotations

import os
from pathlib import Path
import sys
import tempfile

from test_zsh_widgets import exercise


REGISTERED = (
    r"""bindkey -e
autoload -Uz compinit
compinit -D
typeset -a words=(outside)
CURRENT=23
add_choice() {
  print -r -- "event:$CURRENT:${#words}:${(j:|:)words}:$PREFIX:$SUFFIX:$service:$WIDGET:$BUFFER|" >>log
  case $words[2] in
   a*) compadd -- alpha beta ;;
   s*) compadd -S "=" -- set ;;
   z*) compadd -Q -S '' -- zebra ;;
   e*) compadd -Q -S '' -- "" ;;
   n*) compadd -- red green ;;
   *) compadd -- 'two words' ;;
  esac
  print -r -- "status:$?" >>log
}
compdef add_choice demo
display() { print -r -- "line:$BUFFER:$CURSOR:$CURRENT:$words" >>log; BUFFER=":"; zle accept-line; }
zle -N display
bindkey '^T' display
PS1='CHECK> '
count=0
precmd() { (( ++count )); print -r -- "READY-$count"; }
""",
    (
        b"demo a\t\x14",
        b"demo s\t\x14",
        b"demo z\t\x14",
        b"demo e\t\x14",
        b"demo n\t\x14",
        b"demo \t\x14",
        b"demo 'one two' t\t\x14",
        b"demo xyz t\t\x14",
    ),
    r"""event:2:2:demo|a:a::demo:expand-or-complete:demo a|
status:0
line:demo alpha :11:23:outside
event:2:2:demo|s:s::demo:expand-or-complete:demo s|
status:0
line:demo set=:9:23:outside
event:2:2:demo|z:z::demo:expand-or-complete:demo z|
status:0
line:demo zebra:10:23:outside
event:2:2:demo|e:e::demo:expand-or-complete:demo e|
status:1
line:demo e:6:23:outside
event:2:2:demo|n:n::demo:expand-or-complete:demo n|
status:1
line:demo n:6:23:outside
event:2:2:demo|:::demo:expand-or-complete:demo |
status:0
line:demo two\ words :16:23:outside
event:3:3:demo|'one two'|t:t::demo:expand-or-complete:demo 'one two' t|
status:0
line:demo 'one two' two\ words :26:23:outside
event:3:3:demo|xyz|t:t::demo:expand-or-complete:demo xyz t|
status:0
line:demo xyz two\ words :20:23:outside
""",
)

NESTED = (
    r"""bindkey -e
words=(outer)
CURRENT=11
_nested() {
 print -r -- "nested:$WIDGET:$WIDGETFUNC:$CONTEXT:$service:$CURRENT:$#words:${(j:|:)words}:$PREFIX:$SUFFIX" >>log
 compstate[insert]=
 compstate[list]=
 cmd="${(Q)words[1]}"
}
outer() {
 local cmd
 zle -C pick .complete-word _nested
 zle pick
 print -r -- "outer:$?:$cmd:$WIDGET:$WIDGETFUNC:$CURRENT:$words" >>log
 zle -D pick
 BUFFER=":"
 zle accept-line
}
zle -N outer
bindkey '^R' outer
PS1='CHECK> '
count=0
precmd() { (( ++count )); print -r -- "READY-$count"; }
""",
    (
        b"x z\x12",
        b"say one \x12",
        b"demo ab\x1b[D\x12",
    ),
    r"""nested:outer:outer:start::2:2:x|z:z:
outer:1:x:outer:outer:11:outer
nested:outer:outer:start::3:3:say|one|::
outer:1:say:outer:outer:11:outer
nested:outer:outer:start::2:2:demo|ab:ab:
outer:1:demo:outer:outer:11:outer
""",
)

CHOICES = (
    r"""bindkey -e
autoload -Uz compinit
compinit -D
mkdir 'one dir'
touch one-file
_set() {
 local -a choices=(alpha beta 'two words')
 local -A keys=(color one width two)
 print -r -- "request:$service:$CURRENT:${(j:|:)words}:$PREFIX:$SUFFIX:${(t)words}:${(t)CURRENT}:$compstate[context]" >>log
 case $words[2] in
   array) compadd -a -- choices ;;
   key) compadd -k -S '=' -- keys ;;
   force) compadd -U -P '+' -- test ;;
   one) _cd -/ ;;
   *) compadd -- alpha 'two words' ;;
 esac
 print -r -- "matches:$?:$compstate[nmatches]" >>log
}
compdef _set run
compdef again=run
compdef -p _set 'check*'
display() { print -r -- "line:$BUFFER:$CURSOR:$+words:$+CURRENT:$+compstate" >>log; BUFFER=":"; zle accept-line; }
zle -N display
bindkey '^T' display
PS1='CHECK> '
count=0
precmd() { (( ++count )); print -r -- "READY-$count"; }
""",
    (
        b"run array al\t\x14",
        b"again key wi\t\x14",
        b"run force xx\t\x14",
        b"run one\t\x14",
        b"checkit al\t\x14",
        b"run 'tw\t\x14",
        b"run tw\\ w\t\x14",
        b"VAR=v run 'b c' al\x1b[D\t\x14",
        b"echo ok | run array b\t\x14",
    ),
    r"""request:run:3:run|array|al:al::array-local-special:integer-local-special:command
matches:0:1
line:run array alpha :16:0:0:0
request:run:3:again|key|wi:wi::array-local-special:integer-local-special:command
matches:0:1
line:again key width=:16:0:0:0
request:run:3:run|force|xx:xx::array-local-special:integer-local-special:command
matches:0:1
line:run force +test :16:0:0:0
request:run:2:run|one:one::array-local-special:integer-local-special:command
matches:0:1
line:run one\ dir/:13:0:0:0
request:checkit:2:checkit|al:al::array-local-special:integer-local-special:command
matches:0:1
line:checkit alpha :14:0:0:0
request:run:2:run|'tw:tw::array-local-special:integer-local-special:command
matches:0:1
line:run 'two words' :16:0:0:0
request:run:2:run|tw\ w:tw\ w::array-local-special:integer-local-special:command
matches:1:0
line:run tw\ w:9:0:0:0
request:run:3:run|'b c'|al:al::array-local-special:integer-local-special:command
matches:0:1
line:VAR=v run 'b c' alpha :22:0:0:0
request:run:3:run|array|b:b::array-local-special:integer-local-special:command
matches:0:1
line:echo ok | run array beta :25:0:0:0
""",
)


DISPLAY = r"""bindkey -e
PS1='CHECK> '
integer step=0
precmd() { (( ++step )); print -r -- "READY-$step."; }
autoload -Uz compinit
compinit -D
display() {
 print -r -- "line:$BUFFER:$CURSOR:$+PREFIX:$+compstate" >>log
 BUFFER=':'
 zle .accept-line
}
zle -N display
bindkey '^T' display
"""

CHOOSE = r"""_choose() {
 print -r -- "state:$service:$PREFIX:$SUFFIX:$compstate[insert]:$compstate[list]:$compstate[to_end]" >>log
 compadd -- alpha alps amber
}
compdef _choose run
"""

MATCHES = (
    DISPLAY + r"""_collect() {
 case $words[2] in
   group) compadd -J left -- alpha alpha; compadd -J right -- alpha ;;
   match) compadd -M 'm:{a-z}={A-Z}' -- Alpha Beta ;;
   exclude) local -a avoid=('b*'); compadd -F avoid -- beta better blue ;;
   capture)
     local -a words_out quoted keep=(red blue green)
     compadd -O words_out -- 'two words' beta 'two other'
     compadd -A quoted -- 'two words' beta 'two other'
     compadd -D keep -- 'two words' beta 'two other'
     print -r -- "out:$compstate[nmatches]:${(j:|:)words_out}:${(j:|:)quoted}:${(j:|:)keep}" >>log
     compadd -a -- words_out ;;
   affix) compadd -p pre -s tail -i beg -I end -P + -S = -- alpha ;;
   array) local -a labels=('one' 'two'); compadd -d labels -X title -V nums -- beta alpha ;;
   order) compadd -V first -- amber alpha; compadd -J next -- alps alaska ;;
   inner) compadd -- 'two words' ;;
   *) compstate[insert]=$words[2]; compadd -- alps alpha amber ;;
 esac
 print -r -- "matches:$?:$compstate[nmatches]" >>log
}
compdef _collect run
""",
    (
        b'run group a\t\x14',
        b'run match a\t\x14',
        b'run exclude b\t\x14',
        b'run capture tw\t\x14',
        b'run capture b\t\x14',
        b'run affix prea\t\x14',
        b'run array b\t\x14',
        b'echo $(run inner tw\t\x14',
        b"run inner 'tw\t\x14",
        b'run order a\t\t\x14',
        b'run order a\t\t\t\x14',
        b'run order a\t\t\t\t\x14',
        b'run all al\t\x14',
        b'run 2 a\t\x14',
        b'run menu al\t\t\x14',
        b'run unambiguous al\t\x14',
    ),
    r"""matches:0:2
line:run group alpha :16:0:0
matches:0:1
line:run match Alpha :16:0:0
matches:1:0
line:run exclude b:13:0:0
out:0:two words|two other:two\ words|two\ other:red|green
matches:0:2
line:run capture two\ :17:0:0
out:0:beta:beta:blue
matches:0:1
line:run capture beta :17:0:0
matches:0:1
line:run affix beg+prealphatail=end:30:0:0
matches:0:1
line:run array beta :15:0:0
matches:0:1
line:echo $(run inner two\ words :28:0:0
matches:0:1
line:run inner 'two words' :22:0:0
matches:0:4
matches:0:4
line:run order amber:15:0:0
matches:0:4
matches:0:4
line:run order alpha:15:0:0
matches:0:4
matches:0:4
line:run order alaska:16:0:0
matches:0:2
line:run all alpha alps :19:0:0
matches:0:3
line:run 2 alps:10:0:0
matches:0:2
line:run menu alps:13:0:0
matches:0:2
line:run unambiguous alp:19:0:0
""",
)

MENU = (
    DISPLAY + CHOOSE,
    (
        b'run al\t\x14',
        b'run al\t\t\x14',
        b'run a\t\t\t\x14',
        b'run alph\t\x14',
        b'run a\x1b[D\t\x14',
    ),
    r"""state:run:al::automenu-unambiguous:ambiguous:match
line:run alp:7:0:0
state:run:al::automenu-unambiguous:ambiguous:match
state:run:alp::automenu-unambiguous:ambiguous:match
line:run alp:7:0:0
state:run:a::automenu-unambiguous:ambiguous:match
state:run:a::automenu:ambiguous:match
line:run alps:8:0:0
state:run:alph::automenu-unambiguous:ambiguous:match
line:run alpha :10:0:0
state:run:a::automenu-unambiguous:ambiguous:single
line:run a:5:0:0
""",
)

IN_WORD = (
    DISPLAY + 'setopt COMPLETE_IN_WORD ALWAYS_TO_END\n' + CHOOSE,
    (
        b'run alha\x1b[D\x1b[D\t\x14',
        b'run alx\x1b[D\t\x14',
        b'run alps\x1b[D\t\x14',
    ),
    r"""state:run:al:ha:automenu-unambiguous:ambiguous:match
line:run alpha :10:0:0
state:run:al:x:automenu-unambiguous:ambiguous:match
line:run alx:6:0:0
state:run:alp:s:automenu-unambiguous:ambiguous:match
line:run alps :9:0:0
""",
)

START_MENU = (
    DISPLAY + 'setopt MENU_COMPLETE\n' + CHOOSE,
    (
        b'run a\t\x14',
        b'run a\t\t\x14',
        b'run al\t\t\t\x14',
    ),
    r"""state:run:a::menu:ambiguous:match
line:run alpha:9:0:0
state:run:a::menu:ambiguous:match
line:run alps:8:0:0
state:run:al::menu:ambiguous:match
line:run alpha:9:0:0
""",
)

NO_MENU = (
    DISPLAY + 'unsetopt AUTO_MENU AUTO_LIST\n' + CHOOSE,
    (
        b'run a\t\t\x14',
        b'run al\t\t\t\x14',
    ),
    r"""state:run:a::unambiguous::match
state:run:a::unambiguous::match
line:run a:5:0:0
state:run:al::unambiguous::match
state:run:alp::unambiguous::match
state:run:alp::unambiguous::match
line:run alp:7:0:0
""",
)


SERVICES = (
    DISPLAY + r"""
_before() {
 print -r -- "first:$service:$words[1]" >>log
 [[ $PREFIX == stop ]] && _compskip=all
 compadd -- previous stop
}
_direct() { print -r -- "direct:$service:$_compskip" >>log; compadd -- direct }
_after() { print -r -- "last:$service:$_compskip" >>log; compadd -- post }
compdef _direct zztest=other
compdef zzcopy=zztest
compdef -p _before 'zz*=special'
compdef -P _after 'zz*'
""",
    (
        b'zztest d\t\x14',
        b'zzcopy p\t\x14',
        b'zzunknown po\t\x14',
        b'zztest stop\t\x14',
    ),
    r"""first:special:zztest
direct:other:patterns
line:zztest direct :14:0:0
first:special:zzcopy
direct:other:patterns
line:zzcopy previous :16:0:0
first:special:zzunknown
last:zzunknown:default
line:zzunknown post :15:0:0
first:special:zztest
line:zztest stop :12:0:0
""",
)


QUOTED = (
    DISPLAY + r"""
_quoted() {
 case $words[2] in
   suffix) compadd -S = -- alpha ;;
   prefix) compadd -i beg -P p -p pre -S = -- alpha ;;
   group) compadd -- alpha alps ;;
 esac
}
compdef _quoted run
""",
    (
        b'run suffix "a"\t\x14',
        b"run suffix 'a'\t\x14",
        b'run prefix pr\t\x14',
        b'run prefix pprea\t\x14',
        b'run group "al"\t\x14',
        b'run group "a"\t\t\t\x14',
    ),
    r"""line:run suffix "alpha=":19:0:0
line:run suffix 'alpha=':19:0:0
line:run prefix pr:13:0:0
line:run prefix begpprealpha=:24:0:0
line:run group "alp":14:0:0
line:run group "alpha":16:0:0
""",
)


def main(binary):
    checks = 0
    for case in (
        REGISTERED, NESTED, CHOICES, MATCHES, MENU, IN_WORD, START_MENU, NO_MENU, SERVICES, QUOTED,
    ):
        if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
            with tempfile.TemporaryDirectory(prefix="cjsh-comp-ref-") as tmp:
                checks += exercise(reference, Path(tmp).resolve(), *case, reference=True)
        with tempfile.TemporaryDirectory(prefix="cjsh-comp-") as tmp:
            checks += exercise(binary, Path(tmp).resolve(), *case)
    print(f"CJSH_TEST_COUNTS passed={checks} failed=0 skipped=0")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
