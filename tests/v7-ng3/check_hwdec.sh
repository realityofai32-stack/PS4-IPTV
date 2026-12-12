#!/usr/bin/env bash
# NG3 decoder checks on the PC (ASan + UBSan): shutdown order (HW3's test), client order (with the hook), the native session,
# and the production broker behind the real FFmpeg 5.0 wrapper. The PS4 decoder itself is simulated.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="${V7_TEST_OUT:-$repo/build/ng3-host/decoder}"
mkdir -p "$out/include"
cp -a "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/mpv" "$out/include/"
flags=(-I"$out/include" -O1 -g -Wall -Wextra -Werror -Wno-misleading-indentation -Wno-unused-parameter -Wno-deprecated-declarations -pthread -fno-pie -fsanitize=address,undefined -fno-omit-frame-pointer)
v="$repo/src/player/hwdec/validated"
ff="$repo/build/hwdec-integration-1-host/ffmpeg-5.0"
export ASAN_OPTIONS=detect_leaks=0
g++ -std=c++17 "${flags[@]}" -no-pie "$repo/tests/v7-hwdec-player-3/test_lifecycle.cpp" "$repo/src/platform/termination.cpp" "$repo/src/platform/thread_id.cpp" -o "$out/lifecycle-test"
"$out/lifecycle-test"
g++ -std=c++17 "${flags[@]}" -no-pie "$repo/tests/v7-ng3/test_client.cpp" "$v/client.cpp" "$repo/src/platform/clock.cpp" "$repo"/src/i18n/{i18n,strings_en,strings_tr}.cpp "$repo"/src/core/{utf8,format}.cpp "$repo/src/platform/termination.cpp" "$repo/src/platform/thread_id.cpp" -o "$out/client-test"
"$out/client-test"
g++ -std=c++17 "${flags[@]}" -no-pie "$repo/tests/v7-ng3/test_hwsession.cpp" "$v/session.cpp" "$repo/src/player/hwdec/hwdec_core.cpp" -o "$out/session-test"
"$out/session-test"
g++ -std=c++17 "${flags[@]}" -no-pie -I"$ff" -I"$repo/toolchain/openssl-1.1.1/include" \
 "$repo/tests/v7-ng3/test_hwffmpeg.cpp" "$v/backend.cpp" "$v/session.cpp" "$v/ffmpeg_bridge.cpp" "$repo/src/player/hwdec/hwdec_core.cpp" "$repo/src/platform/termination.cpp" "$repo/src/platform/thread_id.cpp" \
 "$repo/src/player/enhance/pipeline.cpp" \
 "$ff/libavformat/libavformat.a" "$ff/libavcodec/libavcodec.a" "$ff/libavutil/libavutil.a" \
 -L"$repo/toolchain/openssl-1.1.1/lib" -Wl,-rpath,"$repo/toolchain/openssl-1.1.1/lib" -lcrypto -lm -o "$out/ffmpeg-test"
assets="$out/assets"
mkdir -p "$assets"
cp -u "$repo"/tests/hwdec-integration-1/assets/*.mp4 "$repo"/build/hwdec-suite-1-assets/avc_720p24_ref6.mp4 "$assets/"
"$out/ffmpeg-test" "$assets"
V7_THIRD_FAULT=1 "$out/ffmpeg-test" "$assets"
V7_CREATE_FAULT=1 "$out/ffmpeg-test" "$assets"
