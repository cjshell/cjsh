#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
cd "$1"
shopt -s dotglob nullglob

# The deployment job compares this digest with all files in the final runtime.
files=(
    busybox-1.38.0.tar.bz2 busybox-LICENSE busybox.config bzImage initrd.gz
    libv86.mjs linux-source.tar.xz seabios-1.16.2.tar.gz seabios.bin seabios.config
    state.v86zst v86-LICENSE v86-MIT v86-fallback.wasm v86.wasm
)
diff -u <(printf '%s\n' "${files[@]}") <(printf '%s\n' *)
for file in "${files[@]}"; do
    test -f "$file" && test -s "$file" && test ! -L "$file" || exit 1
done
sha256sum -- * | sha256sum | cut -d' ' -f1
