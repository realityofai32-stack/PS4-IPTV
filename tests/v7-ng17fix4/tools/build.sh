#!/bin/bash
# build.sh <engine dir> [extra flags]: the harness against that engine's sources
set -euo pipefail
d=$1; shift
here="$(cd "$(dirname "$0")" && pwd)"
g++ -std=c++17 -O2 -pthread "$@" -I "$d/src" -o "$d/fix2eval" "$here/fix2eval.cpp" "$d/src/player/enhance/motion.cpp" \
    "$d/src/player/enhance/image.cpp" "$here/clock_stub.cpp"
