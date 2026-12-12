#!/usr/bin/env bash
# The Validation step motion-quality on the PC (ASan + UBSan), with the host FFmpeg 5.0 of tests/v7-ng3/check_mpv.sh:
# what the console must find on the same media. With a third argument, a source tree whose src/player/enhance/motion.cpp
# is used instead (the NG7 snapshot: where the floors must fail).
#   check_quality.sh <output folder> <validation-media-ng7 folder> [other source tree]
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="${1:?output folder}"; media="${2:?media folder}"; motion="${3:-$repo}/src/player/enhance/motion.cpp"
ff="${V7_TEST_FFMPEG:-$repo/build/ng3-host/mpv/ffmpeg}"
[[ -f "$ff/lib/libavcodec.a" ]] || { echo "run tests/v7-ng3/check_mpv.sh first"; exit 1; }
[[ -f "$motion" ]] || { echo "no $motion"; exit 1; }
mkdir -p "$out"
flags=(-std=c++17 -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter -pthread -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -D__STDC_CONSTANT_MACROS -I"$ff/include" -I"$repo/src")
g++ "${flags[@]}" "$repo/tests/v7-ng8/quality_main.cpp" "$repo"/src/player/bench/*.cpp "$repo/src/app/console_test.cpp" "$motion" "$repo"/src/player/enhance/{image,restoration,pipeline,task_pool}.cpp "$repo"/src/player/gpu/{painter,painter_motion,painter_restore,motion_plan,device_ps4,frame_pool}.cpp \
    "$repo"/src/platform/{clock,log,redact,fs,thread_tuning,thread_id,termination}.cpp "$repo"/src/i18n/{i18n,strings_en,strings_tr}.cpp "$repo"/src/core/{utf8,format}.cpp \
    -Wl,--start-group "$ff"/lib/lib{avformat,avcodec,swresample,swscale,avutil}.a -Wl,--end-group -lm -ldl -o "$out/quality"
[[ -n "${V7_QUALITY_BUILD_ONLY:-}" ]] && exit 0
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1}" "$out/quality" "$media"
