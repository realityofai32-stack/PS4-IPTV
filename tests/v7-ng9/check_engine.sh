#!/usr/bin/env bash
# NG9: the player's side of the motion search on the graphics processor (src/player/gpu/painter_motion.cpp) with a
# simulated graphics processor that reads the real packets and runs motion.cl and paint.cl as C++ (ASan + UBSan, TSan).
# Nothing here is a result of the PS4's GPU.   check_engine.sh <output folder>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"; cd "$repo"
out="${1:?output folder}"; mkdir -p "$out"
FLAGS="-std=c++17 -g -O2 -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-unused-function -Itests/gpu-lab -pthread"
SOURCES="src/player/enhance/motion.cpp src/player/enhance/image.cpp src/platform/clock.cpp src/i18n/i18n.cpp
    src/i18n/strings_en.cpp src/i18n/strings_tr.cpp src/core/utf8.cpp src/core/format.cpp src/platform/log.cpp
    src/platform/redact.cpp src/platform/fs.cpp src/platform/thread_tuning.cpp src/platform/thread_id.cpp
    src/platform/termination.cpp src/player/gpu/painter.cpp src/player/gpu/painter_motion.cpp src/player/gpu/painter_restore.cpp src/player/gpu/motion_plan.cpp src/player/gpu/frame_pool.cpp src/player/gpu/warm_up.cpp
    src/player/enhance/pipeline.cpp src/player/enhance/restoration.cpp src/player/enhance/task_pool.cpp
    src/player/bench/gpu_bench.cpp src/player/enhance/session.cpp src/player/enhance/capture.cpp src/core/hash.cpp"
ASAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
CL='-DHOST_CL_FILE="../../src/player/gpu/paint.cl"'
g++ $FLAGS $ASAN "$CL" tests/v7-ng9/test_motion_engine.cpp $SOURCES -o "$out/test_motion_engine"
"$out/test_motion_engine"
g++ $FLAGS -fsanitize=thread "$CL" tests/v7-ng9/test_motion_engine.cpp $SOURCES -o "$out/test_motion_engine_tsan"
setarch -R "$out/test_motion_engine_tsan" > "$out/tsan.log" 2>&1 || { tail -40 "$out/tsan.log"; exit 1; }
if /usr/bin/grep -aq 'WARNING: ThreadSanitizer' "$out/tsan.log"; then head -60 "$out/tsan.log"; exit 1; fi
echo "TSan: $(tail -1 "$out/tsan.log")"
