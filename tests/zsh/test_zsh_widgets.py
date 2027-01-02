#!/usr/bin/env python3

# test_zsh_widgets.py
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

"""Compare widget events in the line editor with Zsh and a recorded trace."""

from __future__ import annotations

import difflib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import termios
import time
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "core"))
from pty_support import open_fifo_writer, release_fifo_reader, utf8_locale
from test_agent_mode_interactive import PROMPT_INPUT_START, Session

UTF8_LOCALE = utf8_locale()


class DuringCallback(bytes):
    """Send these keys while the callback waits for a line from the FIFO."""


CONFIG = r"""bindkey -e
PS1='CHECK> '
state() { print -r -- "$1|$WIDGET|$WIDGETFUNC|$KEYMAP|$LASTWIDGET|$CURSOR|$BUFFER|$LBUFFER|$RBUFFER" >>log; }
record() {
  state start
  CURSOR=1
  state middle
  LBUFFER='left '
  RBUFFER='right'
  state change
  print -r -- "slice:${#BUFFER}:${LBUFFER[2]}:${RBUFFER[2,4]}:${LBUFFER#l}:${RBUFFER%t}:${WIDGET#cap}" >>log
  CURSOR=999
  state high
  CURSOR=-6
  state low
  CURSOR=6
  BUFFER=short
  state clipped
  zle -I; print "invalidate:$?" >>log
  zle -M notice; print "message:$?" >>log
  zle -R; print "refresh:$?" >>log
  zle reset-prompt; print "reset:$?" >>log
  zle redisplay; print "redisplay:$?" >>log
  zle push-line
  state pushed
  BUFFER='print accepted >>log'
  zle accept-line
  print "submit:$?" >>log
}
follow() {
  state restored
  zle -K vicmd
  state normal
  zle -K main
  state insert
  BUFFER=$'first line\nsecond'
  CURSOR=14
  zle up-line
  print "up:$?:$CURSOR" >>log
  BUFFER='print follow >>log'
  zle accept-line
}
zle -N capture record
zle -N later follow
bindkey -M emacs '^x^r' capture
bindkey -M emacs '^T' later
keymap() {
  print -r -- "map:$KEYMAP:$1:$LASTWIDGET:$CURSOR" >>log
  print -r -- "map:$KEYMAP:$1"
}
zle -N zle-keymap-select keymap
pick() {
 print -r -- "pick:$WIDGET:$KEYMAP:$BUFFER" >>log
 RBUFFER=''
 LBUFFER='submit:print picked >>log'
 LBUFFER=${LBUFFER#submit:}
 zle accept-line
}
for key in arrow app status-reply alt ctrl; do zle -N "$key" pick;done
bindkey -M emacs '^[[A' arrow '^[OA' app '\e[0n' status-reply '\ec' alt '^R' ctrl
bindkey -s '^B' '^R'
bindkey -M viins '^R' ctrl
bindkey -M vicmd 'k' arrow
count=0
precmd() { (( ++count )); print -r -- "READY-$count"; }
"""
EXPECTED = """start|capture|record|main|self-insert|3|abc|abc|
middle|capture|record|main|self-insert|1|abc|a|bc
change|capture|record|main|self-insert|5|left right|left |right
slice:10:e:igh:eft :righ:ture
high|capture|record|main|self-insert|10|left right|left right|
low|capture|record|main|self-insert|0|left right||left right
clipped|capture|record|main|self-insert|5|short|short|
invalidate:0
message:0
refresh:0
reset:0
redisplay:0
pushed|capture|record|main|push-line|0|||
submit:0
accepted
restored|later|follow|main|capture|5|short|short|
map:vicmd:main:capture:5
normal|later|follow|vicmd|zle-keymap-select|5|short|short|
map:main:vicmd:zle-keymap-select:5
insert|later|follow|main|zle-keymap-select|5|short|short|
up:0:3
follow
pick:arrow:main:x
picked
pick:app:main:y
picked
pick:status-reply:main:s
picked
pick:alt:main:z
picked
pick:ctrl:main:q
picked
pick:ctrl:main:echo 's
picked
pick:ctrl:main:echo "s
picked
pick:ctrl:main:echo (s
picked
pick:ctrl:main:echo {s
picked
pick:ctrl:main:echo [s
picked
pick:ctrl:main:a
picked
map:vicmd:main:self-insert:1
pick:arrow:vicmd:b
picked
"""
KEYS = (
    b"abc\x18\x12", b"\x14", b"x\x1b[A", b"y\x1bOA", b"s\x1b[0n", b"z\x1bc", b"q\x02",
    b"echo 's\x12", b'echo "s\x12', b"echo (s\x12", b"echo {s\x12", b"echo [s\x12",
    b"bindkey -v\r", b"a\x12", b"b\x1b", b"k",
)


START = """bindkey -e
PS1='CHECK> '
integer step=0
precmd() { (( ++step )); print -r -- "READY-$step."; }
"""
SHOW = """show() {
  print -r -- "show:$BUFFER:$CURSOR:$LASTWIDGET:$KEYMAP" >>log
  BUFFER=':'
  zle .accept-line
}
zle -N show
bindkey '^T' show
"""


VI_CHANGE = START + SHOW + r"""change(){
 zle -f vichange
 print -r -- "change:$?:$WIDGET:$KEYS:$KEYMAP:$CURSOR:$BUFFER:$+NUMERIC:$NUMERIC" >>log
 LBUFFER+=X
}
replay(){
 zle .vi-repeat-change
 print -r -- "repeat:$?:$CURSOR:$BUFFER:$KEYS_QUEUED_COUNT" >>log
}
zle -N change
zle -N replay
bindkey -M vicmd v change '.' replay '^T' show
start(){
 zle -K vicmd
 print -r -- "start:$?:$KEYMAP" >>log
}
zle -N start
bindkey '^R' start
"""


def widget(body):
    return START + """test_widget() {
""" + body + """
 BUFFER=':'
 zle .accept-line
}
zle -N probe test_widget
bindkey '^R' probe
"""


READ_INPUT = widget(r"""
 print -r -- READ-READY
 IFS= read -t 2 -r reply </dev/tty
 local result=$?
 [[ $reply == $'a\rb' ]] && reply=ctrl-j
 print -r -- "read:$result:$reply" >>log
""")


RECURSIVE = r"""bindkey -e
PS1='CHECK> '
typeset -gi step=0
precmd() {
 (( ++step ))
 print -r -- "READY-$step"
}
before() {
 (( step <= 4 )) || return
 print -r -- "begin:$step:$WIDGET:$ZLE_RECURSIVE" >>log
 read -r <gate
 zle .recursive-edit
 local val=$?
 print -r -- "done:$step:$val:$WIDGET:$ZLE_RECURSIVE:$LASTWIDGET:$BUFFER" >>log
 if (( step == 1 )); then
    BUFFER="print -r -- first-$BUFFER >>log"
 elif (( step == 2 )); then
    BUFFER="print -r -- second-$BUFFER >>log"
 elif (( step == 3 )); then
    BUFFER='print cancelled >>log'
 else
    BUFFER="print -r -- fourth-$BUFFER >>log"
 fi
 zle .accept-line
}
inner() {
 print -r -- "inner:$WIDGET:$ZLE_RECURSIVE:$BUFFER" >>log
 zle .recursive-edit
 print -r -- "returned:$?:$WIDGET:$ZLE_RECURSIVE:$BUFFER" >>log
 zle .accept-line
}
accept() {
 print -r -- "accept:$WIDGET:$ZLE_RECURSIVE:$BUFFER" >>log
 zle .accept-line
}
stop() {
 print -r -- "stop:$WIDGET:$ZLE_RECURSIVE:$BUFFER" >>log
 zle .send-break
 print unexpected >>log
}
zle -N zle-line-init before
zle -N deeper inner
zle -N end-it accept
zle -N cancel-it stop
bindkey '^T' deeper '^R' end-it '^B' cancel-it
"""
RECURSIVE_KEYS = tuple(DuringCallback(keys) for keys in (b"abc\r", b"de\x14fg\x12", b"hi\x02", b"j\x12"))
RECURSIVE_TRACE = """begin:1:zle-line-init:0
done:1:0:zle-line-init:0:.recursive-edit:abc
first-abc
begin:2:zle-line-init:0
inner:deeper:1:de
accept:end-it:2:defg
returned:0:deeper:1:defg
done:2:0:zle-line-init:0:.recursive-edit:defg
second-defg
begin:3:zle-line-init:0
stop:cancel-it:1:hi
done:3:1:zle-line-init:0:.recursive-edit:hi
cancelled
begin:4:zle-line-init:0
accept:end-it:1:j
done:4:0:zle-line-init:0:.recursive-edit:j
fourth-j
"""


