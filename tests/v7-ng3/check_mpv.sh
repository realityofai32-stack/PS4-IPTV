#!/usr/bin/env bash
# The PS4's mpv version (0.34.1) on the PC, with FFmpeg 5.0, the v7video filter and the app's processing code: only
# the playback core (null video and audio outputs), compiled from the source files the PS4 libmpv.a holds. It checks
# how mpv and the filter work together, not the PS4's speed, Piglet or its audio output.
# Usage: check_mpv.sh <media> [mpv|stall|tracks|live|provider|startup|queue] [cpus]
# Use V7_MPV_NETWORK=1 and a new output directory for the live HTTP tests.
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
out="${V7_TEST_OUT:-$repo/build/ng3-host/mpv}"
ff="$out/ffmpeg-5.0"
ass="$repo/build/host-ass"
old="$repo/build/ng2-host/mpv"
mkdir -p "$out/gen/generated/etc" "$out/gen/generated/sub" "$out/obj"
"$repo/tests/subtitles/build-host-ass-stack.sh" > /dev/null
sum="$(cat "$repo/scripts/ffmpeg-filters/vf_v7video.c" "$repo/src/player/enhance/v7video_bridge.h" "$repo/scripts/ffmpeg-filters/vf_v7colour.c" "$repo/src/player/colour/v7colour_bridge.h" "$repo/scripts/ffmpeg-patches/hls-fmp4-seek.sh" "$repo/scripts/ffmpeg-patches/subtitles-ng19.sh" | sha256sum | cut -c1-16)"
network=--disable-network
if [[ "${V7_MPV_NETWORK:-0}" == 1 ]]; then
    network=--enable-network
    sum="$sum-network"
fi
if [[ ! -f "$out/.ffmpeg-$sum" ]]; then
    [[ ! -e "$ff" ]] || { echo "Choose a new test directory for these FFmpeg inputs: $out" >&2; exit 1; }
    echo "51e919f7d205062c0fd4fae6243a84850391115104ccf1efc451733bc0ac7298  $repo/toolchain/downloads/ffmpeg-5.0.tar.xz" | sha256sum -c --quiet -
    tar xJf "$repo/toolchain/downloads/ffmpeg-5.0.tar.xz" -C "$out"
    cd "$ff"
    cp "$repo/scripts/ffmpeg-filters/vf_v7video.c" "$repo/src/player/enhance/v7video_bridge.h" libavfilter/
    cp "$repo/scripts/ffmpeg-filters/vf_v7colour.c" "$repo/src/player/colour/v7colour_bridge.h" libavfilter/   # NG20-FIX1
    bash "$repo/scripts/ffmpeg-patches/hls-fmp4-seek.sh"
    bash "$repo/scripts/ffmpeg-patches/subtitles-ng19.sh"
    sed -i 's|^extern const AVFilter ff_vf_cas;$|&\nextern const AVFilter ff_vf_v7video;|' libavfilter/allfilters.c
    sed -i 's|^OBJS-$(CONFIG_CAS_FILTER).*$|&\nOBJS-$(CONFIG_V7VIDEO_FILTER)                += vf_v7video.o|' libavfilter/Makefile
    sed -i 's|^extern const AVFilter ff_vf_v7video;$|&\nextern const AVFilter ff_vf_v7colour;|' libavfilter/allfilters.c
    sed -i 's|^OBJS-$(CONFIG_V7VIDEO_FILTER).*$|&\nOBJS-$(CONFIG_V7COLOUR_FILTER)               += vf_v7colour.o|' libavfilter/Makefile
    PATH="$repo/toolchain/nasm/usr/bin:$PATH" ./configure --prefix="$out/ffmpeg" --disable-autodetect --disable-programs --disable-doc "$network" \
        --disable-encoders --disable-muxers --disable-avdevice --disable-hwaccels --enable-version3 --disable-inline-asm > "$out/ffmpeg-configure.log" 2>&1 || { tail -20 "$out/ffmpeg-configure.log"; exit 1; }
    PATH="$repo/toolchain/nasm/usr/bin:$PATH" make -j4 > "$out/ffmpeg-make.log" 2>&1 || { tail -8 "$out/ffmpeg-make.log"; exit 1; }
    make install > /dev/null 2>&1
    touch "$out/.ffmpeg-$sum"
    cd "$repo"
