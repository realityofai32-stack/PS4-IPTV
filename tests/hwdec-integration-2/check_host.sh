#!/usr/bin/env bash
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$repo/build/hwdec-integration-2-host"
mkdir -p "$out"
flags=(-D_GNU_SOURCE -std=c11 -O2 -g -Wall -Wextra -Werror)
if [[ "${HWDIAG_SANITIZE:-}" == 1 ]]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
cc "${flags[@]}" "$repo/tests/hwdec-integration-2/native_modules.c" "$repo/tests/hwdec-integration-2/test_dependencies.c" "$repo/tests/hwdec-suite-1/journal.c" -o "$out/dependencies"
"$out/dependencies"
python3 "$repo/tests/hwdec-integration-2/test_integration.py"
