#!/usr/bin/env bash

# dev-setup.sh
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

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_root=$(CDPATH= cd -- "$script_dir/.." && pwd)

LLVM_MAJOR=23
LLVM_GPG_FINGERPRINT="6084F3CF814B57C1CF12EFD515CF4D18AF4F7421"
MIN_CMAKE_MAJOR=3
MIN_CMAKE_MINOR=25
MIN_PYTHON_MAJOR=3
MIN_PYTHON_MINOR=10
MIN_NODE_MAJOR=24

usage() {
    cat <<'EOF'
Usage: bash tools/dev-setup.sh [options]

Check or install the developer environment for cjsh.

Profiles (combinable; install mode defaults to --core, check mode defaults to --core --lint --conformance):
  --core          C/C++ compiler, CMake >= 3.25, Ninja, Python >= 3.10, Git, and ccache
  --lint          LLVM 23 clang-format and clang-tidy
  --sanitizers    Clang with ASan, UBSan, and libFuzzer support
  --conformance   Linux ncurses headers plus pinned Oils and yash suites
  --docs          Local Python venv for MkDocs plus tests/docs npm packages
  --all           Enable every profile above

Modes:
  --check         Verify tools and versions without installing anything
  --dry-run       Print install commands without running them
  -y, --yes       Pass non-interactive confirmation flags to package managers
  -h, --help      Show this help message
EOF
}

want_core=0
want_lint=0
want_sanitizers=0
want_conformance=0
want_docs=0
profile_specified=0
check_only=0
dry_run=0
assume_yes=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --core)
            want_core=1
            profile_specified=1
            shift
            ;;
        --lint)
            want_lint=1
            profile_specified=1
            shift
            ;;
        --sanitizers)
            want_sanitizers=1
            profile_specified=1
            shift
            ;;
        --conformance)
            want_conformance=1
            profile_specified=1
            shift
            ;;
        --docs)
            want_docs=1
            profile_specified=1
            shift
            ;;
        --all)
            want_core=1
            want_lint=1
            want_sanitizers=1
            want_conformance=1
            want_docs=1
            profile_specified=1
            shift
            ;;
        --check)
            check_only=1
            shift
            ;;
        --dry-run)
            dry_run=1
            shift
            ;;
        -y|--yes)
            assume_yes=1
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

if [[ $profile_specified -eq 0 ]]; then
    if [[ $check_only -eq 1 ]]; then
        want_core=1
        want_lint=1
        want_conformance=1
    else
        want_core=1
    fi
fi

detect_platform() {
    host_os=${CJSH_DEV_SETUP_OS:-$(uname -s)}
    linux_distro=${CJSH_DEV_SETUP_DISTRO:-}
    linux_codename=${CJSH_DEV_SETUP_CODENAME:-}
    if [[ $host_os == "Linux" && -z $linux_distro && -r /etc/os-release ]]; then
        # shellcheck disable=SC1091
        . /etc/os-release
        linux_distro=${ID:-unknown}
        linux_codename=${VERSION_CODENAME:-${UBUNTU_CODENAME:-}}
        if [[ $linux_distro != "ubuntu" && $linux_distro != "debian" && ${ID_LIKE:-} == *debian* ]]; then
            linux_distro="debian"
        elif [[ $linux_distro != "fedora" && ${ID_LIKE:-} == *fedora* ]]; then
            linux_distro="fedora"
        elif [[ $linux_distro != "arch" && ${ID_LIKE:-} == *arch* ]]; then
            linux_distro="arch"
        fi
    fi
}

sudo_prefix=()
if [[ $(id -u) -ne 0 ]] && command -v sudo >/dev/null 2>&1; then
    sudo_prefix=(sudo)
fi

run_cmd() {
    if [[ $dry_run -eq 1 ]]; then
        printf '[dry-run]'
        printf ' %q' "$@"
        printf '\n'
    else
        "$@"
    fi
}

version_at_least() {
    local actual_major=$1 actual_minor=$2 req_major=$3 req_minor=$4
    if (( actual_major > req_major )); then
        return 0
    fi
    if (( actual_major == req_major && actual_minor >= req_minor )); then
        return 0
    fi
    return 1
}

parse_major_minor() {
    awk '{
        if (match($0, /[0-9]+\.[0-9]+/)) {
            v = substr($0, RSTART, RLENGTH)
            split(v, parts, ".")
            print parts[1], parts[2]
            exit 0
        }
    }'
}

