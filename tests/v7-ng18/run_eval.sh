#!/usr/bin/env bash
# NG18: the automatic restoration (restoration.h + restore.cl as C++) on every clip and encode, and on the clean
# references themselves. run_eval.sh <footage> <enc> <eval binary> <frames> <out.txt> [restored-output dir]
set -euo pipefail
foot="$1" enc="$2" ev="$3" n="$4" out="$5" keep="${6:-}"
: > "$out"
while read -r name size fps; do
  w=${size%x*}; h=${size#*x}
  for v in clean iptv-low iptv vod mpeg2; do
    src="$enc/$name-$v.yuv"; [[ $v == clean ]] && src="$foot/$name.yuv"
    o=(); [[ -n $keep ]] && o=("$keep/$name-$v.yuv")
    { echo "== $name $v"; "$ev" "$foot/$name.yuv" "$src" "$w" "$h" "$n" auto "${o[@]}" 2>&1 | grep -v '^frame'; } >> "$out"
  done
done < "$foot/sizes.txt"
