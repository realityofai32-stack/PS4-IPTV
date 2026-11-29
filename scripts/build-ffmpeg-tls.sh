#!/usr/bin/env bash
# Rebuild the PS4 FFmpeg 5.0 static libraries with HTTPS (TLS over mbedTLS) for the playback stack.
#
# The recipe is PacBrew's ps4-openorbis-ffmpeg 5.0-5 (PKGBUILD sha256 c37f761b...b31e6, the exact build that is in
# the sysroot; its configure line is embedded in libavutil.a as avutil_configuration). Only these changes:
#
#   --enable-protocol=...,https,tls   HTTPS and the TLS layer under it (HLS segments, redirects and keys reuse them)
#   --enable-mbedtls                  TLS backend: the Mbed TLS 2.16.6 already linked for libcurl (same library,
#                                     same CA bundle, same platform entropy path that libcurl uses on the console)
#   --enable-version3                 required by FFmpeg for mbedTLS (Apache-2.0); V7 Player is GPL-3.0-or-later
#
# Every other option (codecs, demuxers, protocols, filters) is unchanged, and it is the same FFmpeg version, so the
# prebuilt libmpv 0.34.1 links against the result without being rebuilt: its stream_lavf/demux_lavf already pass
# tls_verify / ca_file / user_agent to FFmpeg, including nested HLS segment opens (demuxer-lavf-propagate-opts).
#
# Output: toolchain/ffmpeg-5.0-tls/{include,lib} (git-ignored). CMakeLists.txt links these libraries in place of the
# sysroot's libav*.a. The sysroot itself is not modified.
#
# Usage: scripts/build-ffmpeg-tls.sh [--force]
set -euo pipefail
export LC_ALL=C

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TC="$REPO/toolchain"
OPENORBIS="$TC/pacbrew/opt/pacbrew/ps4/openorbis"
LLVM="$TC/llvm-12.0.1/bin"
# x86 SIMD (the PacBrew build has it: ~500 SSE2/AVX2 entry points in libavcodec.a). Project-local NASM from the
# distribution package (apt-get download nasm; dpkg-deb -x ... toolchain/nasm), or any nasm on PATH.
NASM_DIR="$TC/nasm/usr/bin"
ARCHIVE="$TC/downloads/ffmpeg-5.0.tar.xz"
ARCHIVE_SHA256="51e919f7d205062c0fd4fae6243a84850391115104ccf1efc451733bc0ac7298"
SRC_ROOT="$TC/src/ffmpeg-tls"
PREFIX="$TC/ffmpeg-5.0-tls"
STAMP="$PREFIX/.build-ok"
RECIPE_ID="pacbrew-ffmpeg-5.0-5+tls-mbedtls-1"

if [[ "${1:-}" != "--force" && -f "$STAMP" && "$(cat "$STAMP")" == "$RECIPE_ID" ]]; then
    echo "FFmpeg TLS build up to date: $PREFIX"
    exit 0
fi

for p in "$OPENORBIS/link.x" "$OPENORBIS/usr/lib/libmbedtls.a" "$OPENORBIS/usr/include/mbedtls/ssl.h"; do
    [[ -e "$p" ]] || { echo "missing $p - see docs/linux-build.md" >&2; exit 1; }
done
[[ -e "$LLVM/clang" || -e "$LLVM/clang.exe" ]] || {
    echo "missing LLVM clang (including .exe) in $LLVM - see docs/linux-build.md" >&2; exit 1;
}

if [[ ! -f "$ARCHIVE" ]]; then
    echo "downloading FFmpeg 5.0 source"
    curl -fsSL --retry 3 -o "$ARCHIVE.part" https://ffmpeg.org/releases/ffmpeg-5.0.tar.xz
    mv "$ARCHIVE.part" "$ARCHIVE"
fi
echo "$ARCHIVE_SHA256  $ARCHIVE" | sha256sum -c --quiet -

rm -rf "$SRC_ROOT" "$PREFIX"
mkdir -p "$SRC_ROOT"
tar xJf "$ARCHIVE" -C "$SRC_ROOT"
cd "$SRC_ROOT/ffmpeg-5.0"

# pkg-config: equivalent of PacBrew's openorbis-pkg-config wrapper (same mapping as cmake/ps4-linux.cmake)
# pkgconf is bundled as a Windows executable by setup-toolchain.ps1 and as a native
# binary on Linux. Prefer the project-local copy, then fall back to PATH.
PKGCONF="$TC/pkgconf/pkgconf"
if [[ -x "$PKGCONF.exe" ]]; then PKGCONF="$PKGCONF.exe"; fi
if [[ ! -x "$PKGCONF" ]]; then PKGCONF="$(command -v pkgconf || command -v pkgconf.exe || true)"; fi
[[ -n "$PKGCONF" ]] || { echo "pkgconf not found" >&2; exit 1; }

