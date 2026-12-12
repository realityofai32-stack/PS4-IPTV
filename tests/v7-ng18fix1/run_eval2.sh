#!/usr/bin/env bash
# NG18-FIX1: NG18's and FIX1's automatic restoration (eval2) on every clip and encode, and on the masters themselves.
#   run_eval2.sh <footage> <encodes> <eval2> <frames> <out.txt> [clips...]
set -euo pipefail
export LC_ALL=C
foot="$1" enc="$2" ev="$3" n="$4" out="$5"; shift 5
clips=("$@"); [[ ${#clips[@]} -gt 0 ]] || clips=($(cut -d' ' -f1 "$foot/sizes.txt"))
for name in "${clips[@]}"; do
  size=$(awk -v n="$name" '$1 == n {print $2}' "$foot/sizes.txt"); w=${size%x*}; h=${size#*x}
  for v in clean iptv-low iptv vod mpeg2; do
    src="$enc/$name-$v.yuv"; [[ $v == clean ]] && src="$foot/$name.yuv"
    [[ -f $src ]] || continue
    for mode in ng18 auto; do
      r=$("$ev" "$foot/$name.yuv" "$src" "$w" "$h" "$n" $mode)
      [[ $mode == ng18 ]] && printf '%-13s %-9s %-6s %s\n' "$name" "$v" input "$(sed -n 2p <<<"$r" | sed 's/^ *input *//')" >> "$out"
      printf '%-13s %-9s %-6s %s\n' "$name" "$v" "$([[ $mode == auto ]] && echo fix1 || echo ng18)" "$(sed -n 3p <<<"$r" | sed 's/^ *restored *//')" >> "$out"
      [[ $mode == auto ]] && printf '%-13s %-9s %-6s %s\n' "$name" "$v" level "$(sed -n 1p <<<"$r")" >> "$out"
    done
  done
done