fi
m="$repo/build/media-it/mpv-0.34.1"
g="$out/gen/generated"
if [[ ! -f "$g/ready" && -f "$old/gen/generated/ready" ]]; then
    cp -r "$old/gen/." "$out/gen/" && cp "$old"/obj/*.o "$out/obj/"
fi
if [[ ! -f "$g/ready" ]]; then
    python3 -I "$m/TOOLS/file2string.py" "$m/etc/input.conf" > "$g/etc/input.conf.inc"
    python3 -I "$m/TOOLS/file2string.py" "$m/etc/builtin.conf" > "$g/etc/builtin.conf.inc"
    python3 -I "$m/TOOLS/file2string.py" "$m/sub/osd_font.otf" > "$g/sub/osd_font.otf.inc"
    python3 "$m/TOOLS/matroska.py" --generate-header > "$g/ebml_types.h"
    python3 "$m/TOOLS/matroska.py" --generate-definitions > "$g/ebml_defs.c"
    printf '#define VERSION "0.34.1-v7-host"\n#define BUILDDATE "-"\n#define MPVCOPYRIGHT "mpv contributors"\n' > "$g/version.h"
    {
        grep -rhoE "\bHAVE_[A-Z0-9_]+" --include=*.c --include=*.h "$m" | sort -u | while read -r f; do
            case "$f" in
                HAVE_POSIX|HAVE_GLOB|HAVE_GLOB_POSIX|HAVE_STDATOMIC|HAVE_VECTOR|HAVE_GPL|HAVE_LINUX_FSTATFS|HAVE_GLIBC_THREAD_NAME|HAVE_LIBDL) echo "#define $f 1" ;;
                *) echo "#define $f 0" ;;
            esac
        done
        echo '#define CONFIGURATION "v7 host test"'
        echo '#define FULLCONFIG "v7 host test"'
        echo '#define MPV_CONFDIR "/nonexistent"'
        echo '#define DEFAULT_DVD_DEVICE "/dev/null"'
        echo '#define DEFAULT_CDROM_DEVICE "/dev/null"'
    } > "$out/gen/config.h"
    touch "$g/ready"
fi
# the members of the PS4 library that are not its display and audio ends, as source paths
python3 -I - "$repo" "$m" > "$out/sources.txt" <<'PY'
import os, subprocess, sys, collections
repo, m = sys.argv[1:3]
names = subprocess.run(['ar', 't', f'{repo}/toolchain/pacbrew/opt/pacbrew/ps4/openorbis/usr/lib/libmpv.a'], capture_output=True, text=True).stdout.split()
count = collections.Counter('.'.join(n.split('.')[:-2]) for n in names)
where = collections.defaultdict(list)
for d, dirs, files in os.walk(m):
    dirs[:] = [x for x in dirs if x not in ('test', 'libmpv_examples')]
    for f in files:
        if f.endswith('.c'):
            where[f].append(os.path.relpath(os.path.join(d, f), m))
skip = ('video/out/opengl/', 'video/out/placebo/', 'video/out/vulkan/', 'video/out/d3d11/')
for n, c in sorted(count.items()):
    if n in ('ra_ps4.c', 'ao_sdl.c', 'libmpv_gl.c') or 'sdl' in n:
        continue
    hits = [p for p in where[n] if not p.startswith(skip)]
    for p in hits:
        print(p)
PY
inc=(-I"$out/gen" -I"$m" -I"$out/ffmpeg/include" -I"$ass/libass/include")
cflags=(-std=gnu11 -O1 -g -w -fcommon -pthread -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D_LARGEFILE_SOURCE
        -Wno-implicit-function-declaration -Wno-incompatible-pointer-types -Wno-int-conversion)
export m out
compile() { o="$out/obj/$(echo "$1" | tr '/' '_').o"; [[ -f "$o" ]] || gcc "${@:2}" -c "$m/$1" -o "$o" || { echo "FAILED $1" >&2; return 1; }; }
export -f compile
xargs -P 4 -I{} bash -c 'compile "$@"' _ {} "${cflags[@]}" "${inc[@]}" < "$out/sources.txt" 2> "$out/compile.log" || { grep -E "error|FAILED" "$out/compile.log" | head -20 || tail -20 "$out/compile.log"; exit 1; }
lib() { echo "$out/ffmpeg/lib/lib$1.a"; }
what="${2:-mpv}"
mkdir -p "$out/inc/mpv" && ln -sf "$m/libmpv/client.h" "$out/inc/mpv/client.h"
wrap=()
[[ "$what" == queue ]] && wrap=(-Wl,--wrap=avcodec_send_packet)
g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -pthread -I"$m" -I"$out/ffmpeg/include" -D__STDC_CONSTANT_MACROS -c "$repo/tests/v7-ng3/test_$what.cpp" -o "$out/test_$what.o"
for f in "$repo"/src/player/enhance/*.cpp "$repo"/src/player/colour/*.cpp "$repo"/src/player/gpu/device_ps4.cpp "$repo"/src/player/{stat_poll,tracks,stability}.cpp "$repo"/src/platform/{clock,log,redact,fs,thread_tuning,thread_id,termination}.cpp "$repo"/src/i18n/{i18n,strings_en,strings_tr}.cpp "$repo"/src/core/{utf8,format,hash}.cpp; do
    g++ -std=c++17 -O2 -g -Wall -Wextra -pthread -I"$out/inc" -c "$f" -o "$out/app_$(basename "$f").o" &
    while (( $(jobs -r | wc -l) >= 4 )); do wait -n; done
done
wait
g++ -pthread "${wrap[@]}" -o "$out/$what-test" "$out/test_$what.o" "$out"/app_*.o "$out"/obj/*.o \
    -Wl,--start-group "$(lib avfilter)" "$(lib swscale)" "$(lib avformat)" "$(lib avcodec)" "$(lib swresample)" "$(lib avutil)" -Wl,--end-group \
    "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl 2> "$out/link.log" \
    || { grep -oE "undefined reference to .*" "$out/link.log" | sort | uniq -c | sort -rn | head -20; exit 1; }
[[ "${V7_BUILD_ONLY:-0}" == 1 ]] && exit 0
if [[ $# -gt 2 ]]; then taskset -c "$3" "$out/$what-test" "$1"; else "$out/$what-test" "$1"; fi
