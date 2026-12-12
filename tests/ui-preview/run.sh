#!/usr/bin/env bash
# run.sh <script> <output dir>: renders the script's frames offscreen as PNG files
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
script="$(realpath "$1")"; mkdir -p "$2"; out="$(realpath "$2")/"
cd "${V7_TEST_OUT:-$repo/build/ui-preview${PREVIEW_SAN:+-san}}"
export ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=print_stacktrace=1
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy timeout "${PREVIEW_TIMEOUT:-120}" ./v7_ui_preview "$script" "$out" > run.log 2>&1 || { echo "failed ($?)"; tail -5 run.log; exit 1; }
# every finding counts, cross2d included (it is instrumented as well)
if grep -nE "runtime error|AddressSanitizer" run.log; then echo "sanitizer findings in run.log"; exit 1; fi
python3 -I - "$out" <<'PY'
import sys, glob, os
from PIL import Image
for p in glob.glob(sys.argv[1] + '*.ppm'):
    Image.open(p).save(p[:-3] + 'png'); os.remove(p); print(p[:-3] + 'png')
PY
