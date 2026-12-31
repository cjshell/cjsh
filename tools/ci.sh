#!/usr/bin/env bash

# ci.sh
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

set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")/.."

is_llvm23() {
    "$1" --version 2>/dev/null | grep -Eq 'version 23\.'
}

clang_format=""
clang_tidy=""

find_llvm23() {
    if is_llvm23 clang-format && is_llvm23 clang-tidy; then
        clang_format=$(command -v clang-format)
        clang_tidy=$(command -v clang-tidy)
        return 0
    fi
    if is_llvm23 clang-format-23 && is_llvm23 clang-tidy-23; then
        clang_format=$(command -v clang-format-23)
        clang_tidy=$(command -v clang-tidy-23)
        return 0
    fi
    return 1
}

if ! find_llvm23; then
    if command -v brew >/dev/null; then
        llvm=$(brew --prefix llvm@23 2>/dev/null || true)
        if [[ -n $llvm && -d $llvm/bin ]]; then
            export PATH="$llvm/bin:$PATH"
        fi
    fi
    if ! find_llvm23; then
        echo "Install clang-format and clang-tidy from LLVM 23. Run 'bash tools/dev-setup.sh --lint'." >&2
        exit 1
    fi
fi

configure_args=(--preset release -DCJSH_DIALECTS=all)
common=$(git rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)
add_checkout() {
    local option=$1 checkout="${common%/.git}/build/conformance/$2"
    if [[ -n ${!option:-} ]]; then
        configure_args+=("-D$option:PATH=${!option}")
    elif [[ -n $common && -d $checkout ]] &&
        ! grep -qs "^$option:[^=]*=." build/release/CMakeCache.txt; then
        configure_args+=("-D$option:PATH=$checkout")
    fi
}
add_checkout CJSH_OILS_SPEC_DIR oils
add_checkout CJSH_YASH_SRC_DIR yash

build_args=(--preset release)
build_jobs=${CJSH_BUILD_JOBS:-${CMAKE_BUILD_PARALLEL_LEVEL:-}}
if [[ -n $build_jobs ]]; then
    build_args+=(--parallel "$build_jobs")
else
    build_args+=(--parallel)
fi
lint_jobs=${CJSH_LINT_JOBS:-4}
test_jobs=${CJSH_TEST_JOBS:-${CTEST_PARALLEL_LEVEL:-4}}

cmake "${configure_args[@]}"
cmake --build "${build_args[@]}"
python3 -m unittest discover -s tests/tooling -p 'test_*.py' -v
python3 tests/lint.py --jobs "$lint_jobs" \
    --clang-format "$clang_format" \
    --clang-tidy "$clang_tidy"
ctest --preset release --parallel "$test_jobs" --output-on-failure
