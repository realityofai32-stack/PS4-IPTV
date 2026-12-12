#!/usr/bin/env bash
# NG8's painter drawn in row bands on the pool's threads gives the bytes of one thread (tests/v7-ng7/test_split.cpp),
# ASan + UBSan and TSan, on raw 4:2:0 clips:   check_split.sh <output folder> <w> <h> <file.yuv> [<w> <h> <file>]...
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"; cd "$repo"
out="${1:?output folder}"; shift; mkdir -p "$out"
FLAGS="-std=c++17 -g -O2 -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-unused-function -pthread"
SOURCES="tests/v7-ng7/test_split.cpp src/player/enhance/motion.cpp src/player/enhance/image.cpp src/player/enhance/task_pool.cpp
    src/platform/clock.cpp src/i18n/i18n.cpp src/i18n/strings_en.cpp src/i18n/strings_tr.cpp src/core/utf8.cpp src/core/format.cpp
    src/platform/log.cpp src/platform/redact.cpp src/platform/fs.cpp src/platform/thread_tuning.cpp src/platform/thread_id.cpp
    src/platform/termination.cpp"
g++ $FLAGS -fsanitize=address,undefined -fno-sanitize-recover=undefined $SOURCES -o "$out/split_asan"
g++ $FLAGS -fsanitize=thread $SOURCES -o "$out/split_tsan"
while (( $# >= 3 )); do
    w="$1" h="$2" f="$3"; shift 3
    frames=12; bytes=$(( w * h * 3 / 2 * frames ))
    head -c "$bytes" "$f" | "$out/split_asan" "$w" "$h"
    head -c "$bytes" "$f" | setarch -R "$out/split_tsan" "$w" "$h" > "$out/tsan.log" 2>&1 || { tail -40 "$out/tsan.log"; exit 1; }
    if /usr/bin/grep -aq 'WARNING: ThreadSanitizer' "$out/tsan.log"; then head -60 "$out/tsan.log"; exit 1; fi
    echo "TSan $w x $h: $(tail -1 "$out/tsan.log")"
done
