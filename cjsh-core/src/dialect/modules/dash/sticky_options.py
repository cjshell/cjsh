# sticky_options.py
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

"""Check sticky definitions when a scope changes its selection before it ends."""

from shlex import quote


def check_sticky(check, enabled):
    for target in enabled:
        for last, status, flags, word in (("true", 0, "pf", "probe.*"), ("false", 1, "", "probe.txt")):
            body = ('set -pf; kept() { echo "$-"; echo probe.*; }; '
                    f'cjshopt dialect {target}; {last}')
            forms = {
                "block": f"cjshopt dialect dash {{ {body}; }}",
                "eval": f"cjshopt dialect eval dash {quote(body)}",
                "source": f"echo {quote(body)} >init; cjshopt dialect source dash ./init",
            }
            for form, command in forms.items():
                check(f"capture options in a Dash {form} after selecting {target} and running {last}",
                      f': >probe.txt; {command}; echo $?; kept; echo probe.*',
                      f"{status}\n{flags}\n{word}\nprobe.txt\n")

    check("discard every earlier selection in a failed Dash block",
          'cjshopt dialect dash { set -p; first() { echo "first=$-"; }; '
          'cjshopt dialect dash --sticky; set +p; set -f; second() { echo "second=$-"; }; '
          'cjshopt dialect dash; false; }; first; second', "first=\nsecond=\n")
    check("preserve a successful inner selection when the outer scope fails",
          'cjshopt dialect dash { set -p; outer() { echo "outer=$-"; }; '
          'cjshopt dialect dash { set -f; inner() { echo "inner=$-"; }; cjshopt dialect dash; }; '
          'cjshopt dialect dash; false; }; outer; inner', "outer=\ninner=f\n")
    check("preserve an outer selection when the inner scope fails",
          'cjshopt dialect dash { set -p; outer() { echo "outer=$-"; }; cjshopt dialect dash; '
          'cjshopt dialect dash { set -f; inner() { echo "inner=$-"; }; cjshopt dialect dash; false; }; '
          'true; }; outer; inner', "outer=p\ninner=\n")

    # A command substitution starts another scope. Read the exported values from a direct child.
    exported = ('printenv SHELLOPTS >opts; read -r value <opts; [ "$SHELLOPTS" = "$value" ]; echo $?; '
                'printenv BASHOPTS >opts; read -r value <opts; [ "$BASHOPTS" = "$value" ]; echo $?')
    if "bash" in enabled and "zsh" in enabled:
        for label, body in (
            ("localoptions", "setopt localoptions; cjshopt dialect bash; "
                             "export SHELLOPTS BASHOPTS; set -f; shopt -s nullglob"),
            ("trace", "cjshopt dialect bash; export SHELLOPTS BASHOPTS; set -x"),
        ):
            check(f"refresh Bash exports when a Zsh function restores {label}",
                  f"cjshopt dialect zsh; f() {{ {body}; }}; f 2>/dev/null; {exported}",
                  "0\n0\n")
    if "bash" in enabled:
        check("refresh Bash exports when GLOBIGNORE changes dotglob after Dash",
              f"cjshopt dialect bash; export SHELLOPTS BASHOPTS; GLOBIGNORE=x; {exported}; "
              f"unset GLOBIGNORE; {exported}", "0\n0\n0\n0\n")
