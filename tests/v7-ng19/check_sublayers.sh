#!/usr/bin/env bash
# NG19, PC: picture subtitles through the patched sub/sd_lavc.c, compared with mpv's own RGBA path.
# Builds on tests/v7-ng3/check_mpv.sh (the PS4's mpv 0.34.1 compiled for the PC with FFmpeg 5.0): the same objects,
# with sd_lavc.c replaced by sd_lavc.c + scripts/mpv-ps4/sd_lavc-layers.patch, linked twice:
#   layers  with src/player/subtitle_layers.cpp (the console's path: libass-format layers)
#   rgba    without it (v7_sub_layers_plan stays NULL: mpv's RGBA parts, as before NG19 and as on any PC)
# Both take mpv's screenshot with subtitles (sub/draw_bmp.c) at the given times, at the video's size (the
# subtitles' own size: draw_bmp.c draws libass-format parts unscaled; scaling is covered by test_subtitle_layers.cpp).
# Usage: check_sublayers.sh <media> <sid> <time>...   -> per time the largest and mean difference, in levels
# (V7_BUILD_ONLY=1: build, also subformats-test from test_subformats.cpp, and stop)
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
[[ $# -ge 3 ]] || { echo "usage: $0 <media> <sid> <time>..." >&2; exit 2; }
base="${V7_TEST_OUT:-$repo/build/ng3-host/mpv}"
out="$repo/build/v7-ng19-host/sublayers"
m="$repo/build/media-it/mpv-0.34.1"
if [[ ! -f "$base/gen/generated/ready" || ! -f "$base/ffmpeg/lib/libavcodec.a" ]]; then
    V7_BUILD_ONLY=1 V7_TEST_OUT="$base" "$repo/tests/v7-ng3/check_mpv.sh" /dev/null mpv
fi
mkdir -p "$out/src/sub" "$out/shots"
cp "$m/sub/sd_lavc.c" "$out/src/sub/sd_lavc.c"
(cd "$out/src" && patch -s -p1 < "$repo/scripts/mpv-ps4/sd_lavc-layers.patch")
ass="$repo/build/host-ass"
inc=(-I"$base/gen" -I"$m" -I"$m/sub" -I"$base/ffmpeg/include" -I"$ass/libass/include")
gcc -std=gnu11 -O1 -g -Wall -Wno-unused -pthread -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -Werror=implicit-function-declaration \
    "${inc[@]}" -c "$out/src/sub/sd_lavc.c" -o "$out/sd_lavc.o"
objs=()
for o in "$base"/obj/*.o; do
    [[ "$(basename "$o")" == sub_sd_lavc.c.o ]] || objs+=("$o")
done
g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -I"$m" -c "$repo/tests/v7-ng19/test_sublayers.cpp" -o "$out/test.o"
g++ -std=c++17 -O2 -g -Wall -Wextra -Werror -c "$repo/src/player/subtitle_layers.cpp" -o "$out/subtitle_layers.o"
lib() { echo "$base/ffmpeg/lib/lib$1.a"; }
for kind in layers rgba; do
    extra=()
    [[ "$kind" == layers ]] && extra=("$out/subtitle_layers.o")
    g++ -pthread -o "$out/$kind-test" "$out/test.o" "${extra[@]}" "$out/sd_lavc.o" "${objs[@]}" "$base"/app_*.o \
        -Wl,--start-group "$(lib avfilter)" "$(lib swscale)" "$(lib avformat)" "$(lib avcodec)" "$(lib swresample)" "$(lib avutil)" -Wl,--end-group \
        "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl
done
g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -I"$m" -c "$repo/tests/v7-ng19/test_subformats.cpp" -o "$out/formats.o"
g++ -pthread -o "$out/subformats-test" "$out/formats.o" "$out/subtitle_layers.o" "$out/sd_lavc.o" "${objs[@]}" "$base"/app_*.o \
    -Wl,--start-group "$(lib avfilter)" "$(lib swscale)" "$(lib avformat)" "$(lib avcodec)" "$(lib swresample)" "$(lib avutil)" -Wl,--end-group \
    "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl
[[ "${V7_BUILD_ONLY:-0}" == 1 ]] && exit 0
# (not nm | grep -q: with pipefail, grep leaving early makes nm fail)
[[ "$(nm "$out/layers-test")" == *" T v7_sub_layers_plan"* ]] || { echo "layers-test lacks the planner" >&2; exit 1; }
[[ "$(nm "$out/rgba-test")" != *" T v7_sub_layers_plan"* ]] || { echo "rgba-test has the planner" >&2; exit 1; }
media="$(realpath "$1")"
sid="$2"
shift 2
rm -f "$out"/shots/*.ppm
"$out/layers-test" "$media" "$sid" "$out/shots/layers" "$@" > /dev/null
"$out/rgba-test" "$media" "$sid" "$out/shots/rgba" "$@" > /dev/null
"$out/rgba-test" "$media" no "$out/shots/none" "$@" > /dev/null   # no subtitle: proves the subtitle drew something
python3 -I - "$out/shots" "$@" <<'PY'
import sys
from pathlib import Path
shots, times = Path(sys.argv[1]), sys.argv[2:]
def ppm(p):
    data = p.read_bytes()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]
worst_all = 0
for t in times:
    w, h, a = ppm(shots / f"layers-{t}.ppm")
    w2, h2, b = ppm(shots / f"rgba-{t}.ppm")
    w3, h3, c = ppm(shots / f"none-{t}.ppm")
    assert (w, h) == (w2, h2) == (w3, h3) and len(a) == len(b) == len(c)
    drawn = sum(1 for i in range(0, len(b), 3) if b[i:i + 3] != c[i:i + 3])
    if not drawn:
        sys.exit(f"t={t}: no subtitle on the picture (choose a time when one is shown)")
    diffs = [abs(x - y) for x, y in zip(a, b)]
    worst, mean = max(diffs), sum(diffs) / len(diffs)
    over = sum(1 for d in diffs if d > 4)
    worst_all = max(worst_all, worst)
    print(f"t={t}: {w}x{h}, {drawn} pixels show the subtitle; largest difference {worst} levels, mean {mean:.4f}, "
          f"values over 4 levels: {over}")
print(f"largest difference over all times: {worst_all}")
if worst_all > 4:
    sys.exit("the layers differ from mpv's RGBA subtitles by more than 8-bit rounding")
PY
