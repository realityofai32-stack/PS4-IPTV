#!/usr/bin/env bash
# V7 Player 1.0.0 (NG28-FIX1 baseline): rebuild PacBrew's FreeType 2.10.1, FriBidi 1.0.4 and libass 0.14.0 with
# PacBrew's own recipes (ps4-openorbis-portlibs d6a523a5: same versions, configure options and ps4vars.sh flags) and,
# optionally, small upstream security fixes applied unchanged. No version change, no header change: the build links
# these libraries in place of the sysroot's copies (CMakeLists.txt PS4IPTV_MEDIA_LIBS); the sysroot is not modified.
#
# The fixes (docs/ng28fix1-restore/SECURITY-ASSESSMENT.md; patches in scripts/media-libs-patches/):
#   FreeType  CVE-2020-15999  PNG glyph heap overflow (fonts embedded in Matroska files reach FreeType)
#             CVE-2025-27363  TrueType GX subglyph out-of-bounds write
#   FriBidi   CVE-2019-18397  stack overflow from crafted subtitle text
#   libass    CVE-2020-24994  stack overflow from nested \t() subtitle tags
#
# Usage: scripts/build-media-libs-patched.sh <new output folder> [--unpatched]
#   <out>/prefix/lib/{libfreetype,libfribidi,libass}.a; --unpatched builds the recipes alone (to compare them with the
#   PacBrew libraries object by object: scripts/compare-static-libs.py)
set -euo pipefail
export LC_ALL=C
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TC="$REPO/toolchain"
OPENORBIS="$TC/pacbrew/opt/pacbrew/ps4/openorbis"
LLVM="$TC/llvm-12.0.1/bin"
DL="$TC/downloads"
PATCHES="$REPO/scripts/media-libs-patches"
OUT="${1:?usage: $0 <new output folder> [--unpatched]}"
PATCHED=1
[[ "${2:-}" == --unpatched ]] && PATCHED=0
[[ ! -e "$OUT" ]] || { echo "choose a new output folder" >&2; exit 1; }
OUT="$(mkdir -p "$OUT" && cd "$OUT" && pwd)"
SRC="$OUT/src"
PREFIX="$OUT/prefix"
mkdir -p "$SRC" "$PREFIX/lib"

check() { echo "$2  $DL/$1" | sha256sum -c --quiet -; }
check freetype-2.10.1.tar.xz 16dbfa488a21fe827dc27eaf708f42f7aa3bb997d745d31a19781628c36ba26f
check fribidi-1.0.4.tar.bz2 94bdfe553e004d8bd095b109e182682311dd511740d5083326d1582f1df237be
check libass-0.14.0.tar.xz 881f2382af48aead75b7a0e02e65d88c5ebd369fe46bc77d9270a94aa8fd38a2

# ps4vars.sh (PacBrew ps4-openorbis-vars) with the project-local paths
export CC="$LLVM/clang" CXX="$LLVM/clang++" AS="$LLVM/clang" LD="$LLVM/ld.lld" AR="$LLVM/llvm-ar"
export RANLIB="$LLVM/llvm-ranlib" NM="$LLVM/llvm-nm" STRIP="$LLVM/llvm-strip" OBJCOPY="$LLVM/llvm-objcopy"
ARCH="--target=x86_64-pc-freebsd12-elf"
export CFLAGS="$ARCH -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4 -D__BSD_VISIBLE -D_BSD_SOURCE -O2 -fPIC -funwind-tables"
export CFLAGS="$CFLAGS -isysroot $OPENORBIS -isystem $OPENORBIS/include -I$OPENORBIS/usr/include"
export CXXFLAGS="$CFLAGS -isystem $OPENORBIS/include/c++/v1"
export CPPFLAGS="$CFLAGS -isystem $OPENORBIS/include/c++/v1"
LIBS="-L$OPENORBIS/lib -L$OPENORBIS/usr/lib -lc -lclang_rt.builtins-x86_64 -lkernel -lSceLibcInternal"
export LIBS
export LDFLAGS="$ARCH -fuse-ld=lld -Wl,-melf_x86_64 -Wl,-pie -Wl,--script=$OPENORBIS/link.x -Wl,--eh-frame-hdr $LIBS -nostdlib"
cat > "$SRC/pkg-config" <<EOF
#!/bin/sh
PKG_CONFIG_DIR= PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$OPENORBIS/usr/lib/pkgconfig" \\
PKG_CONFIG_SYSROOT_DIR="$TC/pacbrew" exec /usr/bin/pkgconf --static "\$@"
EOF
chmod +x "$SRC/pkg-config"
export PKG_CONFIG="$SRC/pkg-config"
export PATH="$LLVM:$PATH"
JOBS="${MEDIA_LIBS_JOBS:-4}"
run() {
    local name="$1"; shift
    "$@" > "$SRC/$name.log" 2>&1 || { tail -40 "$SRC/$name.log"; echo "$name failed" >&2; exit 1; }
}
apply() {   # apply <patch file>, in the current source folder
    (( PATCHED )) || return 0
    patch -p1 --forward --no-backup-if-mismatch < "$PATCHES/$1" > "$SRC/patch-$1.log" 2>&1 ||
        { cat "$SRC/patch-$1.log"; echo "patch $1 does not apply" >&2; exit 1; }
    echo "applied $1"
}

# FreeType 2.10.1 (PacBrew freetype 2.10.1-3)
tar xJf "$DL/freetype-2.10.1.tar.xz" -C "$SRC"
cd "$SRC/freetype-2.10.1"
apply freetype-2.10.1-CVE-2020-15999.patch
apply freetype-2.10.1-CVE-2025-27363.patch
run freetype-configure ./configure --prefix="$OPENORBIS/usr" --host=x86_64 --disable-shared --enable-static \
    --with-zlib --with-bzip2 --with-png --enable-freetype-config
run freetype-make make
cp objs/.libs/libfreetype.a "$PREFIX/lib/"

# FriBidi 1.0.4 (PacBrew libfribidi 1.0.4-2)
tar xjf "$DL/fribidi-1.0.4.tar.bz2" -C "$SRC"
cd "$SRC/fribidi-1.0.4"
apply fribidi-1.0.4-CVE-2019-18397.patch
run fribidi-configure ./configure --prefix="$OPENORBIS/usr" --host=x86_64 --disable-shared --enable-static
run fribidi-make make -j "$JOBS"
cp lib/.libs/libfribidi.a "$PREFIX/lib/"

# libass 0.14.0 (PacBrew libass 0.14.0-2)
tar xJf "$DL/libass-0.14.0.tar.xz" -C "$SRC"
cd "$SRC/libass-0.14.0"
apply libass-0.14.0-CVE-2020-24994.patch
run libass-configure ./configure --prefix="$OPENORBIS/usr" --host=x86_64 --disable-shared --enable-static \
    --disable-asm --enable-large-tiles --disable-require-system-font-provider
# the library only: the test programs need libtool archives the relocated sysroot cannot provide
run libass-make make -j "$JOBS" -C libass libass.la LIBS=   # a static archive links nothing: no dependency .la read
cp libass/.libs/libass.a "$PREFIX/lib/"

(cd "$PREFIX/lib" && sha256sum *.a > SHA256SUMS)
echo "media libraries ($( ((PATCHED)) && echo patched || echo unpatched)) in $PREFIX/lib"
