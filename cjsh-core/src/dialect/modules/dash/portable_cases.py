# portable_cases.py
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


"""Exercise lookup and builtin errors with controlled files, limits and signals."""

CASES = {
    "path builtin marker diagnostic": (
        'PATH=%builtin; missing_program; echo $?; PATH=%builtin:%builtin; exec missing_program'
    ),
    "path absent diagnostic": 'unset PATH; exec nonexistent_command',
    "path embedded interpreter": (
        r'printf "#!/missing_interpreter\n" >prog; chmod 755 prog; PATH=.; exec prog'
    ),
    "path directory diagnostic": 'mkdir localcmd; PATH=.; exec localcmd',
    "path directory loop diagnostic": 'ln -s self self; PATH=self:; exec not_there',
    "path command default absent": 'PATH=; command -pV cjsh_no_such_command; echo $?',
    "path builtin first priority": 'PATH=%builtin:.; type echo; command -v printf',
    "path external before builtin": ': >echo; chmod 755 echo; PATH=.:%builtin; type echo; command -v echo',
    "path hash display": (
        ': >a; : >b; chmod 755 a b; PATH=missing:.:; hash a b; hash; type b; '
        'PATH=missing::.; hash a b; hash; type b'
    ),
    "path readonly prefix": (
        'mkdir p; echo "fn() { :; }" >p/fn; PATH=p%func; readonly v; v=4 fn; echo after'
    ),
    "path hash invalid option": 'hash -rz; echo rc=$?',
    "path hash absent definition": 'mkdir p; echo : >p/f; PATH=p%func; hash f; echo rc=$?',
    "signal empty operand": 'kill -s ""; echo $?; trap : ""; echo $?',
    "signal list names": (
        'kill -l >names; read first <names; echo "first=$first"; grep "^TERM$" names; rm names'
    ),
    "ulimit listing": (
        'ulimit -c 0; ulimit -Sa >limits; echo rc=$?; grep "^coredump(blocks)" limits; '
        'rm limits; ulimit -Hc'
    ),
    "ulimit soft above hard": 'ulimit -c 0; ulimit -Sc unlimited; echo "$?"; ulimit -c',
    "local export visibility": (
        'f() { local v=private a=ok; export a; export -p >listing; grep "^export [av]=" listing; '
        'rm listing; }; f'
    ),
    "read prompt escaped remainder": r"""IFS=: read -p hello v <<'EOF'
a:\q
EOF
echo "<$v>" """,
    "read invalid identifier diagnostic": "read bad-name <<'EOF'\ntext\nEOF\necho rc=$?",
    "pwd invalid readonly": 'mkdir sub; cd sub; readonly PWD; pwd -P; echo $?',
    "for missing do at EOF": 'for x;',
}
