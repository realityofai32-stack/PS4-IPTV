#!/usr/bin/env bash
# NG17-FIX4: real native high-frame-rate footage for the PC evaluation (raw 8-bit 4:2:0, local only).
#   fetch_footage.sh <outdir>   (run from the repository root: the sealed clips come from build/checkpoint-*)
# Netflix Chimera / El Fuente previews (media.xiph.org/video/derf/webm, 59.94 fps, scaled to 1920x1080):
#   (C) Netflix Inc., CC BY-NC-ND 4.0: non-commercial evaluation only, never redistributed (the scaled frames stay
#   on this PC; nothing derived goes into the repository or a package).
# Xiph derf y4m (HTTP ranges, only the frames used): SVT 50 fps sequences and the 60 fps "soccer" sequence, research
#   test material, local evaluation only.
set -euo pipefail
repo="$(pwd)"
out="${1:?outdir}"; mkdir -p "$out"; cd "$out"
base=https://media.xiph.org/video/derf

netflix() {   # name first count -> <short>.yuv 1920x1080
  local name=$1 first=$2 count=$3 short=$4
  [[ -f $short.yuv ]] && return
  [[ -f $name.webm ]] || curl -sf --max-time 600 -o "$name.webm" "$base/webm/${name}_4096x2160_60fps_10bit_420.webm"
  ffmpeg -nostdin -v error -i "$name.webm" -vf "select='between(n\,$first\,$((first + count - 1)))',scale=1920:1080:flags=lanczos,format=yuv420p" \
    -vsync 0 -f rawvideo "$short.yuv"
}
xiph() {   # name first count short -> <short>.yuv at the file's size
  local name=$1 first=$2 count=$3 short=$4
  [[ -f $short.yuv ]] && return
  local url="$base/y4m/$name.y4m" header w h size frame from
  header=$(curl -sf -r 0-200 "$url" | head -1)
  w=$(sed 's/.* W\([0-9]*\).*/\1/' <<<"$header"); h=$(sed 's/.* H\([0-9]*\).*/\1/' <<<"$header")
  if grep -q C422 <<<"$header"; then size=$((w * h * 2)); else size=$((w * h * 3 / 2)); fi
  frame=$((size + 6)); from=$((${#header} + 1 + first * frame))
  { printf '%s\n' "$header"; curl -sf -r "$from-$((from + count * frame - 1))" "$url"; } \
    | ffmpeg -nostdin -v error -i - -pix_fmt yuv420p -f rawvideo "$short.yuv"
  echo "$short ${w}x$h" >> sizes.txt
}

# rapidly changing light: fire and torches at night (dancers), a bar's lights, a lit tunnel with a flag
netflix Netflix_RitualDance 300 61 ritual
netflix Netflix_BarScene 300 61 bar
netflix Netflix_TunnelFlag 300 61 tunnel
# sport and fast limbs: boxing; people and thin lines in a pan: a crosswalk
netflix Netflix_BoxingPractice 60 61 boxing
netflix Netflix_Crosswalk 60 61 crosswalk
# real football at native 60 fps (704x576), runners (crowd), thin lines in a pan (old town)
xiph soccer_4cif 60 61 soccer
xiph crowd_run_1080p50 100 51 crowd
xiph old_town_cross_420_720p50 100 51 oldtown
rm -f ./*.webm

# the sealed validation files (own and Xiph-based), decoded as the evaluation used them (checked byte for byte)
sealed() {   # file short count [seek]
  local file=$1 short=$2 count=$3 seek=${4:-}
  [[ -f $short.yuv ]] && return
  ffmpeg -nostdin -v error ${seek:+-ss $seek} -i "$repo/$file" -frames:v "$count" -f rawvideo -pix_fmt yuv420p "$short.yuv"
}
sealed build/checkpoint-v7-ng17/media/ng17-neon-1080p50.mkv neon50 101
sealed build/checkpoint-v7-ng4/validation-media-ng4/pitch-1080p50.mkv pitch50 101
sealed build/checkpoint-v7-ng17/media/ng17-rain-720p50.mkv rain50 101
sealed build/checkpoint-v7-ng15/media/motion-1080p5994.mkv motion60 91
sealed build/v7-ng7-work/validation-media-ng7/film-1080p24.mkv film24 120 20
sealed build/checkpoint-v7-ng17/media/ng17-flashes-720p24.mkv flashes24 72 12
ls -la
