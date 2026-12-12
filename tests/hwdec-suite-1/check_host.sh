#!/usr/bin/env bash
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
source_dir="$repo/tests/hwdec-suite-1"
out="$repo/build/hwdec-suite-1-host"
mkdir -p "$out"
flags=(-std=c11 -D_POSIX_C_SOURCE=200809L -O2 -g -Wall -Wextra -Werror)
if [[ "${HWDIAG_SANITIZE:-}" == 1 ]]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie); fi
cc "${flags[@]}" "$source_dir/journal.c" "$source_dir/test_journal.c" -o "$out/journal-test"
"$out/journal-test"
cc "${flags[@]}" "$source_dir/integration_policy.c" "$source_dir/test_policy.c" -o "$out/policy-test"
"$out/policy-test"
cc "${flags[@]}" -DHWDIAG_HOST_TEST "$source_dir/cpu_transfer.c" "$source_dir/test_transfer.c" -o "$out/transfer-test"
"$out/transfer-test"
printf '%s\n' 'Journal persistence/corruption and default-off integration policy PASS'
