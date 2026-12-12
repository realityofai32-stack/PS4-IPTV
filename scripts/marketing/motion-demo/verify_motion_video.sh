#!/bin/bash
# verify_motion_video.sh <workdir> <video> <scale 1|2>: checks the comparison video against the engine's own output.
#   timing   every frame 1001/60000 s apart (59.94 fps), the expected number of frames, BT.709 tags
#   cadence  per shot and panel: frames that repeat the one before (the 24 FPS side repeats ~60 %, the 3:2 pattern of a
#            60 Hz screen; the 60 FPS side should not)
#   fidelity per shot and panel: PSNR of the video against the engine's frames (index-aligned). Both panels must lose
#            the same in encoding, so the comparison stays fair.
# scale: 1 = the 3840x2160 master, 2 = the 1920x1080 version (the engine's frames are scaled down the same way first)
set -euo pipefail
export LC_ALL=C
work="${1:?workdir}"; v="${2:?video}"; s="${3:-1}"
shots=(bbb-meadow:0 tos-walk:140 tos-orbit:140 bbb-bunny:0 sintel-dragon:0 sintel-desert:0)
echo "== $(basename "$v")  ($(stat -c %s "$v") bytes)"
ffprobe -v error -select_streams v:0 -show_entries \
  stream=codec_name,profile,width,height,r_frame_rate,avg_frame_rate,nb_frames,pix_fmt,color_space,color_transfer,color_primaries,color_range,bit_rate \
  -of default=nw=1 "$v" | paste -sd' '
ffprobe -v error -select_streams v:0 -show_entries packet=pts -of csv=p=0 "$v" | sort -n |
  awk 'NR>1{c[$1-p]++} {p=$1} END{for(k in c) printf "timestamp step %s (time base 1/60000) x %d\n", k, c[k]}'
start=180
N="settb=1/60000,setpts=N*1001"
for e in "${shots[@]}"; do
  name=${e%%:*}; bar=${e##*:}
  n=$(grep -c ' ' "$work/shots/$name/shot.txt")
  made=$(grep -c ' made ' "$work/shots/$name/shot.txt")
  ph=$(( (1080 - 2 * bar) / s )); pw=$((1912 / s)); top=$(( (540 + bar) / s ))
  line="$name: $n frames, engine made $made"
  for k in off on; do
    x=$([ $k = on ] && echo $((1924 / s)) || echo $((4 / s)))
    ref="[1:v]$N,crop=1912:$((1080 - 2 * bar)):4:$bar"
    [ "$s" = 2 ] && ref="$ref,scale=$pw:$ph:flags=lanczos"
    p=$(ffmpeg -nostdin -v info -i "$v" -f yuv4mpegpipe -i "$work/shots/$name/$k.y4m" -filter_complex \
      "[0:v]trim=start_frame=$start:end_frame=$((start + n)),$N,crop=$pw:$ph:$x:$top,split[a][c];$ref[b];[a][b]psnr;[c]scale=480:-2,signalstats,metadata=print:key=lavfi.signalstats.YDIF:file=$work/ydif-$k.txt,nullsink" \
      -f null - 2>&1 | grep -o 'average:[0-9.inf]*' | head -1)
    rep=$(paste - - < "$work/ydif-$k.txt" | awk 'NR>1{split($4,b,"="); if (b[2] < 0.02) r++; t++} END{printf "%d/%d", r, t}')
    line="$line | $k: PSNR ${p#average:} dB, repeats $rep"
  done
  echo "$line"
  start=$((start + n))
done
