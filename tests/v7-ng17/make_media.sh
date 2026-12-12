#!/usr/bin/env bash
# NG17: the files of the ng17-* Validation steps (bench::media::NG17_*), into the validation-media-ng7 folder.
#
#   ng17-water-1080p2997.mkv   Xiph red_kayak_1080p, frames 0-299 (whitewater: NG16 saw a cut in every pair)
#   ng17-rain-720p50.mkv       Xiph park_joy_420_720p50 (fast pan behind trees) with synthetic rain (synth.cpp, seed 11)
#   ng17-rain-720p25.mkv       ... every second picture of the same frames
#   ng17-neon-1080p50.mkv      the first 12 s of pitch-1080p50.mkv as a night scene with flickering coloured lights
#                              (synth.cpp dark,neon, seed 15)
#   ng17-neon-1080p25.mkv      ... every second picture of the same frames
#   ng17-flashes-720p24.mkv    Tears of Steel (c) Blender Foundation, CC BY 3.0, mango.blender.org: 20 s from 7:58
#                              (gunfire in the church: muzzle flashes, real cuts)
# The 50 fps files hold the real pictures between those of the 25 fps files (ng17-quality compares them).
#
#   make_media.sh <output folder> <folder with pitch-1080p50.mkv> <tears_of_steel_720p.mov>
# NG17_SOURCES=<folder>: kayak300.yuv / park720.yuv already fetched (raw 4:2:0); otherwise read from media.xiph.org.
set -euo pipefail
export LC_ALL=C
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="${1:?output folder}"; pitch="${2:?folder with pitch-1080p50.mkv}/pitch-1080p50.mkv"; tos="${3:?tears_of_steel_720p.mov}"
mkdir -p "$out"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
g++ -O2 -std=c++17 -o "$work/synth" "$here/synth.cpp"
x264=(-c:v libx264 -preset slow -profile:v high -crf 18 -pix_fmt yuv420p -bf 2 -refs 4 -threads 4)
audio() { echo -f lavfi -i "sine=f=330:r=48000:d=$1"; }

# raw 4:2:0 frames [first, first + count) of a Xiph y4m on stdout, through HTTP ranges (no whole download)
xiph() {
  local name=$1 first=$2 count=$3 cached="${NG17_SOURCES:-}/$4"
  if [[ -n "${NG17_SOURCES:-}" && -f "$cached" ]]; then cat "$cached"; return; fi
  local url="https://media.xiph.org/video/derf/y4m/$name.y4m" header size frame from
  header=$(curl -s -r 0-200 "$url" | head -1)
  local w h; w=$(sed 's/.* W\([0-9]*\).*/\1/' <<<"$header"); h=$(sed 's/.* H\([0-9]*\).*/\1/' <<<"$header")
  if grep -q C422 <<<"$header"; then size=$((w * h * 2)); else size=$((w * h * 3 / 2)); fi
  frame=$((size + 6)); from=$((${#header} + 1 + first * frame))
  { printf '%s\n' "$header"; curl -s -r "$from-$((from + count * frame - 1))" "$url"; } \
    | ffmpeg -nostdin -v error -i - -pix_fmt yuv420p -f rawvideo -
}

# whitewater, 10 s at 29.97
xiph red_kayak_1080p 0 300 kayak300.yuv \
  | ffmpeg -nostdin -v error -y -f rawvideo -pix_fmt yuv420p -s 1920x1080 -framerate 30000/1001 -i - $(audio 10) \
      -map 0:v -map 1:a "${x264[@]}" -level 4.1 -g 60 -c:a aac -b:a 96k -shortest "$out/ng17-water-1080p2997.mkv"

# rain over the fast pan, 10 s: 50 fps and every second picture at 25
xiph park_joy_420_720p50 0 500 park720.yuv | "$work/synth" - 1280 720 - rain 11 \
  | ffmpeg -nostdin -v error -y -f rawvideo -pix_fmt yuv420p -s 1280x720 -framerate 50 -i - $(audio 10) \
      -map 0:v -map 1:a "${x264[@]}" -level 4.2 -g 100 -c:a aac -b:a 96k -shortest "$out/ng17-rain-720p50.mkv" \
      -map 0:v -map 1:a -vf "select='not(mod(n\,2))',setpts=N/25/TB" -r 25 "${x264[@]}" -level 4.1 -g 50 \
      -c:a aac -b:a 96k -shortest "$out/ng17-rain-720p25.mkv"

# flickering lights at night, 12 s
ffmpeg -nostdin -v error -i "$pitch" -t 12 -pix_fmt yuv420p -f rawvideo - | "$work/synth" - 1920 1080 - dark,neon 15 \
  | ffmpeg -nostdin -v error -y -f rawvideo -pix_fmt yuv420p -s 1920x1080 -framerate 50 -i - $(audio 12) \
      -map 0:v -map 1:a "${x264[@]}" -level 4.2 -g 100 -c:a aac -b:a 96k -shortest "$out/ng17-neon-1080p50.mkv" \
      -map 0:v -map 1:a -vf "select='not(mod(n\,2))',setpts=N/25/TB" -r 25 "${x264[@]}" -level 4.1 -g 50 \
      -c:a aac -b:a 96k -shortest "$out/ng17-neon-1080p25.mkv"

# muzzle flashes and cuts, 20 s of the film with its sound
ffmpeg -nostdin -v error -y -ss 478 -i "$tos" -t 20 -map 0:v:0 -map 0:a:0 "${x264[@]}" -level 4.1 -g 48 \
  -c:a aac -b:a 128k -ac 2 "$out/ng17-flashes-720p24.mkv"

cd "$out"
files=(ng17-water-1080p2997.mkv ng17-rain-720p50.mkv ng17-rain-720p25.mkv ng17-neon-1080p50.mkv ng17-neon-1080p25.mkv
       ng17-flashes-720p24.mkv)
for f in "${files[@]}"; do
  ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,profile,level,width,height,avg_frame_rate,nb_frames \
    -show_entries format=duration -of compact "$f"
done
sha256sum "${files[@]}" > SHA256SUMS-NG17-additions.txt
for f in "${files[@]}"; do printf '{"%s", %s},\n' "$f" "$(stat -c %s "$f")"; done