find_llvm_tool() {
    local name=$1
    local candidate=""
    if command -v "$name" >/dev/null 2>&1 &&
        "$name" --version 2>/dev/null | grep -Eq "version ${LLVM_MAJOR}\."; then
        command -v "$name"
        return 0
    fi
    if command -v "${name}-${LLVM_MAJOR}" >/dev/null 2>&1 &&
        "${name}-${LLVM_MAJOR}" --version 2>/dev/null | grep -Eq "version ${LLVM_MAJOR}\."; then
        command -v "${name}-${LLVM_MAJOR}"
        return 0
    fi
    if command -v brew >/dev/null 2>&1; then
        local prefix
        prefix=$(brew --prefix "llvm@${LLVM_MAJOR}" 2>/dev/null || true)
        candidate="$prefix/bin/$name"
        if [[ -n $prefix && -x $candidate ]] &&
            "$candidate" --version 2>/dev/null | grep -Eq "version ${LLVM_MAJOR}\."; then
            echo "$candidate"
            return 0
        fi
    fi
    return 1
}

check_environment() {
    local failures=0

    report_ok() {
        printf 'OK   %-18s %s\n' "$1" "$2"
    }
    report_fail() {
        printf 'FAIL %-18s %s\n' "$1" "$2"
        failures=$((failures + 1))
    }
    report_opt() {
        printf 'INFO %-18s %s\n' "$1" "$2"
    }

    if [[ $want_core -eq 1 ]]; then
        local cc_bin="" cxx_bin=""
        for candidate in "${CC:-}" cc clang gcc; do
            if [[ -n $candidate ]] && command -v "$candidate" >/dev/null 2>&1; then
                cc_bin=$(command -v "$candidate")
                break
            fi
        done
        for candidate in "${CXX:-}" c++ clang++ g++; do
            if [[ -n $candidate ]] && command -v "$candidate" >/dev/null 2>&1; then
                cxx_bin=$(command -v "$candidate")
                break
            fi
        done
        if [[ -n $cc_bin ]]; then
            report_ok "C compiler" "$cc_bin"
        else
            report_fail "C compiler" "missing (run 'bash tools/dev-setup.sh --core')"
        fi
        if [[ -n $cxx_bin ]]; then
            report_ok "C++ compiler" "$cxx_bin"
        else
            report_fail "C++ compiler" "missing (run 'bash tools/dev-setup.sh --core')"
        fi

        if command -v cmake >/dev/null 2>&1; then
            local cmake_ver cmake_major cmake_minor
            cmake_ver=$(cmake --version 2>/dev/null | head -n 1)
            read -r cmake_major cmake_minor <<< "$(printf '%s\n' "$cmake_ver" | parse_major_minor)"
            if [[ -n ${cmake_major:-} && -n ${cmake_minor:-} ]] &&
                version_at_least "$cmake_major" "$cmake_minor" "$MIN_CMAKE_MAJOR" "$MIN_CMAKE_MINOR"; then
                report_ok "CMake" "$cmake_ver"
            else
                report_fail "CMake" "found '$cmake_ver', need >= ${MIN_CMAKE_MAJOR}.${MIN_CMAKE_MINOR} (run 'bash tools/dev-setup.sh --core')"
            fi
        else
            report_fail "CMake" "missing, need >= ${MIN_CMAKE_MAJOR}.${MIN_CMAKE_MINOR} (run 'bash tools/dev-setup.sh --core')"
        fi

        if command -v ninja >/dev/null 2>&1; then
            report_ok "Ninja" "$(ninja --version 2>/dev/null | head -n 1)"
        else
            report_fail "Ninja" "missing (run 'bash tools/dev-setup.sh --core')"
        fi

        if command -v python3 >/dev/null 2>&1; then
            local py_ver py_major py_minor
            py_ver=$(python3 --version 2>&1 | head -n 1)
            read -r py_major py_minor <<< "$(printf '%s\n' "$py_ver" | parse_major_minor)"
            if [[ -n ${py_major:-} && -n ${py_minor:-} ]] &&
                version_at_least "$py_major" "$py_minor" "$MIN_PYTHON_MAJOR" "$MIN_PYTHON_MINOR"; then
                report_ok "Python" "$py_ver"
            else
                report_fail "Python" "found '$py_ver', need >= ${MIN_PYTHON_MAJOR}.${MIN_PYTHON_MINOR} (run 'bash tools/dev-setup.sh --core')"
            fi
        else
            report_fail "Python" "missing, need >= ${MIN_PYTHON_MAJOR}.${MIN_PYTHON_MINOR} (run 'bash tools/dev-setup.sh --core')"
        fi

        if command -v git >/dev/null 2>&1; then
            report_ok "Git" "$(git --version 2>/dev/null | head -n 1)"
        else
            report_fail "Git" "missing (run 'bash tools/dev-setup.sh --core')"
        fi

        if command -v ccache >/dev/null 2>&1; then
            report_ok "ccache" "$(ccache --version 2>/dev/null | head -n 1)"
        else
            report_opt "ccache" "optional, not installed (speeds up rebuilds across worktrees)"
        fi
    fi

    if [[ $want_lint -eq 1 ]]; then
        local cf ct
        if cf=$(find_llvm_tool clang-format); then
            report_ok "clang-format" "$cf (LLVM ${LLVM_MAJOR})"
        else
            report_fail "clang-format" "LLVM ${LLVM_MAJOR} missing (run 'bash tools/dev-setup.sh --lint')"
        fi
        if ct=$(find_llvm_tool clang-tidy); then
            report_ok "clang-tidy" "$ct (LLVM ${LLVM_MAJOR})"
        else
            report_fail "clang-tidy" "LLVM ${LLVM_MAJOR} missing (run 'bash tools/dev-setup.sh --lint')"
        fi
    fi

    if [[ $want_sanitizers -eq 1 ]]; then
        if command -v clang >/dev/null 2>&1 && command -v clang++ >/dev/null 2>&1; then
            report_ok "Clang" "$(clang --version 2>/dev/null | head -n 1)"
        else
            report_fail "Clang" "missing (run 'bash tools/dev-setup.sh --sanitizers')"
        fi
    fi

    if [[ $want_conformance -eq 1 ]]; then
        local conf_args=(--check)
        if [[ -n ${CJSH_DEV_SETUP_CONFORMANCE_DIR:-} ]]; then
            conf_args+=(--dir "$CJSH_DEV_SETUP_CONFORMANCE_DIR")
        fi
        if sh "$script_dir/setup-conformance.sh" "${conf_args[@]}" >/dev/null 2>&1; then
            report_ok "Conformance" "pinned Oils and yash checkouts ready"
        else
            report_fail "Conformance" "missing or outdated (run 'sh tools/setup-conformance.sh')"
        fi
    fi

    if [[ $want_docs -eq 1 ]]; then
        local mkdocs_bin=""
        if [[ -x "$repo_root/.venv/bin/mkdocs" ]]; then
            mkdocs_bin="$repo_root/.venv/bin/mkdocs"
        elif command -v mkdocs >/dev/null 2>&1; then
            mkdocs_bin=$(command -v mkdocs)
        fi
        if [[ -n $mkdocs_bin ]]; then
            report_ok "MkDocs" "$mkdocs_bin"
        else
            report_fail "MkDocs" "missing (run 'bash tools/dev-setup.sh --docs')"
        fi

        if command -v node >/dev/null 2>&1; then
            local node_ver node_major node_minor
            node_ver=$(node --version 2>/dev/null | head -n 1)
            read -r node_major node_minor <<< "$(printf '%s\n' "$node_ver" | parse_major_minor)"
            if [[ -n ${node_major:-} ]] && (( node_major >= MIN_NODE_MAJOR )); then
                report_ok "Node.js" "$node_ver"
            else
                report_fail "Node.js" "found '$node_ver', need >= ${MIN_NODE_MAJOR} (run 'bash tools/dev-setup.sh --docs')"
            fi
        else
            report_fail "Node.js" "missing, need >= ${MIN_NODE_MAJOR} (run 'bash tools/dev-setup.sh --docs')"
        fi

        if command -v docker >/dev/null 2>&1; then
            report_ok "Docker" "$(docker --version 2>/dev/null | head -n 1)"
        else
            report_opt "Docker" "optional, needed for playground builds and Linux screenshot tests"
        fi
    fi

    if [[ $failures -ne 0 ]]; then
        printf '\n%d required check(s) failed.\n' "$failures" >&2
        return 1
    fi
    printf '\nAll selected developer checks passed.\n'
    return 0
}

