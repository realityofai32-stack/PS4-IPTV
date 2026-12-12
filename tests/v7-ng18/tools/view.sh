#!/usr/bin/env bash
# NG18: one comparison picture: reference | input | restored, a crop of frame N, scaled, optionally brightened.
#   view.sh <WxH> <frame> <crop w:h:x:y> <zoom> <gain (1 = as is)> <out.png> <ref.yuv> <input.yuv> <restored.yuv>
set -euo pipefail
size=$1 n=$2 crop=$3 zoom=$4 gain=$5 out=$6; shift 6
args=(); i=0; f=""
for y in "$@"; do
  args+=(-f rawvideo -pix_fmt yuv420p -s "$size" -i "$y")
  f+="[$i]select=eq(n\\,$n),crop=$crop,scale=iw*$zoom:ih*$zoom:flags=neighbor,format=rgb24,lutrgb=r='clip(val*$gain,0,255)':g='clip(val*$gain,0,255)':b='clip(val*$gain,0,255)',pad=iw+8:ih:0:0:white[v$i];"
  i=$((i + 1))
done
inputs=""; for ((k = 0; k < i; k++)); do inputs+="[v$k]"; done
ffmpeg -nostdin -v error -y "${args[@]}" -filter_complex "${f}${inputs}hstack=inputs=$i" -frames:v 1 "$out"
