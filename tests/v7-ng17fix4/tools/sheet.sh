#!/bin/bash
# sheet.sh <w> <h> <first> <count> <tile width> <out.png> <file.y>...: one row of output pictures per file
set -euo pipefail
w=$1 h=$2 first=$3 count=$4 tw=$5 out=$6; shift 6
args=(); fc=""; i=0
for f in "$@"; do
  args+=(-f rawvideo -pix_fmt gray -s ${w}x${h} -i "$f")
  fc+="[$i:v]select='between(n,$first,$((first+count-1)))',scale=$tw:-2,pad=iw+4:ih+4:2:2:white,tile=${count}x1[r$i];"
  i=$((i+1))
done
ins=""; for ((j=0;j<i;j++)); do ins+="[r$j]"; done
ffmpeg -v error -y "${args[@]}" -filter_complex "${fc}${ins}vstack=inputs=$i[o]" -map "[o]" -frames:v 1 "$out"
