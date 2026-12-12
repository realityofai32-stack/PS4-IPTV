#!/usr/bin/env bash
# Independent build directories and title IDs. Never rebuilds V7 or FFmpeg.
set -euo pipefail
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
tc="$repo/toolchain"
variant="${1:-core}"
if [[ "$variant" == gpu ]]; then out="$repo/build/hwdec-suite-1-gpu"; suite_gpu=ON; else out="$repo/build/hwdec-suite-1"; suite_gpu=OFF; fi
export OPENORBIS="$tc/pacbrew/opt/pacbrew/ps4/openorbis"
export OO_PS4_TOOLCHAIN="$OPENORBIS"
"$tc/cmake/bin/cmake" -G Ninja -S "$repo/tests/hwdec-suite-1" -B "$out" \
    -DCMAKE_MAKE_PROGRAM="$tc/ninja/ninja" \
    -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/ps4-linux.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DSUITE_GPU="$suite_gpu"
"$tc/cmake/bin/cmake" --build "$out" --parallel 2
python3 - "$out" <<'PY'
from pathlib import Path
import hashlib, sys
out = Path(sys.argv[1])
files = sorted([*out.glob('*.pkg'), out/'eboot.bin', out/'v7hwdiag'])
(out/'SHA256SUMS.txt').write_text(''.join(hashlib.sha256(p.read_bytes()).hexdigest()+'  '+p.name+'\n' for p in files))
print((out/'SHA256SUMS.txt').read_text(), end='')
PY
