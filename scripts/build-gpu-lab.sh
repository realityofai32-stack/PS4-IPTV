#!/usr/bin/env bash
# The GPU lab: a small package of its own (VGPU00001). Never touches V7, its data or FFmpeg.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tc="$repo/toolchain"; lab="$repo/tests/gpu-lab"; out="${1:-$repo/build/gpu-lab}"
checkpoint="${2:-}"
recovery=OFF
if [[ -n "$checkpoint" ]]; then
    [[ ! -e "$out" ]] || { echo "Choose a new GPU build directory: $out" >&2; exit 1; }
    recovery=ON
fi
export OPENORBIS="$tc/pacbrew/opt/pacbrew/ps4/openorbis"
export OO_PS4_TOOLCHAIN="$OPENORBIS"
export LC_ALL=C
python3 "$lab/build_kernels.py" "$tc/llvm-12.0.1/bin" "$lab/kernels.cl" "$out/kernels"
# results are only continued by the same build: named after everything it is made of
build="$(cd "$repo" && sha256sum tests/gpu-lab/{lab,gpu,main,platform_ps4}.cpp tests/gpu-lab/*.h tests/gpu-lab/kernels.cl \
    tests/gpu-lab/build_kernels.py src/app/console_test.{h,cpp} src/platform/fs.{h,cpp} | sha256sum | cut -c1-12)"
[[ -z "$checkpoint" ]] || build="$checkpoint"
"$tc/cmake/bin/cmake" -G Ninja -S "$lab" -B "$out" -DCMAKE_MAKE_PROGRAM="$tc/ninja/ninja" \
    -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/ps4-linux.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DLAB_KERNELS="$out/kernels" -DLAB_BUILD="$build" -DLAB_RECOVERY="$recovery" > "$out/configure.log"
"$tc/cmake/bin/cmake" --build "$out" --parallel 4
# A program that imports something its system does not have may not even start, without any trace (HWDG00010). So the
# lab may only import what programs that already started on the console import; the graphics driver is never linked.
"$tc/llvm-12.0.1/bin/llvm-nm" -D --undefined-only "$out/v7gpulab.oelf" | awk '{print $NF}' | sort -u > "$out/imports.txt"
sort -u "$lab/proven_imports.txt" | /usr/bin/grep -v '^#' > "$out/proven.txt"
[[ $(wc -l < "$out/imports.txt") -gt 30 ]] || { echo "the import list is not complete"; exit 1; }
if [[ -n "$(comm -23 "$out/imports.txt" "$out/proven.txt")" ]]; then
    echo "FAIL imports that are not proven on the console: $(comm -23 "$out/imports.txt" "$out/proven.txt" | tr '\n' ' ')"; exit 1
fi
if /usr/bin/grep -q '^sceGnm\|^sceVideoOut' "$out/imports.txt"; then echo "FAIL the graphics driver is linked"; exit 1; fi
echo "imports: $(wc -l < "$out/imports.txt"), all proven on the console, none of the graphics driver's"
echo "build $build"; sha256sum "$out"/*.pkg
