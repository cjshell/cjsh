# words.py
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


"""Compare parameter expansion, field boundaries, pattern matching and command substitution."""

CASES = {
    "arithmetic quoted variable single": "x=3; echo $(( '$x' ))",
    "arithmetic quoted empty locale": 'echo $(( $"" ))',
    "arithmetic quoted unmatched": 'echo $(( "2 + 3 ))',
    "arithmetic escaped quote": r'echo $(( \"2\" + 3 ))',
    "arithmetic escaped backtick": r'echo $(( \` + 1 ))',
    "arithmetic escaped backslash": r'echo $(( \\ + 1 ))',
    "arithmetic quoted term": 'echo $(( "1 + 2" * 3 ))',
    "arithmetic quoted variable": 'x="1 + 2"; echo $(( $x * 3 )); echo $(( "$x" * 3 ))',
    "arithmetic quoted single": "echo $(( '2' * 3 ))",
    "arithmetic quoted nested": 'echo "$(( 1 + "2" ))"',
    "arithmetic quoted command": 'echo $(( "$(echo 3)" + 2 ))',
    "arithmetic quoted default": 'echo $(( ${unset:-"42"} + 2 ))',
    "arithmetic escaped digit": r'echo $(( \2 + 3 ))',
    "arithmetic escaped dollar": r'v=1; echo $(( \$v + 2 ))',
    "empty fields star test": 'set -- "" ""; IFS=; echo "<${*:-minus}><${*:+plus}>"',
    "empty fields at test": 'set -- "" ""; IFS=; echo "<${@:-minus}><${@:+plus}>"',
    "empty fields star test unquoted": 'set -- "" ""; IFS=; echo a=${*:-minus} b=${*:+plus}',
    "empty fields at test unquoted": 'set -- "" ""; IFS=; echo a=${@:-minus} b=${@:+plus}',
    "ifs assigned during expansion": r"""unset IFS; x='a:b c'; set -- ${IFS:=:}$x; echo "$#:$IFS"; printf '<%s>\n' "$@" """,
    "ifs assigned in arithmetic": 'IFS=:; set -- $((IFS=3)); echo "$#:<$1>"',
    "ifs replaced before quoted star": r"""IFS=abcdefghijklmnop; set -- A B; printf '<%s>\n' "$((IFS=9223372036854775807))$*" """,
    "positional trim before assignment": (
        'IFS=:; set -- aa bb; a=${@#aa:}; b=${*#aa:}; c="${@#aa:}"; d="${*#aa:}"; '
        'printf \'<%s>\\n\' "$a" "$b" "$c" "$d" '
    ),
    "positional trim before here document": """IFS=:; set -- aa bb; cat <<EOF
<${@#aa:}><${*#aa:}><"${@#aa:}"><"${*#aa:}">
EOF""",
    "ifs assignment and command order": (
        "x='a3b'; i=0; set -- $x$(echo first >>order; printf c3d)$((IFS=3))$((i+=1))"
        '''"$(echo second >>order; printf 'e3f')"; echo "$#:$i"; printf '<%s>' "$@"; cat order'''
    ),
    # Positional parameters and defaults
    "words positional indexes": 'set -- a b c d e f g h i j k; echo "$10:${10}:${11}:${12-default}:${#10}"',
    "words absent positional": 'set --; set -- "$@"; echo "$#"; set -- "<$@>"; echo "$#:$1"',
    "words empty positional": "set -- '' ''; printf '<%s>\\n' \"${@:-default}\" \"${*:-default}\"",
    "words repeated at": "set -- 'a b' '' c; printf '<%s>\\n' pre\"$@\":\"$@\"post",
    "words empty positional fallback": 'set --; printf "<%s>\\n" "${@-a b}" "${*-a b}" "${@+yes}" "${*+yes}"',
    "words positional default": "set -- 'a b' '' c; printf '<%s>\\n' \"${@:-D}\" \"${*:-D}\"",
    "words positional default empty IFS": 'IFS=; set -- "a b" c; printf "<%s>\\n" ${@:-D} ${*:-D} ${@-D}',
    "words positional trimming": 'set -- pre-one pre-two; printf "<%s>\\n" "${@#pre-}" "${*#pre-}"',
    "words positional trimming separator": 'IFS=:; set -- a.c b.c; printf "<%s>\\n" "${@%.c}" "${*%.c}"',
    "words positional shortest edge": 'set -- a b c; printf "<%s>\\n" "${@#a}" "${@%c}" "${@%b}"',
    "words positional longest edge": 'set -- a b c; printf "<%s>\\n" "${@##a}" "${@%%a}" "${@%%b}"',
    "words positional star combined pattern": 'IFS=:; set -- a b c; printf "<%s>\\n" "${*#a:b}" "${*%b:c}"',
    "words positional star separate pattern": 'IFS=:; set -- a b c; printf "<%s>\\n" ${*#a:b} ${*%b:c}',
    "words positional empty trim": 'set --; set -- "${@#a}" "${*%b}"; echo "$#:<$1>:<$2>"',
    "words prefix past quoted bytes": (
        r"""set -- a:b 0123456789; printf '<%s>\n' "${@##a:bcd}" "${@##a*b?}" "${@##a*bx}" "${@##'a:bcd'}" "${@##abc}" """
    ),
    "words suffix past quoted bytes": (
        r"""set -- :a 'b:*' 0123456789; printf '<%s>\n' "${@%a}" "${@%b}" "${@%*z?}" "${@%*b}" "${@%'*b'}" """
    ),
    "words prefix on list": (
        r"""set -- abc 'b:*' def; printf '<%s>\n' "${@##a}" "${@##ab}" "${@%*z}" "${@%:*}" """
    ),
    "words positional assignment": 'IFS=:; set -- "a b" "" c; x="$@"; y=$@; z="$*"; echo "<$x><$y><$z>"',
    "words positional empty IFS": 'IFS=; set -- "a b" "" c; printf "<%s>\\n" $* $@ "$*" "$@"',
    "words positional nounset": 'set -u; set --; echo "<$@><$*>:${#@}:${#*}:${1-default}"',
    "words positional assignment error": 'set --; echo "${1:=fallback}"; echo after',
    "words positional braced assignment error": 'set --; echo "${10=fallback}"; echo after',
    "words star assignment error": 'set --; echo "${*:=fallback}"; echo after',
    "words at assignment error": 'set --; echo "${@:=fallback}"; echo after',
    "words ordinary readonly assignment error": 'readonly x; echo "${x:=fallback}"; echo after',
    "words positional nounset error": 'set -u; echo "$3"; echo after',
    "words nested assignment order": 'unset a b; echo "${a:=${b:=ok}}:$a:$b:${a:=bad}"; echo "$a:$b"',
    "words default skip expansion": 'x=here; echo "${x:-$(echo hidden >seen)}:${y:+$(echo hidden >seen)}"',
    "words default skip error": 'x=here; echo "${x:-${y:?oops}}:${y:+${z:?oops}}"',
    "words default skip bad substitution": 'x=here; echo "${x:-${y:1}}"; echo after',
    "words default literal whitespace": 'unset x; printf "<%s>\\n" L${x:-a b}R L${x:-"a b"}R',
    "words default quoted fragments": 'unset x; v="a b"; printf "<%s>\\n" ${x:-"$v" c} ${x:-a "$v"}',
    "words default expansion assignment": 'unset x; v="a b"; printf "<%s>\\n" ${x:=$v}; echo "<$x>"',
    "words default empty quote": 'set -- ${x:-""} ${x:-} "${x:-}"; echo "$#"; printf "<%s>\\n" "$@"',
    "words default single quotes": """unset x; echo "${x:-'a b'}" ${x:-'a b'}""",
    "words null error message": 'x=; echo "${x?missing}:${x:?bad $x value}"; echo after',
    "words nounset trim": 'set -u; unset x; echo "${x%a}"; echo after',
    "words nounset length": 'set -u; unset x; echo "${#x}"; echo after',
    "words unset length": 'unset x; echo "${#x}:${#1}:${#?}:${#-}"',
    "words ordinary length bytes": 'v="é東"; echo "${#v}:${v#?}:${v%?}"',
    "words UTF-8 locale byte trim": (
        'LC_ALL=C.UTF-8; v="é東"; p="?"; echo "${v##?}|${v%%?}|${v#$p}|${v%$p}"'
    ),
    "words UTF-8 locale ordinary length bytes": 'LC_ALL=C.UTF-8; v="é東"; echo "${#v}:${v#?}:${v%?}"',

    # Splitting in compound words
    "words split mixed separators": 'IFS=" :"; v="  :a : b::c:  "; printf "<%s>\\n" $v',
    "words split mixed fragments": 'IFS=" :"; v="  :a : b::c:  "; printf "<%s>\\n" p:$v:q',
    "words split adjacent expansions": 'IFS=:; x="a:"; y=":b"; printf "<%s>\\n" $x$y "$x"$y $x"$y"',
    "words split quoted empty": 'IFS=:; x="a:"; set -- $x"" ""$x "$x" ""; echo "$#"; printf "<%s>\\n" "$@"',
    "words split space empty": 'x=" a "; set -- $x"" ""$x ""$x""; echo "$#"; printf "<%s>\\n" "$@"',
    "words split adjacent fields": 'IFS=:; set -- a :b; printf "<%s>" $@',
    "words split across an empty field": 'IFS=:; set -- a "" :b; printf "<%s>" $*',
    "words split before leading delimiter": 'IFS=:; set -- "" :b; printf "<%s>" $@',
    "words split across two delimiters": 'IFS=:; set -- a: :b; printf "<%s>" $@',
    "words split positional empty": 'IFS=:; set -- "" a "" b ""; printf "<%s>\\n" $@ $*',
    "words split positional delimiters": 'IFS=:; set -- a: :b :c:; printf "<%s>\\n" L$@R L$*R',
    "words split positional prefix": 'IFS=:; set -- "" a ""; printf "<%s>\\n" L$@R L$*R',
    "words split positional whitespace": 'IFS=" :"; set -- "a: " " :b" " :c: "; printf "<%s>\\n" L$@R L$*R',
    "words split positional default": 'IFS=:; set -- "" a ""; printf "<%s>\\n" ${@:-D} ${*:-D}',
    "words split after unset": 'IFS=:; unset IFS; v="one two:three"; printf "<%s>\\n" $v; set -- a b; echo "$*"',
    "words split arithmetic": 'IFS=3; printf "<%s>\\n" p3q$((33))z3a',
    "words split default operands": 'IFS=:; unset v; printf "<%s>\\n" a:b${v:-c:d}e:f ${v:-"c:d"}',
    "words split command output": 'IFS=:; printf "<%s>\\n" p:q:$(printf ":a::b:"):r',
    "words split substitution whitespace": 'printf "<%s>\\n" p$(printf " a b ")q "$(printf " a b ")"',
    "words split glob after expansion": 'touch aa.bar bb.bar; v="*.bar *.absent"; printf "<%s>\\n" $v "$v"',
    "words split before wildcard": 'touch aXb; IFS="*"; v="a*b"; printf "<%s>\\n" a*b $v',
    "words split multibyte IFS": 'IFS=ç; x="açbã"; set -- $x; printf "<%s>\\n" "$@" "$*"',
    "words UTF-8 locale split multibyte IFS": 'LC_ALL=C.UTF-8; IFS=ç; x="açbã"; set -- $x; printf "<%s>\\n" "$@" "$*"',

    # Trimming and shell patterns
    "words trim glob": 'v=foo/bar/baz; echo "${v#*/}:${v##*/}:${v%/*}:${v%%/*}"',
    "words trim quoted variable": 'v="a*bc"; p="a*"; echo "${v#"$p"}:${v#$p}:${v##$p}"',
    "words trim single quotes": """v='a*bc'; echo "${v#'a*'}:${v#'a'*}" """,
    "words trim command pattern": 'v=abc; echo "${v#$(printf "a*")}:${v##$(printf "a*")}"',
    "words trim escaped bracket": r'''v="[x]z"; echo "${v#\[*\]}:${v#"["*"]"}"''',
    "words trim no match": 'v=abc; echo "${v#}:${v%%}:${v#q*}:${v%[!a-z]}"',
    "words trim special hash": 'set -- a b c; echo "${##}:${#-n}:${#%3}:${###3}"',
    "words pattern escaped expansion": r'''p="a*"; case abc in "$p") echo literal ;; $p) echo match ;; esac''',
    "words pattern negated ranges": 'case b in [^b]) echo caret ;; [!b]) echo bang ;; *) echo other ;; esac',
    "words pattern caret literal": 'case ^ in [^]) echo yes ;; *) echo no ;; esac',
    "words trim caret literal": 'v=baz; echo "${v#[^b]}:${v#[!b]}"',
    "words pattern character class": 'case a5 in [[:alpha:]][[:digit:]]) echo yes ;; *) echo no ;; esac',
    "words pattern standard classes": (
        'case "aB9 " in [[:lower:]][[:upper:]][[:xdigit:]][[:blank:]]) echo yes ;; esac; '
        'case "A7!" in [[:alpha:]][[:digit:]][[:punct:]]) echo yes ;; esac; '
        'case "z!? " in [[:alnum:]][[:graph:]][[:print:]][[:space:]]) echo yes ;; esac; '
        'case "$(printf "\\t")" in [[:cntrl:]]) echo yes ;; esac'
    ),
    "words pattern nonstandard classes": (
        'for v in a _ "a]" "w]" "b]"; do case "$v" in '
        '[[:word:]]) echo "word $v" ;; [[:ascii:]]) echo "ascii $v" ;; '
        '[[:bogus:]]) echo "unknown $v" ;; esac; done'
    ),
    "words pattern collating symbols": (
        'for v in a "a]" ".]" "=]"; do case "$v" in '
        '[[.a.]]) echo "collating $v" ;; [[=a=]]) echo "equivalent $v" ;; esac; done'
    ),
    "words UTF-8 locale bracket bytes": (
        'LC_ALL=C.UTF-8; case é in [é]) echo one ;; [é]?) echo two ;; esac; '
        'case é in [[:alpha:]]) echo alpha ;; [!a]?) echo bytes ;; esac'
    ),
    "words pattern invalid bracket": 'case "[ab" in [ab) echo literal ;; *) echo other ;; esac',
    "words pattern wildcard slash": 'case .a/b in ?a*) echo yes ;; *) echo no ;; esac',
    "words pattern bytes": 'case é in ?) echo one ;; ??) echo two ;; *) echo many ;; esac',
    "words UTF-8 locale pattern bytes": 'LC_ALL=C.UTF-8; case é in ?) echo one ;; ??) echo two ;; *) echo many ;; esac',

    # Pathnames and tilde expansion
    "words glob repeated slashes": 'mkdir -p d/e; echo d//[e]* d/e*//',
    "words glob nested quoted name": 'mkdir "a b"; touch "a b/x" "a b/y"; printf "<%s>\\n" "a b"/[xy]',
    "words glob hidden entries": 'mkdir d; touch d/.a d/.b d/a; printf "<%s>\\n" d/* d/.* d/[.]a d/.?',
    "words glob caret": 'touch a.t b.t c.t ^.t; printf "<%s>\\n" [^b].t [!b].t',
    "words glob caret alone": 'touch a.t ^.t; printf "<%s>\\n" [^].t',
    "words glob bracket literals": 'touch "[one" "[two"; printf "<%s>\\n" [one [t*',
    "words glob nonstandard classes": (
        'touch a.t "a].t" "w].t" "b].t"; '
        'printf "<%s>\\n" [[:word:]].t [[:ascii:]].t [[:bogus:]].t [[.a.]].t [[=a=]].t'
    ),
    "words UTF-8 locale glob bracket bytes": (
        'LC_ALL=C.UTF-8; touch é.x a.x; printf "<%s>\\n" [é].x [é]?.x ?[é].x [[:alpha:]].x'
    ),
    "words glob double star": 'mkdir -p d/sub; touch d/a d/sub/b; printf "<%s>\\n" d/** d/**/*.missing d/**/?',
    "words glob disable and restore": 'touch abc.x; set -f; echo *.x; set +f; echo *.x',
    "words glob digits": 'touch a2 a1 a4 ab; printf "<%s>\\n" a[[:digit:]] a[!0-9]',
    "words glob escaped variable": r"""touch a.x '*.x'; v='\*.x'; printf '<%s>\n' $v \*.x "*.x" *.x""",
    "words glob utf8 bytes": 'touch é.x ab.x; printf "<%s>\\n" ?.x ??.x',
    "words UTF-8 locale glob utf8 bytes": 'LC_ALL=C.UTF-8; touch é.x ab.x; printf "<%s>\\n" ?.x ??.x',
    "words glob redirected": 'touch target-1; echo hi >target-*; cat target-1',
    "words tilde home root": 'HOME=/; printf "<%s>\\n" ~ ~/file ~//file',
    "words tilde home empty": 'HOME=; set -- ~ ~/file; echo "$#:<$1>:<$2>"',
    "words tilde home unset": 'unset HOME; printf "<%s>\\n" ~ ~/file',
    "words tilde home empty assignment": 'HOME=; x=~; export y=~; echo "<$x><$y>"',
    "words tilde home unset assignment": 'unset HOME; x=~/a:~/b; export y=~; echo "<$x><$y>"',
    "words tilde home trailing slash": 'HOME=/home/example/; x=~/a:~/b; printf "<%s>\\n" "$x" ~/c',
    "words tilde home metacharacters": 'HOME="a b/*"; printf "<%s>\\n" ~ ~/"d e"',
    "words tilde assignment": 'HOME=/home/example; x=~/a:~/b; echo "$x"; echo x=~/a:~/b',
    "words tilde local": 'HOME=/home/example; f() { local x=~/a:~/b; echo "$x"; }; f',
    "words tilde declaration": 'HOME=/home/example; export x=~/a:~/b; echo "$x"; readonly y=~/a:~/b; echo "$y"',
    "words tilde default": 'HOME=/home/example; unset v; printf "<%s>\\n" ${v:-~} "${v:-~}"',
    "words tilde special dirs": 'HOME=/home/example; OLDPWD=/prev; printf "<%s>\\n" ~+ ~-',
    "words tilde subject": 'HOME=/home/example; case ~/x in ~/*) echo match ;; *) echo no ;; esac',

    # Substitution and expansion order
    "words substitution blank lines": r'''v=$(printf 'a\n\nb\n\n'); printf '<%s>\n' "$v"''',
    "words substitution NUL and newlines": r'''v=$(printf 'a\0b\n\0\n'); printf '<%s>\n' "$v"''',
    "words substitution stderr": 'x=$(echo err >&2; echo out; exit 7); echo "$?:<$x>"',
    "words substitution status order": 'a=$(printf a; exit 3) b=$(printf b; exit 5); echo "$?:$a:$b"',
    "words substitution prior status": 'false; echo "$(echo "$?"):$?:$(echo "$?")"; echo "$?"',
    "words substitution swallowed exit": 'echo "$(exit 9)"; echo "$?"',
    "words substitution arithmetic status": 'value=$(( $(printf 6; exit 7) + 1 )); echo "$?:$value"',
    "words substitution positional": 'set -- "a b" c; x=$(shift; echo "$#:$1"); echo "$x:$#:$1"',
    "words substitution isolated state": 'x=old; a=$(x=new; set -f; echo "$x:$-"); echo "$a:$x:$-"',
    "words substitution directory": 'mkdir sub; dir=$(cd sub; pwd); echo "${dir##*/}"; test -d sub; echo "$?"',
    "words substitution redirection": 'printf sample >data; v=$(<data); echo "$?:<$v>"',
    "words substitution empty": 'v=$(); echo "$?:<$v>"',
    "words substitution missing command": 'v=$(absent_dash_command); echo "$?:<$v>"',
    "words substitution errexit": 'set -e; v=$(false; echo bad); echo after',
    "words substitution nested assignment": 'a=old; a=$(echo "$a") b=$(echo "$a"); echo "$a:$b"',
    "words substitution escaped dollars": r'''v=word; printf '<%s>\n' "\$(echo $v)" "$(printf '%s' "\$v")"''',
    "words substitution case parentheses": 'echo "$(case x in (x) echo yes ;; (*) echo no ;; esac)"',
}


