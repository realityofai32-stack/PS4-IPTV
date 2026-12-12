#!/bin/bash
# build.sh <engine dir> [extra flags]: ng26eval against that engine's sources (the working tree: the repository root)
set -euo pipefail
d=$1; shift
here="$(cd "$(dirname "$0")" && pwd)"
g++ -std=c++17 -O2 -pthread "$@" -I "$d/src" -o "${OUT:-$d/ng26eval}" "$here/ng26eval.cpp" "$d/src/player/enhance/motion.cpp" \
    "$d/src/player/enhance/image.cpp" "$here/clock_stub.cpp"
