#!/usr/bin/env bash
# NG23: the console Validation's file for play-sub-nokey. NG22's ng22-sub-normal.mkv (tests/v7-ng22/make_media.sh) with
# each block of its Turkish SubRip track rewritten in place as a SimpleBlock without the keyframe flag
# (tests/v7-ng23/sub_variants.py nokey-simple: every size, Cue and cluster position the same). mpv 0.34.1 shows none of
# its lines after a seek back over lines read already; NG23's libmpv (scripts/mpv-ps4/demux-v7.patch) shows them.
#   make_media.sh <NG22 media dir> <out dir>
set -euo pipefail
export LC_ALL=C
ng22="${1:?NG22 media dir}"
out="${2:?out dir}"
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$out"
python3 -I "$here/sub_variants.py" nokey-simple "$ng22/ng22-sub-normal.mkv" "$out/ng23-sub-nokey.mkv" 3
python3 -I "$here/mkv_subprobe.py" "$out/ng23-sub-nokey.mkv" | sed -n '/^subtitle track/,/^findings/p'
