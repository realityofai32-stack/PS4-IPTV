#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Every PC check of the GPU lab: the kernels' compilation, the kernels as C++, and the whole lab on the simulated GPU.
# None of this is a result of the PS4's GPU.  check_host.sh [quick]: without TSan and the 1080p run
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; repo="$(cd "$here/../.." && pwd)"
out="${V7_TEST_OUT:-$repo/build/ng3-gpulab}"; host="$out/host"; mkdir -p "$host"; cd "$repo"
"$here/check_kernels.sh"
python3 "$here/build_kernels.py" "$repo/toolchain/llvm-12.0.1/bin" "$here/kernels.cl" "$out/kernels" | tail -1
W="-std=c++17 -g -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-unused-function -I$here -I$out/kernels"
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
LAB="$here/test_lab.cpp $here/lab.cpp $here/gpu.cpp $here/fake_gpu.cpp src/app/console_test.cpp src/platform/fs.cpp"
run() { local path; path="$(mktemp -d "$host/run-$1.XXXXXX")"; "${@:2}" "$path"; }
g++ $W -O1 $SAN "$here/test_kernels.cpp" src/player/enhance/image.cpp -o "$host/test_kernels"
"$host/test_kernels"
RECOVERY=(-DV7_GPU_RECOVERY=1 '-DLAB_BUILD="NG3F-HOST"' '-DLAB_VERSION="01.02"')
g++ $W -O2 $SAN -pthread "${RECOVERY[@]}" -Dmain=v7_gpu_recovery_main -c "$here/recovery.cpp" -o "$host/recovery.o"
g++ $W -O2 $SAN -pthread "${RECOVERY[@]}" "$host/recovery.o" "$here"/{test_recovery,video_probe,gpu,fake_gpu}.cpp \
    src/app/console_test.cpp src/platform/fs.cpp -o "$host/test_recovery"
run recovery "$host/test_recovery"
g++ $W -O2 $SAN -pthread -DLAB_WIDTH=448 -DLAB_HEIGHT=272 $LAB -o "$host/test_lab"
run small "$host/test_lab"
if [[ "${1:-}" != quick ]]; then
    g++ $W -O2 $SAN -pthread -DLAB_FULL $LAB -o "$host/test_lab_full"
    run full "$host/test_lab_full" | cut -c1-120
    g++ $W -O1 -fsanitize=thread -pthread -DLAB_WIDTH=448 -DLAB_HEIGHT=272 $LAB -o "$host/test_lab_tsan"
    run tsan setarch -R "$host/test_lab_tsan" > "$host/tsan.log" 2>&1 || { tail -20 "$host/tsan.log"; exit 1; }
    if grep -q 'WARNING: ThreadSanitizer' "$host/tsan.log"; then echo "FAIL data races, see $host/tsan.log"; exit 1; fi
    echo "TSan: $(tail -1 "$host/tsan.log")"
fi
echo "PASS all PC checks of the GPU lab"
