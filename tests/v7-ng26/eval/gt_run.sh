#!/usr/bin/env bash
# gt_run.sh <ng26eval binary> <out dir> <step> <clip>...: ground truth over the NG26 footage, 4 at a time
set -euo pipefail
export LC_ALL=C
bin="$1"; out="$2"; step="$3"; shift 3
repo="$(cd "$(dirname "$0")/../../.." && pwd)"
f="${NG26_FOOTAGE:-$repo/build/v7-ng26-work/footage}"   # tests/v7-ng26/fetch_footage.sh: <clip>.yuv + sizes.txt
mkdir -p "$out"
for c in "$@"; do
    size=$(awk -v c="$c" '$1==c {print $2}' "$f/sizes.txt"); w=${size%x*}; h=${size#*x}
    [[ -f "$f/$c.yuv" && -n "$size" ]] || continue
    echo "nice -n 10 timeout 1800 '$bin' gt $c $w $h '$f/$c.yuv' $step '$out' ${BC:-0} > '$out/$c.log' 2>&1"
done | xargs -P 4 -I{} bash -c '{}'
for c in "$@"; do [[ -f "$out/$c.log" ]] && cat "$out/$c.log"; done
