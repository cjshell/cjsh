# path_markers.py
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

"""Compare PATH components that select functions, builtins, or external commands."""

CASES = {}
FUNCTION = r"""mkdir p q
printf '%s\n' 'echo "load:$#:$1:$v"' 'v=loaded' 'f() { echo "function:$#:$1:$v"; }' >p/f
ln -s /bin/false q/f
set -- outer
v=original
"""
BUILTIN = "mkdir p q; ln -s /bin/false p/echo; ln -s /bin/true q/echo; "
SEARCH = "PATH=p%func:q:/bin; "
ORDER = "PATH=p:%builtin:/bin; "
UNSYNCHRONIZED_PIPELINE = FUNCTION + SEARCH + 'echo top | f hi; echo "rc=$?:$v"; hash; type f'

for label, path in (
    ("function", "p%func:q:/bin"),
    ("function suffix", "p%funcother:q:/bin"),
    ("first executable", "q:p%func:/bin"),
    ("two functions", "missing%func:p%func:q:/bin"),
    ("empty marker", "p%:q:/bin"),
    ("unknown", "p%other:q:/bin"),
    ("abbreviation", "p%f:q:/bin"),
    ("upper case", "p%FUNC:q:/bin"),
    ("builtin suffix", "p%builtin:q:/bin"),
    ("absolute", "$PWD/p%func:q:/bin"),
    ("trailing slash", "p/%func:q:/bin"),
):
    CASES[f"path marker {label}"] = (
        FUNCTION + f'PATH={path}; f one; echo "first=$?:$v"; f two; echo "next=$?:$v"; hash'
    )

for label, command in (
    ("type", "type f f"),
    ("command v", "command -v f"),
    ("command V", "command -V f"),
    ("command call", "command f hi"),
    ("bypass", "f hi; command f other; echo bypass=$?; hash; type f"),
    ("hash reset", "command f; hash -r; f second"),
    ("default path", "command -p f hi"),
    ("default type", "command -p -V f"),
    ("default check", "command -p -v f"),
    ("first stage", "f hi | sed s/^/pipe:/"),
    # Synchronize both stages through a file written by the loaded function.
    ("last stage",
     "printf '%s\\n' 'f() { echo \"function:$#:$1:$v\"; : >ready; }' >>p/f; "
     "(while [ ! -f ready ]; do :; done; echo top) | f hi"),
    ("pipeline assignment", "v=prefix f hi | sed s/^/pipe:/"),
    ("pipeline path", "PATH=/bin f hi | sed s/^/pipe:/"),
    ("quoted pipeline", '"f" hi | sed s/^/pipe:/'),
    ("variable pipeline", 'cmd=f; "$cmd" hi | sed s/^/pipe:/'),
    ("pipeline expansion", 'f "$(echo hi)" | sed s/^/pipe:/'),
    ("pipeline redirect", "f hi >out | cat; sed s/^/file:/ out"),
    ("pipeline failed redirect", "f hi <absent | cat"),
    ("background", "f hi & wait $!"),
    ("group", "(f hi)"),
    ("substitution", 'x=$(f hi); echo "x=$x"'),
    ("prefix", "v=prefix f hi"),
    ("prefix redirect", "v=prefix f hi >out; echo content; cat out"),
    ("redirect", "f hi >out; echo content; cat out"),
    ("failed redirect", "f hi >absent/out"),
    ("type redirect", "type f >/dev/null"),
    ("skip", "false && f hi"),
    ("source", ". f"),
    ("reload", "f hi; unset -f f; f ho"),
    ("persist", "f hi; PATH=q:/bin; f ho"),
    ("defined", "f() { echo prior; }; f hi"),
    ("exec", "exec f"),
    ("command prefix", "v=local command f hi"),
    ("function scope", "outer() { local v=local; f child; echo v=$v; }; outer argument"),
    ("trace", "set -x; f hi; set +x"),
):
    CASES[f"path autoload {label}"] = (
        FUNCTION + SEARCH + command + '; echo "rc=$?:$v"; hash; type f'
    )
