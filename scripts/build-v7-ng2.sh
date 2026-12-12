#!/usr/bin/env bash
# Full V7 NG2 (hardware coverage, video processing) on NG1. FFmpeg: --hwdec build with the v7video filter; mpv unchanged.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${1:-$repo/build/v7-ng2}"
export OPENORBIS="$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis"
export OO_PS4_TOOLCHAIN="$OPENORBIS"
[[ -f "$repo/build/v7-hwdec-player-1-media/manifest.json" ]]
"$repo/toolchain/cmake/bin/cmake" -G Ninja -S "$repo" -B "$out" \
 -DCMAKE_MAKE_PROGRAM="$repo/toolchain/ninja/ninja" -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/ps4-linux.cmake" \
 -DCMAKE_BUILD_TYPE=Release -DPS4IPTV_HWDEC=ON -DPS4IPTV_HWDEC_VALIDATED=ON
"$repo/toolchain/cmake/bin/cmake" --build "$out" --parallel 2
