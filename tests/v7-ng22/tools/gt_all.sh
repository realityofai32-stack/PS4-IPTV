#!/usr/bin/env bash
# NG22 (not product code): fix2eval gt (step 2: frames i and i+2 the sources, i+1 the truth) over the local footage of
# NG17-FIX4 / NG18-FIX1 / NG18-FIX4 (never in the repository or on the stick), 4 at a time.
#   gt_all.sh <fix2eval binary> <out dir>
set -euo pipefail
export LC_ALL=C
bin="$1"; out="$2"
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
f1="$repo/build/v7-ng18fix1-work/footage"; f4="$repo/build/v7-ng18fix4-work/footage"
mkdir -p "$out"
jobs=(
  "neon 1920 1080 $f4/neon50.yuv" "neonb 1920 1080 $f4/neon50b.yuv" "pitch 1920 1080 $f4/pitch50.yuv"
  "motion 1920 1080 $f4/motion60.yuv" "rain 1280 720 $f4/rain50.yuv" "water 1920 1080 $f4/water30.yuv"
  "film 1920 1080 $f4/film24.yuv" "flashes 1920 1080 $f4/flashes24.yuv"
  "bar 1920 1080 $f1/bar.yuv" "barnight 1920 1080 $f1/bar-night.yuv" "boxing 1920 1080 $f1/boxing.yuv"
  "boxingnight 1920 1080 $f1/boxing-night.yuv" "dinner 1920 1080 $f1/dinner.yuv" "gym 1920 1080 $f1/gym.yuv"
  "narrator 1920 1080 $f1/narrator.yuv")
for j in "${jobs[@]}"; do
    set -- $j
    [[ -f "$4" ]] || continue
    echo "nice -n 10 timeout 1800 '$bin' gt $1 $2 $3 '$4' 2 '$out' > '$out/$1.log' 2>&1"
done | xargs -P 4 -I{} bash -c '{}'
cat "$out"/*.log | sort
