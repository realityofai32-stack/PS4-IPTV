#!/usr/bin/env bash
# Full optional V7 adapter. Reuses existing prebuilt FFmpeg/mpv, never rebuilds SDK.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
out="${1:-$repo/build/v7-hwdec-player-1}"
export OPENORBIS="$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis"
export OO_PS4_TOOLCHAIN="$OPENORBIS"
python3 "$repo/tests/v7-hwdec-player-1/prepare_media.py"
"$repo/toolchain/cmake/bin/cmake" -G Ninja -S "$repo" -B "$out" \
 -DCMAKE_MAKE_PROGRAM="$repo/toolchain/ninja/ninja" -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/ps4-linux.cmake" \
 -DCMAKE_BUILD_TYPE=Release -DPS4IPTV_HWDEC=ON -DPS4IPTV_HWDEC_VALIDATED=ON
"$repo/toolchain/cmake/bin/cmake" --build "$out" --parallel 2
