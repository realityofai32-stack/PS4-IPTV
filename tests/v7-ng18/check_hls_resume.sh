#!/usr/bin/env bash
# NG18: where an fMP4 HLS resume really lands, with the PS4's mpv 0.34.1 + FFmpeg 5.0 on the PC (real demuxers and
# decoders, null outputs). Repeats each case and prints every landing position: the time-pos at the playback restart
# after the resume, and at the first picture drawn after it. A case passes when every run lands within 0.75 s.
# Usage: check_hls_resume.sh <startup-test binary from tests/v7-ng3/check_mpv.sh ... startup> <output dir> [runs]
# The binary's FFmpeg decides "before" (scripts/ffmpeg-patches/hls-fmp4-seek.sh without the NG18 part) or "after".
set -uo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
test="$(realpath "$1")"
out="$(realpath -m "$2")"
runs="${3:-10}"
media="${V7_MEDIA:-$repo/build/v7-ng7-work/validation-media-ng7}"
hls="$media/ng3f-hls/master.m3u8"
[[ -f "$hls" ]] || { echo "missing $hls" >&2; exit 1; }
mkdir -p "$out"
failed=0
run() {   # cache(off/on) url what start
    local pass=0 i lands=""
    for (( i = 1; i <= runs; i++ )); do
        if [[ "$1" == off ]]; then
            V7_MPV_NOCACHE=1 timeout 60 nice "$test" "$2" 0 0 "$4" 0 2 "$3" > "$out/last.log" 2>&1
        else
            timeout 60 nice "$test" "$2" 0 0 "$4" 0 2 "$3" > "$out/last.log" 2>&1
        fi
        local l
        l="$(sed -n 's/^resume to [0-9.]*: landed \([-0-9.na]*\), first picture after it \([-0-9.na]*\)$/\1\/\2/p' "$out/last.log")"
        lands="$lands ${l:-?}"
        if grep -q '^PASS' "$out/last.log"; then pass=$((pass + 1)); else cp "$out/last.log" "$out/fail-$(basename "$2")-$3-$4-$1-$i.log"; fi
    done
    printf '%-26s %-5s %-4s cache %-3s %2d/%d  landed/first picture:%s\n' "$(basename "$2")" "$3" "$4" "$1" "$pass" "$runs" "$lands" | tee -a "$out/summary.txt"
    (( pass == runs )) || failed=1
}
for c in off on; do for s in 8 2 9 20; do run $c "$hls" hls $s; done; done
run off "$hls" start 8
run off "$hls" seek 0
for f in film-1080p23976.mp4 motion-720p30.mp4; do run off "$media/$f" start 5; run off "$media/$f" seek 0; done
echo "result: $([[ $failed == 0 ]] && echo PASS || echo FAIL)" | tee -a "$out/summary.txt"
exit "$failed"
