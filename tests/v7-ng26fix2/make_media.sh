#!/usr/bin/env bash
# NG26-FIX2: the Validation's subtitle file for track switching and font requests. NG19's film (Sintel trailer, CC BY
# 3.0, 25 s, with its sound) with two Turkish text tracks holding the four lines of NG19's SAMI file
# (player/bench/subtitle_text_check.h), each twice, 2.5 s on screen, as ng22-sub-normal.mkv:
#   track 1  SubRip (as ng22-sub-normal.mkv)
#   track 2  ASS whose style asks for "Arial" (no such font on the console: libass falls back to V7's subtitle font,
#            the font NG26-FIX2 serves from memory), the same lines without override tags
#   make_media.sh <NG19 media dir> <out dir>
set -euo pipefail
export LC_ALL=C
ng19="${1:?NG19 media dir}"
out="${2:?out dir}"
mkdir -p "$out"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
python3 -I - "$work" <<'PY'
import sys
cues = [(1.0, "Şimdi değil, İstanbul'a gidiyoruz."), (4.0, "Çığ düştü: ağaçlar, öğle güneşi."),
        (7.0, "Işık söndü mü? Gözlüğüm nerede?"), (10.0, "İyi geceler, sevgili dinleyiciler.")]
def srt_stamp(t):
    ms = int(round(t * 1000))
    return '%02d:%02d:%02d,%03d' % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)
def ass_stamp(t):
    cs = int(round(t * 100))
    return '%d:%02d:%02d.%02d' % (cs // 360000, cs // 6000 % 60, cs // 100 % 60, cs % 100)
blocks, events = [], []
for k in range(2):
    for start, text in cues:
        s = start + 12 * k
        blocks.append(f"{len(blocks) + 1}\n{srt_stamp(s)} --> {srt_stamp(s + 2.5)}\n{text}\n")
        events.append(f"Dialogue: 0,{ass_stamp(s)},{ass_stamp(s + 2.5)},Default,,0,0,0,,{text}")
open(sys.argv[1] + "/tur.srt", "w", encoding="utf-8").write("\n".join(blocks))
ass = """[Script Info]
ScriptType: v4.00+
PlayResX: 1920
PlayResY: 1080
WrapStyle: 0

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Arial,64,&H00FFFFFF,&H000000FF,&H00000000,&H64000000,-1,0,0,0,100,100,0,0,1,3,1,2,60,60,60,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
""" + "\n".join(events) + "\n"
open(sys.argv[1] + "/tur.ass", "w", encoding="utf-8").write(ass)
PY
nice ffmpeg -nostdin -v error -y -i "$ng19/ng19-film-pgs-1080p24.mkv" -i "$work/tur.srt" -i "$work/tur.ass" \
    -map 0:v -map 0:a -map 1:0 -map 2:0 -c copy \
    -metadata:s:s:0 language=tur -metadata:s:s:0 title="Türkçe" -disposition:s:0 0 \
    -metadata:s:s:1 language=tur -metadata:s:s:1 title="Türkçe (ASS)" -disposition:s:1 0 \
    -metadata title="V7 NG26-FIX2 film with Turkish SubRip and ASS subtitles (Sintel trailer, CC BY 3.0)" \
    "$out/ng26fix2-sub-tracks.mkv"
ffprobe -v error -show_entries stream=index,codec_name:stream_tags=title -of csv=p=0 "$out/ng26fix2-sub-tracks.mkv"
