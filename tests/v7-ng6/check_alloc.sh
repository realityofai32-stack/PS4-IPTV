#!/usr/bin/env bash
# Failed allocations in the video processing. Usage: check_alloc.sh [address|thread] [output folder]
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
kind="${1:-address}"
case "$kind" in address) san=undefined ;; thread) san=thread ;; *) echo "address or thread" >&2; exit 2 ;; esac
out="${2:-$repo/build/v7-ng6-work/alloc-check}"
mkdir -p "$out"
s="$repo/src"
# "address": the test has its own operator new, so glibc's checks (MALLOC_CHECK_ / perturb) take AddressSanitizer's place
g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -fsanitize=$san -fno-omit-frame-pointer -fno-pie -no-pie \
    "$repo/tests/v7-ng6/test_alloc.cpp" "$s"/player/enhance/*.cpp "$s"/platform/{clock,log,redact,fs,thread_tuning,thread_id,termination}.cpp \
    "$s"/i18n/{i18n,strings_en,strings_tr}.cpp "$s"/core/{utf8,format,hash}.cpp -o "$out/alloc-$kind"
MALLOC_PERTURB_=165 UBSAN_OPTIONS=halt_on_error=1 TSAN_OPTIONS=halt_on_error=1 "$out/alloc-$kind"
