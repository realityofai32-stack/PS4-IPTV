#!/usr/bin/env bash
# The console test's measurements (decode_bench, speed_bench) and its journal on the PC, with the host FFmpeg 5.0 that
# tests/v7-ng3/check_mpv.sh built (run that first). ASan + UBSan on the app's side.
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ff="${V7_TEST_FFMPEG:-$repo/build/ng3-host/mpv/ffmpeg}"
out="${V7_TEST_OUT:-$repo/build/ng3-host/bench}"
[[ -f "$ff/lib/libavcodec.a" ]] || { echo "run tests/v7-ng3/check_mpv.sh first"; exit 1; }
mkdir -p "$out"
flags=(-std=c++17 -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter -pthread -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -D__STDC_CONSTANT_MACROS -I"$ff/include" -I"$repo/src")
g++ "${flags[@]}" "$repo/tests/v7-ng3/test_bench.cpp" "$repo"/src/player/bench/*.cpp "$repo/src/app/console_test.cpp" "$repo"/src/player/enhance/{image,restoration,motion,pipeline,task_pool}.cpp "$repo"/src/player/gpu/{painter,painter_motion,painter_restore,motion_plan,device_ps4,frame_pool}.cpp \
    "$repo"/src/platform/{clock,log,redact,fs,thread_tuning,thread_id,termination}.cpp "$repo"/src/i18n/{i18n,strings_en,strings_tr}.cpp "$repo"/src/core/{utf8,format}.cpp \
    -Wl,--start-group "$ff"/lib/lib{avformat,avcodec,swresample,swscale,avutil}.a -Wl,--end-group -lm -ldl -o "$out/bench-test"
n="$(nm "$out/bench-test" | grep -c __asan_ || true)"; (( n > 0 )) || { echo "not instrumented"; exit 1; }
# NG27: each input can be given (the folders below were those of NG3's PC; the 1080p clip is also in the repository)
ref8="${V7_BENCH_REF8:-$repo/build/hwdec-suite-1-assets/avc_1080p24_ref8.mp4}"
[[ -f "$ref8" ]] || ref8="$repo/tests/hwdec-integration-1/assets/avc_1080p24_ref8.mp4"
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1}" "$out/bench-test" "$ref8" "${V7_BENCH_REF6:-$repo/build/hwdec-suite-1-assets/avc_720p24_ref6.mp4}" \
    "${V7_BENCH_HEVC10:-$repo/build/hwtest/media/HEVC 1080p24 10bit 6Mbps.mkv}" "${V7_BENCH_FILM:-$repo/build/ng1-media/1 Film 1080p24 Blu-ray tarzi 25 Mbps.mkv}" \
    "${V7_BENCH_MEDIA:-$repo/build/ng3-media}"
