<!--
  dash.md

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2027 Caden Finley

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
-->

# Dash compatibility

Release builds omit Dash by default. Configure with `cmake --preset release -DCJSH_DIALECTS=all` to include it.
Use `cjsh --dialect dash script` for scripts that target Dash 0.5.12.
The default build starts in native `cjsh` mode. Both `--posix` and the name `sh` still select the POSIX dialect.
The Dash module uses the cjsh parser and execution engine. You can use the module without a separate Dash installation.

```sh
cjsh --dialect dash -c 'echo "$((2 + 3))"'
cjsh -c 'cjshopt dialect dash; cjshopt dialect status'
cjsh -c 'cjshopt dialect eval dash "echo ready"; cjshopt dialect status'
cjsh -c 'cjshopt dialect dash { echo ready; }; cjshopt dialect status'
```

## Local variables

In Dash, `local NAME` inherits the visible value. An assignment changes the local value until the function returns.
The following script prints `<outer>` twice. The POSIX dialect prints `<>` on the first line.

```sh
v=outer
f() {
    local v
    printf '<%s>\n' "$v"
    v=inner
}
f
printf '<%s>\n' "$v"
```

## Options and syntax

- Use `local -` to restore shell options on return. The dot command uses the caller's positional parameters.
- Use `echo -n` to omit the newline. Dash interprets backslash escapes without `-e`.
- Use `$(...)` for command substitution and `$((...))` for arithmetic.
  The reference version treats `$'text'` as a literal dollar sign followed by quoted text.
- Dash parses a command list inside backquotes. It counts lines from the start of that list for syntax errors.
- Use `set -o` to list options. Dash rejects `pipefail` and uses the last pipeline command's status.
- The interactive shell reads the file that `ENV` names. A session switch reads no startup files.

## Tested version

The [Dash module guide](https://github.com/cjshell/cjsh/blob/master/cjsh-core/src/dialect/modules/dash/README.md) lists the reference tests and their limits.
The module targets the tested version. Other versions can accept different syntax and options.
