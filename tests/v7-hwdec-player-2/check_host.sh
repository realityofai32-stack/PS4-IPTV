#!/usr/bin/env bash
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$repo/build/v7-hwdec-player-2-host"
mkdir -p "$out/include"
cp -a "$repo/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/include/mpv" "$out/include/"
flags=(-I"$out/include" -O1 -g -Wall -Wextra -Werror -Wno-misleading-indentation -Wno-unused-parameter -Wno-deprecated-declarations -pthread -fno-pie -fsanitize=address,undefined -fno-omit-frame-pointer)
v="$repo/src/player/hwdec/validated"
ff="$repo/build/hwdec-integration-1-host/ffmpeg-5.0"
# Actual production dispatcher and signal/owner lifetime tests.
g++ -std=c++17 "${flags[@]}" -no-pie "$repo/tests/v7-hwdec-player-2/test_lifecycle.cpp" "$repo/src/platform/termination.cpp" "$repo/src/platform/thread_id.cpp" -o "$out/lifecycle-test"
ASAN_OPTIONS=detect_leaks=0 "$out/lifecycle-test"
g++ -std=c++17 "${flags[@]}" -no-pie "$repo/tests/v7-hwdec-player-2/test_client.cpp" "$v/client.cpp" "$repo/src/platform/clock.cpp" "$repo"/src/i18n/{i18n,strings_en,strings_tr}.cpp "$repo"/src/core/{utf8,format}.cpp "$repo/src/platform/termination.cpp" "$repo/src/platform/thread_id.cpp" -o "$out/client-test"
ASAN_OPTIONS=detect_leaks=0 "$out/client-test"
# Same real FFmpeg5 wrapper, host-only software oracle; native Session unchanged.
g++ -std=c++17 "${flags[@]}" -no-pie -I"$ff" -I"$repo/toolchain/openssl-1.1.1/include" \
 "$repo/tests/v7-hwdec-player-2/test_ffmpeg.cpp" "$v/backend.cpp" "$v/session.cpp" "$v/ffmpeg_bridge.cpp" "$repo/src/player/hwdec/hwdec_core.cpp" "$repo/src/platform/termination.cpp" "$repo/src/platform/thread_id.cpp" \
 "$ff/libavformat/libavformat.a" "$ff/libavcodec/libavcodec.a" "$ff/libavutil/libavutil.a" \
 -L"$repo/toolchain/openssl-1.1.1/lib" -Wl,-rpath,"$repo/toolchain/openssl-1.1.1/lib" -lcrypto -lm -o "$out/ffmpeg-test"
ASAN_OPTIONS=detect_leaks=0 "$out/ffmpeg-test" "$repo/tests/hwdec-integration-1/assets"
# Simulate the console's unavailable lstat, exercising the ACTUAL no-follow code.
g++ -std=c++17 "${flags[@]}" -no-pie -DLOCALMEDIA_NO_LSTAT -DPS4IPTV_FFMPEG_FORMATS -I"$ff" \
 "$repo/tests/v7-hwdec-player-2/test_filesystem.cpp" "$repo/src/media/local_media.cpp" "$repo/src/media/local_media_ffmpeg.cpp" "$repo/src/platform/fs.cpp" \
 "$ff/libavformat/libavformat.a" "$ff/libavcodec/libavcodec.a" "$ff/libavutil/libavutil.a" \
 -Wl,--wrap=lstat -lm -o "$out/filesystem-test"
ASAN_OPTIONS=detect_leaks=0 "$out/filesystem-test" "$repo/build/v7-hwdec-player-1-media" "/run/media/$USER/16 GB"
