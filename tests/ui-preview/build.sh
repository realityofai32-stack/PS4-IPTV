#!/usr/bin/env bash
# Builds the PC preview of the real V7 interface. Run once before: ./fetch-headers.sh
# NG25: PREVIEW_EDITION=lite V7_TEST_OUT=<own directory> builds V7 Player Lite's interface
# NG26: PREVIEW_CONSUMER=1 (own V7_TEST_OUT) builds the consumer release's interface (no engineering screens)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
out="${V7_TEST_OUT:-$repo/build/ui-preview${PREVIEW_SAN:+-san}}"
mkdir -p "$out/generated" "$out/assets/fonts"
cp "$repo"/third_party/inter/Inter-{Regular,SemiBold}.ttf "$repo"/third_party/fonts-fallback/*.ttf \
   "$repo"/third_party/fonts-subtitles/V7Subtitles.ttf "$repo"/third_party/instrument-serif/InstrumentSerif-Regular.ttf "$out/assets/fonts/"
cp "$repo/third_party/cacert/cacert.pem" "$out/assets/"
printf '#define APP_VERSION "1.0.0"\n#define APP_TITLE_ID "IPTV00002"\n#define BUILD_DATE "preview"\n#define BUILD_GIT_HASH "preview"\n#define BUILD_TYPE "Preview"\n#define BUILD_CHECKPOINT_ID "PREVIEW"\n#define BUILD_PACKAGE_VERSION "host"\n' > "$out/generated/build_info.h.new"
cmp -s "$out/generated/build_info.h.new" "$out/generated/build_info.h" || mv "$out/generated/build_info.h.new" "$out/generated/build_info.h"
"$repo/toolchain/cmake/bin/cmake" -G Ninja -S "$here" -B "$out" -DCMAKE_MAKE_PROGRAM="$repo/toolchain/ninja/ninja" \
  -DCMAKE_C_COMPILER=/usr/bin/gcc -DCMAKE_CXX_COMPILER=/usr/bin/g++ -DV7_PREVIEW_SANITIZE="${PREVIEW_SAN:+ON}" \
  -DV7_PREVIEW_EDITION="${PREVIEW_EDITION:-premium}" \
  -DV7_PREVIEW_CONSUMER="$([[ ${PREVIEW_CONSUMER:-0} == 1 ]] && echo ON || echo OFF)" > "$out/configure.log"
"$repo/toolchain/cmake/bin/cmake" --build "$out" --parallel 4 -- ${NINJA_ARGS:-}