RECURSIVE_INPUT = r"""bindkey -e
integer step=0
precmd() { (( ++step )); print -r -- "READY-$step."; }
inspect() {
  print -r -- "back:$ZLE_RECURSIVE:$BUFFER:$CURSOR" >>log
  BUFFER=:
  zle .accept-line
}
nested() {
  zle .recursive-edit
  print -r -- "return:$?:$ZLE_RECURSIVE:$BUFFER:$CURSOR:$#KEYS:$KEYS" >>log
  BUFFER=:
  zle .accept-line
}
ready() { print -r -- "RECEIVED-$ZLE_RECURSIVE."; }
zle -N inspect
zle -N nested
zle -N ready
bindkey '^R' nested '^T' inspect '^Y' ready
"""
BOUND_INPUT = RECURSIVE_INPUT + "bindkey '^C' inspect\nbindkey -s '^F' '^C'\n"
REMAPPED_INPUT = BOUND_INPUT + "stty intr '^X'\n"
UNBOUND_INPUT = RECURSIVE_INPUT + "stty intr '^X'\n"

INTERRUPT_CASES = (
    ((b"abc\x12de\n",), "return:0:0:abcde:5:1:\n\n"),
    ((b"abc\x12de\x07",), "return:1:0:abcde:5:1:\x07\n"),
    (((b"abc\x12de\x19", b"RECEIVED-1."), b"\x03"), "return:1:0:abcde:5:0:\n"),
    (((b"abc\x19", b"RECEIVED-0."), b"\x03"), ""),
    ((b"print ready\n",), ""),
    ((b"abc\x06",), "back:0:abc:3\n"),
)


DESCRIPTORS = r"""bindkey -e
PS1='WATCH> '
receive() {
  local record
  IFS= read -r -u "$1" -d $'\0' record
  print -r -- "receive:$?:$#:$(( $1 == channel )):$WIDGET:$BUFFER:$record" >>log
  zle -F "$1"
  eval 'exec {channel}<&-'
  zle -R
  print -r -- "refresh:$?" >>log
  print READY-1
}
watch() {
  print -r -- "watch:$WIDGET:$BUFFER" >>log
  exec {channel}<<<'incoming'
  zle -Fw "$channel" update
}
change() {
  local record
  IFS= read -r -u "$1" record
  print -r -- "change:$?:$#:$WIDGET:$BUFFER:$CURSOR:$record" >>log
  zle -F "$1"
  exec {channel}<&-
  LBUFFER+='-new'
  zle -R
  print READY-2
}
show() {
  print -r -- "show:$WIDGET:$LASTWIDGET:$BUFFER:$CURSOR" >>log
  BUFFER=''
  zle .accept-line
  print READY-3
}
zle -N prepare watch
zle -N update change
zle -N inspect show
bindkey '^T' prepare '^R' inspect
exec {channel}< <(printf 'pipe\0'; IFS= read -r release <gate)
zle -F "$channel" receive
"""
DESCRIPTOR_KEYS = (b"abc\x14", b"\x12")
DESCRIPTOR_TRACE = """receive:0:1:1:::pipe
refresh:0
watch:prepare:abc
change:0:1:update:abc:3:incoming
show:inspect:update:abc-new:7
"""


# cjsh restores the prompt and editor modes even if a callback changes the terminal.
# Zsh 5.9 leaves the new modes in effect.
RESTORE_INPUT = SHOW + r"""integer step=0
precmd() { (( ++step )); (( step > 1 )) && print -r -- "READY-$step"; }
reset_input() {
 zle -F "$1"
 exec 7<&-
 stty sane </dev/tty || return 1
 print -r -- READY-1
}
bindkey '^R' show
exec 7<<<ready
zle -F 7 reset_input
"""


READY_PAIR = r"""bindkey -e
PS1='WATCH> '
finish() {
  local record
  IFS= read -r -u "$1" record
  print -r -- "finish:$#:$1:$record" >>log
  zle -F "$1"
  exec 7<&-
  zle -R
  print READY-1
}
receive() {
  local record
  IFS= read -r -u "$1" record
  print -r -- "first:$#:$1:$record" >>log
  zle -F "$1"
  exec 8<&-
  zle -F 7 finish
}
typeset -gi count=0
busy() {
  (( ++count ))
  print -r -- "attempt:$count" >>log
  if (( count >= 2 )); then zle -F 7; fi
}
exec 7<<<'second'
exec 8<<<'first'
zle -F 7 busy
zle -F 8 receive
inspect() {
  zle -FL >>log
  print -r -- "inspect:$WIDGET:$BUFFER" >>log
  BUFFER=''
  zle .accept-line
  print READY-2
}
zle -N inspect
bindkey '^T' inspect
"""
PAIR_TRACE = """attempt:1
first:1:8:first
finish:1:7:second
inspect:inspect:ok
"""
NO_HANDLER = READY_PAIR.replace("zle -F 7 busy", "zle -F 7 undefined_handler")
CLOSED = r"""PS1='WATCH> '
integer count=0
invalid() {
  (( ++count ))
  print -r -- "invalid:$#:$1:$2" >>log
  zle -F "$1"
  print INVALID-HANDLED
}
check() {
  zle -FL >>log
  print -r -- "attempts:$count" >>log
  zle -F 73 2>/dev/null
  BUFFER=''
  zle .accept-line
  print READY-2
}
zle -N inspect check
bindkey '^T' inspect
zle -F 73 invalid
print READY-1
"""
CLOSED_TRACE = """zle -F 73 invalid
attempts:0
"""


def watch_input(body, widget=False):
    config = START + SHOW + r"""arm() {
 print -r -- "arm:$WIDGET:$BUFFER:$CURSOR" >>log
 exec 7<<<$'one\ntwo'
 zle -F 7 first
}
zle -N arm
bindkey '^B' arm
""" + body
    if widget:
        config = config.replace("zle -F 7 first", "zle -Fw 7 first") + "zle -N first\n"
    return config


WIDGET_CASES = (
    (READ_INPUT, ((b"\x12", b"READ-READY"), b"abc\r"), "read:0:abc\n"),
    (READ_INPUT, ((b"\x12", b"READ-READY"), b"a\nb\r"), "read:0:ctrl-j\n"),
    (START + SHOW + r"""pause_input() {
 print -r -- WAITING
 /bin/sh -c 'read line <gate'
}
zle -N pause_input
bindkey '^B' pause_input '^R' show
""", ((b"ab\x02", b"WAITING"), DuringCallback(b"j\x12")), "show:abj:3:self-insert:main\n"),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 print -r -- FD-READY
 read -r <gate
}
bindkey '^R' show
"""), ((b"ab\x02", b"FD-READY"), DuringCallback(b"j\x12")),
     "arm:arm:ab:2\nshow:abj:3:self-insert:main\n"),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 print -r -- "start:$WIDGET:$LASTWIDGET:$BUFFER:$#KEYS" >>log
 BUFFER=': '
 :
 zle .accept-line
 print -r -- "accept:$?:$BUFFER:$KEYS_QUEUED_COUNT:$#KEYS" >>log
 print -r -- INPUT-READY
}
""", widget=True),
     ((b"ab\x02", b"INPUT-READY"), b'\x14', b'z\x14'),
     """arm:arm:ab:2
start:first:arm:ab:0
accept:0:: :0:0
show:: :2:first:main
show:z:1:self-insert:main
"""),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 print -r -- "start:$WIDGET:$LASTWIDGET:$BUFFER:$#KEYS" >>log
 BUFFER=': '
 print -z 'saved'; zle -U 'body'
 zle .accept-line
 print -r -- "accept:$?:$BUFFER:$KEYS_QUEUED_COUNT:$#KEYS" >>log
 print -r -- INPUT-READY
}
""", widget=True),
     ((b"ab\x02", b"INPUT-READY"), b'y', b'z\x14'),
     """arm:arm:ab:2
