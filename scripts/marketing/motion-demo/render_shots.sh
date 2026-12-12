#!/bin/bash
# render_shots.sh <workdir>: each shot of shots.txt through V7 Player's engine (v7_motion_render), Motion Smoothing
# 60 FPS. Every shot starts PREROLL seconds early, as playback does after a seek; those pictures are cut afterwards.
# Writes <workdir>/shots/<name>/{on,off}.y4m (the shot only, 60000/1001), on.txt and stats.txt.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
work="${1:?workdir}"
bin="$work/v7_motion_render"
PREROLL=1
mkdir -p "$work/shots"
export LC_ALL=C
while read -r name file start dur; do
    [[ -z "$name" || "$name" == \#* ]] && continue
    d="$work/shots/$name"
    [[ -f "$d/done" ]] && continue
    mkdir -p "$d"
    ffmpeg -nostdin -v error -ss "$(echo "$start - $PREROLL" | bc)" -i "$work/$file" -t "$(echo "$dur + $PREROLL + 0.5" | bc)" \
        -an -sn -pix_fmt yuv420p -strict -1 -f yuv4mpegpipe -y "$d/in.y4m"
    "$bin" "$d/in.y4m" "$d" smooth60 0 2> "$d/render.log"
    # the shot: output pictures whose time is in [PREROLL, PREROLL + dur)
    first=$(awk -v p=$PREROLL '$1 >= p - 1e-6 {print NR - 1; exit}' "$d/on.txt")
    count=$(awk -v p=$PREROLL -v d="$dur" '$1 >= p - 1e-6 && $1 < p + d - 1e-6 {n++} END {print n}' "$d/on.txt")
    for k in on off; do
        ffmpeg -nostdin -v error -f yuv4mpegpipe -i "$d/full-$k.y4m" -vf "select='between(n\,$first\,$((first + count - 1)))'" \
            -fps_mode passthrough -strict -1 -f yuv4mpegpipe -y "$d/$k.y4m" 2>/dev/null || true
    done
    awk -v a=$((first + 1)) -v b=$((first + count)) 'NR >= a && NR <= b' "$d/on.txt" > "$d/shot.txt"
    echo "$name: first $first count $count made $(grep -c ' made ' "$d/shot.txt") source $(grep -c ' source ' "$d/shot.txt")" | tee "$d/done"
    rm -f "$d/in.y4m"
done < "$here/shots.txt"
