#!/usr/bin/env bash
# V7 Player 1.0.0: PC check of scripts/media-libs-patches on host builds of the console's versions (FreeType 2.10.1,
# FriBidi 1.0.4, libass 0.14.0, configured as tests/subtitles/build-host-ass-stack.sh builds them).
#   1. ordinary subtitles render to the same pixels with and without the patches (FreeType, FriBidi, libass);
#   2. CVE-2020-24994: a line with 100000 nested \t() crashes the unpatched libass, the patched one renders it;
#   3. CVE-2019-18397: AddressSanitizer reports the unpatched FriBidi's stack overflow, not the patched one's.
# FreeType's two fixes are checked by (1) for ordinary fonts and by the object comparison of the PS4 build
# (scripts/compare-static-libs.py); no crafted font is shipped here.
set -euo pipefail
export LC_ALL=C
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
DL="$repo/toolchain/downloads"
P="$repo/scripts/media-libs-patches"
out="${V7_TEST_OUT:-$repo/build/media-libs-security-check}"
rm -rf "${out:?}"
mkdir -p "$out"
CF="-O2 -g -fPIC -Wno-incompatible-pointer-types -Wno-int-conversion -Wno-implicit-function-declaration"
J=4

stack() {   # stack <name> <patched 0/1>
    local d="$out/$1" s="$out/$1/src"
    mkdir -p "$s"
    tar xJf "$DL/freetype-2.10.1.tar.xz" -C "$s"
    tar xjf "$DL/fribidi-1.0.4.tar.bz2" -C "$s"
    tar xJf "$DL/libass-0.14.0.tar.xz" -C "$s"
    if [[ "$2" == 1 ]]; then
        (cd "$s/freetype-2.10.1" && patch -s -p1 < "$P/freetype-2.10.1-CVE-2020-15999.patch" \
            && patch -s -p1 < "$P/freetype-2.10.1-CVE-2025-27363.patch")
        (cd "$s/fribidi-1.0.4" && patch -s -p1 < "$P/fribidi-1.0.4-CVE-2019-18397.patch")
        (cd "$s/libass-0.14.0" && patch -s -p1 < "$P/libass-0.14.0-CVE-2020-24994.patch")
    fi
    (cd "$s/freetype-2.10.1" && CFLAGS="$CF" ./configure --prefix="$d/freetype" --disable-shared --enable-static \
        --without-zlib --without-bzip2 --without-png --without-harfbuzz --without-brotli && make -j$J && make install) \
        > "$d/freetype.log" 2>&1 || { tail -30 "$d/freetype.log"; exit 1; }
    (cd "$s/fribidi-1.0.4" && CFLAGS="$CF" ./configure --prefix="$d/fribidi" --disable-shared --enable-static \
        --disable-docs && make -j$J -C lib && make -C lib install && make install-pkgconfigDATA) \
        > "$d/fribidi.log" 2>&1 || { tail -30 "$d/fribidi.log"; exit 1; }
    (cd "$s/libass-0.14.0" && PKG_CONFIG_PATH="$d/freetype/lib/pkgconfig:$d/fribidi/lib/pkgconfig" CFLAGS="$CF" \
        ./configure --prefix="$d/libass" --disable-shared --enable-static --disable-fontconfig --disable-harfbuzz \
        --disable-asm --disable-require-system-font-provider && make -j$J -C libass && make -C libass install \
        && make install-pkgconfigDATA) > "$d/libass.log" 2>&1 || { tail -30 "$d/libass.log"; exit 1; }
    gcc -O1 -g -I"$d/libass/include" "$here/render_check.c" "$d/libass/lib/libass.a" "$d/fribidi/lib/libfribidi.a" \
        "$d/freetype/lib/libfreetype.a" -lm -o "$d/render_check"
    # FriBidi again with AddressSanitizer, for its own check
    local a="$out/$1/fribidi-asan"
    mkdir -p "$a"
    tar xjf "$DL/fribidi-1.0.4.tar.bz2" -C "$a"
    mv "$a/fribidi-1.0.4" "$a/src"
    [[ "$2" == 1 ]] && (cd "$a/src" && patch -s -p1 < "$P/fribidi-1.0.4-CVE-2019-18397.patch")
    (cd "$a/src" && CFLAGS="-O1 -g -fsanitize=address -fno-omit-frame-pointer" ./configure --prefix="$a/inst" \
        --disable-shared --enable-static --disable-docs && make -j$J -C lib && make -C lib install) \
        > "$a/build.log" 2>&1 || { tail -30 "$a/build.log"; exit 1; }
    gcc -O1 -g -fsanitize=address -fno-omit-frame-pointer -I"$a/inst/include/fribidi" "$here/fribidi_check.c" \
        "$a/inst/lib/libfribidi.a" -o "$d/fribidi_check"
}

stack unpatched 0
stack patched 1
font="$repo/third_party/fonts-subtitles/V7Subtitles.ttf"
fails=0
check() { if [[ "$1" == ok ]]; then echo "PASS  $2"; else echo "FAIL  $2"; fails=$((fails + 1)); fi; }

"$out/unpatched/render_check" hash "$font" x > "$out/hash-unpatched.txt"
"$out/patched/render_check" hash "$font" x > "$out/hash-patched.txt"
distinct=$(cut -d' ' -f2 "$out/hash-patched.txt" | sort -u | wc -l)
cmp -s "$out/hash-unpatched.txt" "$out/hash-patched.txt" && (( distinct > 5 )) && r=ok || r=no
check $r "ordinary subtitles: the same pixels at $(wc -l < "$out/hash-patched.txt") times ($distinct different pictures)"

set +e
( ulimit -s 8192; "$out/unpatched/render_check" nested "$font" 100000 ) > "$out/nested-unpatched.txt" 2>&1
u=$?
( ulimit -s 8192; "$out/patched/render_check" nested "$font" 100000 ) > "$out/nested-patched.txt" 2>&1
p=$?
"$out/unpatched/fribidi_check" > "$out/fribidi-unpatched.txt" 2>&1
fu=$?
"$out/patched/fribidi_check" > "$out/fribidi-patched.txt" 2>&1
fp=$?
set -e
[[ $u -ne 0 && $p -eq 0 ]] && grep -q '^rendered' "$out/nested-patched.txt" && r=ok || r=no
check $r "CVE-2020-24994: 100000 nested \\t(): unpatched exit $u (crash expected), patched exit $p ($(cat "$out/nested-patched.txt"))"
[[ $fu -ne 0 ]] && grep -qE '(heap|stack)-buffer-overflow' "$out/fribidi-unpatched.txt" && [[ $fp -eq 0 ]] && r=ok || r=no
check $r "CVE-2019-18397: unpatched FriBidi $(grep -oE -m1 '(heap|stack)-buffer-overflow' "$out/fribidi-unpatched.txt" || echo 'no report'), patched exit $fp ($(tail -1 "$out/fribidi-patched.txt"))"
echo "$fails failure(s)"
exit $(( fails > 0 ))