start:first:arm:ab:0
accept:0:: :4:0
show:savedbodyz:10:self-insert:main
"""),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 zle -U 'body'
 print -r -- "pushed:$?:$KEYS_QUEUED_COUNT" >>log
 print -r -- INPUT-READY
}
""", widget=True),
     ((b"ab\x02", b"INPUT-READY"), b'\xc3\xa9\x14'),
     """arm:arm:ab:2
pushed:0:4
show:ab?ody?:7:self-insert:main
""", UTF8_LOCALE),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 print -r -- "start:$WIDGET:$BUFFER:$ZLE_RECURSIVE" >>log
 print -r -- INPUT-READY
 zle .recursive-edit
 print -r -- "done:$?:$BUFFER:$ZLE_RECURSIVE" >>log
}
""", widget=True),
     ((b"ab\x02", b"INPUT-READY"), b'x\r\xe8\xb1\xa1\x14'),
     """arm:arm:ab:2
start:first:ab:0
done:0:abx:0
show:abx??:5:self-insert:main
""", UTF8_LOCALE),
    (START + SHOW + r"""observe_byte() {
 print -nr -- "$KEYS" | od -An -tx1 | tr -d '[:space:]' >>log
 zle .self-insert
 print -r -- ":$?:$CURSOR" >>log
}
zle -N observe_byte
bindkey '\xC3' observe_byte
bindkey 'xy' observe_byte
""", (b"\xc3\xa9xy\xc3bZ\x14",), """c3:0:1
7879:0:2
c3:1:2
show:éyZ:3:self-insert:main
""", UTF8_LOCALE),
    (START + SHOW + r"""observe_byte() {
 print -nr -- "$KEYS" | od -An -tx1 | tr -d '[:space:]' >>log
 zle .self-insert
 print -r -- ":$?:$CURSOR" >>log
}
zle -N self-insert observe_byte
precmd() {
 (( ++step ))
 if (( step > 1 )); then zle -A .self-insert self-insert; fi
 print -r -- "READY-$step."
}
""", (b"\xc3\xa9\xe8\xb1X\xa9\x14",), """c3a9:0:1
e8b158:0:2
a9:0:3
show:é??:3:self-insert:main
""", UTF8_LOCALE),
    (START + SHOW + r"""observe_byte() {
 print -r -- "null:$CURSOR" >>log
}
zle -N observe_byte
bindkey '^@' observe_byte
""", (b"\xc3\0Z\xa9\0\x14",), """null:3
show:?Z?:3:observe_byte:main
""", UTF8_LOCALE),
    (watch_input(r"""first() {
 local line
 IFS= read -r -u $1 line
 print -r -- "first:$?:$#:$1:$line:$WIDGET:$WIDGETFUNC:$BUFFER:$CURSOR:$LASTWIDGET:$KEYMAP:$KEYS" >>log
 zle -F "$1"
 exec 7<&-
 zle .backward-char
 LBUFFER+='-'
 zle -R
 print -r -- FD-READY
 return 7
}

""", widget=True),
     ((b"ab\x02", b"FD-READY"), b'\x14'),
     """arm:arm:ab:2
first:0:1:7:one:first:first:ab:2:arm:main:
show:a-b:2:first:main
"""),
    (watch_input(r"""first() {
 local line
 IFS= read -r -u $1 line
 print -r -- "first:$?:$#:$1:$line:$WIDGET:$BUFFER" >>log
 zle -Fw $1 second
 zle -FL >>log
}
second() {
 local line
 IFS= read -r -u $1 line
 print -r -- "second:$?:$#:$1:$line:$WIDGET:$BUFFER:$LASTWIDGET" >>log
 zle -F $1
 exec 7<&-
 LBUFFER+=done
 zle -R
 print -r -- FD-READY
}
zle -N second
"""),
     ((b"ab\x02", b"FD-READY"), b'\x14'),
     """arm:arm:ab:2
first:0:1:7:one::
zle -F -w 7 second
second:0:1:7:two:second:ab:arm
show:abdone:6:second:main
"""),
    (watch_input(r"""first() {
 local line
 IFS= read -r -u $1 line
 print -r -- "first:$?:$#:$1:$line:$WIDGET:$BUFFER" >>log
 zle -F "$1"
 exec 7<&-
 exec 7<<<'new'
 zle -F 7 second
}
second() {
 local line
 IFS= read -r -u $1 line
 print -r -- "second:$?:$#:$1:$line:$WIDGET:$BUFFER" >>log
 zle -F "$1"
 exec 7<&-
 print -r -- FD-READY
}

""", widget=True),
     ((b"ab\x02", b"FD-READY"), b'\x14'),
     """arm:arm:ab:2
first:0:1:7:one:first:ab
second:0:1:7:new::
show:ab:2:first:main
"""),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 zle -D first
 print -r -- "removed:$?:$WIDGET:$BUFFER" >>log
 RBUFFER='rest'
 print -r -- FD-READY
}

""", widget=True),
     ((b"ab\x02", b"FD-READY"), b'\x14'),
     """arm:arm:ab:2
removed:0:first:ab
show:abrest:2:first:main
"""),
    (watch_input(r"""integer calls=0
first() {
 (( ++calls ))
 local line
 IFS= read -r -u $1 line
 print -r -- "first:$?:$calls:$#:$1:$line:$WIDGET:$BUFFER" >>log
 if (( calls == 1 )); then
   LBUFFER+=a
 else
   zle -F "$1"
   exec 7<&-
   LBUFFER+=b
   print -r -- FD-READY
 fi
}

""", widget=True),
     ((b"ab\x02", b"FD-READY"), b'\x14'),
     """arm:arm:ab:2
first:0:1:1:7:one:first:ab
first:0:2:1:7:two:first:aba
show:abab:4:first:main
"""),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 zle -U 'body'
 print -r -- "pushed:$?:$KEYS_QUEUED_COUNT" >>log
 print -r -- FD-READY
}

""", widget=True),
     ((b"ab\x02", b"FD-READY"), b'\x14', b'\x14'),
     """arm:arm:ab:2
