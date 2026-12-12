#!/usr/bin/env bash
# NG15: the native 60 fps reference and the same pictures at 30 fps, for the console's ref60-* steps.
#
#   motion-1080p5994.mkv          V7's own synthetic scene rendered natively at 60000/1001 fps (no third-party content):
#                                 a detailed background (a fractal, smooth and fine areas) panning on a curve, a detailed box on a fast Lissajous path
#                                 (it covers and uncovers the background), a turning wheel, and a burned-in caption that
#                                 never moves (still edges, like subtitles and channel logos).
#   motion-1080p2997-from60.mkv   every second picture of exactly the same rendered frames (0, 2, 4 ...) at 30000/1001.
#
# Interpolating the 29.97 file to 59.94 has to produce the pictures the 59.94 file shows in between: the console
# compares them (ref60-quality) and plays both (ref60-native, ref60-interp).
#     make_reference_media.sh <output folder>
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="${1:?output folder}"; mkdir -p "$out"
font="$repo/third_party/inter/Inter-SemiBold.ttf"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
seconds=12
rate=60000/1001
# the background texture once (4K, still), then every picture is a window of it: smooth sub-pixel panning after the scale
ffmpeg -nostdin -v error -y \
  -f lavfi -i "mandelbrot=size=3840x2160:rate=1:start_x=-0.7436447860:start_y=0.1318252536:start_scale=0.0009:end_scale=0.0009:maxiter=1500:outer=normalized_iteration_count:inner=period" \
  -vf "gblur=sigma=1.2" \
  -frames:v 1 "$work/background.png"
# lossless intermediate: both files are encoded from the very same pictures
ffmpeg -nostdin -v error -y \
  -loop 1 -framerate $rate -i "$work/background.png" \
  -f lavfi -i "testsrc2=size=480x270:rate=$rate" \
  -f lavfi -i "testsrc=size=300x300:rate=$rate" \
  -filter_complex "
    [0:v]crop=2880:1620:x='480+480*sin(2*PI*t/6)':y='270+270*sin(2*PI*t/8.5)',scale=1920:1080:flags=lanczos,format=yuv420p,setsar=1 [bg];
    [1:v]format=yuv420p [box];
    [2:v]format=yuva420p,rotate=a='1.3*t':c=none:ow=300:oh=300 [wheel];
    [bg][box]overlay=x='720+680*sin(2*PI*t/4.7)':y='405+300*sin(2*PI*t/3.1)':eval=frame [a];
    [a][wheel]overlay=x=1560:y=90:eval=frame [b];
    [b]drawtext=fontfile='$font':text='V7 reference - native 59.94 fps - this caption never moves':fontsize=46:fontcolor=white:borderw=3:bordercolor=black:x=(w-text_w)/2:y=h-120,
       trim=end_frame=$((seconds * 60)),format=yuv420p [v]" \
  -map "[v]" -c:v ffv1 -level 3 "$work/master.mkv"
ffmpeg -nostdin -v error -y -i "$work/master.mkv" -f lavfi -i "sine=f=330:r=48000:d=$seconds" -map 0:v -map 1:a \
  -c:v libx264 -preset slow -profile:v high -level 4.2 -crf 18 -pix_fmt yuv420p -g 120 -bf 2 -refs 4 -threads 4 \
  -c:a aac -b:a 96k -shortest "$out/motion-1080p5994.mkv"
ffmpeg -nostdin -v error -y -i "$work/master.mkv" -f lavfi -i "sine=f=330:r=48000:d=$seconds" -map 0:v -map 1:a \
  -vf "select='not(mod(n\,2))',setpts=N/(30000/1001)/TB" -r 30000/1001 \
  -c:v libx264 -preset slow -profile:v high -level 4.1 -crf 18 -pix_fmt yuv420p -g 60 -bf 2 -refs 4 -threads 4 \
  -c:a aac -b:a 96k -shortest "$out/motion-1080p2997-from60.mkv"
for f in motion-1080p5994.mkv motion-1080p2997-from60.mkv; do
  ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,profile,level,width,height,avg_frame_rate,nb_frames \
    -show_entries format=duration -of compact "$out/$f"
done
(cd "$out" && sha256sum motion-1080p5994.mkv motion-1080p2997-from60.mkv && stat -c '%n %s' motion-1080p5994.mkv motion-1080p2997-from60.mkv)
