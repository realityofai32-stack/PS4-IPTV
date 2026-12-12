#!/usr/bin/env bash
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$repo"
out="$1"
mkdir "$out"
gpu=tests/gpu-lab
sdk=toolchain/pacbrew/opt/pacbrew/ps4/openorbis
mkdir "$out/include"
cp -a "$sdk/usr/include/mpv" "$out/include/"
tests=tests/v7-ng4
san=(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-pie -no-pie)
flags=(-std=c++17 -O2 -g -Wall -Wextra -Werror -Wno-unused-parameter -pthread "${san[@]}")
python3 "$gpu/build_kernels.py" toolchain/llvm-12.0.1/bin "$gpu/kernels.cl" "$out/kernels"
defs=(-DV7_GPU_RECOVERY=1 -DV7_LAB_AUDIO=1 '-DLAB_BUILD="NG4-HOST"' '-DLAB_VERSION="01.03"')
g++ "${flags[@]}" "${defs[@]}" -I"$out/kernels" -I"$gpu" -Dmain=v7_gpu_recovery_main -c "$gpu/recovery.cpp" -o "$out/recovery.o"
g++ "${flags[@]}" "${defs[@]}" -I"$out/kernels" -I"$gpu" "$out/recovery.o" "$gpu"/{gpu,fake_gpu,video_probe}.cpp \
    src/app/console_test.cpp src/platform/fs.cpp "$tests/test_audio_watchdog.cpp" -o "$out/audio"
timeout 20 "$out/audio" "$out"
g++ "${flags[@]}" -I"$out/include" "$tests/test_pacing.cpp" src/player/hwdec/validated/pacing.cpp \
    src/platform/{clock,fs,log,redact}.cpp src/i18n/{i18n,strings_en,strings_tr}.cpp src/core/{utf8,format}.cpp -o "$out/pacing"
"$out/pacing"