pushed:0:4
show:ab:2:first:main
show:body:4:self-insert:main
"""),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 print -r -- "start:$WIDGET:$BUFFER:$ZLE_RECURSIVE" >>log
 print -r -- FD-READY
 zle .recursive-edit
 print -r -- "done:$?:$BUFFER:$ZLE_RECURSIVE" >>log
}

""", widget=True),
     ((b"ab\x02", b"FD-READY"), b'x\ry\x14'),
     """arm:arm:ab:2
start:first:ab:0
done:0:abx:0
show:abx:3:undefined-key:main
"""),
    (watch_input(r"""first() {
 zle -F "$1"
 exec 7<&-
 print -r -- "start:$WIDGET:$BUFFER:$ZLE_RECURSIVE" >>log
 print -r -- FD-READY
 read -r <gate
 zle .recursive-edit
 bindkey '^My' inspect_key
 print -r -- "done:$?:$BUFFER:$ZLE_RECURSIVE" >>log
}


inspect_key(){
  print -r -- "inspect:$WIDGET:$KEYS:$#KEYS:$BUFFER:$LASTWIDGET" >>log
}
zle -N inspect_key
zle -N undefined-key inspect_key
""", widget=True),
     ((b"ab\x02", b"FD-READY"), DuringCallback(b'x\ry\x14')),
     """arm:arm:ab:2
start:first:ab:0
done:0:abx:0
inspect:inspect_key:
y:2:abx:first
show:abx:3:inspect_key:main
"""),
    (DESCRIPTORS, DESCRIPTOR_KEYS, DESCRIPTOR_TRACE),
    (READY_PAIR, (b"ok\x14",), PAIR_TRACE),
    (NO_HANDLER, (b"ok\x14",), PAIR_TRACE.removeprefix("attempt:1\n")),
    (CLOSED, (b"ok\x14",), CLOSED_TRACE),
    *((BOUND_INPUT, (*keys, b"back\x14"), expected + "back:0:back:4\n")
      for keys, expected in INTERRUPT_CASES),
    (REMAPPED_INPUT, ((b"abc\x12de\x19", b"RECEIVED-1."), b"\x18", b"back\x14"),
     "return:1:0:abcde:5:0:\nback:0:back:4\n"),
    (REMAPPED_INPUT, ((b"abc\x19", b"RECEIVED-0."), b"\x03", b"back\x14"),
     "back:0:abc:3\nback:0:back:4\n"),
    (UNBOUND_INPUT, ((b"abc\x19", b"RECEIVED-0."), b"\x03z\x14"), "back:0:abcz:4\n"),
    (CONFIG, KEYS, EXPECTED),
    (RECURSIVE, RECURSIVE_KEYS, RECURSIVE_TRACE),
    (widget(r"""for v in BUFFER CURSOR MARK RBUFFER LBUFFER KEYMAP WIDGET WIDGETFUNC KEYS LASTWIDGET \
         NUMERIC PENDING KEYS_QUEUED_COUNT CONTEXT PREBUFFER ZLE_STATE REGION_ACTIVE CUTBUFFER; do
 print -r -- "$v:${(tP)v}:${(P)v}" >>log
done
print -r -- "paste:${#zle_bracketed_paste}:${(t)zle_bracketed_paste}" >>log"""), (b'abc\x12',), """BUFFER:scalar-local-special:abc
CURSOR:integer-local-special:3
MARK:integer-local-special:0
RBUFFER:scalar-local-special:
LBUFFER:scalar-local-special:abc
KEYMAP:scalar-local-readonly-special:main
WIDGET:scalar-local-readonly-special:probe
WIDGETFUNC:scalar-local-readonly-special:test_widget
KEYS:scalar-local-readonly-special:\x12
LASTWIDGET:scalar-local-readonly-special:self-insert
NUMERIC::
PENDING:integer-local-readonly-special:0
KEYS_QUEUED_COUNT:integer-local-readonly-special:0
CONTEXT:scalar-local-readonly-special:start
PREBUFFER:scalar-local-readonly-special:
ZLE_STATE:scalar-local-readonly-special:globalhistory insert
REGION_ACTIVE:integer-local-special:0
CUTBUFFER:scalar-local-special:
paste:2:array
"""),
    (widget(r"""zle .backward-char -n 2
print -r -- "left:$?:$CURSOR" >>log
zle .forward-char -n -1
print -r -- "negative:$?:$CURSOR" >>log
zle .forward-char -n 0
print -r -- "zero:$?:$CURSOR" >>log
zle .forward-char -n 10
print -r -- "end:$?:$CURSOR" >>log
zle .backward-delete-char -n 2
print -r -- "remove:$?:$CURSOR:$BUFFER" >>log
zle .self-insert -n 3
print -r -- "insert:$?:$CURSOR:$BUFFER" >>log"""), (b'abcdef\x12',), """left:0:4
negative:0:3
zero:0:3
end:0:6
remove:0:4:abcd
insert:0:7:abcd\x12\x12\x12
"""),
    (widget(r"""MARK=1
REGION_ACTIVE=1
print -r -- "region:$MARK:$CURSOR:$REGION_ACTIVE" >>log
zle .copy-region-as-kill
print -r -- "copy:$?:$CUTBUFFER:$REGION_ACTIVE" >>log
zle .kill-region
print -r -- "kill:$?:$BUFFER:$CURSOR:$MARK:$CUTBUFFER" >>log
zle .yank
print -r -- "yank:$?:$BUFFER:$CURSOR:$MARK:$CUTBUFFER" >>log"""), (b'abc\x12',), """region:1:3:1
copy:0:bc:1
kill:0:a:1:1:bc
yank:0:abc:3:1:bc
"""),
    (widget(r"""MARK=-4
print -r -- "$MARK" >>log
MARK=99
print -r -- "$MARK" >>log
BUFFER="a"
print -r -- "$CURSOR:$MARK" >>log
MARK=0
LBUFFER=def
print -r -- "$CURSOR:$MARK" >>log
zle .exchange-point-and-mark
print -r -- "$?:$CURSOR:$MARK" >>log"""), (b'abc\x12',), """0
3
1:3
3:0
0:0:3
"""),
    (widget(r"""BUFFER=$'abcd\nx\nabcdefgh'
CURSOR=13
zle up-line
print -r -- "step:$?:$CURSOR" >>log
zle up-line
print -r -- "step:$?:$CURSOR" >>log
zle up-line
print -r -- "step:$?:$CURSOR" >>log
zle down-line -n 2
print -r -- "step:$?:$CURSOR" >>log
zle down-line
print -r -- "step:$?:$CURSOR" >>log"""), (b'abc\x12',), """step:0:6
step:0:4
step:1:0
step:0:13
step:1:13
"""),
    (widget(r"""print -r -- "n1:$+NUMERIC:$NUMERIC" >>log
NUMERIC=3
print -r -- "n2:$+NUMERIC:$NUMERIC" >>log
zle .backward-char
print -r -- "n3:$?:$CURSOR:$NUMERIC" >>log
zle .forward-char -N
print -r -- "n4:$?:$CURSOR:$NUMERIC" >>log
zle .forward-char -n 2
print -r -- "n5:$?:$CURSOR:$NUMERIC" >>log
unset NUMERIC
print -r -- "n6:$+NUMERIC:$NUMERIC" >>log"""), (b'abcdef\x12',), """n1:0:
n2:1:3
n3:0:3:3
n4:0:4:3
n5:0:6:3
n6:0:
"""),
    (widget(r"""zle .forward-char
print -r -- "end:$?:$CURSOR" >>log
zle .backward-char -n 30
print -r -- "left:$?:$CURSOR" >>log
zle .backward-char
print -r -- "start:$?:$CURSOR" >>log
zle .delete-char -n 4
print -r -- "delete:$?:$CURSOR:$BUFFER" >>log
zle .backward-delete-char
print -r -- "back:$?:$CURSOR:$BUFFER" >>log
zle .up-line
print -r -- "up:$?:$CURSOR" >>log
zle .down-line
print -r -- "down:$?:$CURSOR" >>log"""), (b'abc\x12',), """end:0:3
left:0:0
start:0:0
delete:1:3:abc
back:0:2:ab
up:1:0
down:1:0
"""),
    (widget(r"""zle -U ''
print -r -- "empty:$?:$KEYS_QUEUED_COUNT" >>log
zle -U 2>/dev/null
print -r -- "missing:$?" >>log
zle -U a b 2>/dev/null
print -r -- "extra:$?:$KEYS_QUEUED_COUNT" >>log
zle -U -- ''
print -r -- "dash:$?:$KEYS_QUEUED_COUNT" >>log"""), (b'abc\x12',), """empty:0:0
missing:1
extra:1:0
dash:0:0
"""),
    (widget(r"""zle .backward-char -f wrong 2>/dev/null
print -r -- "unknown:$?:$CURSOR:$LASTWIDGET" >>log
zle .backward-char -f nolast
print -r -- "move:$?:$CURSOR:$LASTWIDGET" >>log
zle .forward-char -K vicmd
print -r -- "move:$?:$CURSOR:$KEYMAP:$LASTWIDGET" >>log
zle .forward-char -n 0
print -r -- "move:$?:$CURSOR:$LASTWIDGET" >>log"""), (b'abc\x12',), """unknown:1:3:self-insert
move:0:2:self-insert
move:0:3:main:.forward-char
move:0:3:.forward-char
"""),
    (widget(r"""MARK=1
CURSOR=2
zle .set-mark-command
print -r -- "mark:$?:$MARK:$REGION_ACTIVE" >>log
CURSOR=0
zle .exchange-point-and-mark
print -r -- "exchange:$?:$MARK:$CURSOR:$REGION_ACTIVE" >>log
zle .deactivate-region
print -r -- "deactivate:$?:$MARK:$CURSOR:$REGION_ACTIVE" >>log
CUTBUFFER=word
zle .yank
print -r -- "yank:$?:$MARK:$CURSOR:$BUFFER:$REGION_ACTIVE:$YANK_ACTIVE:$YANK_START:$YANK_END" >>log
zle .kill-whole-line
print -r -- "kill:$?:$MARK:$CURSOR:$BUFFER:$CUTBUFFER" >>log"""), (b'abc\x12',), """mark:0:2:1
exchange:0:0:2:1
deactivate:0:0:2:0
yank:0:2:6:abwordc:0:1:2:6
kill:0:0:0::abwordc
"""),
    (widget(r"""BUFFER="abc"
CURSOR=2
zle .down-line
print -r -- "down:$?:$CURSOR" >>log
zle .up-line
print -r -- "up:$?:$CURSOR" >>log
zle .backward-char
print -r -- "back:$?:$CURSOR" >>log
zle .down-line
print -r -- "down:$?:$CURSOR" >>log
BUFFER=$'abc\ndef\nhij'
CURSOR=7
zle .up-line -n 3
print -r -- "up3:$?:$CURSOR" >>log
zle .down-line -n 3
print -r -- "down3:$?:$CURSOR" >>log"""), (b'abc\x12',), """down:1:2
up:1:0
back:0:0
down:1:0
up3:2:0
down3:1:8
"""),
    (START + r"""inner() {
  print -r -- "in:$WIDGET:$WIDGETFUNC:$KEYMAP:$LASTWIDGET:$#:$*:$+NUMERIC:$NUMERIC" >>log
  return 7
}
outer() {
  print -r -- "outer:$WIDGET:$WIDGETFUNC:$KEYMAP:$LASTWIDGET" >>log
  zle kid -w -n 3 -K vicmd -- aa bb
  print -r -- "out1:$?:$WIDGET:$WIDGETFUNC:$KEYMAP:$LASTWIDGET:$+NUMERIC" >>log
  zle kid -f nolast -- hi
  print -r -- "out2:$?:$WIDGET:$WIDGETFUNC:$KEYMAP:$LASTWIDGET" >>log
  zle .backward-char -n 2 -f nolast
  print -r -- "move:$?:$CURSOR:$LASTWIDGET" >>log
  zle kid -K missing 2>/dev/null
  print -r -- "bad:$?:$KEYMAP:$LASTWIDGET" >>log
  BUFFER=':'
  zle .accept-line
}
zle -N kid inner
zle -N parent outer
bindkey '^R' parent
""", (b'abc\x12',), """outer:parent:outer:main:self-insert
in:kid:inner:vicmd:self-insert:2:aa bb:1:3
out1:7:parent:outer:main:kid:0
in:parent:outer:main:kid:1:hi:0:
out2:7:parent:outer:main:kid
move:0:1:kid
bad:1:main:kid
"""),
    (START + SHOW + r"""add() {
  zle -U 'end'
  zle -U 'start'
  print -r -- "queue:$?:$KEYS_QUEUED_COUNT:$BUFFER" >>log
}
zle -N add
bindkey '^R' add
""", (b'abc\x12\x14',), """queue:0:8:abc
show:abcstartend:11:self-insert:main
"""),
    (START + SHOW + r"""bindkey -N alt emacs
bindkey -A alt main
bindkey -s ax 'OK'
bindkey -s a 'A'
""", (b'ax\x14', b'ab\x14'), """show:OK:2:self-insert:main
show:Ab:2:self-insert:main
"""),
    (START + SHOW, (b'abc\x1b[200~xy\x1b[201~\x14', b'\x1b[200~first\nsecond\x1b[201~\x14'), """show:abcxy:5:bracketed-paste:main
show:first
second:12:bracketed-paste:main
"""),
    (START + SHOW + r"""begin() {
 print -r -- "begin:$WIDGET:$LASTWIDGET:$KEYMAP:$CURSOR:$BUFFER" >>log
}
done_edit() {
 print -r -- "finish:$WIDGET:$LASTWIDGET:$KEYMAP:$CURSOR:$BUFFER" >>log
}
zle -N zle-line-init begin
zle -N zle-line-finish done_edit
""", (b'ab\x14', b':\r'), """begin:zle-line-init:accept-line:main:0:
show:ab:2:self-insert:main
finish:zle-line-finish:show:main:1::
begin:zle-line-init:zle-line-finish:main:0:
finish:zle-line-finish:accept-line:main:1::
begin:zle-line-init:zle-line-finish:main:0:
finish:zle-line-finish:accept-line:main:6:exit 0
"""),
    (START + SHOW + r"""bindkey -r '^R'
bindkey -r 'q'
""", (b'aqb\x12\x14',), """show:ab:2:undefined-key:main
"""),
    (START + r"""select_map() { print -r -- "select:$1:$KEYMAP:$WIDGET" >>log }
inner() { print -r -- "inner:$WIDGET:$KEYMAP:$1" >>log }
outer() {
  zle kid -w -K viins -- a
  print -r -- "after:$?:$WIDGET:$KEYMAP:$LASTWIDGET" >>log
  zle kid -K main -- b
  print -r -- "after:$?:$WIDGET:$KEYMAP:$LASTWIDGET" >>log
  BUFFER=':'
  zle .accept-line
}
zle -N kid inner
zle -N parent outer
zle -N zle-keymap-select select_map
bindkey '^R' parent
""", (b'abc\x12',), """select:main:viins:zle-keymap-select
inner:kid:viins:a
select:viins:main:zle-keymap-select
after:0:parent:main:zle-keymap-select
inner:parent:main:b
after:0:parent:main:kid
"""),
    (START + SHOW + r"""swap() {
  bindkey '^R' show
  LBUFFER+='done'
}
zle -N swap
bindkey '^R' swap
""", (b'abc\x12\x14', b'abc\x12'), """show:abcdone:7:swap:main
show:abc:3:self-insert:main
"""),
    (START + r"""NUMERIC=9
inner() {
 print -r -- "before:$+NUMERIC:$NUMERIC" >>log
 NUMERIC=2
 zle .backward-char
 print -r -- "after:$+NUMERIC:$NUMERIC:$CURSOR" >>log
}
outer(){
 print -r -- "initial:$+NUMERIC:$NUMERIC:${(t)NUMERIC}" >>log
 NUMERIC+=3
 zle kid
 print -r -- "shared:$+NUMERIC:$NUMERIC" >>log
 zle kid -N
 print -r -- "local:$+NUMERIC:$NUMERIC" >>log
 unset NUMERIC
 print -r -- "reset:$+NUMERIC:$NUMERIC:${(t)NUMERIC}" >>log
 BUFFER='print -r -- "end:$+NUMERIC:$NUMERIC" >>log'
 zle .accept-line
}
zle -N kid inner
zle -N probe outer
bindkey '^R' probe
""", (b'abcdef\x12',), """initial:0::
before:1:4
after:1:2:4
shared:1:2
before:0:
after:1:2:2
local:1:2
reset:0::
end:1:9
"""),
    (START + SHOW + r"""push() {
  zle -U 'tail'
  zle -U $'head\030'
  print -r -- "$KEYS_QUEUED_COUNT" >>log
}
mid() {
  print -r -- "mid:$BUFFER:$KEYS_QUEUED_COUNT" >>log
  zle -U 'mid'
}
zle -N push
zle -N mid
bindkey '^R' push '^X' mid
""", (b'abc\x12\x14',), """9
mid:abchead:4
show:abcheadmidtail:14:self-insert:main
"""),
    (START + SHOW, (b'x\x1b[200~ab\x14c\rde\x1b[201~\x14',), """show:xab\x14c
de:8:bracketed-paste:main
"""),
    (START + SHOW + r"""bindkey -s ax 'match'
bindkey -s a 'A'
bindkey -s b 'B'
bindkey -s '^R' 'ab'
""", (b'\x12\x14', b'aab\x14', b'axab\x14'), """show:AB:2:self-insert:main
show:AAB:3:self-insert:main
show:mAtchAB:7:self-insert:main
"""),
    (widget(r"""zle .yank
print -r -- "empty:$?:$CURSOR:$BUFFER:$YANK_ACTIVE" >>log
for n in -2 0 1 2; do
 BUFFER=abc
 CURSOR=1
 CUTBUFFER=yz
 MARK=3
 REGION_ACTIVE=1
 zle .yank -n $n
 print -r -- "insert:$n:$?:$CURSOR:$MARK:$BUFFER:$YANK_ACTIVE:$YANK_START:$YANK_END:$REGION_ACTIVE" >>log
 zle .backward-char
 print -r -- "back:$CURSOR:$MARK:$YANK_ACTIVE:$YANK_START:$YANK_END:$REGION_ACTIVE" >>log
done"""), (b'abc\x12',), """empty:1:3:abc:1
insert:-2:1:1:3:abc:1:0:0:1
back:0:3:0:0:0:1
insert:0:0:1:1:abc:1:1:0:1
back:0:1:0:1:0:1
insert:1:0:3:1:ayzbc:1:1:3:0
back:2:1:0:1:3:0
insert:2:0:5:1:ayzyzbc:1:1:5:0
back:4:1:0:1:5:0
"""),
    (widget(r"""BUFFER='hi.zsh    foo/bar_x  | echo? y'
CURSOR=0
for name in forward-word backward-word emacs-forward-word emacs-backward-word; do
 for n in 1 1 1 1 1; do
  zle .$name
  print -r -- "$name:$?:$CURSOR" >>log
 done
done
print -r -- "chars:$WORDCHARS" >>log"""), (b'abc\x12',), """forward-word:0:10
forward-word:0:23
forward-word:0:29
forward-word:0:30
forward-word:0:30
backward-word:0:29
backward-word:0:23
backward-word:0:10
backward-word:0:0
backward-word:0:0
emacs-forward-word:0:6
emacs-forward-word:0:19
emacs-forward-word:0:28
emacs-forward-word:0:30
emacs-forward-word:0:30
emacs-backward-word:0:29
emacs-backward-word:0:23
emacs-backward-word:0:10
emacs-backward-word:0:0
emacs-backward-word:0:0
chars:*?_-.[]~=/&;!#$%^(){}<>
"""),
    (widget(r"""for name in beginning-of-line end-of-line; do
 for n in -2 -1 0 1 2 3; do
   BUFFER=$'abc\ndef\nghi'
   CURSOR=5
   zle .$name -n $n
   print -r -- "$name:$n:$?:$CURSOR" >>log
 done
done"""), (b'abc\x12',), """beginning-of-line:-2:0:11
beginning-of-line:-1:0:7
beginning-of-line:0:0:5
beginning-of-line:1:0:4
beginning-of-line:2:0:0
beginning-of-line:3:0:0
end-of-line:-2:0:0
end-of-line:-1:0:4
end-of-line:0:0:5
end-of-line:1:0:7
end-of-line:2:0:11
end-of-line:3:0:11
"""),
    (widget(r"""CURSOR=1
MARK=3
zle .kill-region
print -r -- "k:$?:$BUFFER:$CUTBUFFER:$CURSOR:$MARK" >>log
zle .yank
print -r -- "y:$?:$BUFFER:$CURSOR:$YANK_START:$YANK_END" >>log
zle .backward-delete-char -n 2
print -r -- "d:$?:$BUFFER:$CURSOR" >>log"""), (b'a\xc3\xa9\xf0\x9f\x90\x9az\x12',), """k:0:az:é🐚:1:1
y:0:aé🐚z:3:1:3
d:0:az:1
""", UTF8_LOCALE),
    (widget(r"""BUFFER='a-b/c.d:f g'
for spec in '' - -/ -/.; do
 WORDCHARS=$spec
 CURSOR=0
 zle .forward-word
 print -r -- "$WORDCHARS:$?:$CURSOR" >>log
 zle .backward-word
 print -r -- "back:$?:$CURSOR" >>log
done"""), (b'abc\x12',), """:0:2
back:0:0
-:0:4
back:0:0
-/:0:6
back:0:0
-/.:0:8
back:0:0
"""),
    (widget(r"""BUFFER='abc def ghi'
CURSOR=3
zle .kill-word
print -r -- "word:$?:$CURSOR:$BUFFER:$CUTBUFFER" >>log
zle .backward-kill-word
print -r -- "back:$?:$CURSOR:$BUFFER:$CUTBUFFER" >>log
zle .kill-line
print -r -- "line:$?:$CURSOR:$BUFFER:$CUTBUFFER" >>log
zle .yank
print -r -- "replay:$?:$CURSOR:$BUFFER:$CUTBUFFER" >>log"""), (b'abc\x12',), """word:0:3:abc ghi: def
back:0:0: ghi:abc def
line:0:0::abc def ghi
replay:0:11:abc def ghi:abc def ghi
"""),
    (widget(r"""BUFFER=abc
CURSOR=1
MARK=1
zle .self-insert
print -r -- "ins:$?:$CURSOR:$MARK" >>log
REGION_ACTIVE=1
MARK=0
zle .self-insert
print -r -- "second:$?:$CURSOR:$MARK:$REGION_ACTIVE:$BUFFER" >>log
zle .exchange-point-and-mark
print -r -- "exchange:$?:$CURSOR:$MARK:$REGION_ACTIVE" >>log"""), (b'abc\x12',), """ins:0:2:1
second:0:3:0:0:a\x12\x12bc
exchange:0:0:3:1
"""),
    (START + SHOW + r"""change() {
 zle -K alt
 print -r -- "change:$?:$KEYMAP:$BUFFER" >>log
}
resume() {
 print -r -- "resume:$WIDGET:$KEYMAP:$LASTWIDGET:$BUFFER:$CURSOR" >>log
 zle -K main
 zle show
}
zle -N change
zle -N resume
bindkey '^R' change
bindkey -N alt
bindkey -M alt '^T' resume
""", (b'ab\x12xyz\x14', b'ab\x12x\x14'), """change:0:alt:ab
resume:resume:alt:undefined-key:ab:2
show:ab:2:undefined-key:main
change:0:alt:ab
resume:resume:alt:undefined-key:ab:2
show:ab:2:undefined-key:main
"""),
    (START + SHOW, (b'abcdef\x1b3\x02\x14', b'abc\x1b3x\x14', b'abcdef\x1b2\x7f\x14'), """show:abcdef:3:backward-char:main
show:abcxxx:6:self-insert:main
show:abcd:4:backward-delete-char:main
"""),
    (START + SHOW + r"""change() {
 zle -K alt
 print -r -- "change:$?:$KEYMAP:$BUFFER" >>log
}
resume() {
 print -r -- "resume:$WIDGET:$KEYMAP:$LASTWIDGET:$BUFFER:$CURSOR" >>log
 zle -K main
 zle show
}
zle -N change
zle -N resume
bindkey '^R' change
bindkey -N alt emacs
bindkey -M alt '^T' resume
replace() {
 bindkey -N alt
 bindkey -M alt '^T' resume
 print -r -- "replace:$KEYMAP" >>log
}
zle -N replace
bindkey -M alt 'x' replace
""", (b'ab\x12xy\x14',), """change:0:alt:ab
replace:alt
resume:resume:alt:undefined-key:ab:2
show:ab:2:undefined-key:main
"""),
    (widget(r"""print -r -- "$BUFFER:$CURSOR:$MARK" >>log
CURSOR=2
print -r -- "$LBUFFER:$RBUFFER:$CURSOR" >>log
LBUFFER+='é'
RBUFFER+='終'
print -r -- "$BUFFER:$CURSOR" >>log
CURSOR=1
BUFFER='象牙'
print -r -- "$BUFFER:$LBUFFER:$RBUFFER:$CURSOR" >>log"""), (b'a\xc3\xa9\xf0\x9f\x90\x9az\x12',), """aé🐚z:4:0
aé:🐚z:2
aéé🐚z終:3
象牙:象:牙:1
""", UTF8_LOCALE),
    (START + SHOW + r"""say() {
  zle -M 2>/dev/null
  print -r -- "missing:$?" >>log
  zle -M a b 2>/dev/null
  print -r -- "extra:$?" >>log
  zle -M -- ZLE_notice_here
  LBUFFER+=after
}
zle -N say
bindkey '^R' say
""", ((b"before\x12", b"ZLE_notice_here"), b"\x14"), """missing:1
extra:1
show:beforeafter:11:say:main
"""),
    (START + SHOW + r"""say() {
  zle -R ZLE_status_here ZLE_first ZLE_second
  LBUFFER+=after
}
zle -N say
bindkey '^R' say
""", ((b"before\x12", b"ZLE_second"), b"\x14"), "show:beforeafter:11:say:main\n"),
    (widget(r"""BUFFER=$'abcdef\nx\nabcdef'
CURSOR=13
for name in up-line down-line up-line up-line up-line down-line down-line down-line; do
  zle .$name
  print -r -- "$name:$?:$CURSOR" >>log
done
CURSOR=8
zle .up-line -n -1
print -r -- "negative:$?:$CURSOR" >>log
CURSOR=12
zle .up-line -n 0
print -r -- "zero:$?:$CURSOR" >>log
zle .up-line -n 10
print -r -- "high:$?:$CURSOR" >>log
zle .down-line -n 10
print -r -- "low:$?:$CURSOR" >>log"""), (b'abc\x12',), """up-line:0:8
down-line:0:13
up-line:0:8
up-line:0:4
up-line:1:0
down-line:0:8
down-line:0:13
down-line:1:13
negative:0:13
zero:0:13
high:8:0
low:8:9
"""),
    (widget(r"""for v in YANK_ACTIVE YANK_START YANK_END REGION_ACTIVE PENDING KEYS_QUEUED_COUNT \
         ZLE_RECURSIVE BUFFERLINES PREDISPLAY POSTDISPLAY WIDGETSTYLE PREFIX SUFFIX KEYMAP; do
 print -r -- "$v:${(tP)v}:${(P)v}" >>log
done
for n in -7 3 2 1 0; do
 REGION_ACTIVE=$n
 YANK_START=$n
 YANK_END=$n
 print -r -- "$n:$REGION_ACTIVE:$YANK_START:$YANK_END" >>log
done"""), (b'abc\x12',), """YANK_ACTIVE:integer-local-readonly-special:0
YANK_START:integer-local-special:0
YANK_END:integer-local-special:0
REGION_ACTIVE:integer-local-special:0
PENDING:integer-local-readonly-special:0
KEYS_QUEUED_COUNT:integer-local-readonly-special:0
ZLE_RECURSIVE:integer-local-readonly-special:0
BUFFERLINES:integer-local-readonly-special:1
PREDISPLAY:scalar-local-special:
POSTDISPLAY:scalar-local-special:
WIDGETSTYLE:scalar-local-readonly-special:
PREFIX::
SUFFIX::
KEYMAP:scalar-local-readonly-special:main
-7:1:-7:-7
3:1:3:3
2:1:2:2
1:1:1:1
0:0:0:0
"""),
    (START + SHOW + r"""change() {
 zle -K alt
 print -r -- "change:$?:$KEYMAP:$BUFFER" >>log
}
resume() {
 print -r -- "resume:$WIDGET:$KEYMAP:$LASTWIDGET:$BUFFER:$CURSOR" >>log
 zle -K main
 zle show
}
zle -N change
zle -N resume
bindkey '^R' change
bindkey -N alt emacs
bindkey -M alt -s xy 'ok' xyz 'ok2'
bindkey -M alt -rp x
bindkey -M alt '^T' resume
""", (b'ab\x12xyz\x14', b'ab\x12x\x14'), """change:0:alt:ab
resume:resume:alt:self-insert:abxyz:5
show:abxyz:5:self-insert:main
change:0:alt:ab
resume:resume:alt:self-insert:abx:3
show:abx:3:self-insert:main
"""),
    (widget(r"""for flag in kill yank yankbefore vichange nolast something; do
 zle -f $flag 2>/dev/null
 print -r -- "flag:$flag:$?:$YANK_ACTIVE" >>log
done
zle -f 2>/dev/null
print -r -- "empty:$?" >>log
zle -f yank kill
print -r -- "multi:$?:$YANK_ACTIVE" >>log"""), (b'abc\x12',), """flag:kill:0:0
flag:yank:0:0
flag:yankbefore:0:0
flag:vichange:0:0
flag:nolast:1:0
flag:something:1:0
empty:1
multi:0:0
"""),
    (START + SHOW + r"""PREDISPLAY=mine
POSTDISPLAY=own
decorate(){
 print -r -- "initial:$PREDISPLAY:$POSTDISPLAY:$BUFFER:$CURSOR:$BUFFERLINES" >>log
 PREDISPLAY=first
 PREDISPLAY+='_'
 POSTDISPLAY=last
 POSTDISPLAY+='_'
 zle -R
 print -r -- "set:$PREDISPLAY:$POSTDISPLAY:$BUFFER:$CURSOR:$BUFFERLINES" >>log
}
more(){
 print -r -- "more:$PREDISPLAY:$POSTDISPLAY:$BUFFER:$CURSOR:$BUFFERLINES" >>log
 BUFFER='print -r -- "outside:$PREDISPLAY:$POSTDISPLAY" >>log'
 zle .accept-line
}
zle -N decorate
zle -N more
bindkey '^R' decorate '^P' more
""", ((b'abc\x12', b'last_'), b'd\x10', b'x\x10'), """initial:::abc:3:1
set:first_:last_:abc:3:1
more:first_:last_:abcd:4:1
outside:mine:own
more:::x:1:1
outside:mine:own
"""),
    (widget(r"""BUFFER=$'a\nb\nc'
print -r -- "new:$BUFFERLINES" >>log
zle -R
print -r -- "refresh:$BUFFERLINES" >>log
PREDISPLAY=$'first\n'
POSTDISPLAY=$'\nlast'
zle -R
print -r -- "extra:$BUFFERLINES:$CURSOR" >>log
BUFFER=''
zle -R
print -r -- "empty:$BUFFERLINES:$CURSOR" >>log"""), (b'abc\x12',), """new:1
refresh:3
extra:5:3
empty:3:0
"""),
    (START + SHOW + r"""pending(){
 print -r -- "pending:$PENDING:$KEYS_QUEUED_COUNT" >>log
 zle -U 'xy'
 print -r -- "more:$PENDING:$KEYS_QUEUED_COUNT" >>log
}
zle -N pending
bindkey '^R' pending
""", (b'abc\x12xyz\x14',), """pending:4:0
more:4:2
show:abcxyxyz:8:self-insert:main
"""),
    (START + SHOW + r"""cut(){
 zle .backward-kill-word
 print -r -- "cut:$BUFFER:$CUTBUFFER:$YANK_ACTIVE" >>log
}
nothing(){ print -r -- "none:$YANK_ACTIVE" >>log }
zle -N cut
zle -N nothing
bindkey '^R' cut '^P' nothing
""", (b'aa bb cc\x12\x12\x14', b'aa bb cc\x12\x10\x12\x14'), """cut:aa bb :cc:0
cut:aa :bb :0
show:aa :3:cut:main
cut:aa bb :cc:0
none:0
cut:aa :bb :0
show:aa :3:cut:main
"""),
    (START + SHOW + r"""y(){
 CUTBUFFER=xx
 zle .yank
 print -r -- "during:$YANK_ACTIVE:$YANK_START:$YANK_END" >>log
}
nothing(){ print -r -- "none:$YANK_ACTIVE:$YANK_START:$YANK_END" >>log }
zle -N y
zle -N nothing
bindkey '^R' y '^P' nothing
""", (b'z\x12\x10\x10\x14', b'\x10\x14'), """during:1:1:3
none:0:1:3
none:0:1:3
show:zxx:3:nothing:main
none:0:0:0
show::0:nothing:main
"""),
    (START + SHOW + r"""flag() {
 CUTBUFFER='hello'
 YANK_START=1
 YANK_END=3
 zle -f $mode kill
 print -r -- "flag:$?:$YANK_ACTIVE" >>log
}
after() {
 print -r -- "after:$YANK_ACTIVE:$YANK_START:$YANK_END" >>log
 zle .backward-kill-word
 print -r -- "cut:$?:$BUFFER:$CUTBUFFER:$YANK_ACTIVE" >>log
 mode=yankbefore
 zle show
}
mode=yank
zle -N flag
zle -N after
bindkey '^R' flag '^P' after
""", (b"abc\x12\x10", b"def\x12\x10"), """flag:0:0
after:2:1:3
cut:0::abchello:0
show::0:.backward-kill-word:main
flag:0:0
after:1:1:3
cut:0::defhello:0
show::0:.backward-kill-word:main
"""),
    (VI_CHANGE, (b'ab\x122v3.\x14',), """start:0:vicmd
change:0:change:v:vicmd:1:ab:1:2
repeat:0:2:aXb:1
change:0:change:v:vicmd:2:aXb:1:3
show:aXXb:3:change:vicmd
"""),
    (VI_CHANGE.replace(" '.' replay", ""), (b'ab\x12v..\x14',), """start:0:vicmd
change:0:change:v:vicmd:1:ab:0:
change:0:change:v:vicmd:2:aXb:0:
change:0:change:v:vicmd:3:aXXb:0:
show:aXXXb:4:change:vicmd
"""),
    (VI_CHANGE.replace("LBUFFER+=X", "LBUFFER+=X\n bindkey -M vicmd v backward-char"), (b'abc\x12v.\x14',), """start:0:vicmd
change:0:change:v:vicmd:2:abc:0:
repeat:0:3:abXc:1
show:abXc:2:backward-char:vicmd
"""),
    (VI_CHANGE.replace(" LBUFFER+=X", " LBUFFER+=X\n zle .vi-insert")
     .replace("bindkey '^R' start", "bindkey '^R' start '^P' vi-cmd-mode"), (b'ab\x12vgo\x10.\x14',), """start:0:vicmd
change:0:change:v:vicmd:1:ab:0:
repeat:0:3:aXgob:4
change:0:change:v:vicmd:3:aXgob:0:
show:aXgXgoob:5:vi-cmd-mode:vicmd
"""),
    (VI_CHANGE, (b'ab\x12v\x14', b'cd\x12.\x14'), """start:0:vicmd
change:0:change:v:vicmd:1:ab:0:
show:aXb:2:change:vicmd
start:0:vicmd
repeat:0:1:cd:1
change:0:change:v:vicmd:1:cd:0:
show:cXd:2:change:vicmd
"""),
    (VI_CHANGE + "bindkey '^N' change '^P' replay\n", (b'abc\x0e\x10\x14',), """change:0:change:\x0e:main:3:abc:0:
repeat:1:4:abcX:0
show:abcX:4:replay:main
"""),
)


