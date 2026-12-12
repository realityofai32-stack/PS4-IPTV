#!/usr/bin/env bash
# NG20, PC: build tests/v7-ng20/test_messages.cpp against the console's mpv 0.34.1 + FFmpeg 5.0 (network on), as
# built by tests/v7-ng3/check_mpv.sh, and run it once.
#   check_messages.sh <url> <seconds> <live|vod> [subtitle file]      (V7_BUILD_ONLY=1: build and stop)
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
base="${V7_TEST_OUT:-$repo/build/v7-ng20-host/mpv-net}"
m="$repo/build/media-it/mpv-0.34.1"
if [[ ! -f "$base/gen/generated/ready" || ! -f "$base/ffmpeg/lib/libavcodec.a" ]]; then
    V7_BUILD_ONLY=1 V7_MPV_NETWORK=1 V7_TEST_OUT="$base" "$repo/tests/v7-ng3/check_mpv.sh" /dev/null mpv
fi
exe="$base/messages-test"
if [[ ! -x "$exe" || "$repo/tests/v7-ng20/test_messages.cpp" -nt "$exe" ]]; then
    g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -I"$m" -c "$repo/tests/v7-ng20/test_messages.cpp" -o "$base/messages.o"
    lib() { echo "$base/ffmpeg/lib/lib$1.a"; }
    ass="$repo/build/host-ass"
    g++ -pthread -o "$exe" "$base/messages.o" "$base"/app_*.o "$base"/obj/*.o \
        -Wl,--start-group "$(lib avfilter)" "$(lib swscale)" "$(lib avformat)" "$(lib avcodec)" "$(lib swresample)" "$(lib avutil)" -Wl,--end-group \
        "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl
fi
[[ "${V7_BUILD_ONLY:-0}" == 1 ]] && exit 0
"$exe" "$@"
