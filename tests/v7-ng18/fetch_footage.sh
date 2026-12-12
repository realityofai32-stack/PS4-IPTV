#!/usr/bin/env bash
# NG18: uncompressed reference footage for the Picture Restoration evaluation (8-bit 4:2:0 y4m from Xiph's derf
# collection; 4:2:2 masters are converted to 4:2:0; research test material, local evaluation only: nothing of it goes into the repository or a package).
# Only the frames used are fetched (HTTP ranges). Output: <short>.yuv + sizes.txt ("short WxH fps").
#   fetch_footage.sh <outdir> [frames, default 30] [only this short name]
set -euo pipefail
out="${1:?outdir}"; count="${2:-30}"; only="${3:-}"; mkdir -p "$out"; cd "$out"
base=https://media.xiph.org/video/derf/y4m
xiph() {   # name first short
  local name=$1 first=$2 short=$3
  [[ -n $only && $short != "$only" ]] && return
  [[ -f $short.yuv ]] && return
  local url="$base/$name.y4m" header w h size frame from fps
  header=$(curl -sf -r 0-300 "$url" | head -1)
  w=$(sed 's/.* W\([0-9]*\).*/\1/' <<<"$header"); h=$(sed 's/.* H\([0-9]*\).*/\1/' <<<"$header")
  fps=$(sed 's/.* F\([0-9:]*\).*/\1/' <<<"$header")
  local fmt=yuv420p
  grep -q ' C444' <<<"$header" && { echo "$name is 4:4:4" >&2; exit 1; }
  if grep -q ' C422' <<<"$header"; then fmt=yuv422p; size=$((w * h * 2)); else size=$((w * h * 3 / 2)); fi
  frame=$((size + 6)); from=$((${#header} + 1 + first * frame))
  curl -sf --retry 3 -r "$from-$((from + count * frame - 1))" "$url" > "$short.part"
  python3 -I - "$short.part" "$short.yuv" "$size" "$count" <<'PY'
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
  if [[ $fmt != yuv420p ]]; then   # 4:2:2 masters: chroma halved vertically, as a broadcaster's 4:2:0 encode does
    ffmpeg -nostdin -v error -f rawvideo -pix_fmt $fmt -s "${w}x$h" -i "$short.yuv" -pix_fmt yuv420p -f rawvideo "$short.420"
    mv "$short.420" "$short.yuv"
  fi
  echo "$short ${w}x$h $fps" >> sizes.txt
}
xiph elephants_dream_1080p24 600 dark-anim     # dark animated film
xiph sintel_trailer_2k_1080p24 300 sintel      # animation, skies and night
xiph speed_bag_1080p 100 gym                   # dark live action (boxing gym)
xiph dinner_1080p30 100 dinner                 # faces, dim interior
xiph blue_sky_1080p25 50 sky                   # smooth gradient (sky)
xiph touchdown_pass_1080p 100 football         # sport, grass, players
xiph soccer_4cif 60 soccer-sd                  # sport, SD (704x576)
xiph crowd_run_1080p50 100 crowd               # fine detail, runners
xiph park_joy_1080p50 100 park                 # fine detail, trees
xiph KristenAndSara_1280x720_60 100 faces      # faces, plain background (720p)
