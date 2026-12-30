#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."

out=docs/src/assets/playground/runtime
mkdir -p build/playground-linux "$out"
docker build --platform linux/386 --iidfile build/playground-linux/image .github/scripts/playground

# A linked worktree stores Git metadata outside the source tree.
mounts=(-v "$PWD:/src:ro")
if [[ -f .git ]]; then
    common=$(git rev-parse --path-format=absolute --git-common-dir)
    mounts+=(-v "$common:$common:ro")
fi
docker run --rm --network=none --platform linux/386 --user "$(id -u):$(id -g)" \
    -v "$PWD/build/playground-linux:/build" -v "$PWD/$out:/out" \
    "${mounts[@]}" "$(<build/playground-linux/image)" sh /src/.github/scripts/playground/guest.sh

node .github/scripts/playground/build-snapshot.mjs "$out"