# Each unquoted fragment uses the final IFS of its word. A quoted star joins immediately.
for label, expression in {
    "assignment before": '${IFS:=:}$x',
    "assignment after": '$x${IFS:=:}',
    "quoted assignment": '$x"${IFS:=:}"',
    "arithmetic after": '$x$((IFS=3))',
    "quoted arithmetic": '$x"$((IFS=3))"',
    "quoted star twice": '"$*"$((IFS=3))"$*"',
    "unquoted at": '$@$((IFS=3))',
    "unquoted star": '$*"$((IFS=3))"',
    "three words": '$x ${IFS:=:} $x',
    "two words": '$x ${IFS:=:}$x',
    "assignment alone": '${IFS:=:} $x',
    "arithmetic alone": '$x "$((IFS=3))" $x',
    "repeated variable": '$x$((IFS=3))$x',
    "literal separators": '$x:${IFS:=:}:"$*"',
    "quoted variable": 'a"$x"${IFS:=:}a',
    "quoted join": '"${IFS:=:}$*"',
    "arithmetic between": '$x$((IFS=3))3$*',
    "indirect expression": '$x$(( $expr ))$x',
}.items():
    CASES["ifs update " + label] = (
        f"unset IFS; expr='IFS=3'; x='a3u:b c'; set -- 'a3x' 'b3y'; set -- {expression}; "
        '''printf '%s:' "$#"; printf '<%s>' "$@"; echo'''
    )

