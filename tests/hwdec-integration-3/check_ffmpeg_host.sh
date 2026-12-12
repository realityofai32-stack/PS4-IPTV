#!/usr/bin/env bash
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$repo/build/hwdec-integration-3-host"
ff="$repo/build/hwdec-integration-1-host/ffmpeg-5.0"
flags=(-O2 -g -Wall -Wextra -Werror -Wno-misleading-indentation -Wno-unused-parameter -DHWDIAG_HOST_TEST)
if [[ "${HWDIAG_SANITIZE:-}" == 1 ]]; then flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie); fi
cc -std=c11 "${flags[@]}" -c "$repo/tests/hwdec-suite-1/cpu_transfer.c" -o "$out/transfer-ffmpeg.o"
g++ -std=c++17 "${flags[@]}" -pthread -no-pie -I"$ff" -I"$repo/toolchain/openssl-1.1.1/include" \
 "$repo/tests/hwdec-integration-3/test_ffmpeg.cpp" "$repo/tests/hwdec-integration-3/session.cpp" \
 "$repo/tests/hwdec-integration-3/bridge.cpp" "$repo/src/player/hwdec/hwdec_core.cpp" "$out/transfer-ffmpeg.o" \
 "$ff/libavformat/libavformat.a" "$ff/libavcodec/libavcodec.a" "$ff/libavutil/libavutil.a" \
 -L"$repo/toolchain/openssl-1.1.1/lib" -Wl,-rpath,"$repo/toolchain/openssl-1.1.1/lib" -lcrypto -lm -o "$out/ffmpeg-bridge-test"
"$out/ffmpeg-bridge-test" "$repo/tests/hwdec-integration-1/assets"
