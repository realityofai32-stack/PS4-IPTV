#!/usr/bin/env bash
# NG21 validation media: the sound formats of films, series and broadcasts, each with 20 s of film-1080p24.mkv's
# picture (H.264, copied: the decoder's load is a real film's) and a synthetic programme made by FFmpeg (aevalsrc: no
# third-party sound). Written next to the NG7 - NG20 files in the Validation media folder; src/player/bench/
# media_files.inc lists their sizes.
#
# The surround programme ("film"), the same in every surround file:
#   front left / right   music: two chords
#   centre               dialogue: 300 Hz and 1.2 kHz, opened and closed four times a second (syllables)
#   LFE                  45 Hz
#   surrounds            effects: 3 kHz and 5.1 kHz
#   from 8 to 12 s       a loud scene: every channel near full scale (0.94 - 0.95). Mixed down to stereo with mpv's
#                        own matrix it peaks about +7 dB over full scale: clipped without V7's limiter (NG21).
# The stereo programme ("dialogue"): quiet speech-like centre (-24 dBFS) with loud bursts (-3 dBFS) every 4 s, for
# dialogue enhancement, night mode and audio delay.
#
#   ng21-ac3-51.mkv        AC-3 5.1, 448 kbit/s (DVD, TV, most streams)
#   ng21-eac3-51.mkv       E-AC-3 5.1, 640 kbit/s (streaming services' "DD+")
#   ng21-aac-51.mp4        AAC-LC 5.1, 384 kbit/s, in MP4
#   ng21-dts-51.mkv        DTS 5.1 (core), 1509 kbit/s (Blu-ray rips)
#   ng21-truehd-51.mkv     Dolby TrueHD 5.1, lossless (Blu-ray remuxes)
#   ng21-flac-71.mkv       FLAC 7.1, lossless
#   ng21-opus-51.mkv       Opus 5.1 (back surrounds: the layout Opus maps), 256 kbit/s (WebM / YouTube rips)
#   ng21-mp2-stereo.ts     MPEG-TS with MPEG-1 Layer II stereo, 256 kbit/s (DVB broadcast)
#   ng21-dialogue-stereo.mkv  AAC stereo, 192 kbit/s
#
#   make_media.sh <validation media dir (validation-media-ng7)> <new out dir>
set -euo pipefail
export LC_ALL=C
media="${1:?validation media dir}"; out="${2:?out dir}"
film="$media/film-1080p24.mkv"
[[ -f "$film" ]] || { echo "FAIL: missing $film" >&2; exit 1; }
mkdir "$out"
ff() { ffmpeg -nostdin -v error -y "$@"; }
secs=20

# one channel each; L = 1 + gain in the loud scene
loud() { echo "(1+$1*between(t\\,8\\,12))"; }
syll="(0.5+0.5*sin(2*PI*4*t))"
FL="(0.30*sin(2*PI*220*t)+0.15*sin(2*PI*330*t))*$(loud 1.1)"
FR="(0.30*sin(2*PI*247*t)+0.15*sin(2*PI*370*t))*$(loud 1.1)"
FC="(0.40*sin(2*PI*300*t)+0.15*sin(2*PI*1200*t))*$syll*$(loud 0.7)"
LFE="0.50*sin(2*PI*45*t)*$(loud 0.9)"
SL="(0.25*sin(2*PI*3000*t)+0.20*sin(2*PI*5100*t))*$(loud 1.1)"
SR="(0.25*sin(2*PI*3100*t)+0.20*sin(2*PI*5000*t))*$(loud 1.1)"
BL="(0.25*sin(2*PI*2600*t)+0.20*sin(2*PI*4300*t))*$(loud 1.1)"
BR="(0.25*sin(2*PI*2700*t)+0.20*sin(2*PI*4400*t))*$(loud 1.1)"
s51="aevalsrc=exprs=$FL|$FR|$FC|$LFE|$SL|$SR:channel_layout=5.1(side):sample_rate=48000:duration=$secs"
s71="aevalsrc=exprs=$FL|$FR|$FC|$LFE|$BL|$BR|$SL|$SR:channel_layout=7.1:sample_rate=48000:duration=$secs"
# stereo: speech-like centre at -24 dBFS, a loud burst (-3 dBFS, 0.1 s rise) for 1 s every 4 s
burst="0.70*sin(2*PI*150*t)*between(mod(t\\,4)\\,2\\,3)"
talk="0.063*(sin(2*PI*300*t)+0.4*sin(2*PI*1200*t))*$syll"
s20="aevalsrc=exprs=$talk+$burst|$talk+$burst:channel_layout=stereo:sample_rate=48000:duration=$secs"

with() {   # with <file> <audio source> <encoder options...>
    local file="$1" src="$2"
    shift 2
    ff -i "$film" -f lavfi -i "$src" -map 0:v:0 -map 1:a:0 -t "$secs" -c:v copy "$@" "$out/$file"
}
with ng21-ac3-51.mkv "$s51" -c:a ac3 -b:a 448k
with ng21-eac3-51.mkv "$s51" -c:a eac3 -b:a 640k
with ng21-aac-51.mp4 "${s51/5.1(side)/5.1}" -c:a aac -b:a 384k
with ng21-dts-51.mkv "$s51" -strict -2 -c:a dca -b:a 1509k
with ng21-truehd-51.mkv "$s51" -strict -2 -c:a truehd
with ng21-flac-71.mkv "$s71" -c:a flac
with ng21-opus-51.mkv "${s51/5.1(side)/5.1}" -c:a libopus -b:a 256k -mapping_family 1
with ng21-mp2-stereo.ts "$s20" -c:a mp2 -b:a 256k -bsf:v h264_mp4toannexb
with ng21-dialogue-stereo.mkv "$s20" -c:a aac -b:a 192k
(cd "$out" && sha256sum ./*.mkv ./*.mp4 ./*.ts > SHA256SUMS.txt)
for f in "$out"/ng21-*; do
    printf '%s  %s  ' "$(basename "$f")" "$(stat -c %s "$f")"
    ffprobe -v error -select_streams a:0 -show_entries stream=codec_name,channels,channel_layout,sample_rate \
        -of csv=p=0 "$f"
done