for initial in ("unset IFS", "IFS=:", "IFS=", "IFS=' :'", "IFS=': '"):
    for expression in ('$@', '$*', '"$@"', '"$*"', '${@#D}', '${*#D}'):
        CASES[f"ifs change after {initial} {expression}"] = (
            f"{initial}; set -- x y ''; set -- {expression}$((IFS=3)); "
            '''printf '%s:' "$#"; printf '<%s>' "$@"; echo'''
        )

# A separator group can cross positional parameters within one expansion.
for label, expression in {
    "variables": "$x$y",
    "empty variable": "$x$e$y",
    "empty positional": "$@$y",
    "quoted positional": '"$@"$y',
    "command output": "$x$(printf :b)",
    "command first": "$(printf 'a ')$y",
    "default value": "$x${e:-:b}",
    "mixed whitespace": "$x$z",
    "parameter and literal": "$x:${y}",
    "trim after whitespace": "$x${y#q}",
    "positional and whitespace": "$@$z",
    "two adjacent lists": "$@$*",
}.items():
    CASES["ifs fragment " + label] = (
        "IFS=' :'; x='a '; y=:b; z=' :c'; e=''; set -- a ''; set -- " + expression
        + '''; printf '%s:' "$#"; printf '<%s>' "$@"'''
    )

