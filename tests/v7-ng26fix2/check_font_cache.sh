#!/usr/bin/env bash
# NG26-FIX2: builds and runs font_cache_check.cpp against the console's libass / FreeType / FriBidi (build/host-ass,
# made by tests/v7-ng22's tools) with V7's link wraps, as the PS4 links them.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
ass="$repo/build/host-ass"
out="${V7_TEST_OUT:-$repo/build/v7-ng26fix2-work/font-cache}"
mkdir -p "$out/run"
s="$repo/src"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -pthread -DV7_SUBPROBE_HOST -I"$ass/libass/include" -I"$s" \
    "$here/font_cache_check.cpp" "$s/player/subtitle_probe.cpp" "$s/player/subtitle_font_cache.cpp" \
    "$s/platform/fs.cpp" "$s/platform/log.cpp" "$s/platform/clock.cpp" "$s/platform/redact.cpp" \
    "$s/core/format.cpp" "$s/core/utf8.cpp" "$s/i18n/i18n.cpp" "$s/i18n/strings_en.cpp" "$s/i18n/strings_tr.cpp" \
    -Wl,--wrap=sub_get_bitmaps,--wrap=ass_render_frame,--wrap=FT_New_Face,--wrap=FT_New_Memory_Face \
    "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl \
    -o "$out/font_cache_check"
"$out/font_cache_check" "$repo/third_party/fonts-subtitles/V7Subtitles.ttf" "$out/run"
# NG27: FreeType refusing the kept copy (a process of its own): the file is opened instead
rm -rf "$out/run-refused"; mkdir -p "$out/run-refused"
"$out/font_cache_check" "$repo/third_party/fonts-subtitles/V7Subtitles.ttf" "$out/run-refused" refused
