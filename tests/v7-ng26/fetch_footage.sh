#!/usr/bin/env bash
# NG26: real native high-frame-rate footage for the PC evaluation of motion smoothing and Picture Restoration
# (raw 8-bit 4:2:0 1920x1080 unless noted, local only).
#   fetch_footage.sh <outdir>
# Netflix Chimera / El Fuente previews (media.xiph.org/video/derf/webm, 59.94 fps, scaled to 1920x1080):
#   (C) Netflix Inc., CC BY-NC-ND 4.0: non-commercial evaluation only, never redistributed (the scaled frames stay
#   on this PC; nothing derived goes into the repository, a package or the USB stick).
# Xiph derf y4m (HTTP ranges, only the frames used): SVT 50 fps sequences and the 60 fps "soccer" sequence, research
#   test material, local evaluation only.
# 61 frames each: 2 x 30 + 1 and 3 x 20 + 1, so the 1-in-2 (25/30 fps sources) and 1-in-3 (about 20 fps sources, the
# motion of a 24 fps film) ground truths both use every frame.
set -euo pipefail
export LC_ALL=C
out="${1:?outdir}"; mkdir -p "$out"; cd "$out"
base=https://media.xiph.org/video/derf
N=61

netflix() {   # name first short
  local name=$1 first=$2 short=$3
  [[ -f $short.yuv ]] && return
  [[ -f $name.webm ]] || curl -sf --max-time 900 -o "$name.webm" "$base/webm/${name}_4096x2160_60fps_10bit_420.webm"
  ffmpeg -nostdin -v error -i "$name.webm" \
    -vf "select='between(n\,$first\,$((first + N - 1)))',scale=1920:1080:flags=lanczos,format=yuv420p" \
    -fps_mode passthrough -f rawvideo "$short.yuv"
  echo "$short 1920x1080 netflix $name $first" >> sizes.txt
}
xiph() {   # name first short -> <short>.yuv at the file's size
  local name=$1 first=$2 short=$3
  [[ -f $short.yuv ]] && return
  local url="$base/y4m/$name.y4m" header w h size frame from
  header=$(curl -sf -r 0-200 "$url" | head -1)
  w=$(sed 's/.* W\([0-9]*\).*/\1/' <<<"$header"); h=$(sed 's/.* H\([0-9]*\).*/\1/' <<<"$header")
  if grep -q C422 <<<"$header"; then size=$((w * h * 2)); else size=$((w * h * 3 / 2)); fi
  frame=$((size + 6)); from=$((${#header} + 1 + first * frame))
  { printf '%s\n' "$header"; curl -sf -r "$from-$((from + N * frame - 1))" "$url"; } \
    | ffmpeg -nostdin -v error -i - -pix_fmt yuv420p -f rawvideo "$short.yuv"
  echo "$short ${w}x$h xiph $name $first" >> sizes.txt
}

# camera pans, the picture's edges: aerial pan, pan past trees close to the camera (parallax), slow pan over a town,
# driving forward (the roadside leaves at the edges), a roller coaster (fast, near objects)
netflix Netflix_Aerial 120 aerial
xiph park_joy_1080p50 100 parkjoy
xiph old_town_cross_1080p50 100 oldtown
netflix Netflix_DrivingPOV 120 driving
netflix Netflix_RollerCoaster 120 coaster
# camera and objects moving independently, crowds, fast movement
netflix Netflix_Crosswalk 60 crosswalk
netflix Netflix_FoodMarket 60 market
netflix Netflix_PierSeaside 60 pier
xiph crowd_run_1080p50 100 crowd
xiph ducks_take_off_1080p50 100 ducks
netflix Netflix_BoxingPractice 60 boxing
netflix Netflix_Dancers 60 dancers
xiph soccer_4cif 60 soccer
# changing light: fire and torches at night, a bar's lights, a lit tunnel with a flag; dark interiors
netflix Netflix_RitualDance 300 ritual
netflix Netflix_BarScene 300 bar
netflix Netflix_TunnelFlag 300 tunnel
netflix Netflix_Narrator 60 narrator
rm -f ./*.webm
ls -la
