#!/usr/bin/env bash
# NG18: controlled compressed versions of the reference clips (fetch_footage.sh) at realistic IPTV and VOD bitrates,
# decoded back to raw 4:2:0 for the evaluation. Rates per 1920x1080 / 1280x720 / 704x576:
#   iptv-low   x264 veryfast, constant 2.5 / 1.2 / 0.9 Mbit/s (a crowded IPTV multiplex)
#   iptv       x264 veryfast, constant 4.5 / 2.2 / 1.6 Mbit/s (typical IPTV)
#   vod        x264 medium, 6 / 3 / 2 Mbit/s average (a VOD service)
#   mpeg2      MPEG-2, 8 / 4 / 2.5 Mbit/s (older DVB/IPTV: no in-loop deblocking)
#   make_encodes.sh <footage dir> <output dir>
set -euo pipefail
src="$(realpath "${1:?footage}")"; out="${2:?out}"; mkdir -p "$out"; cd "$out"
while read -r name size fps; do
  w=${size%x*}
  case $w in 1920) rl=2500 rm=4500 rv=6000 r2=8000 ;; 1280) rl=1200 rm=2200 rv=3000 r2=4000 ;; *) rl=900 rm=1600 rv=2000 r2=2500 ;; esac
  in=(-f rawvideo -pix_fmt yuv420p -s "$size" -r "$fps" -i "$src/$name.yuv")
  enc() {   # variant codec args...
    local v=$1; shift
    [[ -f $name-$v.yuv ]] && return
    ffmpeg -nostdin -v error -y "${in[@]}" "$@" "$name-$v.mkv"
    ffmpeg -nostdin -v error -y -i "$name-$v.mkv" -pix_fmt yuv420p -f rawvideo "$name-$v.yuv"
    rm "$name-$v.mkv"
  }
  enc iptv-low -threads 4 -c:v libx264 -preset veryfast -b:v ${rl}k -maxrate ${rl}k -bufsize ${rl}k -g 50 -bf 2
  enc iptv -threads 4 -c:v libx264 -preset veryfast -b:v ${rm}k -maxrate ${rm}k -bufsize ${rm}k -g 50 -bf 2
  enc vod -threads 4 -c:v libx264 -preset medium -b:v ${rv}k -maxrate $((rv * 2))k -bufsize $((rv * 2))k -g 48
  enc mpeg2 -threads 4 -c:v mpeg2video -b:v ${r2}k -maxrate ${r2}k -bufsize $((r2 / 2))k -g 12 -bf 2
done < "$src/sizes.txt"
ls | wc -l