CASES["path autoload temporary search"] = (
    FUNCTION + 'PATH=p%func:q:/bin f hi; echo "rc=$?:$v"; hash; type f'
)
CASES["path autoload explicit hash"] = (
    "mkdir p; echo 'f() { echo loaded; }' >p/f; PATH=p%func:/bin; "
    'hash f; echo "$?"; hash; type f; f'
)
CASES["path autoload current directory"] = (
    "echo 'f() { echo loaded; }' >f; PATH=%func:/bin; f; type f; hash"
)
CASES["path autoload side effect"] = (
    "mkdir p; echo 'f() { echo from-file; }; g() { echo auxiliary; }' >p/f; "
    "PATH=p%func:/bin; f; g; hash; type f g"
)

for label, command in (
    ("type", "type f"),
    ("query", "command -v f"),
    ("call", "f"),
    ("tested", "f || echo fail"),
    ("pipeline", "f | cat"),
    ("bypass", "command f"),
    ("exec", "exec f"),
    ("hash", "hash f"),
    ("source", ". f"),
):
    CASES[f"path invalid function {label}"] = (
        "mkdir p q; echo 'echo oops; v=changed; wrong() { echo wrong; }' >p/f; "
        "ln -s /bin/true q/f; " + SEARCH + command + '; echo "rc=$?:$v"; hash'
    )

for label, path in (
    ("before", "p:%builtin:/bin"),
    ("after", "%builtin:p:/bin"),
    ("first", "p:%builtin:q:/bin"),
    ("abbreviation", "p:%b:/bin"),
    ("suffix", "p:%builtinMORE:/bin"),
    ("prefix", "p:abc%builtin:/bin"),
    ("ignored", "p%builtin:/bin"),
    ("implicit", "p:/bin"),
    ("twice", "p:%builtin:%builtin:/bin"),
    ("missing", "missing:%builtin:q:/bin"),
):
    CASES[f"path builtins {label}"] = (
        BUILTIN + f'PATH={path}; type echo; echo hello; printf "rc=%s\\n" "$?"; hash'
    )
for label, command in (
    ("call", "echo hello"),
    ("type", "type echo; type echo"),
    ("describe", "command -V echo"),
    ("query", "command -v echo"),
    ("prefix", "command echo hello"),
    ("default prefix", "command -p echo hello"),
    ("default describe", "command -pV echo"),
    ("hash", "hash echo; type echo"),
    ("pipeline", "echo hello | cat"),
    ("background", "echo hi & wait $!"),
    ("redirect", "echo hi >out; cat out"),
    ("function", r'echo() { printf "fn\n"; }; echo hi; command echo hello'),
    ("temporary builtin", "PATH=/bin echo hi"),
    ("temporary external", "PATH=q:%builtin:/bin echo hi"),
    ("temporary redirect", "PATH=/bin echo hi >out; cat out"),
    ("temporary pipeline", "PATH=/bin echo hi | cat"),
    ("temporary argument", "v=foo echo hi"),
    ("reset", "echo hi; PATH=p:/bin; echo next"),
    ("replacement", "echo hi; rm p/echo; echo hello"),
):
    CASES[f"path precedence {label}"] = (
        BUILTIN + ORDER + command + r'''; printf "rc=%s\n" "$?"; hash'''
    )
CASES["path precedence temporary search"] = (
    BUILTIN + r'''PATH=p:%builtin:/bin echo hello; printf "rc=%s\n" "$?"; hash'''
)
CASES["path precedence protected names"] = (
    'mkdir p; for n in read echo test printf true false cd pwd local kill jobs umask type '
    'alias bg chdir command export hash wait unalias "[" getopts ulimit fg; '
    'do ln -s /bin/true "p/$n"; done; ' + ORDER +
    'type read echo test printf true false cd pwd local kill jobs umask type alias bg '
    'chdir command export hash wait unalias "[" getopts ulimit fg; hash'
)
CASES["path precedence non executable"] = (
    "mkdir p; : >p/echo; " + ORDER + "echo hello; type echo; hash"
)
for label, path in (("default", "p%func:/bin"), ("explicit", "p%func:%builtin:/bin")):
    CASES[f"path function builtin {label}"] = (
        '''mkdir p; echo 'echo() { printf func; }' >p/echo; '''
        f'''PATH={path}; echo hello; printf ":%s\\n" "$?"; type echo; hash'''
    )

