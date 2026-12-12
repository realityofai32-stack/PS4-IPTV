#!/bin/bash
# build.sh <engine dir> [extra flags]: repro against that engine's sources (the working tree: .)
set -euo pipefail
d=$1; shift
here="$(cd "$(dirname "$0")" && pwd)"
g++ -std=c++17 -O2 -pthread "$@" -I "$d/src" -o "${OUT:-$d/repro}" "$here/${TOOL:-repro}.cpp" "$d/src/player/enhance/motion.cpp" \
    "$d/src/player/enhance/image.cpp" "$d/src/core/hash.cpp" "$here/../../v7-ng17fix4/tools/clock_stub.cpp"
