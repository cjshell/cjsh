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

# CJ's Shell (cjsh)&ensp;[![Version](https://img.shields.io/github/v/release/cjshell/cjsh?label=version)](https://github.com/cjshell/cjsh/releases/latest)&ensp;[![Tests](https://img.shields.io/github/actions/workflow/status/cjshell/cjsh/ci.yml?label=tests)](https://github.com/cjshell/cjsh/actions/workflows/ci.yml)&ensp;[![Documentation](https://img.shields.io/badge/documentation-online-blue)](https://cjshell.github.io/cjsh/)

cjsh combines POSIX shell scripting with fuzzy completion, syntax highlighting, multiline editing, and searchable history. One binary includes the shell and its editor.

[![A tour of cjsh: completion, abbreviations, spelling correction, multiline editing, history search, the command palette, and prompt styling](docs/src/cjsh_recording.svg)](https://cjshell.github.io/cjsh/)

## Why cjsh?

- **Four dialects.** Run native cjsh scripts or select POSIX mode with `--posix`. Use `--dialect` to try experimental support for `bash` (5.3) or `zsh`.
- **Compatibility.** The yash suite tests POSIX behavior. Oils also tests shell extensions. A separate check compares Bash mode with Bash 5.3 on the same scripts.
- **Performance.** Benchmarks compare native cjsh with Bash, Zsh, and fish across 12 noninteractive tasks. Each ratio includes startup. [See all timings and raw samples](https://cjshell.github.io/cjsh/reference/language-compatibility/#measured-results).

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

- [Contributing](CONTRIBUTING.md), [developer tools](tools/README.md), and [testing](tests/README.md)
- [Security policy](SECURITY.md) and private reporting. `--secure` does not provide a sandbox.
- [MIT license](LICENSE) and [third-party notices](THIRD_PARTY_NOTICES)