for label, path in (
    ("empty", ""), ("current", ":/bin"), ("dot", ".:/bin"), ("trailing", "/bin:"),
    ("tagged", "%other:/bin"), ("unknown", "p%other:/bin"), ("function", "p%func:/bin"),
    ("builtin", "p%builtin:/bin"), ("function suffix", "p%funcother:/bin"),
    ("builtin suffix", "p%builtins:/bin"), ("embedded", "p%other%func:/bin"),
):
    CASES[f"path directory {label}"] = (
        "mkdir p%other p%func p%builtin; ln -s /bin/true zcmd; "
        "for n in p%other p%func p%builtin; do ln -s /bin/false $n/zcmd; done; "
        f"PATH={path}; type zcmd; command -v zcmd; zcmd; echo rc=$?; hash"
    )
    CASES[f"path source {label}"] = (
        "mkdir p 'p%other'; echo 'echo p' >p/f; echo 'echo literal' >p%other/f; "
        f"echo 'echo dot' >f; PATH={path}; . f; echo rc=$?"
    )
CASES["path CDPATH literal percent"] = "mkdir -p 'p%other/f'; CDPATH=p%other; cd f; pwd"

for label, command in (
    ("builtin", "PATH=/bin true"),
    ("external", "PATH=/bin cat /dev/null"),
    ("same", 'PATH="$PATH" printf hi'),
    ("function", 'PATH="$PATH" f'),
    ("missing", "PATH=/bin no_such"),
    ("inspection", 'PATH="$PATH" hash'),
    ("update", 'PATH="$PATH" hash cat'),
    ("persistent", "PATH=/bin :"),
    ("background", "PATH=/bin true & wait $!"),
    ("literal pipeline", "grep -q x </dev/null | cat"),
    ("quoted pipeline", '"grep" -q x </dev/null | cat'),
    ("variable pipeline", 'cmd=grep; "$cmd" -q x </dev/null | cat'),
    ("external pipeline", """v=temp sh -c 'echo "$v"' | cat"""),
    ("builtin pipeline", 'v=temp export -p | grep "^export v="'),
    ("special pipeline", """v=temp eval 'echo "$v"' | cat"""),
    ("regular pipeline", """v=temp command eval 'echo "$v"' | cat"""),
    ("function pipeline", "v=temp f | cat"),
    ("function background", "v=temp f & wait $!"),
    ("function redirect", "v=temp f >out; cat out"),
    ("function bypass", "cat() { echo fn; }; command cat /dev/null"),
):
    CASES[f"path binding {label}"] = (
        'v=orig; f() { echo "value=$v"; }; hash uname; ' + command + '; echo "rc=$?:$v"; hash'
    )

for label, command in (
    ("background", "v=prefix f & wait $!"),
    ("arguments", "v=prefix f hi & wait $!"),
    ("pipeline", 'cmd=f; v=prefix "$cmd" arg | cat'),
    ("redirect", "v=prefix f hi >out & wait $!; cat out"),
    ("local", "outer() { local v=local; v=temp f hi & wait $!; }; outer"),
):
    CASES[f"path binding auto {label}"] = (
        FUNCTION + SEARCH + command + '; echo "rc=$?:$v"; hash'
    )

for label, command in (
    ("after cd", "cd d; f; echo status=$?; hash"),
    ("inspect after cd", "cd d; type f; hash; f; hash"),
    ("query after cd", "cd d; command -V f; hash; f; hash"),
    ("hash after cd", "cd d; hash f; hash; f; hash"),
    ("bypass after cd", "cd d; command f; echo s=$?; hash; type f"),
):
    CASES[f"path cache {label}"] = (
        "mkdir -p q d/p; ln -s /bin/false q/f; echo 'f() { echo loaded; }' >d/p/f; "
        "PATH=p%func:$PWD/q:/bin; f; " + command
    )

