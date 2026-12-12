#!/usr/bin/env bash
# NG25: builds the two consumer packages of one V7 Player release from the same sources (docs/ng25/EDITIONS.md):
#   V7-Player-Lite-<version>.pkg      title IPTV00002 (installs over v0.5.0 and the engineering checkpoints)
#   V7-Player-Premium-<version>.pkg   title IPTV00003 (its own title: installs beside Lite)
# Both use the engine the console Validation measured (the NG checkpoints): FFmpeg with the V7 filters and the PS4
# hardware decoder (<FFmpeg prefix> from scripts/build-ffmpeg-tls.sh --hwdec --work-dir=...), libmpv NG23
# (scripts/mpv-ps4/build-libmpv-v7.sh), HWDEC + HWDEC_VALIDATED. Unlike a checkpoint they are consumer builds:
# PS4IPTV_ENGINEERING=OFF (no Validation suite, no test clips, no verbose log lines). Every package is checked by
# tests/v7-ng25/verify_release.py. <new output directory> must not exist: nothing is ever overwritten or deleted.
# Usage: scripts/build-v7-release.sh <new output directory> <FFmpeg prefix> [lite|premium|both]
set -euo pipefail
export LC_ALL=C
[[ $# == 2 || $# == 3 ]] || { echo "usage: $0 <new output directory> <FFmpeg prefix> [lite|premium|both]" >&2; exit 2; }
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tc="$repo/toolchain"
which="${3:-both}"
case "$which" in
    lite) editions=(lite) ;;
    premium) editions=(premium) ;;
    both) editions=(lite premium) ;;
    *) echo "edition must be lite, premium or both" >&2; exit 2 ;;
esac
out="$(realpath -m "$1")"
ff="$(realpath "$2")"
[[ -f "$ff/lib/libavformat.a" && -f "$ff/.build-ok" ]] || { echo "not a finished FFmpeg prefix: $ff" >&2; exit 2; }
[[ ! -e "$out" ]] || { echo "the output directory exists already: $out" >&2; exit 2; }
mkdir -p "$out"

version="$(sed -n 's/^set(APP_VERSION "\([0-9.]*\)")$/\1/p' "$repo/CMakeLists.txt")"
[[ "$version" =~ ^[0-9]+\.[0-9]\.[0-9]$ ]] || { echo "APP_VERSION not found in CMakeLists.txt" >&2; exit 1; }

bash "$repo/scripts/mpv-ps4/build-libmpv-v7.sh" "$out/libmpv" NG23 > "$out/libmpv.log" 2>&1 || { tail -20 "$out/libmpv.log"; exit 1; }
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(date -u +%s)}"
export OPENORBIS="$tc/pacbrew/opt/pacbrew/ps4/openorbis"
export OO_PS4_TOOLCHAIN="$OPENORBIS"

python3 -I "$repo/tests/v7-ng3-recovery/build_inputs.py" "$ff" NG27FIX1 > "$out/build-inputs.json"
printf '%s\n' "$SOURCE_DATE_EPOCH" > "$out/build-epoch.txt"
id="R${version//./}-$(cat "$out/build-epoch.txt" "$out/build-inputs.json" | sha256sum | cut -c1-12)"
printf '%s\n' "$id" > "$out/RELEASE-ID.txt"

mkdir "$out/packages"
for edition in "${editions[@]}"; do
    name="$([[ "$edition" == lite ]] && echo Lite || echo Premium)"
    title_id="$([[ "$edition" == lite ]] && echo IPTV00002 || echo IPTV00003)"
    build="$out/$edition"
    # each edition its own build identity: both keep their data in /data/PS4IPTV/, and the crash guards' records
    # (Settings::guardBuild) belong to the build that made them
    edition_id="$id-$edition"
    "$tc/cmake/bin/cmake" -G Ninja -S "$repo" -B "$build" \
        -DCMAKE_MAKE_PROGRAM="$tc/ninja/ninja" -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/ps4-linux.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
        -DPS4IPTV_HWDEC=ON -DPS4IPTV_HWDEC_VALIDATED=ON -DPS4IPTV_ENGINEERING=OFF -DPS4IPTV_CONSOLE_TEST=OFF \
        -DPS4IPTV_TEXT_TEST_AT_START=OFF -DV7_EDITION="$edition" -DPS4IPTV_RELEASE_ID="$edition_id" \
        -DPS4IPTV_FFMPEG_PREFIX="$ff" -DPS4IPTV_MPV_LIBRARY="$out/libmpv/libmpv.a" > "$out/$edition.log" 2>&1 \
        || { tail -30 "$out/$edition.log"; exit 1; }
    "$tc/cmake/bin/cmake" --build "$build" --parallel "${V7_BUILD_JOBS:-4}" >> "$out/$edition.log" 2>&1 \
        || { tail -30 "$out/$edition.log"; exit 1; }
    # 1.0.0: the security-fixed subtitle libraries are linked, never the sysroot's copies (linker map)
    for lib in libass.a libfreetype.a libfribidi.a; do
        grep -q "toolchain/media-libs-ps4/prefix/lib/$lib(" "$build/ps4iptv.map" || { echo "$lib: patched copy not linked" >&2; exit 1; }
        ! grep -q "openorbis/usr/lib/$lib(" "$build/ps4iptv.map" || { echo "$lib: the sysroot's copy is linked" >&2; exit 1; }
    done
    pkg="$out/packages/V7-Player-$name-$version.pkg"
    cp "$build/IV0001-${title_id}_00-${title_id}0002000.pkg" "$pkg"
    python3 -I "$repo/tests/v7-ng25/verify_release.py" "$edition" "$edition_id" "$version" "$build" "$pkg" "$out/verify-$edition"
done
python3 -I "$repo/tests/v7-ng3-recovery/build_inputs.py" "$ff" NG27FIX1 > "$out/build-inputs-after.json"
cmp "$out/build-inputs.json" "$out/build-inputs-after.json"
(cd "$out/packages" && sha256sum ./*.pkg > SHA256SUMS.txt)
printf 'Verified release %s (%s) in %s/packages\n' "$id" "${editions[*]}" "$out"
