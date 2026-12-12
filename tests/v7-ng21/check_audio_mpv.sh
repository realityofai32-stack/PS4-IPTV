#!/usr/bin/env bash
# NG21, PC: every NG21 file (tests/v7-ng21/make_media.sh) through the console's mpv 0.34.1 + FFmpeg 5.0
# (tests/v7-ng3/check_mpv.sh's build) with V7's audio chains (player/audio_fx.cpp), against mpv alone.
#   check_audio_mpv.sh <NG21 media dir>
# Checks, per file:
#   mpv alone            the surround files clip (thousands of samples cut at full scale: mpv mixes them down to
#                        about +7 dB and its conversion for the output cuts the rest), as V7 played them before NG21
#   v7 / dialogue / night / both / delay
#                        the chain accepted, the meter's values reach the client, the output never over the limit
#                        (-0.2 dBFS), the same length as mpv's alone (nothing lost or added), stereo out
#   stereo files, v7     no chain at all (only the meter): the output equals mpv's alone sample for sample (peak, RMS)
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
dir="${1:?NG21 media dir}"
base="${V7_TEST_OUT:-$repo/build/v7-ng20-host/mpv-net}"
m="$repo/build/media-it/mpv-0.34.1"
[[ -f "$base/ffmpeg/lib/libavcodec.a" && -d "$base/obj" ]] || { echo "FAIL: build $base first (tests/v7-ng20/check_messages.sh with V7_BUILD_ONLY=1)" >&2; exit 1; }
out="$repo/build/v7-ng21-work/audio-mpv"
mkdir -p "$out"
exe="$out/audio-mpv-test"
if [[ ! -x "$exe" || "$repo/tests/v7-ng21/test_audio_mpv.cpp" -nt "$exe" || "$repo/src/player/audio_fx.cpp" -nt "$exe" ]]; then
    g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -I"$m" -c "$repo/tests/v7-ng21/test_audio_mpv.cpp" -o "$out/test.o"
    g++ -std=c++17 -O2 -g -Wall -Wextra -Werror -c "$repo/src/player/audio_fx.cpp" -o "$out/audio_fx.o"
    lib() { echo "$base/ffmpeg/lib/lib$1.a"; }
    ass="$repo/build/host-ass"
    g++ -pthread -o "$exe" "$out/test.o" "$out/audio_fx.o" "$base"/app_*.o "$base"/obj/*.o \
        -Wl,--start-group "$(lib avfilter)" "$(lib swscale)" "$(lib avformat)" "$(lib avcodec)" "$(lib swresample)" "$(lib avutil)" -Wl,--end-group \
        "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl
fi
fails=0
fail() { echo "  FAIL $*"; fails=$((fails + 1)); }
val() { sed -n "s/.*\b$1=\([^ ]*\).*/\1/p" <<< "$2"; }
gt() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a > b) }'; }
for f in "$dir"/ng21-*; do
    name="$(basename "$f")"
    ch="$(ffprobe -v error -select_streams a:0 -show_entries stream=channels -of csv=p=0 "$f" | head -1)"
    echo "$name ($ch channels)"
    ref="$("$exe" "$f" "$out/ref.wav" "$ch" mpv)"
    echo "  mpv      $ref"
    refFrames="$(val frames "$ref")"
    if (( ch > 2 )) && (( $(val clipped "$ref") < 1000 )); then fail "$name: mpv alone did not clip (the file is not loud enough to show it)"; fi
    for mode in v7 dialogue night both delay; do
        r="$("$exe" "$f" "$out/$mode.wav" "$ch" "$mode")"
        echo "  $(printf '%-8s' "$mode") $r"
        [[ "$(val end "$r")" == eof ]] || fail "$name $mode: did not play to its end"
        [[ "$(val channels_out "$r")" == 2 ]] || fail "$name $mode: not stereo"
        [[ "$(val meter "$r")" == yes ]] || fail "$name $mode: the meter's values never reached the client"
        gt "$(val peak_wav_db "$r")" -0.19 && fail "$name $mode: over the limit"
        (( $(val clipped "$r") == 0 )) || fail "$name $mode: clipped samples"
        gt "$(val meter_peak_db "$r")" -0.19 && fail "$name $mode: meter over the limit"
        frames="$(val frames "$r")"
        # the delay adds or removes 100 ms of sound at the start (mpv pads or cuts it); the rest: the same length
        lim=$([[ "$mode" == delay ]] && echo 4900 || echo 480)
        (( frames > refFrames - lim && frames < refFrames + lim )) || fail "$name $mode: $frames frames against $refFrames"
        if [[ "$mode" == v7 ]] && (( ch <= 2 )); then
            [[ "$(val af "$r")" == "@v7meter:lavfi=[asetnsamples=n=2048:p=0,astats="* ]] || fail "$name: a stereo file got a chain"
            [[ "$(val peak_wav_db "$r")" == "$(val peak_wav_db "$ref")" && "$(val rms_wav_db "$r")" == "$(val rms_wav_db "$ref")" ]] \
                || fail "$name: the stereo path changed the sound"
        fi
        if [[ "$mode" == v7 ]] && (( ch > 2 )); then
            [[ "$(val pre "$r")" == yes ]] && gt "$(val pre_peak_db "$r")" 0 || fail "$name: the mixdown before the limiter did not go over full scale"
        fi
    done
done
echo "check_audio_mpv: $fails failure(s)"
(( fails == 0 ))