for label, expression in {
    "quoted then spaces": '"$@"$x',
    "literal between": '"$@"Y$x',
    "empty parameter": '"$@"$v',
    "unset parameter": '"$@"$u',
    "default parameter": '"$@"${u-}$x',
    "alternative parameter": '"$@"${u+yes}$x',
    "second list": '"$@"$*',
    "explicit empty": '"$@"""$v',
    "nested list": '"${u-$@}"$v',
    "trim quoted prefix": '"${@##?}"',
    "trim quoted suffix": '"${@%a*}"',
    "trim quoted pattern": '"${@%\\?}"',
    "trim unset IFS": '${@##??}',
    "trim star unset IFS": '${*%%?}',
}.items():
    CASES["list boundary " + label] = (
        "unset IFS u; set -f; x='a  b'; v=; set -- :a b: ''; set -- " + expression
        + '''; printf '%s:' "$#"; printf '<%s>' "$@"'''
    )

CASES.update({
    "list boundary arithmetic pattern once": (
        '''set -- :a b 1; i=0; printf '<%s>' "${@%$((i+=1))}"; echo "$i"'''
    ),
    "list boundary command pattern once": (
        '''set -- :a b c; printf '<%s>' "${@##$(echo ran >>calls; echo '?')}"; cat calls'''
    ),
    "list boundary assignment pattern once": (
        '''unset x; set -- a:b c:d ef; printf '<%s>' "${@%${x:='*'}}"; echo "$x"'''
    ),
})

