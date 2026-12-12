#!/usr/bin/env bash
# NG18-FIX1: real dark live-action film masters for the restoration evaluation: Netflix's open 4K camera footage on
# Xiph's derf collection (8-bit 4:2:0, 4096x2160 60 fps), scaled to a 1920x1080 master (2048x1080 Lanczos, centre
# crop), as a 1080p VOD/IPTV master would be. Local evaluation only: nothing of it goes into the repository or a package.
# Only the frames used are fetched (HTTP ranges). Output: <short>.yuv (1920x1080 I420) + sizes.txt ("short WxH fps").
#   fetch_dark_footage.sh <outdir> [frames, default 24] [only this short name]
set -euo pipefail
export LC_ALL=C
out="${1:?outdir}"; count="${2:-24}"; only="${3:-}"; mkdir -p "$out"; cd "$out"
base=https://media.xiph.org/video/derf/y4m
clip() {   # name first short
  local name=$1 first=$2 short=$3
  [[ -n $only && $short != "$only" ]] && return
  [[ -f $short.yuv ]] && return
  local url="$base/$name.y4m" header w h size frame from
  header=$(curl -sf -r 0-300 "$url" | head -1)
  w=$(sed 's/.* W\([0-9]*\).*/\1/' <<<"$header"); h=$(sed 's/.* H\([0-9]*\).*/\1/' <<<"$header")
  grep -q ' C420' <<<"$header" || { echo "$name is not 4:2:0" >&2; exit 1; }
  size=$((w * h * 3 / 2)); frame=$((size + 6)); from=$((${#header} + 1 + first * frame))
  curl -sf --retry 3 -r "$from-$((from + count * frame - 1))" "$url" > "$short.part"
  python3 -I - "$short.part" "$short.4k" "$size" "$count" <<'PY'
import sys
src, dst, size, count = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
data = open(src, 'rb').read()
assert len(data) == count * (size + 6), (len(data), count * (size + 6))
with open(dst, 'wb') as f:
    for i in range(count):
        at = i * (size + 6)
        assert data[at:at + 6] == b'FRAME\n', 'not a frame header'
        f.write(data[at + 6:at + 6 + size])
PY
  rm "$short.part"
  ffmpeg -nostdin -v error -f rawvideo -pix_fmt yuv420p -s "${w}x$h" -i "$short.4k" \
    -vf "scale=2048:1080:flags=lanczos,crop=1920:1080" -pix_fmt yuv420p -f rawvideo "$short.yuv"
  rm "$short.4k"
  echo "$short 1920x1080 24:1" >> sizes.txt
}
clip Netflix_BarScene_4096x2160_60fps_8bit_420 120 bar             # dim bar: faces, hair, fabric, dark walls
clip Netflix_Narrator_4096x2160_60fps_8bit_420 120 narrator        # daylight street: faces, fabric, glasses (HQ check)
clip Netflix_BoxingPractice_4096x2160_60fps_8bit_420 120 boxing    # dark gym, skin, motion
