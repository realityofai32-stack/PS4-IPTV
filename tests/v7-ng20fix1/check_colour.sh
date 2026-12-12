#!/usr/bin/env bash
# NG20-FIX1, PC: the colour program colour.cl compiled for the PS4's GPU with every instruction checked and equal to
# the player's header (src/player/colour/colour_kernel.h); compiled as C++ with the player's warnings; with the NG20
# colour media (6 pictures from 1 s on: the files start black), its accuracy against mpv 0.34.1's own mapping (colour_check: PSNR >= 45 dB, p99.9 <= 4, max <= 8).
# Nothing here is a result of the PS4's GPU (that is the console's Validation: the converter checks itself there).
#   check_colour.sh <new output folder> [NG20 media folder]
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"; cd "$repo"
out="$(realpath -m "${1:?output folder}")"; media="${2:-}"
mkdir "$out"
python3 tests/gpu-lab/build_kernels.py toolchain/llvm-12.0.1/bin src/player/colour/colour.cl "$out/kernel" gpucolour
cmp "$out/kernel/kernels_gen.h" src/player/colour/colour_kernel.h || {
    echo "FAIL src/player/colour/colour_kernel.h is not made from colour.cl: copy $out/kernel/kernels_gen.h"; exit 1; }
echo "colour_kernel.h is made from colour.cl"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unknown-pragmas -Isrc -o "$out/colour_check" tests/v7-ng20fix1/colour_check.cpp
[[ -n "$media" ]] || { echo "no media folder: accuracy not checked"; exit 0; }
fails=0
for c in "ng20-hlg-film-1080p24.mkv hlg 10" "ng20-hdr10-1000nit-1080p24.mkv pq1000 10" "ng20-p3-film-1080p24.mkv p3 8"; do
    set -- $c
    fmt=yuv420p; [[ $3 == 10 ]] && fmt=yuv420p10le
    ffmpeg -v error -nostdin -ss 1 -i "$media/$1" -frames:v 6 -f rawvideo -pix_fmt $fmt "$out/$2.raw"
    echo "== $1 ($2)"
    "$out/colour_check" "$out/$2.raw" 1920 1080 $3 6 $2 || fails=$((fails + 1))
done
(( fails == 0 )) && echo "colour.cl meets the limits for all three files" || { echo "FAIL $fails file(s)"; exit 1; }
