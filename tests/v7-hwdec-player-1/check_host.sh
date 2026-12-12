#!/usr/bin/env bash
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$repo/build/v7-hwdec-player-1-host"
mkdir -p "$out/include"
cp -a "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/mpv" "$out/include/"
flags=(-I"$out/include" -O1 -g -Wall -Wextra -Werror -Wno-misleading-indentation -Wno-unused-parameter -pthread -fno-pie -fsanitize=address,undefined -fno-omit-frame-pointer)
# Same behavioral scenarios as HWDG13, compiled against the actual new sources.
sed -e "s|#include \"session.h\"|#include \"$repo/src/player/hwdec/validated/session.h\"|" \
 -e "s|#include \"actor.h\"|#include \"$repo/src/player/hwdec/validated/actor.h\"|" \
 "$repo/tests/hwdec-integration-3/test_session.cpp" > "$out/session-test.cpp"
g++ -std=c++17 "${flags[@]}" -no-pie "$out/session-test.cpp" "$repo/src/player/hwdec/validated/session.cpp" "$repo/src/player/hwdec/hwdec_core.cpp" -o "$out/session-test"
ASAN_OPTIONS=detect_leaks=0 "$out/session-test"
g++ -std=c++17 "${flags[@]}" -no-pie "$repo/tests/v7-hwdec-player-1/test_client.cpp" "$repo/src/player/hwdec/validated/client.cpp" -o "$out/client-test"
ASAN_OPTIONS=detect_leaks=0 "$out/client-test"
ff="$repo/build/hwdec-integration-1-host/ffmpeg-5.0"
g++ -std=c++17 "${flags[@]}" -no-pie -Wno-deprecated-declarations -I"$ff" \
 -I"$repo/toolchain/openssl-1.1.1/include" \
 "$repo/tests/v7-hwdec-player-1/test_ffmpeg.cpp" \
 "$repo/src/player/hwdec/validated/backend.cpp" "$repo/src/player/hwdec/validated/session.cpp" \
 "$repo/src/player/hwdec/validated/ffmpeg_bridge.cpp" "$repo/src/player/hwdec/hwdec_core.cpp" \
 "$ff/libavformat/libavformat.a" "$ff/libavcodec/libavcodec.a" "$ff/libavutil/libavutil.a" \
 -L"$repo/toolchain/openssl-1.1.1/lib" -Wl,-rpath,"$repo/toolchain/openssl-1.1.1/lib" -lcrypto -lm -o "$out/ffmpeg-test"
ASAN_OPTIONS=detect_leaks=0 "$out/ffmpeg-test" "$repo/tests/hwdec-integration-1/assets"