install_macos() {
    if [[ $dry_run -eq 0 ]] && ! command -v brew >/dev/null 2>&1; then
        echo "Install Homebrew first from https://brew.sh, then run this script again." >&2
        exit 1
    fi
    if [[ $dry_run -eq 0 ]] && ! xcode-select -p >/dev/null 2>&1; then
        echo "Install Xcode Command Line Tools first with 'xcode-select --install'." >&2
        exit 1
    fi

    local packages=()
    if [[ $want_core -eq 1 ]]; then
        packages+=(cmake ninja python@3.13 ccache)
    fi
    if [[ $want_lint -eq 1 || $want_sanitizers -eq 1 ]]; then
        packages+=("llvm@${LLVM_MAJOR}")
    fi
    if [[ $want_docs -eq 1 ]]; then
        if ! command -v node >/dev/null 2>&1; then
            packages+=("node@${MIN_NODE_MAJOR}")
        fi
    fi

    if [[ ${#packages[@]} -gt 0 ]]; then
        run_cmd brew install "${packages[@]}"
    fi
    if [[ $want_lint -eq 1 ]]; then
        echo "Note: add Homebrew LLVM ${LLVM_MAJOR} to PATH for direct lint invocations:"
        echo "  export PATH=\"\$(brew --prefix llvm@${LLVM_MAJOR})/bin:\$PATH\""
    fi
}

install_apt_llvm23() {
    local codename=$1
    local apt_yes=()
    [[ $assume_yes -eq 1 ]] && apt_yes=(-y)

    if [[ -z $codename ]]; then
        echo "Could not determine Debian/Ubuntu codename for apt.llvm.org. Set VERSION_CODENAME or use .devcontainer/." >&2
        exit 1
    fi

    if [[ $dry_run -eq 1 ]]; then
        echo "[dry-run] Install LLVM ${LLVM_MAJOR} APT repository for '${codename}' (verified fingerprint ${LLVM_GPG_FINGERPRINT})"
        run_cmd "${sudo_prefix[@]}" apt-get update
        run_cmd "${sudo_prefix[@]}" apt-get install "${apt_yes[@]}" --no-install-recommends \
            "clang-format-${LLVM_MAJOR}" "clang-tidy-${LLVM_MAJOR}"
        return 0
    fi

    local tmp_key
    tmp_key=$(mktemp)
    trap 'rm -f "$tmp_key"' RETURN
    curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key -o "$tmp_key"
    local fingerprint
    fingerprint=$(gpg --show-keys --with-colons "$tmp_key" | awk -F: '$1=="fpr" {print $10; exit}')
    if [[ $fingerprint != "$LLVM_GPG_FINGERPRINT" ]]; then
        echo "LLVM GPG key fingerprint mismatch: got '${fingerprint}', expected '${LLVM_GPG_FINGERPRINT}'." >&2
        exit 1
    fi
    "${sudo_prefix[@]}" install -d -m 755 /etc/apt/keyrings
    "${sudo_prefix[@]}" install -m 644 "$tmp_key" /etc/apt/keyrings/llvm.asc
    printf 'deb [signed-by=/etc/apt/keyrings/llvm.asc] https://apt.llvm.org/%s/ llvm-toolchain-%s-%s main\n' \
        "$codename" "$codename" "$LLVM_MAJOR" |
        "${sudo_prefix[@]}" tee "/etc/apt/sources.list.d/llvm-${LLVM_MAJOR}.list" >/dev/null
    "${sudo_prefix[@]}" apt-get update
    "${sudo_prefix[@]}" apt-get install "${apt_yes[@]}" --no-install-recommends \
        "clang-format-${LLVM_MAJOR}" "clang-tidy-${LLVM_MAJOR}"
}

install_linux() {
    local packages=()
    case "$linux_distro" in
        ubuntu|debian)
            local apt_yes=()
            [[ $assume_yes -eq 1 ]] && apt_yes=(-y)
            if [[ $want_core -eq 1 ]]; then
                packages+=(build-essential cmake ninja-build python3 python3-venv python3-pip git ccache)
            fi
            if [[ $want_sanitizers -eq 1 ]]; then
                packages+=(clang libclang-rt-dev ninja-build)
            fi
            if [[ $want_conformance -eq 1 ]]; then
                packages+=(libncurses-dev make)
            fi
            if [[ $want_lint -eq 1 ]]; then
                packages+=(curl ca-certificates gnupg)
            fi
            if [[ ${#packages[@]} -gt 0 ]]; then
                run_cmd "${sudo_prefix[@]}" apt-get update
                run_cmd "${sudo_prefix[@]}" apt-get install "${apt_yes[@]}" --no-install-recommends "${packages[@]}"
            fi
            if [[ $want_lint -eq 1 ]]; then
                install_apt_llvm23 "$linux_codename"
            fi
            ;;
        fedora)
            local dnf_yes=()
            [[ $assume_yes -eq 1 ]] && dnf_yes=(-y)
            if [[ $want_core -eq 1 ]]; then
                packages+=(gcc gcc-c++ cmake ninja-build python3 python3-pip git ccache)
            fi
            if [[ $want_sanitizers -eq 1 ]]; then
                packages+=(clang compiler-rt libasan libubsan)
            fi
            if [[ $want_conformance -eq 1 ]]; then
                packages+=(ncurses-devel make)
            fi
            if [[ $want_lint -eq 1 ]]; then
                packages+=(clang-tools-extra)
            fi
            if [[ ${#packages[@]} -gt 0 ]]; then
                run_cmd "${sudo_prefix[@]}" dnf install "${dnf_yes[@]}" "${packages[@]}"
            fi
            if [[ $want_lint -eq 1 ]]; then
                echo "Note: CI requires LLVM ${LLVM_MAJOR}. If Fedora ships an older LLVM, use .devcontainer/ for exact lint parity."
            fi
            ;;
        arch)
            local pacman_flags=(-S --needed)
            [[ $assume_yes -eq 1 ]] && pacman_flags+=(--noconfirm)
            if [[ $want_core -eq 1 ]]; then
                packages+=(base-devel cmake ninja python git ccache)
            fi
            if [[ $want_sanitizers -eq 1 ]]; then
                packages+=(clang compiler-rt)
            fi
            if [[ $want_conformance -eq 1 ]]; then
                packages+=(ncurses make)
            fi
            if [[ $want_lint -eq 1 ]]; then
                packages+=(clang)
            fi
            if [[ ${#packages[@]} -gt 0 ]]; then
                run_cmd "${sudo_prefix[@]}" pacman "${pacman_flags[@]}" "${packages[@]}"
            fi
            if [[ $want_lint -eq 1 ]]; then
                echo "Note: CI requires LLVM ${LLVM_MAJOR}. If Arch ships a different major version, use .devcontainer/ for exact lint parity."
            fi
            ;;
        alpine)
            if [[ $want_core -eq 1 ]]; then
                packages+=(build-base cmake ninja python3 py3-pip git ccache bash)
            fi
            if [[ $want_sanitizers -eq 1 ]]; then
                packages+=(clang compiler-rt)
            fi
            if [[ $want_conformance -eq 1 ]]; then
                packages+=(ncurses-dev make)
            fi
            if [[ ${#packages[@]} -gt 0 ]]; then
                run_cmd "${sudo_prefix[@]}" apk add --no-cache "${packages[@]}"
            fi
            if [[ $want_lint -eq 1 ]]; then
                echo "Note: CI requires LLVM ${LLVM_MAJOR} on glibc Linux. Use .devcontainer/ for exact lint parity."
            fi
            ;;
        *)
            echo "Unsupported Linux distribution '${linux_distro:-unknown}'. Install the required tools manually or open this repository in .devcontainer/." >&2
            exit 1
            ;;
    esac
}

install_docs_env() {
    local venv_dir="$repo_root/.venv"
    run_cmd python3 -m venv "$venv_dir"
    run_cmd "$venv_dir/bin/python" -m pip install -r "$repo_root/docs/requirements.txt"
    if command -v npm >/dev/null 2>&1; then
        run_cmd npm ci --prefix "$repo_root/tests/docs" --ignore-scripts
    else
        echo "Note: install Node.js ${MIN_NODE_MAJOR}+ and run 'npm ci --prefix tests/docs --ignore-scripts' for website browser tests."
    fi
}

detect_platform

if [[ $check_only -eq 1 ]]; then
    check_environment
    exit $?
fi

case "$host_os" in
    Darwin)
        install_macos
        ;;
    Linux)
        install_linux
        ;;
    *)
        echo "Unsupported OS '$host_os'. On Windows, use WSL 2 (Ubuntu 24.04) or open this repository in .devcontainer/." >&2
        exit 1
        ;;
esac

if [[ $want_conformance -eq 1 ]]; then
    run_cmd sh "$script_dir/setup-conformance.sh"
fi

if [[ $want_docs -eq 1 ]]; then
    install_docs_env
fi

if [[ $dry_run -eq 0 ]]; then
    echo "Setup finished. Run 'bash tools/dev-setup.sh --check' to verify the environment."
fi
