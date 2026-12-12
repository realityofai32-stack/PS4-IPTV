#!/usr/bin/env bash
# NG27: builds and runs the torrent engine tests (tests/torrent/test_engine.cpp) on this PC against the host build of
# the patched libtorrent (scripts/build-libtorrent.sh --host [--san address|thread]): the console's configuration
# (select reactor, portable disk I/O, explicit monotonic clock) on Linux, controlled swarms on 127.0.0.1 only.
# Usage: tests/torrent/build.sh [--san address|thread] [--no-run]   (PS4IPTV_TEST_FILTER=name,...: some tests only)
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SAN=""
RUN=1
while [ $# -gt 0 ]; do
    case "$1" in
        --san) SAN="$2"; shift ;;
        --no-run) RUN=0 ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
    shift
done
lt="$repo/toolchain/libtorrent-host${SAN:+-$SAN}"
[ -f "$lt/lib/libtorrent-rasterbar.a" ] || { echo "missing $lt: scripts/build-libtorrent.sh --host${SAN:+ --san $SAN}" >&2; exit 1; }
out="$repo/build/torrent-tests${SAN:+-$SAN}"
mkdir -p "$out/obj"
defs=()
while read -r d; do
    d="${d%%#*}"; d="$(echo "$d" | tr -d '[:space:]')"
    [ -n "$d" ] && defs+=("-D$d")
done < "$repo/scripts/libtorrent-ps4/defines.txt"
sanf=()
[ -n "$SAN" ] && sanf=(-fsanitize="$SAN" -fno-omit-frame-pointer)
[ "$SAN" = address ] && sanf+=(-fsanitize=undefined)
flags=(-std=c++17 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers -pthread
       "${sanf[@]}" -DTORRENT_V7_ORBIS_LIKE -DTORRENT_CLOCK_GETTIME_ID=1 -DTORRENT_USE_IOSTREAM=1 "${defs[@]}"
       -I "$repo/src" -isystem "$lt/include" -isystem "$lt/boost")
s="$repo/src"
mpvinc="$repo/toolchain/host-ui/root/usr/include"
mpvlib="/usr/lib/x86_64-linux-gnu/libmpv.so.2"
srcs=("$repo/tests/host/test_main.cpp" "$repo/tests/torrent/test_engine.cpp" "$repo/tests/torrent/test_player.cpp"
      "$s/torrent/mpv_bridge.cpp" "$s/torrent/engine.cpp" "$s/torrent/cache.cpp" "$s/torrent/stream_plan.cpp" "$s/torrent/file_pick.cpp"
      "$s/torrent/magnet.cpp" "$s/app/torrent_download.cpp" "$s/player/subtitle_files.cpp" "$s/player/tracks.cpp" "$s/downloads/download_model.cpp" "$s/core/json.cpp" "$s/core/utf8.cpp" "$s/core/url.cpp" "$s/platform/fs.cpp" "$s/platform/clock.cpp" "$s/platform/log.cpp"
      "$s/platform/redact.cpp" "$s/downloads/part_file.cpp" "$s/i18n/i18n.cpp" "$s/i18n/strings_en.cpp"
      "$s/i18n/strings_tr.cpp")
objs=()
pids=()
for src in "${srcs[@]}"; do
    o="$out/obj/$(echo "${src#$repo/}" | tr / _).o"
    objs+=("$o")
    if [[ ! -f "$o" || "$src" -nt "$o" || -n "$(find "$s/torrent" "$repo/tests/torrent" -name '*.h' -newer "$o" -print -quit)" || -n "$(find "$s/app/torrent_download.h" "$s/downloads" -name '*.h' -newer "$o" -print -quit)" ]]; then
        g++ "${flags[@]}" -isystem "$mpvinc" -c "$src" -o "$o" &
        pids+=($!)
        if (( ${#pids[@]} >= ${TEST_JOBS:-4} )); then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
    fi
done
fail=0
for p in "${pids[@]}"; do wait "$p" || fail=1; done
(( fail == 0 )) || { echo "compile failed" >&2; exit 1; }
# two programs: the engine against swarms, and the engine through libmpv (the PC's libmpv.so.2, headers of
# toolchain/host-ui; FFmpeg makes the films)
common=()
for o in "${objs[@]}"; do
    case "$o" in *test_engine.cpp.o|*test_player.cpp.o|*mpv_bridge.cpp.o) ;; *) common+=("$o") ;; esac
done
g++ "${flags[@]}" -o "$out/torrent_tests" "${common[@]}" "$out/obj/tests_torrent_test_engine.cpp.o" \
    "$lt/lib/libtorrent-rasterbar.a"
g++ "${flags[@]}" -o "$out/torrent_player_tests" "${common[@]}" "$out/obj/tests_torrent_test_player.cpp.o" \
    "$out/obj/src_torrent_mpv_bridge.cpp.o" "$lt/lib/libtorrent-rasterbar.a" "$mpvlib"
# the previews' seeder (tests/ui-preview/session.sh torrent)
g++ "${flags[@]}" -o "$out/torrent_seed" "$repo/tests/torrent/seed_tool.cpp" "$lt/lib/libtorrent-rasterbar.a"
echo "built $out/torrent_tests $out/torrent_player_tests $out/torrent_seed"
if [ "$RUN" = 1 ]; then
    "$out/torrent_tests"
    # NG27: the player test runs the PC's own libmpv / FFmpeg, which are not built with TSan: their frame-threaded
    # H.264 decoding (libavcodec's own atomics and locks) looks like races to TSan (10 reports in av_buffer_unref,
    # av_frame_side_data_free ..., none with a V7 frame in either stack). Only those uninstrumented modules are
    # ignored; any race through V7's code (instrumented) is still reported and fails the run (exit code 66).
    if [ "$SAN" = thread ]; then
        TSAN_OPTIONS="ignore_noninstrumented_modules=1 ${TSAN_OPTIONS:-}" "$out/torrent_player_tests"
    else
        "$out/torrent_player_tests"
    fi
fi
