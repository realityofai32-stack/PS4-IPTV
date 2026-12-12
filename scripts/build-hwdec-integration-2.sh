#!/usr/bin/env bash
# Standalone candidate integration. Does not build or replace V7 or FFmpeg.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tc="$repo/toolchain"
out="${1:-$repo/build/hwdec-integration-2-candidate}"
export OPENORBIS="$tc/pacbrew/opt/pacbrew/ps4/openorbis"
export OO_PS4_TOOLCHAIN="$OPENORBIS"
"$tc/cmake/bin/cmake" -G Ninja -S "$repo/tests/hwdec-integration-2" -B "$out" \
 -DCMAKE_MAKE_PROGRAM="$tc/ninja/ninja" -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/ps4-linux.cmake" -DCMAKE_BUILD_TYPE=Release
"$tc/cmake/bin/cmake" --build "$out" --parallel 2
