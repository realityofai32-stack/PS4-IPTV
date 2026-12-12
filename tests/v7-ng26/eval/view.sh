#!/bin/bash
# view.sh <w> <h> <footage.yuv> <made.y> <pic> <step> <crop w:h:x:y|full> <tile width> <out.png> [made2.y]
# row 1: source A | made | real | source B ; row 2: |made-real|*4 | |nearer source-real|*4 [| made2 | |made2-real|*4]
set -euo pipefail
w=$1 h=$2 src=$3 made=$4 pic=$5 step=$6 crop=$7 sw=$8 out=$9 made2=${10:-}
per=$((step-1)); pair=$((pic/per)); j=$((pic%per+1))
a=$((pair*step)); t=$((a+j)); b=$((a+step))
nT=3; t4=""; [[ -n ${10:-} ]] && { nT=4; t4="[T4]"; }
near=$a; [[ $((2*j)) -gt $step ]] && near=$b
cf=""; [[ $crop != full ]] && cf="crop=$crop,"
in2=(); fc2=""; r2="[dm][dr]hstack=2,pad=iw*2:ih[r2]"
if [[ -n $made2 ]]; then
  in2=(-f rawvideo -pix_fmt gray -s ${w}x$h -i "$made2")
  fc2="[2:v]select='eq(n\,$pic)',split=2[N][N2];[N2][T4]blend=all_mode=difference,lutyuv=y='min(val*4\,255)'[DN];[N]${cf}scale=$sw:-2[n];[DN]${cf}scale=$sw:-2[dn];"
  r2="[dm][dr][n][dn]hstack=4[r2]"
fi
ffmpeg -v error -y -f rawvideo -pix_fmt yuv420p -s ${w}x$h -i "$src" -f rawvideo -pix_fmt gray -s ${w}x$h -i "$made" "${in2[@]}" \
  -filter_complex "[0:v]format=gray,split=4[s0][s1][s2][s3];\
[s0]select='eq(n\,$a)'[A];[s1]select='eq(n\,$t)',split=$nT[T][T2][T3]$t4;[s2]select='eq(n\,$b)'[B];[s3]select='eq(n\,$near)'[NR];\
[1:v]select='eq(n\,$pic)',split=2[M][M2];\
[M2][T2]blend=all_mode=difference,lutyuv=y='min(val*4\,255)'[DM];\
[NR][T3]blend=all_mode=difference,lutyuv=y='min(val*4\,255)'[DR];${fc2}\
[A]${cf}scale=$sw:-2[a];[M]${cf}scale=$sw:-2[m];[T]${cf}scale=$sw:-2[t];[B]${cf}scale=$sw:-2[b];\
[DM]${cf}scale=$sw:-2[dm];[DR]${cf}scale=$sw:-2[dr];\
[a][m][t][b]hstack=4[r1];$r2;[r1][r2]vstack=2" -frames:v 1 "$out"
