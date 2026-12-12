#!/usr/bin/env bash
# NG27: builds libtorrent-rasterbar 2.0.16 (BSD-3-Clause) for the PS4 - the BitTorrent engine of V7 Player's torrent
# streaming - and, with --host, the same patched sources for the PC (Linux, g++) used by the host tests.
#
#   scripts/build-libtorrent.sh            -> toolchain/libtorrent-ps4/{lib/libtorrent-rasterbar.a,include,boost}
#   scripts/build-libtorrent.sh --host [--san address|thread]
#                                          -> toolchain/libtorrent-host[-<san>]/... (TORRENT_V7_ORBIS_LIKE: the console's
#                                             configuration on Linux, so the PC tests run the console's code paths)
#
# Inputs (pinned, SHA-256 checked): toolchain/downloads/libtorrent-rasterbar-2.0.16.tar.gz (GitHub release asset) and
# boost-1.86.0-b2-nodocs.tar.xz (header-only use: Asio, System, Multiprecision, Pool, CRC...). The PS4 changes are
# scripts/libtorrent-ps4/libtorrent-2.0.16-ps4.patch (see its comments: platform branch, monotonic clock, no
# interface enumeration, kept file handles, thread_local without destructor) and ps4_net_compat.h (FreeBSD network
# constants, forced in front of every file). Compile definitions: scripts/libtorrent-ps4/defines.txt (shared with the app).
set -euo pipefail
export LC_ALL=C

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DL="$ROOT/toolchain/downloads"
LT_TAR="$DL/libtorrent-rasterbar-2.0.16.tar.gz"
LT_SHA=8463b8d786141c3923dbf54ab34e5c3312af9913b591239cb0e30f66ead34b9b
BOOST_TAR="$DL/boost-1.86.0-b2-nodocs.tar.xz"
BOOST_SHA=a4d99d032ab74c9c5e76eddcecc4489134282245fffa7e079c5804b92b45f51d
PATCH="$ROOT/scripts/libtorrent-ps4/libtorrent-2.0.16-ps4.patch"
COMPAT="$ROOT/scripts/libtorrent-ps4/ps4_net_compat.h"
JOBS="${JOBS:-4}"

HOST=0; SAN=""
while [ $# -gt 0 ]; do
    case "$1" in
        --host) HOST=1 ;;
        --san) SAN="$2"; shift ;;
        *) echo "unknown option $1" >&2; exit 2 ;;
    esac
    shift
done

if [ "$HOST" = 1 ]; then
    PREFIX="$ROOT/toolchain/libtorrent-host${SAN:+-$SAN}"
else
    PREFIX="$ROOT/toolchain/libtorrent-ps4"
fi

check() {
    [ -f "$1" ] || { echo "missing $1 (download it: see docs/ng27/TORRENT-ENGINE.md)" >&2; exit 1; }
    echo "$2  $1" | sha256sum -c --quiet - || { echo "SHA-256 mismatch: $1" >&2; exit 1; }
}
check "$LT_TAR" "$LT_SHA"
check "$BOOST_TAR" "$BOOST_SHA"

WORK="$PREFIX/work"
rm -rf "$PREFIX"
mkdir -p "$WORK" "$PREFIX/lib" "$PREFIX/obj"
tar -xzf "$LT_TAR" -C "$WORK"
(cd "$WORK" && patch -p0 --quiet < "$PATCH")
tar -xJf "$BOOST_TAR" -C "$PREFIX"
mv "$PREFIX/boost-1.86.0" "$PREFIX/boost"
LT="$WORK/libtorrent-rasterbar-2.0.16"

# the library's own source list (CMakeLists.txt: sources, kademlia, ed25519) + pe_crypto (encryption on)
mapfile -t SRCS < <(python3 -I - "$LT/CMakeLists.txt" <<'EOF'
import re, sys
s = open(sys.argv[1]).read()
for var, prefix in [('sources', 'src/'), ('kademlia_sources', 'src/kademlia/'), ('ed25519_sources', 'src/ed25519/')]:
    body = re.search(r'set\(%s\s*\n(.*?)\n\)' % var, s, re.S).group(1)
    for line in body.splitlines():
        line = line.split('#')[0].strip()
        if line:
            print(prefix + line)
print('src/pe_crypto.cpp')
EOF
)

DEFS=(-DTORRENT_BUILDING_LIBRARY)
while read -r d; do
    d="${d%%#*}"; d="$(echo "$d" | tr -d '[:space:]')"
    [ -n "$d" ] && DEFS+=("-D$d")
