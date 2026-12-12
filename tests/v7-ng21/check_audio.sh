#!/usr/bin/env bash
# NG21, PC: build and run audio_chain_check against the console's FFmpeg 5.0 (the PC build of tests/v7-ng3/check_mpv.sh,
# the same FFmpeg 5.0 sources and configuration family as the PS4 prefix).
#   check_audio.sh [output dir]
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ff="${V7_FFMPEG50:-$repo/build/v7-ng20-host/mpv-net/ffmpeg}"
out="${1:-$repo/build/v7-ng21-work/audio-check}"
mkdir -p "$out"
[[ -f "$ff/lib/libavfilter.a" ]] || { echo "FFmpeg 5.0 PC build missing: $ff (run tests/v7-ng3/check_mpv.sh first)" >&2; exit 1; }
g++ -std=c++17 -O2 -Wall -Wextra -Werror -I"$ff/include" -I"$repo/src" -o "$out/audio_chain_check" \
    "$repo/tests/v7-ng21/audio_chain_check.cpp" "$repo/src/player/audio_fx.cpp" \
    -Wl,--start-group "$ff/lib/libavfilter.a" "$ff/lib/libswscale.a" "$ff/lib/libswresample.a" "$ff/lib/libavformat.a" \
    "$ff/lib/libavcodec.a" "$ff/lib/libavutil.a" -Wl,--end-group -lm -lpthread
"$out/audio_chain_check"
