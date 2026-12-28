#!/usr/bin/env sh

# setup-conformance.sh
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

set -eu

usage() {
    cat <<'EOF'
Usage: sh tools/setup-conformance.sh [options]

Clone the pinned Oils and yash conformance suites and build the yash harness.

Options:
  --dir <path>    Install oils/ and yash/ under this directory.
  --pins <path>   Read pinned commits from this file (default: tests/conformance/PINS).
  --jobs <N>      Use N parallel workers when building yash (default: CJSH_BUILD_JOBS or 4).
  --github-env    Write CJSH_OILS_SPEC_DIR and CJSH_YASH_SRC_DIR to GITHUB_ENV.
  --check         Verify the pinned checkouts and yash binary without network or build steps.
  --force         Rebuild the yash binary even when the checkout already matches PINS.
  -h, --help      Show this help message.
EOF
}

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_root=$(CDPATH= cd -- "$script_dir/.." && pwd)
pins_file="$repo_root/tests/conformance/PINS"
base_dir=""
jobs=${CJSH_BUILD_JOBS:-4}
write_github_env=0
check_only=0
force_build=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --dir)
            [ "$#" -ge 2 ] || { echo "Missing value for --dir." >&2; exit 2; }
            base_dir=$2
            shift 2
            ;;
        --pins)
            [ "$#" -ge 2 ] || { echo "Missing value for --pins." >&2; exit 2; }
            pins_file=$2
            shift 2
            ;;
        --jobs)
            [ "$#" -ge 2 ] || { echo "Missing value for --jobs." >&2; exit 2; }
            jobs=$2
            shift 2
            ;;
        --github-env)
            write_github_env=1
            shift
            ;;
        --check)
            check_only=1
            shift
            ;;
        --force)
            force_build=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [ ! -f "$pins_file" ]; then
    echo "Missing conformance pins file: $pins_file" >&2
    exit 1
fi

if [ -z "$base_dir" ]; then
    if [ "${GITHUB_ACTIONS:-}" = "true" ] && [ -n "${RUNNER_TEMP:-}" ]; then
        base_dir=$RUNNER_TEMP
    else
        common=$(git -C "$repo_root" rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)
        case "$common" in
            */.git)
                base_dir="${common%/.git}/build/conformance"
                ;;
            *)
                base_dir="$repo_root/build/conformance"
                ;;
        esac
    fi
fi

pin_for() {
    awk -v n="$1" '$1 == n { print $2; exit }' "$pins_file"
}

oils_commit=$(pin_for oils)
yash_commit=$(pin_for yash)
if [ -z "$oils_commit" ] || [ -z "$yash_commit" ]; then
    echo "The pins file must define both oils and yash commits: $pins_file" >&2
    exit 1
fi

oils_dir="$base_dir/oils"
yash_dir="$base_dir/yash"

if [ "$check_only" -eq 1 ]; then
    failed=0
    for entry in "oils:$oils_dir:$oils_commit" "yash:$yash_dir:$yash_commit"; do
        name=${entry%%:*}
        rest=${entry#*:}
        dir=${rest%:*}
        expected=${rest##*:}
        actual=$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)
        if [ "$actual" != "$expected" ]; then
            echo "FAIL: $name checkout at $dir is '${actual:-missing}' (expected $expected)." >&2
            failed=1
        fi
    done
    if [ ! -x "$yash_dir/yash" ]; then
        echo "FAIL: yash harness binary is missing at $yash_dir/yash." >&2
        failed=1
    fi
    if [ "$failed" -ne 0 ]; then
        echo "Run 'sh tools/setup-conformance.sh' to prepare the pinned suites." >&2
        exit 1
    fi
    echo "OK: conformance suites match $pins_file under $base_dir."
    exit 0
fi

mkdir -p "$base_dir"

yash_changed=0
for name in oils yash; do
    case "$name" in
        oils)
            commit=$oils_commit
            checkout=$oils_dir
            url=${CJSH_OILS_REPO_URL:-https://github.com/oils-for-unix/oils.git}
            ;;
        yash)
            commit=$yash_commit
            checkout=$yash_dir
            url=${CJSH_YASH_REPO_URL:-https://github.com/magicant/yash.git}
            ;;
    esac

    current=$(git -C "$checkout" rev-parse HEAD 2>/dev/null || true)
    if [ "$current" = "$commit" ]; then
        echo "Using existing $name checkout at $checkout ($commit)."
        continue
    fi

    if [ -e "$checkout" ] && [ ! -d "$checkout/.git" ]; then
        echo "Refusing to overwrite non-Git path: $checkout" >&2
        exit 1
    fi

    if [ ! -d "$checkout/.git" ]; then
        git init -q "$checkout"
    fi
    git -C "$checkout" fetch -q --depth 1 "$url" "$commit"
    git -C "$checkout" checkout -q --detach FETCH_HEAD
    if [ "$(git -C "$checkout" rev-parse HEAD)" != "$commit" ]; then
        echo "Failed to verify $name commit $commit in $checkout." >&2
        exit 1
    fi
    if [ "$name" = "yash" ]; then
        yash_changed=1
    fi
done

if [ "$force_build" -eq 1 ] || [ "$yash_changed" -eq 1 ] || [ ! -x "$yash_dir/yash" ]; then
    if [ "$force_build" -eq 1 ]; then
        rm -f "$yash_dir/yash"
    fi
    if ! (cd "$yash_dir" && ./configure --disable-nls && make -j"$jobs" yash); then
        echo "Failed to build yash in $yash_dir. On Linux, install libncurses-dev (or run 'bash tools/dev-setup.sh --conformance')." >&2
        exit 1
    fi
else
    echo "Using existing yash harness at $yash_dir/yash."
fi

if [ "$write_github_env" -eq 1 ] || [ -n "${GITHUB_ENV:-}" ]; then
    if [ -z "${GITHUB_ENV:-}" ]; then
        echo "--github-env requires GITHUB_ENV to be set." >&2
        exit 1
    fi
    printf 'CJSH_OILS_SPEC_DIR=%s\n' "$oils_dir" >> "$GITHUB_ENV"
    printf 'CJSH_YASH_SRC_DIR=%s\n' "$yash_dir" >> "$GITHUB_ENV"
else
    cat <<EOF
Conformance suites are ready:
  CJSH_OILS_SPEC_DIR=$oils_dir
  CJSH_YASH_SRC_DIR=$yash_dir

Configure CMake with:
  cmake --preset release -DCJSH_OILS_SPEC_DIR="$oils_dir" -DCJSH_YASH_SRC_DIR="$yash_dir"
Or run 'bash tools/ci.sh', which detects build/conformance/ automatically.
EOF
fi
