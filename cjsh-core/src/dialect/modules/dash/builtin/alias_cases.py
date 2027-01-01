# alias_cases.py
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


"""Compare alias names, listing order, and removal options with Dash."""

CASES = {
    "alias grammar loop in": "alias forx='for x ' i='in 0' in='in 1' for='in 2'\nforx i a; do echo $x; done\nforx in a; do echo $x; done\nforx for a; do echo $x; done",
    "alias grammar loop do": "alias f='for x in 1; ' for=do\nf for echo $x; done",
    "alias grammar loop implicit": "alias f='for x ' for='; do'\nset value\nf for echo $x; done",
    "alias grammar case in": "alias c='case a ' case='in a) :'\nc case X; echo A; esac",
    "alias grammar case valid": "alias c='case a ' token='in a) :'\nc token X; echo A; esac",
    "alias grammar keyword operand": "alias show='echo ' for=X\nshow for",
    "alias grammar quoted keyword": """alias f='for x ' for='; do'\nf "for" echo $x; done""",
    "alias grammar function timing": """alias e=:\nf() { alias e=echo; echo "$(e ok)"; }\nf""",
    "alias grammar function first": """f() { alias e=echo; echo "$(e ok)"; }\nf""",
    "alias grammar fresh line": "x=$(alias false=:\nfalse)",
    "alias grammar double quotes": """alias echo=')'\nf() { printf '<%s>\\n' "$(echo x)"; }\nunalias echo\nf""",
    "alias grammar nested": """alias e='echo from_alias'\nf() { echo "$(echo "$(e inner)")"; }\nunalias e\nf""",
    "alias grammar backquote": """alias e='echo from_alias'\nf() { echo "`e outer`"; }\nunalias e\nf""",
    "alias grammar in parameter": """alias e='echo from_alias'\nf() { echo "${v-$(e inner)}"; }\nunalias e\nf""",
    "alias grammar here document": """alias e='echo from_alias'\nf() {\ncat <<END\n$(e here)\nEND\n}\nunalias e\nf""",
    "alias grammar quoted document": """alias e='echo from_alias'\nf() {\ncat <<'END'\n$(e here)\nEND\n}\nunalias e\nf""",
    "alias grammar eval": """alias e='echo first'\nf() { alias e='echo second'; eval 'echo "$(e x)"'; }\nf""",
    "alias grammar quoted escape": """alias e='echo hi'\nf() { echo "\\$(e ok)"; }\nf""",
    "alias grammar list command": """alias e='echo hi'\nf() { unalias e; e preserved; }\nf""",
    "alias grammar active": """alias f='echo $(f)'\nf""",
    "alias extra operands in order": "alias x=first x x=second x; echo $?",
    "alias extra equals": "alias x==value y=a=b '+=plus' 'x+=other'; alias",
    "alias extra no name": "alias = =x=y ''; echo $?; alias",
    "alias extra flags as names": "alias -p=cmd --=dash -=hyphen; alias -- - -p; echo $?",
    "alias extra assignment after query": "alias x=one x missing z=value z; echo $?; alias",
    "alias extra bucket order": "alias a=1 A=2 ab=3 z=4 AA=5 1=6 -=7 +a=8 _=9; alias",
    "alias extra repeated removal": "alias x=first y=second; unalias x x y; echo $?; alias",
    "alias extra clear before invalid option": "alias x=first; unalias -az; echo $?; alias",
    "alias extra grouped option": "alias x=first; unalias -aa; echo $?; alias",
    "alias extra option after operand": "alias x=first -a=second y=third; unalias x -a; echo $?; alias",
    "alias extra single dash": "alias -=first; unalias -; echo $?; alias",
    "alias extra literal dash": "alias -=first; unalias -- -; echo $?; alias",
    "alias extra assignment removal": "alias x=first; unalias x=first; echo $?; alias",
    "alias extra blank removal": "unalias ''; echo $?",
    "alias extra set after failed query": "alias =x a=1 b=2; echo $?; alias",
    "alias extra colliding names": "alias N=x u=y; alias; alias N=z; alias; unalias N; alias N=x; alias",
    "alias extra names across resize": "alias N=x u=y a=a b=b c=c d=d e=e f=f g=g h=h i=i j=j k=k l=l m=m n=n o=o; alias",
    "alias extra multibyte names": "alias å=1 é=2 ü=3 n=x; alias",
    "alias extra clear before next option": "alias x=1; unalias -a -z; echo $?; alias",
    "alias extra invalid before clear": "alias x=1; unalias -za; echo $?; alias",
    "alias extra long option": "unalias --help; echo $?",
    "alias extra double dash literal": "alias x=1; unalias -- -a; echo $?; alias",
    "alias extra equals name": "alias ==one '=x=two'; alias = '=x'; echo $?",
    "alias extra help": "alias --help; echo $?",
    "alias extra tilde with colon": "alias a=~:~; alias a",
    "alias extra glob": "touch a=b; alias a=*; alias a",
    "alias extra command prefix": "v='echo hi'; command alias a=$v; command alias a",
    "alias extra variable assignment": "v=old; v=new alias a=$v; alias a; echo $v",
    "alias extra empty eval": "alias empty=; alias empty; empty() { echo ok; }; eval 'empty'",
    "alias extra recursive": "alias echo='echo alias:'\necho value",
    "alias extra trailing space": "alias a='echo ' b=word\na b",
    "alias extra separate commands": "alias a='echo new'; a; echo $?",
    "alias extra command lookup": "command alias bogus; echo $?; command unalias bogus; echo $?",
    "alias extra closed output": "alias x=1; alias x >&-; echo $?",
}
