#!/usr/bin/env bash
# V7 Player 1.0.0: checks the poster decoder's stb_image update (third_party/stb/README.V7.txt) on the PC.
#   1. equivalence: V7's decoder (src/images/image_decode.cpp) built with libcross2d's stb_image v2.23 and with
#      third_party/stb's v2.34 decodes a corpus of valid images (tests/images-security/make_corpus.py: the
#      repository's pictures, the files listed in $IMAGE_CORPUS_LIST if set, and generated JPEG / PNG / GIF / BMP
#      variants) to the same sizes and the same RGBA pixels; where they differ, v2.34 must be at least as close as
#      v2.23 to Pillow's decoders on each image
#   2. fuzzing (tests/images-security/image_fuzz.cpp, AddressSanitizer + UndefinedBehaviorSanitizer): v2.34 must survive
#      every mutant; v2.23 is run with the same mutants to record what the update fixes (its failure is expected)
# Compiled as the PS4 build compiles stb_image (libcross2d's gl_texture.cpp: every format, no STBI_ONLY).
# usage: tests/images-security/check.sh <new work dir> [fuzz iterations, default 200000]
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
w="$(realpath -m "${1:?usage: check.sh <new work dir> [iterations]}")"
n="${2:-200000}"
[[ ! -e "$w" ]] || { echo "choose a new work directory" >&2; exit 2; }
command -v ffmpeg > /dev/null || { echo "ffmpeg (system) is needed for the fuzz seed images" >&2; exit 2; }
mkdir -p "$w/seeds" "$w/webp-plain" "$w/webp-san"
old_inc="$repo/external/pplay-reference/libcross2d/include"
new_inc="$repo/third_party/stb"
grep -q 'stb_image - v2.23' "$old_inc/cross2d/skeleton/stb_image.h"
grep -q 'stb_image - v2.34' "$new_inc/cross2d/skeleton/stb_image.h"
# v2.34 with 3f9200aa reverted (third_party/stb/README.V7.txt)
echo "1c7d18066c11f2b977cef806422970e283161d6b2f0da12fa893ac787026dc50  $new_inc/cross2d/skeleton/stb_image.h" | sha256sum -c --quiet
fail=0

s="$w/seeds"
lavfi() { ffmpeg -v error -y -f lavfi -i "testsrc2=s=$1:d=1" "${@:2}"; }
lavfi 64x48 -frames:v 1 "$s/rgb.png"
lavfi 64x48 -frames:v 1 -pix_fmt pal8 "$s/palette.png"
lavfi 64x48 -frames:v 1 -pix_fmt rgba "$s/rgba.png"
lavfi 64x48 -frames:v 1 -pix_fmt gray16be "$s/gray16.png"
lavfi 64x48 -frames:v 1 -q:v 3 "$s/baseline.jpg"
lavfi 80x40 -frames:v 1 -pix_fmt gray "$s/gray.jpg"
lavfi 40x30 -r 5 "$s/anim.gif"
lavfi 40x30 -frames:v 1 "$s/rgb24.bmp"
lavfi 40x30 -frames:v 1 -pix_fmt pal8 "$s/palette.bmp"
lavfi 64x48 -frames:v 1 -c:v libwebp "$s/lossy.webp"
lavfi 64x48 -frames:v 1 -c:v libwebp -lossless 1 "$s/lossless.webp"
lavfi 64x48 -frames:v 1 -c:v libwebp -pix_fmt yuva420p "$s/alpha.webp"

