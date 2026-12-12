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
# --hwdec (experimental, the HWDEC checkpoints): the same build plus V7 Player's "h264_ps4" decoder wrapper
# (scripts/ffmpeg-hwdec/ps4dec.c + src/player/hwdec/v7hw_bridge.h, registered after every other H.264 decoder: used
# only when mpv is told hwdec=ps4). Output: toolchain/ffmpeg-5.0-tls-hwdec, so the normal build stays untouched.
#
# --hevc-speed (the 4K candidate, opt-in): + two upstream speed-ups of the software HEVC decoder, bit-exact
# (scripts/ffmpeg-patches/hevc-speed-5.0.sh). Without it the build is NG28FIX1R's (1.0.0) FFmpeg.
#
# Usage: scripts/build-ffmpeg-tls.sh [--force] [--hwdec] [--hevc-speed] [--work-dir=/absolute/new/directory]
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
RECIPE_ID="pacbrew-ffmpeg-5.0-5+tls-mbedtls-1"
FORCE=0
HWDEC=0
HEVC_SPEED=0
ISOLATED_DIR=""
for arg in "$@"; do
    case "$arg" in
        --force) FORCE=1 ;;
        --hwdec) HWDEC=1 ;;
        --hevc-speed) HEVC_SPEED=1 ;;
        --work-dir=/*) ISOLATED_DIR="${arg#--work-dir=}" ;;
        *) echo "unknown option $arg" >&2; exit 2 ;;
    esac
done
if (( HWDEC )); then
    SRC_ROOT="$TC/src/ffmpeg-tls-hwdec"
    PREFIX="$TC/ffmpeg-5.0-tls-hwdec"
    HWDEC_SUM="$(cat "$REPO/scripts/ffmpeg-hwdec/ps4dec.c" "$REPO/src/player/hwdec/v7hw_bridge.h" | sha256sum | cut -c1-16)"
    RECIPE_ID="$RECIPE_ID+hwdec-h264_ps4-$HWDEC_SUM"
fi
if [[ -n "$ISOLATED_DIR" ]]; then
    SRC_ROOT="$ISOLATED_DIR/source"
    PREFIX="$ISOLATED_DIR/prefix"
fi
# V7 Player's own video filter (both builds)
FILTER_SUM="$(cat "$REPO/scripts/ffmpeg-filters/vf_v7video.c" "$REPO/src/player/enhance/v7video_bridge.h" | sha256sum | cut -c1-16)"
RECIPE_ID="$RECIPE_ID+v7video-$FILTER_SUM"
# NG20-FIX1: V7's colour mapping filter (the conversion itself is in the application)
COLOUR_SUM="$(cat "$REPO/scripts/ffmpeg-filters/vf_v7colour.c" "$REPO/src/player/colour/v7colour_bridge.h" | sha256sum | cut -c1-16)"
RECIPE_ID="$RECIPE_ID+v7colour-$COLOUR_SUM"
# backported upstream fixes (both builds)
PATCH_SUM="$(sha256sum "$REPO/scripts/ffmpeg-patches/hls-fmp4-seek.sh" | cut -c1-16)"
RECIPE_ID="$RECIPE_ID+hls-fmp4-seek-$PATCH_SUM"
SUBTITLES_SUM="$(sha256sum "$REPO/scripts/ffmpeg-patches/subtitles-ng19.sh" | cut -c1-16)"
RECIPE_ID="$RECIPE_ID+subtitles-ng19-$SUBTITLES_SUM"
TLSHOST_SUM="$(sha256sum "$REPO/scripts/ffmpeg-patches/tls-mbedtls-numeric-host.sh" | cut -c1-16)"
RECIPE_ID="$RECIPE_ID+tls-numeric-host-$TLSHOST_SUM"
# 1.0.0: upstream security fixes (scripts/ffmpeg-patches/cve-backports-5.0.sh)
CVE_SUM="$(cat "$REPO/scripts/ffmpeg-patches/cve-backports-5.0.sh" "$REPO"/scripts/ffmpeg-patches/cve-5.0/*.patch | sha256sum | cut -c1-16)"
RECIPE_ID="$RECIPE_ID+cve-5.0-$CVE_SUM"
if (( HEVC_SPEED )); then
    HEVC_SPEED_SUM="$(cat "$REPO/scripts/ffmpeg-patches/hevc-speed-5.0.sh" "$REPO"/scripts/ffmpeg-patches/hevc-speed-5.0/*.patch | sha256sum | cut -c1-16)"
    RECIPE_ID="$RECIPE_ID+hevc-speed-$HEVC_SPEED_SUM"
fi
STAMP="$PREFIX/.build-ok"

if (( ! FORCE )) && [[ -f "$STAMP" && "$(cat "$STAMP")" == "$RECIPE_ID" ]]; then
    echo "FFmpeg TLS build up to date: $PREFIX"
    exit 0
fi

for p in "$OPENORBIS/link.x" "$LLVM/clang" "$OPENORBIS/usr/lib/libmbedtls.a" "$OPENORBIS/usr/include/mbedtls/ssl.h"; do
    [[ -e "$p" ]] || { echo "missing $p - see docs/linux-build.md" >&2; exit 1; }
done

if [[ ! -f "$ARCHIVE" ]]; then
    echo "downloading FFmpeg 5.0 source"
    curl -fsSL --retry 3 -o "$ARCHIVE.part" https://ffmpeg.org/releases/ffmpeg-5.0.tar.xz
    mv "$ARCHIVE.part" "$ARCHIVE"
fi
echo "$ARCHIVE_SHA256  $ARCHIVE" | sha256sum -c --quiet -

if [[ -n "$ISOLATED_DIR" ]]; then
    [[ ! -e "$SRC_ROOT" && ! -e "$PREFIX" ]] || { echo "Choose a fresh FFmpeg work directory" >&2; exit 1; }
else
    rm -rf "$SRC_ROOT" "$PREFIX"
fi
mkdir -p "$SRC_ROOT"
tar xJf "$ARCHIVE" -C "$SRC_ROOT"
cd "$SRC_ROOT/ffmpeg-5.0"

if (( HWDEC )); then
    # the experimental PS4 decoder wrapper: last in the codec list, so FFmpeg's own h264 decoder stays the default
    cp "$REPO/scripts/ffmpeg-hwdec/ps4dec.c" "$REPO/src/player/hwdec/v7hw_bridge.h" libavcodec/
    sed -i 's|^extern const AVCodec ff_vp9_qsv_encoder;$|&\nextern const AVCodec ff_h264_ps4_decoder;|' libavcodec/allcodecs.c
    grep -q '^extern const AVCodec ff_h264_ps4_decoder;$' libavcodec/allcodecs.c || { echo "allcodecs.c not patched" >&2; exit 1; }
    sed -i 's|^OBJS-$(CONFIG_H264_QSV_DECODER).*$|&\nOBJS-$(CONFIG_H264_PS4_DECODER)        += ps4dec.o|' libavcodec/Makefile
    grep -q 'CONFIG_H264_PS4_DECODER' libavcodec/Makefile || { echo "Makefile not patched" >&2; exit 1; }
fi

# FFmpeg 6.1 / 8.0 fixes for seeking in fragmented-MP4 HLS
bash "$REPO/scripts/ffmpeg-patches/hls-fmp4-seek.sh"
# DVB subtitles with full 256-colour lines (FFmpeg 8.0 fix) and SubViewer files past their first line (V7 NG19)
bash "$REPO/scripts/ffmpeg-patches/subtitles-ng19.sh"
# NG26-FIX1: HTTPS host check also for IP-literal hosts (FFmpeg 57a2e704)
bash "$REPO/scripts/ffmpeg-patches/tls-mbedtls-numeric-host.sh"
# 1.0.0: upstream security fixes for the code V7 builds and reaches
bash "$REPO/scripts/ffmpeg-patches/cve-backports-5.0.sh"
# the 4K candidate: software HEVC decoder speed-ups (opt-in)
if (( HEVC_SPEED )); then
    bash "$REPO/scripts/ffmpeg-patches/hevc-speed-5.0.sh"
fi

# pkg-config: equivalent of PacBrew's openorbis-pkg-config wrapper (same mapping as cmake/ps4-linux.cmake)
# the v7video filter: found by configure through allfilters.c, like FFmpeg's own
cp "$REPO/scripts/ffmpeg-filters/vf_v7video.c" "$REPO/src/player/enhance/v7video_bridge.h" libavfilter/
sed -i 's|^extern const AVFilter ff_vf_cas;$|&\nextern const AVFilter ff_vf_v7video;|' libavfilter/allfilters.c
grep -q '^extern const AVFilter ff_vf_v7video;$' libavfilter/allfilters.c || { echo "allfilters.c not patched" >&2; exit 1; }
sed -i 's|^OBJS-$(CONFIG_CAS_FILTER).*$|&\nOBJS-$(CONFIG_V7VIDEO_FILTER)                += vf_v7video.o|' libavfilter/Makefile
grep -q 'CONFIG_V7VIDEO_FILTER' libavfilter/Makefile || { echo "libavfilter Makefile not patched" >&2; exit 1; }
# NG20-FIX1: the v7colour filter, the same way
cp "$REPO/scripts/ffmpeg-filters/vf_v7colour.c" "$REPO/src/player/colour/v7colour_bridge.h" libavfilter/
sed -i 's|^extern const AVFilter ff_vf_v7video;$|&\nextern const AVFilter ff_vf_v7colour;|' libavfilter/allfilters.c
grep -q '^extern const AVFilter ff_vf_v7colour;$' libavfilter/allfilters.c || { echo "allfilters.c not patched (v7colour)" >&2; exit 1; }
sed -i 's|^OBJS-$(CONFIG_V7VIDEO_FILTER).*$|&\nOBJS-$(CONFIG_V7COLOUR_FILTER)               += vf_v7colour.o|' libavfilter/Makefile
grep -q 'CONFIG_V7COLOUR_FILTER' libavfilter/Makefile || { echo "libavfilter Makefile not patched (v7colour)" >&2; exit 1; }

cat > "$SRC_ROOT/openorbis-pkg-config" <<EOF
#!/bin/sh
PKG_CONFIG_DIR= PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$OPENORBIS/usr/lib/pkgconfig" \\
PKG_CONFIG_SYSROOT_DIR="$TC/pacbrew" exec /usr/bin/pkgconf --static "\$@"
EOF
chmod +x "$SRC_ROOT/openorbis-pkg-config"

# ps4vars.sh (PacBrew ps4-openorbis-vars 1.1-3) with the project-local paths
export CC="$LLVM/clang" CXX="$LLVM/clang++" AS="$LLVM/clang" LD="$LLVM/ld.lld" AR="$LLVM/llvm-ar"
export RANLIB="$LLVM/llvm-ranlib" NM="$LLVM/llvm-nm" STRIP="$LLVM/llvm-strip"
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
if [[ -n "$ISOLATED_DIR" ]]; then
    python3 - "$ISOLATED_DIR" <<'PY'
import pathlib
import sys
config = pathlib.Path("config.h")
config.write_text(config.read_text().replace(sys.argv[1] + "/", "isolated-ffmpeg/"))
PY
fi

WANT="CONFIG_V7VIDEO_FILTER CONFIG_HTTPS_PROTOCOL CONFIG_TLS_PROTOCOL CONFIG_MBEDTLS CONFIG_HTTP_PROTOCOL CONFIG_HLS_DEMUXER"
(( HWDEC )) && WANT="$WANT CONFIG_H264_PS4_DECODER"
for want in $WANT; do
    grep -q "^#define $want 1" config.h || { echo "configure did not enable $want" >&2; exit 1; }
done

make --quiet -j "${FFMPEG_JOBS:-$(getconf _NPROCESSORS_ONLN)}" > "$SRC_ROOT/make.log" 2>&1 || { tail -40 "$SRC_ROOT/make.log"; exit 1; }
make --quiet install > "$SRC_ROOT/install.log" 2>&1
if grep -l -a -F "$REPO" "$PREFIX"/lib/*.a; then echo "host path embedded in the libraries above" >&2; exit 1; fi
rm -rf "$PREFIX/share"
cp config.h "$PREFIX/ffmpeg-config.h"
echo "$RECIPE_ID" > "$STAMP"
echo "FFmpeg 5.0 + TLS (mbedTLS)$( (( HWDEC )) && echo ' + h264_ps4' ) installed to $PREFIX"
