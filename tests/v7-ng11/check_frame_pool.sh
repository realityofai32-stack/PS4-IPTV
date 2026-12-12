#!/usr/bin/env bash
# NG11: FFmpeg frames in the GPU's frame pool (frame_pool_av.cpp) with the PC's FFmpeg, ASan + UBSan, then TSan.
#   check_frame_pool.sh <output folder>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"; cd "$repo"
out="${1:?output folder}"; mkdir -p "$out"
ff="${V7_TEST_FFMPEG:-$repo/build/ng3-host/mpv/ffmpeg}"
[[ -f "$ff/lib/libavutil.a" ]] || { echo "run tests/v7-ng3/check_mpv.sh first"; exit 1; }
src=(tests/v7-ng11/test_frame_pool_av.cpp src/player/gpu/frame_pool.cpp src/player/gpu/frame_pool_av.cpp
     src/player/enhance/pipeline.cpp src/player/enhance/task_pool.cpp src/platform/{clock,log,redact,fs,thread_tuning,thread_id,termination}.cpp
     src/i18n/{i18n,strings_en,strings_tr}.cpp src/core/{utf8,format}.cpp)
flags=(-std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -D__STDC_CONSTANT_MACROS -I"$ff/include" -Isrc)
g++ "${flags[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "${src[@]}" "$ff/lib/libavutil.a" -lm -o "$out/test_frame_pool"
"$out/test_frame_pool"
g++ "${flags[@]}" -fsanitize=thread "${src[@]}" "$ff/lib/libavutil.a" -lm -o "$out/test_frame_pool_tsan"
setarch -R "$out/test_frame_pool_tsan" > "$out/tsan.log" 2>&1 || { tail -30 "$out/tsan.log"; exit 1; }
if /usr/bin/grep -aq 'WARNING: ThreadSanitizer' "$out/tsan.log"; then head -40 "$out/tsan.log"; exit 1; fi
echo "TSan: $(tail -1 "$out/tsan.log")"
