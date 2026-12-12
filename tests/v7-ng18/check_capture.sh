#!/usr/bin/env bash
# NG18: check a console capture-restore (from the report ZIP's capture/ folder) against the processor's twin.
#   check_capture.sh <capture.y4m> <capture.txt> <ng18-dark-1080p24.mkv> [master dark-anim.yuv] [work dir]
#   check_capture.sh --self-test <ng18-dark-1080p24.mkv> <work dir>    (a made-up capture: one exact, one with a wrong pixel)
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build() {
    mkdir -p "$1"
    g++ -std=c++17 -O2 -Wall -Wextra -Werror -I"$repo/src" "$repo/tests/v7-ng18/check_capture.cpp" \
        "$repo/src/player/enhance/restoration.cpp" -o "$1/check_capture"
}
if [[ "${1:-}" == --self-test ]]; then
    work="${3:?work dir}"; build "$work"
    ffmpeg -nostdin -v error -y -i "$2" -f rawvideo -pix_fmt yuv420p "$work/decoded.yuv"
    "$work/check_capture" --make "$work/decoded.yuv" 1920 1080 24 4.0 8 "$work/good"
    "$work/check_capture" --make "$work/decoded.yuv" 1920 1080 24 4.0 8 "$work/bad" 5
    "$work/check_capture" "$work/good.y4m" "$work/good.txt" "$work/decoded.yuv" 24 | tail -2
    if "$work/check_capture" "$work/bad.y4m" "$work/bad.txt" "$work/decoded.yuv" 24 > "$work/bad.log"; then
        echo "FAIL: a wrong pixel was not found"; exit 1
    fi
    /usr/bin/grep -q "frame 5 .*DIFFERS" "$work/bad.log" || { echo "FAIL: the wrong picture was not named"; exit 1; }
    echo "PASS self-test: the exact capture passes, the one with a wrong pixel fails at frame 5"
    exit 0
fi
work="${5:-$(mktemp -d)}"; build "$work"
ffmpeg -nostdin -v error -y -i "$3" -f rawvideo -pix_fmt yuv420p "$work/decoded.yuv"
"$work/check_capture" "$1" "$2" "$work/decoded.yuv" 24 ${4:+"$4"}
