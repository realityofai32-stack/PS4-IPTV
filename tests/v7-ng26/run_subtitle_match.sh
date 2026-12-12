#!/usr/bin/env bash
# NG26, PC: the Settings subtitle preview against playback (tests/v7-ng26/subtitle_match.cpp), for the five presets and
# custom styles, in English and Turkish. Needs the console's mpv built for the PC (build/v7-ng20-host/mpv-net, from
# tests/v7-ng3/check_mpv.sh with V7_MPV_NETWORK=1) and the PC libass stack (tests/subtitles/build-host-ass-stack.sh).
#   run_subtitle_match.sh <out dir>
# Pass: in every style, at most 0.5 % of the text area's pixels differ by more than 24 levels and the mean difference
# over that area is below 2 levels (mpv blends the libass pictures in its own way, draw_bmp; the shapes are the same).
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$(realpath -m "${1:?out dir}")"
B="$repo/build/v7-ng20-host/mpv-net"; m="$repo/build/media-it/mpv-0.34.1"; ass="$repo/build/host-ass"
mkdir -p "$out/obj"
for f in "$B/sd_ass_v7.o" "$B/demux_v7.o" "$m/libmpv/client.h" "$ass/libass/lib/libass.a"; do
    [[ -e $f ]] || { echo "missing: $f" >&2; exit 1; }
done
cxx() { g++ -std=c++17 -O1 -g -pthread -I"$repo/src" -I"$m" -I"$ass/libass/include" -c "$@"; }
cxx "$repo/tests/v7-ng26/subtitle_match.cpp" -o "$out/obj/match.o"
cxx "$repo/src/player/subtitle_render.cpp" -o "$out/obj/render.o"
cxx "$repo/src/player/subtitle_style.cpp" -o "$out/obj/style.o"
objs=$(ls "$B"/obj/*.o | /usr/bin/grep -v -e '/sub_sd_ass.c.o$' -e '/demux_demux.c.o$')
lib() { echo "$B/ffmpeg/lib/lib$1.a"; }
g++ -pthread -o "$out/subtitle-match" "$out"/obj/{match,render,style}.o "$B"/app_*.o $objs "$B/sd_ass_v7.o" "$B/demux_v7.o" \
    -Wl,--start-group $(lib avfilter) $(lib swscale) $(lib avformat) $(lib avcodec) $(lib swresample) $(lib avutil) \
    -Wl,--end-group "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl \
    -Wl,--wrap=sub_get_bitmaps

# mpv's config folder as the app fills it (src/player/subtitle_font.cpp)
cfg="$out/config"; mkdir -p "$cfg/fonts"
cp "$repo/third_party/fonts-subtitles/V7Subtitles.ttf" "$cfg/subfont.ttf"
cp "$repo/third_party/inter/Inter-Regular.ttf" "$repo/third_party/fonts-fallback/DejaVuSans.ttf" \
   "$repo/third_party/instrument-serif/InstrumentSerif-Regular.ttf" "$cfg/fonts/"
bg=46607A   # a mid blue-grey: outline, shadow and box all show against it
# (the picture itself does not matter: mpv's subtitle pictures are laid over this colour)
[[ -f $out/video.mkv ]] || ffmpeg -nostdin -v error -f lavfi -i "color=c=0x$bg:s=1920x1080:r=24:d=4" -c:v rawvideo -pix_fmt yuv420p "$out/video.mkv"
printf '1\r\n00:00:00,000 --> 00:00:10,000\r\nSubtitles look like this.\r\nAnd a second line, as in a film.\r\n' > "$out/en.srt"
printf '1\r\n00:00:00,000 --> 00:00:10,000\r\nAltyazılar böyle görünür.\r\nÇiğdem, şu ışığı söndürür müsün?\r\n' > "$out/tr.srt"
# the five presets (p0 Default, p1 Boxed, p2 High contrast, p3 Large, p4 Cinema), then single changes from the
# defaults 0200710100 (digits = font size color opacity background backgroundOpacity edge edgeSize shadow position):
# light / classic font, xsmall / xlarge, yellow at 50 %, a solid black box with the outline, a green 75 % box without
# an edge, no edge, a thick soft edge, a strong shadow, the low and high positions
styles=(p0 p1 p2 p3 p4
        1200710100 2200710100 0000710100 0400710100 0212710100 0200740100 0200330000 0200710000 0200710220
        0200710120 0200710101 0200710103)
for lang in en tr; do
    mkdir -p "$out/$lang"
    "$out/subtitle-match" "$cfg" "$out/video.mkv" "$out/$lang.srt" "$out/$lang" "$bg" "${styles[@]}" > "$out/$lang/run.log" 2>&1 \
        || { tail -20 "$out/$lang/run.log"; exit 1; }
done
python3 -I "$repo/tests/v7-ng26/compare_subtitle_match.py" "$out" "${styles[@]}"
