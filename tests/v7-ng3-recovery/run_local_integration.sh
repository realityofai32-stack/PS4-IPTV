#!/usr/bin/env bash
# Local HTTP/HTTPS fixtures and headless UI verification. Uses synthetic
# profiles and authorized local media. All output goes under a new directory.
set -uo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$(realpath -m "$1")"
mkdir "$out" || exit 1
summary="$out/summary.txt"
result=0
run() {
    local name="$1"; shift
    V7_TEST_OUT="$out/$name" timeout --kill-after=15 600 "$@" > "$out/$name.log" 2>&1
    local rc=$?
    printf '%s %d\n' "$name" "$rc" | tee -a "$summary"
    if (( rc )); then result=1; fi
}
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=1
run https bash "$repo/tests/https/run-https-tests.sh"
run network bash "$repo/tests/network/run-network-tests.sh"
run media bash "$repo/tests/media/run-media-tests.sh"
run stalker bash "$repo/tests/stalker/run-stalker-it.sh"
run downloads bash "$repo/scripts/test-download-integration.sh"
run subtitles bash "$repo/tests/subtitles/run-subtitle-tests.sh"
preview="$out/ui"
V7_TEST_OUT="$preview" bash "$repo/tests/ui-preview/build.sh" > "$out/ui-build.log" 2>&1 || exit 1
V7_TEST_OUT="$preview" bash "$repo/tests/ui-preview/run.sh" "$repo/tests/v7-ng3-recovery/menu.txt" "$out/menu" || exit 1
cp "$preview/run.log" "$out/menu.log"
if ! grep -qx 'reached console-test' "$out/menu.log"; then exit 1; fi
cp "$preview/data/V7-PREVIEW-results.txt" "$out/menu-results.txt"
V7_TEST_OUT="$preview" timeout --kill-after=15 900 bash "$repo/tests/ui-preview/check_streaming.sh" > "$out/streaming.log" 2>&1
rc=$?
printf 'ui-streaming %d\n' "$rc" | tee -a "$summary"
if (( rc )); then result=1; fi
exit "$result"
