#!/usr/bin/env bash
# NG18-FIX1: one comparison picture of dark areas: master | input | restored..., a crop of frame N, scaled, with the
# shadows lifted (luma (v - 16) * gain + 16) and colour deviations amplified ((v - 128) * cgain + 128), so blotches,
# blocks and bands that a dark living room shows are visible on any screen. gain 1 and cgain 1: as it is.
#   view.sh <WxH> <frame> <crop w:h:x:y> <zoom> <gain> <cgain> <out.png> <yuv>...
set -euo pipefail
size=$1 n=$2 crop=$3 zoom=$4 gain=$5 cgain=$6 out=$7; shift 7
args=(); i=0; f=""
for y in "$@"; do
  args+=(-f rawvideo -pix_fmt yuv420p -s "$size" -i "$y")
  f+="[$i]select=eq(n\\,$n),crop=$crop,lutyuv=y='clip((val-16)*$gain+16,0,255)':u='clip((val-128)*$cgain+128,0,255)':v='clip((val-128)*$cgain+128,0,255)',scale=iw*$zoom:ih*$zoom:flags=neighbor,format=rgb24,pad=iw+6:ih:0:0:white[v$i];"
  i=$((i + 1))
done
if ((i == 1)); then
  ffmpeg -nostdin -v error -y "${args[@]}" -filter_complex "${f%;}" -map "[v0]" -frames:v 1 "$out"
else
  inputs=""; for ((k = 0; k < i; k++)); do inputs+="[v$k]"; done
  ffmpeg -nostdin -v error -y "${args[@]}" -filter_complex "${f}${inputs}hstack=inputs=$i" -frames:v 1 "$out"
fi
