#!/usr/bin/env bash
# NG22: the console Validation's subtitle files. NG19's film (Sintel trailer, CC BY 3.0, 25 s, with its sound) with
# an embedded SubRip track in Turkish holding the four lines of NG19's SAMI file (player/bench/subtitle_text_check.h),
# each twice, 2.5 s on screen, in the ways the console's films (John Wick 1 and 3, NG21) can carry them:
#   ng22-sub-zerodur.mkv   UTF-8, every block with BlockDuration 0 (mpv 0.34.1 shows none of them)
#   ng22-sub-cp1254.mkv    the text in Windows-1254 bytes, muxed as it was (mpv shows broken letters)
#   ng22-sub-normal.mkv    UTF-8 with durations: subtitles off at the start, its track turned on while it plays
#   make_media.sh <NG19 media dir> <out dir>
set -euo pipefail
export LC_ALL=C
ng19="${1:?NG19 media dir}"
out="${2:?out dir}"
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$out"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
python3 -I - "$work" <<'PY'
import sys
cues = [(1.0, "Şimdi değil, İstanbul'a gidiyoruz."), (4.0, "Çığ düştü: ağaçlar, öğle güneşi."),
        (7.0, "Işık söndü mü? Gözlüğüm nerede?"), (10.0, "İyi geceler, sevgili dinleyiciler.")]
def stamp(t):
    ms = int(round(t * 1000))
    return '%02d:%02d:%02d,%03d' % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)
blocks = []
for k in range(2):
    for start, text in cues:
        s = start + 12 * k
        blocks.append(f"{len(blocks) + 1}\n{stamp(s)} --> {stamp(s + 2.5)}\n{text}\n")
srt = "\n".join(blocks)
open(sys.argv[1] + "/tur.srt", "w", encoding="utf-8").write(srt)
open(sys.argv[1] + "/tur-cp1254.srt", "wb").write(srt.encode("cp1254"))
PY
mux() {   # <out> <srt> [options for the subtitle input]
    local o="$1" srt="$2"
    shift 2
    nice ffmpeg -nostdin -v error -y -i "$ng19/ng19-film-pgs-1080p24.mkv" "$@" -i "$srt" -map 0:v -map 0:a -map 1:0 \
        -c copy -metadata:s:s:0 language=tur -metadata:s:s:0 title="Türkçe" -disposition:s:0 0 \
        -metadata title="V7 NG22 film with Turkish SubRip subtitles (Sintel trailer, CC BY 3.0)" "$o"
}
mux "$out/ng22-sub-normal.mkv" "$work/tur.srt"
mux "$out/ng22-sub-zerodur.mkv" "$work/tur.srt"
python3 -I "$here/sub_media.py" zerodur "$out/ng22-sub-zerodur.mkv" 3
mux "$out/ng22-sub-cp1254.mkv" "$work/tur-cp1254.srt"
for f in normal zerodur cp1254; do
    ffprobe -v error -select_streams s -show_packets -show_entries packet=pts_time,duration_time \
        -of csv=p=0 "$out/ng22-sub-$f.mkv" | awk 'NR <= 2' | tr '\n' ' '
    echo " <- ng22-sub-$f.mkv"
done
