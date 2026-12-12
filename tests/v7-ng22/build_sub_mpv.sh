#!/usr/bin/env bash
# NG22, PC: builds tests/v7-ng22/test_sub_mpv.cpp against the console's mpv 0.34.1 + FFmpeg 5.0 (network on), as
# built by tests/v7-ng3/check_mpv.sh (tests/v7-ng20/check_messages.sh builds it when missing), twice: with mpv's own
# sub/sd_ass.c (sub-mpv-test-stock) and with V7's (scripts/mpv-ps4/sd_ass-v7.patch: sub-mpv-test-v7). Prints both.
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
base="${V7_TEST_OUT:-$repo/build/v7-ng20-host/mpv-net}"
m="$repo/build/media-it/mpv-0.34.1"
[[ -f "$base/gen/generated/ready" && -f "$base/ffmpeg/lib/libavcodec.a" ]] || V7_BUILD_ONLY=1 "$repo/tests/v7-ng20/check_messages.sh" x 1 vod >&2
patched="$base/sd_ass_v7.o"
if [[ ! -f "$patched" || "$repo/scripts/mpv-ps4/sd_ass-v7.patch" -nt "$patched" ]]; then
    t="$(mktemp -d)"
    mkdir -p "$t/sub"
    cp "$m/sub/sd_ass.c" "$t/sub/"
    (cd "$t" && patch -s -p1 < "$repo/scripts/mpv-ps4/sd_ass-v7.patch")
    gcc -std=gnu11 -O1 -g -Wall -Wno-pointer-sign -fcommon -pthread -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -I"$base/gen" \
        -I"$m" -I"$m/sub" -I"$base/ffmpeg/include" -I"$repo/build/host-ass/libass/include" -c "$t/sub/sd_ass.c" -o "$patched"
    rm -rf "$t"
fi
g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -I"$m" -c "$repo/tests/v7-ng22/test_sub_mpv.cpp" -o "$base/sub.o"
lib() { echo "$base/ffmpeg/lib/lib$1.a"; }
ass="$repo/build/host-ass"
for kind in stock v7; do
    objs=("$base"/obj/*.o)
    [[ "$kind" == v7 ]] && objs=($(printf '%s\n' "${objs[@]}" | grep -v '/sub_sd_ass.c.o$') "$patched")
    g++ -pthread -o "$base/sub-mpv-test-$kind" "$base/sub.o" "$base"/app_*.o "${objs[@]}" \
        -Wl,--start-group "$(lib avfilter)" "$(lib swscale)" "$(lib avformat)" "$(lib avcodec)" "$(lib swresample)" "$(lib avutil)" -Wl,--end-group \
        "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl
    echo "$base/sub-mpv-test-$kind"
done
