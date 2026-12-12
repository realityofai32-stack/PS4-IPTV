#!/bin/bash
# view.sh <name> <w> <h> <footage.yuv> <made.y> <pic> <step> <crop w:h:x:y or full> <scale width> <out.png>
# rows: source A | made | real middle | source B ; second row: |made-real|*4 | |repeat-real|*4 (repeat = nearer source A)
set -euo pipefail
n=$1 w=$2 h=$3 src=$4 made=$5 pic=$6 step=$7 crop=$8 sw=$9 out=${10}
a=$((pic*step)); t=$((a+step/2)); b=$((a+step))
cf=""; [[ $crop != full ]] && cf="crop=$crop,"
ffmpeg -v error -y \
  -f rawvideo -pix_fmt yuv420p -s ${w}x$h -i "$src" \
  -f rawvideo -pix_fmt gray -s ${w}x$h -i "$made" \
  -filter_complex "[0:v]format=gray,split=3[s0][s1][s2];\
[s0]select='eq(n\,$a)'[A];[s1]select='eq(n\,$t)',split=3[T][T2][T3];[s2]select='eq(n\,$b)'[B];\
[1:v]select='eq(n\,$pic)',split=2[M][M2];\
[M2][T2]blend=all_mode=difference,lutyuv=y='min(val*4\,255)'[DM];\
[A]split=2[A1][A2];[A2][T3]blend=all_mode=difference,lutyuv=y='min(val*4\,255)'[DR];\
[A1]${cf}scale=$sw:-2[a];[M]${cf}scale=$sw:-2[m];[T]${cf}scale=$sw:-2[t];[B]${cf}scale=$sw:-2[b];\
[DM]${cf}scale=$sw:-2[dm];[DR]${cf}scale=$sw:-2[dr];\
[a][m][t][b]hstack=4[r1];[dm][dr]hstack=2,pad=iw*2:ih[r2];[r1][r2]vstack=2" -frames:v 1 "$out"