for label, pattern in {
    "absent scalar": '${u#x}',
    "absent index": '${3%x}',
    "absent pid": '${!%$((i+=1))}',
    "absent arithmetic": '${u%$((i+=1))}',
    "absent command": '${u%%$(echo executed >&2)}',
    "absent assignment": '${u#${v:=changed}}',
    "absent error": '${u#${v?missing}}',
    "empty arithmetic": '${e%$((i+=1))}',
    "empty command": '${2#$(echo ran >&2)}',
    "empty assignment": '${e##${v:=changed}}',
    "empty fallthrough": '${u##}',
}.items():
    CASES["trim region " + label] = (
        '''unset u v; i=0; e=; set -- a ''; set -- "$@"''' + pattern
        + '''; printf '%s:<%s>:<%s>' "$#" "$i" "${v-absent}"'''
    )

CASES.update({
    "trim region unset nounset": '''unset u; set -u; echo "${u#$(echo ran >&2)}"; echo after''',
    "trim region nested quotes": (
        """set -- :a 1234567890; printf '<%s>' "${@%$(printf '%s' '*b')}" "${@%*b}" """
        """"${@##$(printf '%s' '*b')}" "${@##*b}" """
    ),
    "trim region continued quote": 'set -- a ""; x=; set -- "${@\\\n}"$x; echo "$#"',
    "trim region continued end": 'set -- a ""; x=; set -- "$@\\\n"$x; echo "$#"',
    "trim region continued start": 'set -- a ""; x=; set -- "\\\n$@"$x; echo "$#"',
    "trim region long literal": (
        """x=$(printf '%04096d' 0); set -- : "$x"; set -- "${@##$x}"; printf '%s:%s:%s' "$#" "$1" "${#2}" """
    ),
})
