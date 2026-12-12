#!/bin/bash
# strip.sh <out dir with name.y> <name> <w> <h> <src.yuv> <first out pic> <last out pic> <csv> <png> [crop w:h:x:y] [scale]
# one row: each output picture (made or source) with the native (held source) below
set -euo pipefail
o=$1 n=$2 w=$3 h=$4 src=$5 a=$6 b=$7 csv=$8 png=$9 crop=${10:-full} sw=${11:-640}
cf=""; [[ $crop != full ]] && cf="crop=$crop,"
cnt=$((b-a+1))
ffmpeg -v error -y -f rawvideo -pix_fmt gray -s ${w}x$h -i "$o/$n.y" -f rawvideo -pix_fmt gray -s ${w}x$h -i "$o/$n-native.y" \
 -filter_complex "[0:v]select='between(n\,$a\,$b)',${cf}scale=$sw:-2,tile=${cnt}x1[r1];[1:v]select='between(n\,$a\,$b)',${cf}scale=$sw:-2,tile=${cnt}x1[r2];[r1][r2]vstack" -frames:v 1 "$png"
