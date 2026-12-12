#!/usr/bin/env bash
# NG22, PC: films shaped like the console's John Wick sessions (an Xtream MKV: H.264 1920x800 23.976, two AC-3
# tracks, Turkish first and default, two SubRip tracks Turkish + English), with subtitles a line every few seconds
# as dialogue comes, and the ways a provider's file can carry them.
#   make_sub_media.sh <out dir> [seconds]
# Files:
#   ng22-subs-normal.mkv      both tracks UTF-8, every block with its duration (mkvmerge / FFmpeg)
#   ng22-subs-cp1254.mkv      the Turkish text in Windows-1254 bytes, muxed as it was (not UTF-8)
#   ng22-subs-zerodur.mkv     the Turkish blocks with BlockDuration 0 (patched in place)
#   ng22-subs-ass.mkv         both tracks as ASS (the native path of sd_ass.c, which V7's patch must leave alone)
#   ng22-subs-tur.srt, ng22-subs-eng.srt, ng22-subs-tur-cp1254.srt  the texts
set -euo pipefail
export LC_ALL=C
out="${1:?out dir}"
secs="${2:-240}"
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$out"
python3 -I "$here/sub_media.py" srt "$out" "$secs"
base="$out/ng22-subs-base.mkv"
if [[ ! -f "$base" ]]; then
    nice ffmpeg -nostdin -v error -y -f lavfi -i "testsrc2=size=1920x800:rate=24000/1001:duration=$secs" \
        -f lavfi -i "sine=frequency=330:sample_rate=48000:duration=$secs" \
        -f lavfi -i "sine=frequency=550:sample_rate=48000:duration=$secs" \
        -map 0:v -map 1:a -map 2:a -c:v libx264 -preset veryfast -crf 26 -g 96 -pix_fmt yuv420p -threads 4 \
        -c:a ac3 -b:a 192k -ac 2 -metadata:s:a:0 language=tur -metadata:s:a:0 title="Türkçe" \
        -metadata:s:a:1 language=eng -metadata:s:a:1 title="İngilizce" -disposition:a:0 default "$base"
fi
mux() {   # <out> <tur srt> [ffmpeg options for the Turkish input]
    local o="$1" tur="$2"
    shift 2
    nice ffmpeg -nostdin -v error -y -i "$base" "$@" -i "$tur" -i "$out/ng22-subs-eng.srt" \
        -map 0 -map 1:s -map 2:s -c copy -metadata:s:s:0 language=tur -metadata:s:s:0 title="Türkçe" \
        -metadata:s:s:1 language=eng -metadata:s:s:1 title="İngilizce" -disposition:s:0 0 -disposition:s:1 0 "$o"
}
mux "$out/ng22-subs-normal.mkv" "$out/ng22-subs-tur.srt"
mux "$out/ng22-subs-cp1254.mkv" "$out/ng22-subs-tur-cp1254.srt"
nice ffmpeg -nostdin -v error -y -i "$out/ng22-subs-normal.mkv" -map 0 -c copy -c:s ass "$out/ng22-subs-ass.mkv"
cp "$out/ng22-subs-normal.mkv" "$out/ng22-subs-zerodur.mkv"
python3 -I "$here/sub_media.py" zerodur "$out/ng22-subs-zerodur.mkv" 4
python3 -I "$here/sub_media.py" check "$out"
