#!/bin/bash
# build.sh [outdir]: v7_motion_render against the working tree's engine (src/player/enhance), with the host flags
set -euo pipefail
repo="$(cd "$(dirname "$0")/../../.." && pwd)"
here="$repo/scripts/marketing/motion-demo"
out="${1:-$repo/build/marketing-motion}"
mkdir -p "$out"
s="$repo/src"
g++ -std=c++17 -O3 -march=native -pthread -w -I "$s" -o "$out/v7_motion_render" "$here/v7_motion_render.cpp" \
    "$s/player/enhance/image.cpp" "$s/player/enhance/restoration.cpp" "$s/player/enhance/motion.cpp" \
    "$s/player/enhance/pipeline.cpp" "$s/player/enhance/session.cpp" "$s/player/enhance/capture.cpp" \
    "$s/player/enhance/task_pool.cpp" "$s/platform/thread_tuning.cpp" "$s/platform/thread_id.cpp" \
    "$s/core/hash.cpp" \
    "$repo/tests/v7-ng17fix4/tools/clock_stub.cpp" "$here/stubs.cpp"
echo "$out/v7_motion_render"