san=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all -g -O1)
# libwebp's decoder, once plain and once sanitized
webp() {
    local dir="$1"; shift
    for c in "$repo"/third_party/libwebp/src/*/*.c; do
        gcc -std=c11 -w "$@" -I "$repo/third_party/libwebp" -c "$c" -o "$dir/$(basename "${c%.c}").o" &
        (( $(jobs -r | wc -l) < 4 )) || wait -n
    done
    wait
}
webp "$w/webp-plain" -O2
webp "$w/webp-san" "${san[@]}"
printf '#define STB_IMAGE_IMPLEMENTATION\n#include "cross2d/skeleton/stb_image.h"\n' > "$w/stb_impl.cpp"
tool() {  # <output> <stb include dir> <source> <flags...>
    local out="$1" inc="$2" src="$3"; shift 3
    local webpdir="$w/webp-plain"
    [[ "$*" == *sanitize* ]] && webpdir="$w/webp-san"
    g++ -std=c++17 -w "$@" -I "$inc" -c "$w/stb_impl.cpp" -o "$out.stb.o"
    g++ -std=c++17 "$@" -Wall -Wextra -I "$repo/src" -I "$inc" -I "$repo/third_party/libwebp" \
        -o "$out" "$src" "$repo/src/images/image_decode.cpp" "$out.stb.o" "$webpdir"/*.o -pthread
}
tool "$w/dump-2.23" "$old_inc" "$repo/tests/images-security/decode_dump.cpp" -O2
tool "$w/dump-2.34" "$new_inc" "$repo/tests/images-security/decode_dump.cpp" -O2
tool "$w/fuzz-2.23" "$old_inc" "$repo/tests/images-security/image_fuzz.cpp" "${san[@]}"
tool "$w/fuzz-2.34" "$new_inc" "$repo/tests/images-security/image_fuzz.cpp" "${san[@]}"

# 1. equivalence
python3 -I "$repo/tests/images-security/make_corpus.py" "$repo" "$w/corpus" ${IMAGE_CORPUS_LIST:+"$IMAGE_CORPUS_LIST"}
(cd "$w/corpus" && find . -type f | sort | xargs "$w/dump-2.23") > "$w/decoded-2.23.txt"
(cd "$w/corpus" && find . -type f | sort | xargs "$w/dump-2.34") > "$w/decoded-2.34.txt"
total=$(wc -l < "$w/decoded-2.23.txt")
refused=$(grep -c $'\trefused' "$w/decoded-2.23.txt" || true)
if cmp -s "$w/decoded-2.23.txt" "$w/decoded-2.34.txt"; then
    echo "PASS equivalence: $total images, the same result with v2.23 and v2.34 ($((total - refused)) decoded to identical pixels, $refused refused by both)"
else
    # a difference is accepted only where v2.34 is at least as close as v2.23 to Pillow (libjpeg / libpng / Pillow's
    # GIF and BMP readers) on every differing image, i.e. v2.34 fixed a decoding error and broke nothing
    { diff "$w/decoded-2.23.txt" "$w/decoded-2.34.txt" || true; } | sed -n 's/^< \([^\t]*\)\t.*/\1/p' > "$w/differ.txt"
    mkdir -p "$w/raw-2.23" "$w/raw-2.34"
    (cd "$w/corpus" && xargs env DUMP_RAW_DIR="$w/raw-2.23" "$w/dump-2.23" < "$w/differ.txt" > /dev/null)
    (cd "$w/corpus" && xargs env DUMP_RAW_DIR="$w/raw-2.34" "$w/dump-2.34" < "$w/differ.txt" > /dev/null)
    if python3 -I - "$w" <<'PY'
import os, sys
from PIL import Image
w = sys.argv[1]
worse = 0
for name in open(os.path.join(w, 'differ.txt')).read().split():
    base = os.path.basename(name)
    ref = Image.open(os.path.join(w, 'corpus', base)).convert('RGBA').tobytes()
    err = {}
    for v in ('2.23', '2.34'):
        p = os.path.join(w, 'raw-' + v, base + '.rgba')
        px = open(p, 'rb').read() if os.path.exists(p) else b''
        err[v] = sum(abs(a - b) for a, b in zip(px, ref)) / len(ref) if len(px) == len(ref) else float('inf')
    better = err['2.34'] <= err['2.23']
    worse += not better
    print(f"  {base}: mean error against Pillow v2.23 {err['2.23']:.3f}, v2.34 {err['2.34']:.3f}"
          f"{'' if better else '  <- WORSE'}")
sys.exit(1 if worse else 0)
PY
    then
        echo "PASS equivalence: $total images; $(wc -l < "$w/differ.txt") decode differently, each one closer to the reference with v2.34 (a v2.23 decoding error fixed); all others identical"
    else
        echo "FAIL equivalence: v2.34 decodes some valid images worse than v2.23 (above)"
        fail=1
    fi
fi

# 2. fuzzing
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
if "$w/fuzz-2.34" "$s" "$n" > "$w/fuzz-2.34.log" 2>&1; then
    echo "PASS fuzz v2.34: $(tail -1 "$w/fuzz-2.34.log")"
else
    echo "FAIL fuzz v2.34: a memory error or undefined behaviour ($w/fuzz-2.34.log)"
    fail=1
fi
if "$w/fuzz-2.23" "$s" "$n" > "$w/fuzz-2.23.log" 2>&1; then
    echo "note fuzz v2.23: no error found in $n mutants this time"
else
    echo "note fuzz v2.23 (expected, fixed by the update): $(grep -m1 -E 'runtime error|ERROR: AddressSanitizer|Assertion' "$w/fuzz-2.23.log" | sed "s|$repo/||")"
fi
echo "$fail failures"
exit "$fail"
