#!/usr/bin/env bash
# NG20: colour test media, made from FFmpeg's own test patterns (no third-party footage). Every file carries its colour
# description in the bitstream (H.264 / HEVC VUI, HEVC SEI for HDR10 metadata), as broadcast and streaming files do.
#   make_colour_media.sh <new output directory> [size, default 1920x1080] [seconds, default 10]
# Pattern: SMPTE HD bars (top), a full-width grey ramp (middle) and moving test card (bottom), so range, matrix and
# tone mapping errors are visible to the eye and measurable.
set -euo pipefail
export LC_ALL=C
[[ $# -ge 1 ]] || { echo "usage: $0 <new output directory> [WxH] [seconds]" >&2; exit 2; }
out="$1"
size="${2:-1920x1080}"
secs="${3:-10}"
w="${size%x*}"
h="${size#*x}"
mkdir "$out"
third=$((h / 3 / 2 * 2))
rest=$((h - 2 * third))
# bars / ramp / moving card, 24 fps; the colour description is set on the pictures (setparams) and written by the
# encoder into the bitstream
pattern="smptehdbars=s=${w}x${third}:r=24:d=${secs}[a];
color=c=black:s=${w}x${third}:r=24:d=${secs},geq=lum='X*255/W':cb=128:cr=128[b];
testsrc2=s=${w}x${rest}:r=24:d=${secs}[c];[a][b][c]vstack=3"
# mk <file> <setparams options> <pixel format> <encoder options...>
mk() {
    local file="$1" params="$2" pixfmt="$3"
    shift 3
    ffmpeg -v error -nostdin -n -filter_complex "${pattern},format=${pixfmt},setparams=${params}" \
        -f lavfi -i "sine=frequency=440:sample_rate=48000:duration=${secs}" -c:a aac -b:a 96k -shortest "$@" "$out/$file"
}
x264=(-c:v libx264 -preset veryfast -crf 18 -g 48)
x265() { echo "log-level=error:keyint=48${1:+:$1}"; }
md1000="hdr10=1:repeat-headers=1:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,50):max-cll=1000,400"
md4000="hdr10=1:repeat-headers=1:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(40000000,50):max-cll=0,0"
p709="color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv"

# SDR, 8-bit H.264
mk ng20-sdr709.mkv "$p709" yuv420p "${x264[@]}"
mk ng20-full709.mkv "color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=pc" yuv420p "${x264[@]}"
mk ng20-pal601.mkv "color_primaries=bt470bg:color_trc=bt709:colorspace=bt470bg:range=tv" yuv420p "${x264[@]}" -s 720x576
mk ng20-prim470m.mkv "color_primaries=bt470m:color_trc=bt709:colorspace=bt709:range=tv" yuv420p "${x264[@]}"
mk ng20-p3.mkv "color_primaries=smpte432:color_trc=bt709:colorspace=bt709:range=tv" yuv420p "${x264[@]}"
mk ng20-trclinear.mkv "color_primaries=bt709:color_trc=linear:colorspace=bt709:range=tv" yuv420p "${x264[@]}"
mk ng20-srgb.mkv "color_primaries=bt709:color_trc=iec61966-2-1:colorspace=bt709:range=tv" yuv420p "${x264[@]}"
mk ng20-422.mkv "$p709" yuv422p "${x264[@]}"
mk ng20-gray.mkv "$p709" gray "${x264[@]}"
mk ng20-rgb.mkv "color_primaries=bt709:color_trc=iec61966-2-1:colorspace=gbr:range=pc" gbrp -c:v libx264rgb -preset veryfast -crf 18 -g 48
# 10-bit HEVC: SDR BT.709, SDR BT.2020, HDR10 (PQ) without and with metadata, HLG
mk ng20-hevc10-709.mkv "$p709" yuv420p10le -c:v libx265 -preset veryfast -crf 20 -x265-params "$(x265)"
mk ng20-sdr2020.mkv "color_primaries=bt2020:color_trc=bt2020-10:colorspace=bt2020nc:range=tv" yuv420p10le -c:v libx265 -preset veryfast -crf 20 -x265-params "$(x265)"
mk ng20-pq-nometa.mkv "color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc:range=tv" yuv420p10le -c:v libx265 -preset veryfast -crf 20 -x265-params "$(x265)"
mk ng20-pq-1000.mkv "color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc:range=tv" yuv420p10le -c:v libx265 -preset veryfast -crf 20 -x265-params "$(x265 "$md1000")"
mk ng20-pq-4000md.mkv "color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc:range=tv" yuv420p10le -c:v libx265 -preset veryfast -crf 20 -x265-params "$(x265 "$md4000")"
mk ng20-hlg.mkv "color_primaries=bt2020:color_trc=arib-std-b67:colorspace=bt2020nc:range=tv" yuv420p10le -c:v libx265 -preset veryfast -crf 20 -x265-params "$(x265)"
(cd "$out" && sha256sum ./*.mkv > SHA256SUMS.txt)
ls -la "$out"