cat > "$SRC_ROOT/openorbis-pkg-config" <<EOF
#!/bin/sh
PKG_CONFIG_DIR= PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$OPENORBIS/usr/lib/pkgconfig" \\
PKG_CONFIG_SYSROOT_DIR="$TC/pacbrew" exec "$PKGCONF" --static "\$@"
EOF
chmod +x "$SRC_ROOT/openorbis-pkg-config"

# ps4vars.sh (PacBrew ps4-openorbis-vars 1.1-3) with the project-local paths.
# On Windows, the bundled LLVM tools carry the .exe suffix.
llvm_tool() {
    if [[ -x "$LLVM/$1" ]]; then printf '%s' "$LLVM/$1"
    elif [[ -x "$LLVM/$1.exe" ]]; then printf '%s' "$LLVM/$1.exe"
    else echo "missing LLVM tool: $LLVM/$1" >&2; exit 1
    fi
}
export CC="$(llvm_tool clang)" CXX="$(llvm_tool clang++)" AS="$(llvm_tool clang)" LD="$(llvm_tool ld.lld)" AR="$(llvm_tool llvm-ar)"
export RANLIB="$(llvm_tool llvm-ranlib)" NM="$(llvm_tool llvm-nm)" STRIP="$(llvm_tool llvm-strip)"
# FFmpeg archive commands can exceed the Windows command-line limit when passed hundreds of object files.
# Use an LLVM response file so llvm-ar receives the complete list instead of a truncated final filename.
REAL_AR="$AR"
AR_WRAPPER="$SRC_ROOT/llvm-ar-response-wrapper.sh"
cat > "$AR_WRAPPER" <<'ARWRAPPER'
#!/usr/bin/env bash
set -euo pipefail
rsp="ar-args-${BASHPID}.rsp"
trap 'rm -f "$rsp"' EXIT
# LLVM response files parse backslashes as escapes in some contexts. FFmpeg's
# object/archive paths contain no spaces in CI, so normalize Windows separators
# and write one unquoted argument per line to preserve each path exactly.
for arg in "$@"; do
    if [[ "$arg" == *" "* ]]; then
        echo "llvm-ar response wrapper: argument contains spaces: $arg" >&2
        exit 2
    fi
    printf '%s\n' "${arg//\\//}" >> "$rsp"
done
"$REAL_AR" "@$rsp"
ARWRAPPER
chmod +x "$AR_WRAPPER"
export REAL_AR SRC_ROOT
export AR="$AR_WRAPPER"
ARCH="--target=x86_64-pc-freebsd12-elf"
export CFLAGS="$ARCH -D__PS4__ -D__OPENORBIS__ -D__ORBIS__ -DPS4 -D__BSD_VISIBLE -D_BSD_SOURCE -O2 -fPIC -funwind-tables"
export CFLAGS="$CFLAGS -isysroot $OPENORBIS -isystem $OPENORBIS/include -I$OPENORBIS/usr/include"
export CXXFLAGS="$CFLAGS -isystem $OPENORBIS/include/c++/v1"
export CPPFLAGS="$CFLAGS -isystem $OPENORBIS/include/c++/v1"
LIBS="-L$OPENORBIS/lib -L$OPENORBIS/usr/lib -lc -lclang_rt.builtins-x86_64 -lkernel -lSceLibcInternal"
export LDFLAGS="$ARCH -fuse-ld=lld -Wl,-melf_x86_64 -Wl,-pie -Wl,--script=$OPENORBIS/link.x -Wl,--eh-frame-hdr $LIBS -nostdlib"
export PATH="$LLVM:$NASM_DIR:$PATH"
command -v nasm >/dev/null || { echo "nasm not found (toolchain/nasm/usr/bin or PATH)" >&2; exit 1; }

./configure --prefix="$PREFIX" \
    --enable-cross-compile --cross-prefix="$LLVM/" \
    --arch=x86_64 --target-os=freebsd \
    --disable-shared --enable-static \
    --pkg-config="$SRC_ROOT/openorbis-pkg-config" \
    --disable-programs --disable-debug --disable-doc \
    --disable-avdevice --disable-hwaccels --disable-encoders --disable-muxers \
    --enable-swscale --enable-swresample --enable-network \
    --disable-protocols --enable-protocol=file,http,https,tls,ftp,tcp,udp,rtmp \
    --enable-zlib --enable-bzlib --enable-libass --enable-libfreetype --enable-libfribidi \
    --enable-version3 --enable-mbedtls \
    --cc="$CC" --cxx="$CXX" --nm="$NM" --strip="$STRIP" --ar="$AR" --ranlib="$RANLIB" \
    > "$SRC_ROOT/configure.log" 2>&1 || { tail -40 "$SRC_ROOT/configure.log"; tail -60 ffbuild/config.log; exit 1; }

