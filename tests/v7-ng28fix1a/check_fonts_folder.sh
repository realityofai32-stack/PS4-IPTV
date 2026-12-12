#!/usr/bin/env bash
# NG28-FIX1A (from NG28-FIX2): builds and runs fonts_folder_check.cpp against the console's libass / FreeType / FriBidi
# (build/host-ass) with V7's link wraps, as the PS4 links them (CMakeLists.txt).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
ass="$repo/build/host-ass"
"$repo/tests/subtitles/build-host-ass-stack.sh" > /dev/null
out="${V7_TEST_OUT:-$repo/build/v7-ng28fix1a-work/fonts-folder}"
rm -rf "${out:?}/run"; mkdir -p "$out/run"
s="$repo/src"
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -pthread -DV7_SUBPROBE_HOST -I"$ass/libass/include" -I"$s" \
    "$here/fonts_folder_check.cpp" "$s/player/subtitle_probe.cpp" "$s/player/subtitle_font_cache.cpp" \
    "$s/platform/fs.cpp" "$s/platform/log.cpp" "$s/platform/clock.cpp" "$s/platform/redact.cpp" \
    "$s/core/format.cpp" "$s/core/utf8.cpp" "$s/i18n/i18n.cpp" "$s/i18n/strings_en.cpp" "$s/i18n/strings_tr.cpp" \
    -Wl,--wrap=sub_get_bitmaps,--wrap=ass_render_frame,--wrap=FT_New_Face,--wrap=FT_New_Memory_Face,--wrap=ass_set_fonts_dir,--wrap=ass_set_fonts \
    "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lstdc++ -lm -ldl \
    -o "$out/fonts_folder_check"
"$out/fonts_folder_check" "$repo" "$out/run"
