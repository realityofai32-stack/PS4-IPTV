#!/usr/bin/env bash
# NG28-FIX1: clips for the PC pacing measurement (tests/v7-ng3/test_pacing.cpp with V7_PACING_FIT=1).
#   fit-hdr10-hevc10-2560x1072-23.976.mkv  HEVC Main10, HDR10 (PQ, BT.2020), 23.976 fps, 45 s, grain + motion: wider
#       than 1920, so V7's colour filter halves it (1280x536) before motion smoothing, as it halves the owner's
#       3840x1600 film to 1920x800 on the console. The PC's motion smoothing runs only up to 720p without the
#       console's graphics processor, which 1280x536 is.
#   fit-hdr10-hevc10-3840x1600-23.976.mkv  the owner's film's geometry (decoder load only on the PC).
# Usage: make_media.sh <output folder>
set -euo pipefail
export LC_ALL=C
out="${1:?output folder}"
mkdir -p "$out"
make() {   # name size seconds
    local f="$out/$1"
    [[ -s "$f" ]] && return 0
    ffmpeg -nostdin -loglevel error -y \
        -f lavfi -i "testsrc2=size=$2:rate=24000/1001,noise=alls=18:allf=t+u,drawbox=x=mod(t*600\,iw):y=ih/3:w=iw/10:h=ih/3:color=white@0.8:t=fill" \
        -f lavfi -i "sine=frequency=440:sample_rate=48000" -t "$3" \
        -pix_fmt yuv420p10le -c:v libx265 -preset fast -x265-params "log-level=error:hdr10=1:repeat-headers=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1000,400" \
        -b:v "$4" -color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc \
        -c:a aac -b:a 128k "$f"
}
make fit-hdr10-hevc10-2560x1072-23.976.mkv 2560x1072 45 18M
make fit-hdr10-hevc10-3840x1600-23.976.mkv 3840x1600 45 30M
(cd "$out" && sha256sum fit-*.mkv > SHA256SUMS.txt)
ls -l "$out"
