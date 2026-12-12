#!/usr/bin/env bash
# NG27-FIX1: builds tests/torrent/swarm_probe.cpp (V7's torrent engine against a real swarm, PC only) from the objects
# tests/torrent/build.sh made, then runs it: swarm_probe.sh "<magnet>" <work folder> [<time limit s>] [--no-dht].
# Only for openly licensed content (docs/ng27fix1/TORRENT-AUDIT.md). The work folder is deleted afterwards.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="$repo/build/torrent-tests"; lt="$repo/toolchain/libtorrent-host"
[ -f "$out/obj/src_torrent_engine.cpp.o" ] || { echo "run tests/torrent/build.sh first" >&2; exit 1; }
defs=()
while read -r d; do
    d="${d%%#*}"; d="$(echo "$d" | tr -d '[:space:]')"
    [ -n "$d" ] && defs+=("-D$d")
done < "$repo/scripts/libtorrent-ps4/defines.txt"
flags=(-std=c++17 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers -pthread
       -DTORRENT_V7_ORBIS_LIKE -DTORRENT_CLOCK_GETTIME_ID=1 -DTORRENT_USE_IOSTREAM=1 "${defs[@]}"
       -I "$repo/src" -isystem "$lt/include" -isystem "$lt/boost")
objs=()
for o in "$out"/obj/src_*.o; do
    case "$o" in *mpv_bridge.cpp.o) ;; *) objs+=("$o") ;; esac
done
g++ "${flags[@]}" -o "$out/swarm_probe" "$repo/tests/torrent/swarm_probe.cpp" "${objs[@]}" "$lt/lib/libtorrent-rasterbar.a"
work="$2"
set +e
"$out/swarm_probe" "$@"
rc=$?
set -e
[[ -n "${KEEP_PROBE_LOG:-}" && -f "$work/logs/log.txt" ]] && cp "$work/logs/log.txt" "$KEEP_PROBE_LOG"
rm -rf "$work"
exit $rc
