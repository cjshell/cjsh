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

# Developer tools

This directory holds the scripts that configure and check a local `cjsh` development environment.

| Path | Purpose |
| --- | --- |
| `dev-setup.sh` | Check or install build, lint, sanitizer, conformance, and documentation tools by profile. |
| `setup-conformance.sh` | Clone the pinned Oils and yash checkouts from [PINS](../tests/conformance/PINS) and compile the `yash` harness. |
| `ci.sh` | Run the local CI checks: release build, tooling unit tests, LLVM 23 lint, and CTest. |
| `demos/record.py` | Record animated terminal demo SVGs for documentation using a private `tmux` session. |

## Quick commands

Check what your machine already has:

```sh
bash tools/dev-setup.sh --check
```

Install core build tools (C/C++ compiler, CMake, Ninja, Python 3, Git, and `ccache`):

```sh
bash tools/dev-setup.sh --core
```

Install the full local CI toolchain (core, LLVM 23 lint, sanitizers, conformance suites, and docs):

```sh
bash tools/dev-setup.sh --all
```

Preview commands without changing your system:

```sh
bash tools/dev-setup.sh --all --dry-run
```

Prepare only the pinned conformance suites:

```sh
sh tools/setup-conformance.sh
```

Run full local CI checks after setup:

```sh
bash tools/ci.sh
```

## Dev Container alternative

To avoid installing system packages on your host, open this repository in a Dev Container or GitHub Codespace.
The configuration in [.devcontainer/devcontainer.json](../.devcontainer/devcontainer.json) uses Ubuntu 24.04 with LLVM 23, Clang sanitizers, and automatic conformance provisioning.

## Other repository scripts

- [tests/lint.py](../tests/lint.py), [tests/coverage.py](../tests/coverage.py), and benchmark drivers remain in [tests/](../tests/README.md).
- Release packaging, copyright updates, and playground container scripts remain in `.github/scripts/`.