# PacBrew: "TODO: fix this"
sed -i 's|#define HAVE_SYSCTL 1|//#define HAVE_SYSCTL 1|g' config.h
# The configure line is embedded in every library (av*_configuration) and so in eboot.bin: keep the build
# machine's absolute paths (user name, home directory) out of the PKG. Sources are compiled in-tree with relative
# paths, so __FILE__ strings carry no host path either (checked below).
sed -i "s|$TC/|toolchain/|g" config.h

for want in CONFIG_HTTPS_PROTOCOL CONFIG_TLS_PROTOCOL CONFIG_MBEDTLS CONFIG_HTTP_PROTOCOL CONFIG_HLS_DEMUXER; do
    grep -q "^#define $want 1" config.h || { echo "configure did not enable $want" >&2; exit 1; }
done

make --quiet -j 4 > "$SRC_ROOT/make.log" 2>&1 || { echo "FFmpeg build failed; inspecting QP filter objects:" >&2; ls -la libavfilter/vf_qp* >&2 || true; tail -100 "$SRC_ROOT/make.log"; exit 1; }

# Repair any libavcodec members omitted by the Windows response-file archiver invocation.
# llvm-ar stores member basenames, so compare each compiled object's basename against the archive table.
# Batch the repair into one response-file call rather than invoking llvm-ar once per object.
archive_members="$SRC_ROOT/libavcodec-archive-members.txt"
"$AR" t libavcodec/libavcodec.a > "$archive_members"
missing_objects=()
while IFS= read -r -d '' object; do
    member="${object##*/}"
    if ! grep -Fqx "$member" "$archive_members"; then
        echo "libavcodec archive is missing $member; queuing $object"
        missing_objects+=("$object")
    fi
done < <(find libavcodec -type f -name '*.o' -print0)

if (("${#missing_objects[@]}" > 0)); then
    echo "Repairing libavcodec.a with ${#missing_objects[@]} missing object(s)"
    "$AR" rcsD libavcodec/libavcodec.a "${missing_objects[@]}"
fi
rm -f "$archive_members"

# Rebuild archive symbol indexes and verify required FFmpeg symbols before installation.
for archive in libavutil/libavutil.a libavformat/libavformat.a libswscale/libswscale.a libswresample/libswresample.a libavfilter/libavfilter.a; do
    [[ -f "$archive" ]] || { echo "expected FFmpeg archive missing: $archive" >&2; exit 1; }
    "$RANLIB" "$archive"
done
"$RANLIB" libavcodec/libavcodec.a

# Avoid piping llvm-nm into grep -q: grep may close the pipe early and trigger an LLVM
# "IO failure on output stream" crash on Windows, which would look like a missing symbol.
defined_symbols="$SRC_ROOT/libavcodec-defined-symbols.txt"
"$NM" -g --defined-only libavcodec/libavcodec.a > "$defined_symbols"
for symbol in avcodec_alloc_context3 ff_amv_decoder; do
    if ! grep -Fq "$symbol" "$defined_symbols"; then
        echo "FFmpeg archive validation failed: libavcodec.a does not define $symbol after ranlib" >&2
        echo "Archive member count: $("$AR" t libavcodec/libavcodec.a | wc -l)" >&2
        echo "Relevant archive members:" >&2
        "$AR" t libavcodec/libavcodec.a | grep -E '(avcodec|options|amv).*\.o' >&2 || true
        echo "Matching object files:" >&2
        for object in libavcodec/options.o libavcodec/avcodec.o libavcodec/amv.o; do
            if [[ -f "$object" ]]; then
                echo "--- $object" >&2
                "$NM" -g --defined-only "$object" > "$SRC_ROOT/diagnostic-object-symbols.txt" || true
                grep -F "$symbol" "$SRC_ROOT/diagnostic-object-symbols.txt" >&2 || true
            fi
        done
        echo "Matching archive symbols:" >&2
        grep -F "$symbol" "$defined_symbols" | head -20 >&2 || true
        rm -f "$defined_symbols" "$SRC_ROOT/diagnostic-object-symbols.txt"
        exit 1
    fi
done
rm -f "$defined_symbols"

make --quiet install > "$SRC_ROOT/install.log" 2>&1
if grep -l -a -F "$REPO" "$PREFIX"/lib/*.a; then echo "host path embedded in the libraries above" >&2; exit 1; fi
rm -rf "$PREFIX/share"
cp config.h "$PREFIX/ffmpeg-config.h"
echo "$RECIPE_ID" > "$STAMP"
echo "FFmpeg 5.0 + TLS (mbedTLS) installed to $PREFIX"
