#!/usr/bin/env bash
# NG18-FIX1 validation media: demanding real footage at an IPTV channel's bitrate, for Picture Restoration with 60 FPS
# smoothing held over half a minute (the console's play-restore-60-water).
#   ng18fix1-water-iptv-1080p2997.mkv  NG17's water clip (ng17-water-1080p2997.mkv: 10 s of real water, 35 Mbit/s) three
#                                      times in a row, encoded as a starved channel: x264 veryfast, constant 4 Mbit/s,
#                                      2 s GOP, no sound. 30 s; the joins are scene cuts.
#   make_media.sh <ng17-water-1080p2997.mkv> <media out dir>
set -euo pipefail
export LC_ALL=C
src="${1:?ng17-water-1080p2997.mkv}"; out="${2:?media out dir}"; mkdir -p "$out"
name=ng18fix1-water-iptv-1080p2997.mkv
ffmpeg -nostdin -v error -y -stream_loop 2 -i "$src" -an -t 30.03 -r 30000/1001 \
    -c:v libx264 -preset veryfast -profile:v high -level 4.1 -b:v 4000k -minrate 4000k -maxrate 4000k -bufsize 4000k \
    -x264-params nal-hrd=cbr:keyint=60:min-keyint=60:scenecut=0 -threads 4 -pix_fmt yuv420p \
    -metadata title="V7 NG18-FIX1 water at an IPTV bitrate (from NG17's water clip)" "$out/$name"
ffprobe -v error -show_entries format=duration,bit_rate,size -of compact "$out/$name"
(cd "$out" && sha256sum "$name")
