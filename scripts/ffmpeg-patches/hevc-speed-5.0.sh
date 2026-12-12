#!/usr/bin/env bash
# 4K candidate (opt-in: scripts/build-ffmpeg-tls.sh --hevc-speed): two upstream FFmpeg speed-ups of the software HEVC
# decoder, backported to 5.0 (run in the FFmpeg source folder). Both leave every decoded picture bit-exact (227 FATE
# HEVC conformance samples and 17 films, 1 and 6 threads: docs/ng28fix1r-4k/):
#   01 4ff36f83  residual decoding without data-dependent branches (CABAC, the largest share of 4K decoding)
#   02 05c6ee22  deblocking boundary strength skipped for identical motion fields
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
for p in "$here"/hevc-speed-5.0/*.patch; do
    patch -p1 --forward --no-backup-if-mismatch -s < "$p" || { echo "FFmpeg patch $(basename "$p") does not apply" >&2; exit 1; }
done
echo "FFmpeg: $(ls "$here"/hevc-speed-5.0/*.patch | wc -l) HEVC decoder speed-ups applied"
