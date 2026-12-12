#!/usr/bin/env bash
# NG25: a development build (V7_EDITION=lite|premium, default premium). The release packages of both editions, with
# the console-measured engine, come from scripts/build-v7-release.sh.
# Builds the PS4 IPTV production PKG (title IPTV00002) natively on Linux: the counterpart of
# scripts/build-ps4iptv.ps1. configure -> compile -> link -> fself (eboot.bin) -> credential guard -> SFO -> GP4
# -> PKG, with cmake/ps4-linux.cmake and the project-local toolchain (toolchain/, see docs/linux-build.md).
# Output: build/ps4iptv-<type>/IV0001-IPTV00002_00-IPTV000020002000.pkg
#         --hwdec: the experimental hardware decoding build in build/ps4iptv-<type>-hwdec/ (same title; the
#         setting is off by default); the normal build directory and FFmpeg are not touched
# Usage: scripts/build-ps4iptv.sh [Release|Debug] [--clean] [--hwdec]
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
type="Release"
clean=0
hwdec=0
for a in "$@"; do
    case "$a" in
        Release|Debug) type="$a" ;;
        --clean) clean=1 ;;
        --hwdec) hwdec=1 ;;
        *) echo "usage: $0 [Release|Debug] [--clean] [--hwdec]" >&2; exit 2 ;;
    esac
done
tc="$repo/toolchain"
suffix=""
if (( hwdec )); then suffix="-hwdec"; fi
build="$repo/build/ps4iptv-${type,,}$suffix"

[[ -f "$repo/external/pplay-reference/libcross2d/CMakeLists.txt" ]] \
    || { echo "pPlay checkout missing: external/pplay-reference (see docs/linux-build.md)" >&2; exit 1; }
for f in "$tc/cmake/bin/cmake" "$tc/ninja/ninja"; do
    [[ -x "$f" ]] || { echo "missing $f (see docs/linux-build.md)" >&2; exit 1; }
done

# FFmpeg 5.0 with HTTPS (built once into toolchain/ffmpeg-5.0-tls; a no-op when it is up to date)
if (( hwdec )); then
    "$repo/scripts/build-ffmpeg-tls.sh" --hwdec
else
    "$repo/scripts/build-ffmpeg-tls.sh"
fi

export OPENORBIS="$tc/pacbrew/opt/pacbrew/ps4/openorbis"
export OO_PS4_TOOLCHAIN="$OPENORBIS"
cmake="$tc/cmake/bin/cmake"

if (( clean )) && [[ -f "$build/build.ninja" ]]; then
    "$cmake" --build "$build" --target clean
fi
# the launch-time text rendering test is a Debug-only diagnostic: always off here (a cached ON would be kept)
"$cmake" -G Ninja -S "$repo" -B "$build" \
    -DCMAKE_MAKE_PROGRAM="$tc/ninja/ninja" \
    -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/ps4-linux.cmake" \
    -DCMAKE_BUILD_TYPE="$type" \
    -DPS4IPTV_TEXT_TEST_AT_START=OFF \
    -DPS4IPTV_HWDEC="$(if (( hwdec )); then echo ON; else echo OFF; fi)" \
    -DV7_EDITION="${V7_EDITION:-premium}"
"$cmake" --build "$build"
ls -l "$build"/*.pkg