done < "$ROOT/scripts/libtorrent-ps4/defines.txt"

if [ "$HOST" = 1 ]; then
    CXX=(g++)
    AR=(ar)
    SANF=()
    [ -n "$SAN" ] && SANF=(-fsanitize="$SAN" -fno-omit-frame-pointer)
    FLAGS=(-std=c++17 -O2 -g -fPIC -fexceptions "${SANF[@]}" -DTORRENT_V7_ORBIS_LIKE -DTORRENT_CLOCK_GETTIME_ID=1
           -DTORRENT_USE_IOSTREAM=1 -I"$LT/include" -I"$LT/deps/try_signal" -isystem "$PREFIX/boost")
else
    OO="$ROOT/toolchain/pacbrew/opt/pacbrew/ps4/openorbis"
    LLVM="$ROOT/toolchain/llvm-12.0.1/bin"
    CXX=("$LLVM/clang++")
    AR=("$LLVM/llvm-ar")
    # the app's own flags (cmake/ps4-linux.cmake): libc++'s headers with -I, searched before the C headers.
    # No folder of the build machine in the package: Boost records where errors come from, with __FILE__ (written
    # relative to the repository: -fmacro-prefix-map) and with clang's __builtin_FILE() in BOOST_CURRENT_LOCATION,
    # which clang 12 does not remap (BOOST_DISABLE_CURRENT_LOCATION: an empty location; nothing else changes)
    FLAGS=(--target=x86_64-pc-freebsd12-elf "-fmacro-prefix-map=$ROOT/=" -DBOOST_DISABLE_CURRENT_LOCATION -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4 -D__BSD_VISIBLE -D_BSD_SOURCE
           -fPIC -funwind-tables -isysroot "$OO" -isystem "$OO/include" -I"$OO/usr/include" -I"$OO/include/c++/v1"
           -std=c++17 -O2 -fexceptions -fvisibility-inlines-hidden -include "$COMPAT"
           -I"$LT/include" -I"$LT/deps/try_signal" -isystem "$PREFIX/boost")
fi

echo "building ${#SRCS[@]} sources -> $PREFIX ($JOBS jobs)"
fail=0
pids=()
for s in "${SRCS[@]}"; do
    o="$PREFIX/obj/$(echo "$s" | tr / _).o"
    "${CXX[@]}" "${FLAGS[@]}" "${DEFS[@]}" -c "$LT/$s" -o "$o" 2> "$o.log" &
    pids+=($!)
    if [ "${#pids[@]}" -ge "$JOBS" ]; then
        wait "${pids[0]}" || fail=$((fail + 1))
        pids=("${pids[@]:1}")
    fi
done
for p in "${pids[@]}"; do wait "$p" || fail=$((fail + 1)); done
warnings=$(cat "$PREFIX"/obj/*.log | grep -c "warning:" || true)
if [ "$fail" != 0 ]; then
    grep -l "error" "$PREFIX"/obj/*.log | head >&2
    echo "FAILED: $fail sources" >&2
    exit 1
fi
"${AR[@]}" rcs "$PREFIX/lib/libtorrent-rasterbar.a" "$PREFIX"/obj/*.o
cp -r "$LT/include" "$PREFIX/include"
cp "$LT/COPYING" "$PREFIX/COPYING.libtorrent"
cp "$PREFIX/boost/LICENSE_1_0.txt" "$PREFIX/COPYING.boost"
cat "$PREFIX"/obj/*.log > "$PREFIX/build-warnings.log"
rm -rf "$WORK" "$PREFIX/obj"
{
    echo "libtorrent-rasterbar 2.0.16 $LT_SHA"
    echo "boost 1.86.0 $BOOST_SHA"
    echo "patch $(sha256sum "$PATCH" | cut -d' ' -f1)"
    echo "compat $(sha256sum "$COMPAT" | cut -d' ' -f1)"
    echo "defines $(sha256sum "$ROOT/scripts/libtorrent-ps4/defines.txt" | cut -d' ' -f1)"
    echo "target $([ "$HOST" = 1 ] && echo "host${SAN:+-$SAN}" || echo ps4)"
} > "$PREFIX/STAMP"
echo "done: $PREFIX/lib/libtorrent-rasterbar.a ($(du -h "$PREFIX/lib/libtorrent-rasterbar.a" | cut -f1)), $warnings compiler warnings"