# A recursive hash can terminate the reference process when it prints an entry.
# Keep those inputs available for strict comparison and check safe completion separately.
REFERENCE_CRASHES = {}
for label, command in (
    ("left to right", "hash cat f; hash"),
    ("right to left", "hash f cat; hash"),
    ("missing before", "hash missing_prog f cat; echo s=$?; hash"),
    ("missing after", "hash cat f missing_prog; echo s=$?; hash"),
    ("replace", "hash cat; hash f cat; hash"),
):
    name = f"path cache {label}"
    script = "mkdir p; echo 'hash; f() { :; }' >p/f; PATH=p%func:/bin; " + command
    if label in ("left to right", "missing after", "replace"):
        REFERENCE_CRASHES[name] = script
    else:
        CASES[name] = script
    for variant, definition in (("reset", "hash -r; "), ("plain", "")):
        CASES[f"{name} {variant}"] = (
            "mkdir p; echo '" + definition + "f() { :; }' >p/f; PATH=p%func:/bin; " + command
        )

for label, definition in (
    ("zero exit", "exit 0"),
    ("error exit", "exit 6"),
    ("zero return", "return 0"),
    ("error return", "return 6"),
    ("false", "false"),
    ("defined return", "f() { echo loaded; }; return 7"),
    ("defined false", "f() { echo loaded; }; false"),
    ("empty", ""),
    ("syntax", "echo before; if then"),
    ("command failure", "missing_cmd"),
):
    for mode, command in (
        ("simple", "f"),
        ("pipeline", "f | echo stage"),
        ("query", "command -v f"),
        ("type", "type f"),
    ):
        CASES[f"path control {label} {mode}"] = (
            f"mkdir p; echo '{definition}' >p/f; PATH=p%func:/bin; {command}; echo after=$?"
        )

for utility in ("echo", "printf"):
    for marker, setup in (
        ("builtin", f"ln -s /bin/false p/{utility}; PATH=p:%builtin:/bin"),
        ("function", f"echo '{utility}() {{ /bin/echo loaded; }}' >p/{utility}; PATH=p%func:%builtin:/bin"),
    ):
        CASES[f"path marker captured {marker} {utility}"] = (
            f'mkdir p; {setup}; x=$({utility} hi); /bin/echo "s=$?:$x"; hash'
        )

for via, invocation in (
    ("command eval", 'command eval "$txt"'),
    ("command source", "command . ./in"),
    ("double command", 'command command eval "$txt"'),
    ("command nested", 'command eval \'. ./in\''),
    ("direct eval", 'eval "$txt"'),
    ("direct source", ". ./in"),
    ("prefix eval", 'v=temporary eval "$txt"'),
    ("prefix command eval", 'v=temporary command eval "$txt"'),
    ("type", "type f"),
    ("hash", "hash f"),
    ("autoload", "f"),
    ("query", "command -v f"),
):
    for mode in ("top", "function"):
        for label, body in (
            ("inherit", 'local v; echo "got=$v"; v=new; echo "end=$v"'),
            ("set", 'local v=inner; echo "got=$v"'),
            ("no local", 'v=updated; echo "got=$v"'),
            ("local options", 'local -; set -f; echo "opt=$-"'),
            ("bad", 'local bad-x=1; echo ran'),
            ("mixed", 'local v=inner; export v; printenv v; u=updated; export u'),
            ("special", 'local v=inner; readonly v; echo "got=$v"'),
            ("returned", 'local v=inner; return 14; echo after'),
        ):
            text = body
            if via in ("query", "type", "hash", "autoload"):
                text += '; f() { echo "func:$v"; }'
            setup = (f"""mkdir p; txt='{text}'; echo "$txt" >in; cp in p/f; """
                     "PATH=p%func:/bin:/usr/bin; v=outer; u=outer; ")
            after = 'echo "rc=$?:$v:$u:$-"; printenv v || :; printenv u || :'
            command = f"{invocation}; {after}"
            if mode == "function":
                command = f"wrapper() {{ local v=caller; {command}; }}; wrapper; {after}"
            CASES[f"local boundary {via} {mode} {label}"] = setup + command
