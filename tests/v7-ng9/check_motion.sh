#!/usr/bin/env bash
# NG9: the motion search of the graphics processor (src/player/gpu/motion.cl), compiled as C++ and run in the order the
# console runs it (motion_plan.cpp), against the processor's search (PairMotion): every vector and cost of both
# directions, on made-up pictures and on the console test's media. ASan + UBSan (V7_MOTION_FAST=1: without, faster).
# Also: motion.cl compiles for the console, passes the instruction check, and gives the checked-in motion_kernel.h.
#   check_motion.sh <output folder> [validation-media-ng7 folder]
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="${1:?output folder}"; media="${2:-}"
ff="${V7_TEST_FFMPEG:-$repo/build/ng3-host/mpv/ffmpeg}"
[[ -f "$ff/lib/libavcodec.a" ]] || { echo "run tests/v7-ng3/check_mpv.sh first"; exit 1; }
mkdir -p "$out"

# the console's code: the same header as the one in the sources
python3 "$repo/tests/gpu-lab/build_kernels.py" "$repo/toolchain/llvm-12.0.1/bin" "$repo/src/player/gpu/motion.cl" "$out/kernels" gpumotion
cmp "$out/kernels/kernels_gen.h" "$repo/src/player/gpu/motion_kernel.h" || { echo "FAIL motion_kernel.h is not the output of motion.cl"; exit 1; }
echo "motion_kernel.h = motion.cl"

flags=(-std=c++17 -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter -pthread -D__STDC_CONSTANT_MACROS -I"$ff/include" -I"$repo/src")
[[ -z "${V7_MOTION_FAST:-}" ]] && flags+=(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
g++ "${flags[@]}" "$repo/tests/v7-ng9/test_motion_kernels.cpp" "$repo"/src/player/bench/*.cpp "$repo/src/app/console_test.cpp" \
    "$repo"/src/player/enhance/{motion,image,restoration,pipeline,task_pool}.cpp "$repo"/src/player/gpu/{painter,painter_motion,painter_restore,device_ps4,motion_plan,frame_pool}.cpp \
    "$repo"/src/platform/{clock,log,redact,fs,thread_tuning,thread_id,termination}.cpp "$repo"/src/i18n/{i18n,strings_en,strings_tr}.cpp "$repo"/src/core/{utf8,format}.cpp \
    -Wl,--start-group "$ff"/lib/lib{avformat,avcodec,swresample,swscale,avutil}.a -Wl,--end-group -lm -ldl -o "$out/motion_kernels"
[[ -n "${V7_MOTION_BUILD_ONLY:-}" ]] && exit 0
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1}" "$out/motion_kernels" ${media:+"$media"}
