<!--
  README.md

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2026 Caden Finley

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

# CJ's Shell (cjsh) [![Version](https://img.shields.io/github/v/release/cjshell/cjsh?label=version)](https://github.com/cjshell/cjsh/releases/latest) [![Tests](https://img.shields.io/github/actions/workflow/status/cjshell/cjsh/ci.yml?label=tests)](https://github.com/cjshell/cjsh/actions/workflows/ci.yml) [![Documentation](https://img.shields.io/badge/documentation-online-blue)](https://cjshell.github.io/cjsh/)

<p align="center">
  <a href="https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results"><img src="https://img.shields.io/endpoint?url=https://cjshell.github.io/cjsh/metrics/posix.json" alt="POSIX mode on yash"></a>&ensp;
  <a href="https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results"><img src="https://img.shields.io/endpoint?url=https://cjshell.github.io/cjsh/metrics/bash.json" alt="Bash mode on Oils"></a>&ensp;
  <a href="https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results"><img src="https://img.shields.io/endpoint?url=https://cjshell.github.io/cjsh/metrics/native.json" alt="Native mode on Oils"></a>&ensp;
  <a href="https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results"><img src="https://img.shields.io/endpoint?url=https://cjshell.github.io/cjsh/metrics/bash-match.json" alt="Bash mode matches Bash 5.3 stdout and exit status"></a>
  <br>
  <a href="https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results"><img src="https://img.shields.io/endpoint?url=https://cjshell.github.io/cjsh/metrics/vs-bash.json" alt="Native cjsh speedup vs Bash across 12 tasks"></a>&ensp;
  <a href="https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results"><img src="https://img.shields.io/endpoint?url=https://cjshell.github.io/cjsh/metrics/vs-zsh.json" alt="Native cjsh speedup vs Zsh across 12 tasks"></a>&ensp;
  <a href="https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results"><img src="https://img.shields.io/endpoint?url=https://cjshell.github.io/cjsh/metrics/vs-dash.json" alt="Native cjsh speedup vs dash across 12 tasks"></a>&ensp;
  <a href="https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results"><img src="https://img.shields.io/endpoint?url=https://cjshell.github.io/cjsh/metrics/vs-fish.json" alt="Native cjsh speedup vs fish across 12 tasks"></a>
</p>

cjsh combines POSIX shell scripting with fuzzy completion, syntax highlighting, multiline editing, and searchable history. One binary includes the shell and its editor.

[![cjsh expands a Git abbreviation, suggests a correction, and indents a loop](docs/src/cjsh_recording.svg)](https://cjshell.github.io/cjsh/)

## Why cjsh?

- **Six dialects.** Run native cjsh scripts or select POSIX mode with `--posix`. Use `--dialect` to try experimental support for `bash` (5.3), `dash`, `ksh93`, or `zsh`.
- **Compatibility.** The yash suite tests POSIX behavior. Oils also tests shell extensions. A separate check compares Bash mode with Bash 5.3 on the same scripts.
- **Performance.** The badges compare native cjsh with Bash, Zsh, dash, and fish across 12 noninteractive tasks. Each ratio includes startup. [See all timings and raw samples](https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results).

[Try cjsh in your browser](https://cjshell.github.io/cjsh/playground/) · [Quick start](https://cjshell.github.io/cjsh/how-to/quick-start/) · [Test results](https://cjshell.github.io/cjsh/reference/language-compatibility/#conformance-tests)

## Install

Use Homebrew on macOS or Linux.

```sh
brew install cjshell/tap/cjsh
cjsh
```

You can also [download a release](https://github.com/cjshell/cjsh/releases/latest),
[install a Linux package](https://cjshell.github.io/cjsh/how-to/install/#package-managers),
or [build from source](https://cjshell.github.io/cjsh/how-to/install/#build-from-source).

## Project

- [Contributing](CONTRIBUTING.md) and [testing](tests/README.md)
- [Security policy](SECURITY.md) and private reporting. `--secure` does not provide a sandbox.
- [MIT license](LICENSE) and [third-party notices](THIRD_PARTY_NOTICES)
