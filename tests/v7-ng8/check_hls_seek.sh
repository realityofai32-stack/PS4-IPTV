#!/usr/bin/env bash
# NG8: seeking in fragmented-MP4 HLS with the PS4's mpv 0.34.1 + FFmpeg 5.0 (scripts/ffmpeg-patches/hls-fmp4-seek.sh).
# NG7's console run of play-hls-fmp4 ended at once after the resume seek; on the PC every seek that mpv's cache could
# not answer failed the same way (6 of 6 natural, 30 of 30 with the cache off) and every cached one passed.
# Usage: check_hls_seek.sh <new output directory> [runs per case, default 10]
# Builds the real-mpv startup test there (with HTTP, like the other NG checks), then runs the Validation fixture:
#   hls N    the app's resume (start=none in the preload hook, exact seek once loaded) at 8 and 20 s, cache off and on
#   start N  mpv's own start= at 8 s, cache off
#   start 0 / seek 0 (a 10 s jump while playing), cache off
# and plain MP4 starts and seeks (the mov demuxer changed). Every case must pass every run.
set -uo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$(realpath -m "$1")"
runs="${2:-10}"
media="${V7_MEDIA:-$repo/build/v7-ng7-work/validation-media-ng7}"
mkdir "$out" || exit 1
V7_BUILD_ONLY=1 V7_MPV_NETWORK=1 V7_TEST_OUT="$out/mpv" bash "$repo/tests/v7-ng3/check_mpv.sh" x startup > "$out/build.log" 2>&1 || { tail -5 "$out/build.log"; exit 1; }
test="$out/mpv/startup-test"
hls="$media/ng3f-hls/master.m3u8"
[[ -f "$hls" ]] || { echo "missing $hls" >&2; exit 1; }
failed=0
run() {   # cache(0/1) url what start
    local pass=0 i
    for (( i = 1; i <= runs; i++ )); do
        if [[ "$1" == off ]]; then
            V7_MPV_NOCACHE=1 timeout 60 nice "$test" "$2" 0 0 "$4" 0 3 "$3" > "$out/last.log" 2>&1
        else
            timeout 60 nice "$test" "$2" 0 0 "$4" 0 3 "$3" > "$out/last.log" 2>&1
        fi
        if grep -q '^PASS' "$out/last.log"; then pass=$((pass + 1)); else cp "$out/last.log" "$out/fail-$(basename "$2")-$3-$4-$1-$i.log"; fi
    done
    printf '%-24s %-5s %-5s cache %-3s %d/%d\n' "$(basename "$2")" "$3" "$4" "$1" "$pass" "$runs" | tee -a "$out/summary.txt"
    (( pass == runs )) || failed=1
}
for c in off on; do run $c "$hls" hls 8; run $c "$hls" hls 20; done
run off "$hls" start 8
run off "$hls" start 0
run off "$hls" seek 0
for f in film-1080p23976.mp4 motion-720p30.mp4; do run off "$media/$f" start 5; run off "$media/$f" seek 0; done
echo "result: $([[ $failed == 0 ]] && echo PASS || echo FAIL)" | tee -a "$out/summary.txt"
exit "$failed"
