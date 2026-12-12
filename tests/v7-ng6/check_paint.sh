#!/usr/bin/env bash
# The GPU's drawing program: compiled for the PS4's GPU with every instruction checked (and equal to the player's
# header), as C++ against the processor's code (NG18: Picture Restoration's programs too), and the player's side of it with a simulated GPU (ASan + UBSan, plain, TSan).
# Nothing here is a result of the PS4's GPU.   check_paint.sh <output folder>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"; cd "$repo"
out="${1:?output folder}"; mkdir -p "$out/kernel"
python3 tests/gpu-lab/build_kernels.py toolchain/llvm-12.0.1/bin src/player/gpu/paint.cl "$out/kernel"
cmp "$out/kernel/kernels_gen.h" src/player/gpu/paint_kernel.h || {
    echo "FAIL src/player/gpu/paint_kernel.h is not made from paint.cl: copy $out/kernel/kernels_gen.h"; exit 1; }
# NG18: Picture Restoration's programs, the same way
mkdir -p "$out/restore-kernel"
python3 tests/gpu-lab/build_kernels.py toolchain/llvm-12.0.1/bin src/player/gpu/restore.cl "$out/restore-kernel" gpurestore
cmp "$out/restore-kernel/kernels_gen.h" src/player/gpu/restore_kernel.h || {
    echo "FAIL src/player/gpu/restore_kernel.h is not made from restore.cl: copy $out/restore-kernel/kernels_gen.h"; exit 1; }
FLAGS="-std=c++17 -g -O2 -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-unused-function -Itests/gpu-lab -pthread"
SOURCES="src/player/enhance/motion.cpp src/player/enhance/image.cpp src/platform/clock.cpp src/i18n/i18n.cpp
    src/i18n/strings_en.cpp src/i18n/strings_tr.cpp src/core/utf8.cpp src/core/format.cpp src/platform/log.cpp
    src/platform/redact.cpp src/platform/fs.cpp src/platform/thread_tuning.cpp src/platform/thread_id.cpp
    src/platform/termination.cpp"
ASAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
CL='-DHOST_CL_FILE="../../src/player/gpu/paint.cl"'
g++ $FLAGS $ASAN "$CL" tests/v7-ng6/test_paint.cpp $SOURCES -o "$out/test_paint"
"$out/test_paint"
PAINTER="tests/v7-ng6/test_painter.cpp src/player/gpu/painter.cpp src/player/gpu/painter_motion.cpp src/player/gpu/painter_restore.cpp src/player/gpu/motion_plan.cpp src/player/gpu/frame_pool.cpp src/player/enhance/pipeline.cpp src/player/enhance/restoration.cpp
    src/player/enhance/task_pool.cpp src/player/bench/gpu_bench.cpp src/player/enhance/session.cpp src/player/enhance/capture.cpp src/core/hash.cpp"
g++ $FLAGS $ASAN "$CL" $PAINTER $SOURCES -o "$out/test_painter"
"$out/test_painter"
# NG27: without sanitizers the simulated GPU takes ~3 ms a picture: the scheduling's timing checks always apply there
# (ASan's ~10 ms is at their edge; TSan's ~37 ms makes the painter Slow, which test_painter.cpp then expects)
g++ $FLAGS "$CL" $PAINTER $SOURCES -o "$out/test_painter_plain"
"$out/test_painter_plain"
g++ $FLAGS -fsanitize=thread "$CL" $PAINTER $SOURCES -o "$out/test_painter_tsan"
setarch -R "$out/test_painter_tsan" > "$out/tsan.log" 2>&1 || { tail -40 "$out/tsan.log"; exit 1; }
if /usr/bin/grep -aq 'WARNING: ThreadSanitizer' "$out/tsan.log"; then head -60 "$out/tsan.log"; exit 1; fi
echo "TSan: $(tail -1 "$out/tsan.log")"
