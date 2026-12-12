#!/usr/bin/env bash
# NG20, PC: build the shader oracle (oracle.cpp, fake_gl.c) on top of the console's mpv 0.34.1 + FFmpeg 5.0 as
# tests/v7-ng3/check_mpv.sh builds it for the PC, adding what that build leaves out: the OpenGL renderer backend with
# PacBrew's PS4 patch (ra_gl.c's precompiled shader lookup, ra_ps4.c with the five shaders), taken from PacBrew's
# mpv.patch (its sha256 is the one in PacBrew's PKGBUILD).
#   build.sh  ->  $V7_TEST_OUT/../oracle/shader-oracle
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
base="${V7_TEST_OUT:-$repo/build/v7-ng20-host/mpv-net}"
out="$(dirname "$base")/oracle"
patch="$repo/build/ng2-investigation/mpv-ps4/mpv.patch"
echo "7117f990b304a6c03d2d2dbbf2ee765b8c1b915b747216511c0e2ce03f05b2d1  $patch" | sha256sum -c --quiet -
if [[ ! -f "$base/gen/generated/ready" || ! -f "$base/ffmpeg/lib/libavcodec.a" ]]; then
    V7_BUILD_ONLY=1 V7_MPV_NETWORK=1 V7_TEST_OUT="$base" "$repo/tests/v7-ng3/check_mpv.sh" /dev/null mpv
fi
rm -rf "$out"
mkdir -p "$out/shim/orbis" "$out/gen"
tar -xzf "$repo/toolchain/downloads/libmpv-0.34.1.tar.gz" -C "$out"
src="$out/mpv-0.34.1"
(cd "$src" && patch -s -p1 < "$patch")
# the PS4 headers ra_ps4.h includes: only the GL types and two declarations are used
cat > "$out/shim/orbis/libkernel.h" <<'EOF'
int sceKernelDebugOutText(int channel, const char *text);
EOF
cat > "$out/shim/orbis/Pigletv2VSH.h" <<'EOF'
#include "video/out/opengl/gl_headers.h"
void glShaderBinary(GLsizei count, const GLuint *shaders, GLenum format, const void *binary, GLsizei length);
EOF
# the base configuration with the OpenGL renderer on
{ cat "$base/gen/config.h"; echo '#undef HAVE_GL'; echo '#define HAVE_GL 1'; } > "$out/gen/config.h"
cp -r "$base/gen/generated" "$out/gen/"
inc=(-I"$out/gen" -I"$out/shim" -I"$src" -I"$base/ffmpeg/include" -I"$repo/build/host-ass/libass/include")
cflags=(-std=gnu11 -O1 -g -w -fcommon -pthread -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -D__PS4__)
objs=()
for f in video/out/opengl/ra_gl.c video/out/opengl/ra_ps4.c video/out/opengl/common.c video/out/opengl/utils.c \
         video/out/opengl/formats.c video/out/opengl/libmpv_gl.c video/out/opengl/context.c video/out/gpu/libmpv_gpu.c \
         options/options.c; do
    o="$out/$(echo "$f" | tr '/' '_').o"
    gcc "${cflags[@]}" "${inc[@]}" -c "$src/$f" -o "$o"
    objs+=("$o")
done
gcc -std=gnu11 -O1 -g -Wall -Wextra -Werror -I"$src" -I"$repo/tests/v7-ng20/shader_oracle" \
    -c "$repo/tests/v7-ng20/shader_oracle/fake_gl.c" -o "$out/fake_gl.o"
g++ -std=c++17 -O1 -g -Wall -Wextra -Werror -I"$src" -I"$repo/src" -I"$repo/tests/v7-ng20/shader_oracle" \
    -c "$repo/tests/v7-ng20/shader_oracle/oracle.cpp" -o "$out/oracle.o"
base_objs=()
for o in "$base"/obj/*.o; do
    case "$(basename "$o")" in video_out_gpu_libmpv_gpu.c.o|options_options.c.o) ;; *) base_objs+=("$o") ;; esac
done
lib() { echo "$base/ffmpeg/lib/lib$1.a"; }
ass="$repo/build/host-ass"
g++ -pthread -Wl,--wrap=ps4_mpv_get_shader_hash -Wl,--wrap=ps4_mpv_get_shader -o "$out/shader-oracle" \
    "$out/oracle.o" "$out/fake_gl.o" "${objs[@]}" "${base_objs[@]}" "$base"/app_*.o \
    -Wl,--start-group "$(lib avfilter)" "$(lib swscale)" "$(lib avformat)" "$(lib avcodec)" "$(lib swresample)" "$(lib avutil)" -Wl,--end-group \
    "$ass/libass/lib/libass.a" "$ass/fribidi/lib/libfribidi.a" "$ass/freetype/lib/libfreetype.a" -lm -ldl
echo "built $out/shader-oracle"
