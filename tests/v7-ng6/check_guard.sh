#!/usr/bin/env bash
# The PS4 SDK's __cxa_guard object on the PC: it must abort with the SDK's thread IDs (the defect is still there, so
# the test can see it) and never with V7's. Usage: check_guard.sh [new or existing output folder] [runs per case]
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="${1:-$repo/build/v7-ng6-work/guard-check}"
runs="${2:-100}"
lib="$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/lib/libc++abi.a"
mkdir -p "$out"
ar p "$lib" cxa_guard.cpp.o > "$out/sdk_guard.o"
echo "SDK object: $(sha256sum < "$out/sdk_guard.o" | cut -c1-64)"
objcopy --redefine-sym syscall=sdk_syscall "$out/sdk_guard.o" "$out/guard.o"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -no-pie "$repo/tests/v7-ng6/guard_race.cpp" "$repo/src/platform/thread_id.cpp" \
    "$out/guard.o" -o "$out/guard_race" -pthread
# the test must use the SDK's guard, not libstdc++'s
test "$(nm "$out/guard_race" | awk '$2 == "T" && $3 ~ /^__cxa_guard_(acquire|release|abort)$/' | wc -l)" = 3
ulimit -c 0
bad=0
for ids in stub fixed; do
    for init in 0 20 1000; do
        for threads in 1 2 6; do
            ok=0 aborted=0 other=0
            for ((i = 0; i < runs; i++)); do
                code=0
                { timeout 10 "$out/guard_race" $ids $init $threads > /dev/null 2> "$out/last.txt" || code=$?; } 2> /dev/null
                case $code in 0) ok=$((ok + 1));; 134) aborted=$((aborted + 1));; *) other=$((other + 1));; esac
            done
            echo "$ids ids, initialization $init us, $threads thread(s): $ok ok, $aborted aborted, $other other"
            (( other == 0 )) || bad=1
            if [[ $ids == fixed || $threads == 1 ]]; then (( aborted == 0 )) || bad=1
            elif (( init == 1000 )); then (( ok == 0 )) || bad=1; fi
        done
    done
done
(( bad == 0 )) && echo "guard check: PASS" || { echo "guard check: FAIL" >&2; exit 1; }
