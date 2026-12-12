#!/usr/bin/env bash
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$repo/build/hwdec-integration-3-host"
mkdir -p "$out"
flags=(-O2 -g -Wall -Wextra -Werror -Wno-misleading-indentation)
if [[ "${HWDIAG_SANITIZE:-}" == 1 ]]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie); fi
cc -std=c11 "${flags[@]}" -DHWDIAG_HOST_TEST -c "$repo/tests/hwdec-suite-1/cpu_transfer.c" -o "$out/cpu.o"
g++ -std=c++17 "${flags[@]}" -no-pie -pthread "$repo/tests/hwdec-integration-3/session.cpp" "$repo/tests/hwdec-integration-3/test_session.cpp" "$repo/src/player/hwdec/hwdec_core.cpp" "$out/cpu.o" -o "$out/session-test"
"$out/session-test"