def exercise(binary, home, config, keys_to_send, expected, locale='C', reference=False):
    recursive = config.startswith(RECURSIVE_INPUT)
    gated = any(isinstance(keys, DuringCallback) for keys in keys_to_send)
    if gated or config == DESCRIPTORS:
        os.mkfifo(home / "gate")
    (home / "config").write_text(config)
    env = {"PATH": "/usr/bin:/bin", "HOME": str(home), "LC_ALL": locale, "PS1": "INIT> "}
    if "LOCPATH" in os.environ:
        env["LOCPATH"] = os.environ["LOCPATH"]
    with patch.dict(os.environ, env, clear=True):
        session = Session(binary, str(home), cwd=str(home), shell_args=("--dialect=zsh",),
                          controlling_terminal=recursive or gated or config in (RESTORE_INPUT, READ_INPUT),
                          prompt_vars=True, reference_args=("-f", "-i") if reference else None)
    log = home / "log"

    def wait_for_editor(marker, start=0, timeout=4):
        session.wait_for(marker, start=start, timeout=timeout)
        offset = session.output.index(marker, start)
        if recursive or (config == RECURSIVE and not reference):
            session.wait_for(b"\x1b[?2004h", start=offset)
        elif not reference and config not in (DESCRIPTORS, READY_PAIR, NO_HANDLER):
            # precmd runs before raw mode. Descriptor callbacks signal within an active edit.
            session.wait_for(PROMPT_INPUT_START, start=offset)

    try:
        session.wait_for(b"INIT> " if reference else PROMPT_INPUT_START, timeout=12)
        session.write(b"source ./config\r")
        try:
            wait_for_editor(b"READY-1")
        finally:
            # Keep the writer open until the handler reads the data. Otherwise Linux
            # Zsh can also report a hangup in the same notification.
            if config == DESCRIPTORS:
                release_fifo_reader(home / "gate")
        if reference and sys.platform.startswith("linux") and config == CLOSED:
            # Linux Zsh reports POLLNVAL. macOS Zsh and cjsh keep the registration.
            session.wait_for(b"INVALID-HANDLED")
            expected = "invalid:2:73:nval\nattempts:1\n"
        if recursive:
            modes = termios.tcgetattr(session.master_fd)
        count = 1
        for keys in keys_to_send:
            start = len(session.output)
            if isinstance(keys, tuple):
                data, message = keys
                session.write(data)
                session.wait_for(message, start=start, timeout=6)
                continue
            if isinstance(keys, DuringCallback):
                with open(open_fifo_writer(home / "gate"), "wb", buffering=0) as gate:
                    flags = termios.tcgetattr(session.master_fd)[3]
                    session.write(keys)
                    gate.write(b"\n")
                if flags & (termios.ECHO | termios.ICANON):
                    raise AssertionError("The callback enabled echo or canonical input.")
                if not flags & termios.ISIG:
                    raise AssertionError("The callback disabled terminal signals.")
            else:
                session.write(keys)
            if keys == b"b\x1b":
                session.wait_for(b"map:vicmd:main", start=start, timeout=6)
            else:
                count += 1
                wait_for_editor(f"READY-{count}".encode(), start=start, timeout=8)
                if recursive:
                    if modes != termios.tcgetattr(session.master_fd) or modes[3] & (termios.ECHO | termios.ICANON):
                        raise AssertionError("The recursive edit changed the terminal mode.")
        session.write(b"exit 0\r")
        deadline = time.monotonic() + 8
        while session.process.poll() is None and time.monotonic() < deadline:
            session.pump()
        if session.process.wait(timeout=1) != 0:
            raise AssertionError("The editor did not exit successfully.")
        got = log.read_text()
        if got != expected:
            difference = "".join(difflib.unified_diff(expected.splitlines(True), got.splitlines(True)))
            raise AssertionError(f"Unexpected widget trace for {binary}\n{difference}")
    except (AssertionError, subprocess.TimeoutExpired) as error:
        trace = log.read_text() if log.exists() else ""
        raise AssertionError(f"{binary} failed\n{str(error)[-800:]}\n{trace}") from error
    finally:
        session.close()
    return len(expected.splitlines())


def main(binary):
    if UTF8_LOCALE == "C":
        sys.exit("The widget tests need the locale C.UTF-8 or en_US.UTF-8. 'locale -a' lists neither.")
    checks = 0
    with tempfile.TemporaryDirectory(prefix="cjsh-widgets-") as tmp:
        checks += exercise(binary, Path(tmp).resolve(), RESTORE_INPUT, (b"j\x12",),
                           "show:j:1:self-insert:main\n")
    for case in WIDGET_CASES:
        if reference := os.environ.get("CJSH_ZSH_REFERENCE"):
            with tempfile.TemporaryDirectory(prefix="cjsh-widgets-ref-") as tmp:
                checks += exercise(reference, Path(tmp).resolve(), *case, reference=True)
        with tempfile.TemporaryDirectory(prefix="cjsh-widgets-") as tmp:
            checks += exercise(binary, Path(tmp).resolve(), *case)
    print(f"CJSH_TEST_COUNTS passed={checks} failed=0 skipped=0")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
