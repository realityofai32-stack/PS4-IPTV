#!/usr/bin/env bash
# NG18 validation media: low-bitrate dark film for Picture Restoration's console steps.
#   ng18-dark-1080p24.mkv  10 s of Elephants Dream (frames 600-839 of Xiph's 1080p master, uncompressed), encoded the
#                          way an IPTV channel is: x264 veryfast, constant 2.5 Mbit/s, 2 s GOP, no sound
# Elephants Dream (c) 2006 Blender Foundation / Netherlands Media Art Institute, CC BY 2.5, https://orange.blender.org
#   make_media.sh <work dir> <media out dir>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
work="${1:?work dir}"; out="${2:?media out dir}"; mkdir -p "$work" "$out"
bash "$repo/tests/v7-ng18/fetch_footage.sh" "$work" 240 dark-anim >/dev/null
src="$work/dark-anim.yuv"
[[ $(stat -c %s "$src") == $((1920 * 1080 * 3 / 2 * 240)) ]] || { echo "FAIL: $src is not 240 pictures"; exit 1; }
ffmpeg -nostdin -v error -y -f rawvideo -pix_fmt yuv420p -s 1920x1080 -r 24 -i "$src" \
    -c:v libx264 -preset veryfast -profile:v high -level 4.0 -b:v 2500k -minrate 2500k -maxrate 2500k \
    -bufsize 2500k -x264-params nal-hrd=cbr:keyint=48:min-keyint=48:scenecut=0 -pix_fmt yuv420p \
    -metadata title="V7 NG18 low-bitrate dark film (Elephants Dream, CC BY 2.5)" "$out/ng18-dark-1080p24.mkv"
ffprobe -v error -show_entries format=duration,bit_rate,size -of compact "$out/ng18-dark-1080p24.mkv"
(cd "$out" && sha256sum ng18-dark-1080p24.mkv)
