#!/usr/bin/env bash
# NG20 validation media (colours the console's renderer did not draw before NG20). Written next to the NG7-NG19 files
# in the Validation media folder; src/player/bench/media_files.inc lists their sizes.
#   ng20-hdr10-1000nit-1080p24.mkv  12 s HEVC Main 10, PQ / BT.2020, HDR10 metadata (mastering 1000 nit, MaxCLL 1000,
#                                   MaxFALL 400): SMPTE bars, a grey ramp, a moving test card (FFmpeg's own patterns)
#   ng20-hdr10-nometa-1080p24.mkv   the same without HDR metadata (the one HDR10 case the console drew before)
#   ng20-hlg-film-1080p24.mkv       film-1080p-hevc-10bit.mkv (Sintel trailer, CC BY 3.0) copied, its HEVC colour
#                                   description rewritten to HLG / BT.2020 (hevc_metadata: no picture re-encoded, the
#                                   decoder's load stays a real film's)
#   ng20-hlg-1080p50.mkv            12 s HEVC Main 10 HLG / BT.2020 at 50 pictures a second (the patterns)
#   ng20-p3-film-1080p24.mkv        20 s of film-1080p24.mkv copied, its H.264 colour description rewritten to Display
#                                   P3 primaries (h264_metadata)
#   ng20-rgb-720p25.mkv             8 s of film-1080p24.mkv at 1280x720 in H.264 RGB (High 4:4:4 Predictive)
#   make_media.sh <validation media dir (validation-media-ng7)> <new out dir>
# (the files of <out dir> are then copied into the Validation media folder on the USB drive)
set -euo pipefail
export LC_ALL=C
media="${1:?validation media dir}"; out="${2:?out dir}"
for f in "$media/film-1080p24.mkv" "$media/film-1080p-hevc-10bit.mkv"; do
    [[ -f "$f" ]] || { echo "FAIL: missing $f" >&2; exit 1; }
done
mkdir "$out"
ff() { ffmpeg -nostdin -v error -y "$@"; }
pattern="smptehdbars=s=1920x360:r=RATE:d=12[a];color=c=black:s=1920x360:r=RATE:d=12,geq=lum='X*255/W':cb=128:cr=128[b];
testsrc2=s=1920x360:r=RATE:d=12[c];[a][b][c]vstack=3,format=yuv420p10le,setparams=color_primaries=bt2020:colorspace=bt2020nc:range=tv:color_trc=TRC"
tone=(-f lavfi -i "sine=frequency=440:sample_rate=48000:duration=12" -c:a aac -b:a 96k -shortest)
x265() { echo "log-level=error:keyint=48:min-keyint=24:repeat-headers=1${1:+:$1}"; }
md="hdr10=1:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,50):max-cll=1000,400"

sed_pattern() { local p="${pattern//RATE/$1}"; echo "${p//TRC/$2}"; }
ff -filter_complex "$(sed_pattern 24 smpte2084)" "${tone[@]}" -c:v libx265 -preset medium -crf 18 -pix_fmt yuv420p10le \
    -x265-params "$(x265 "$md")" "$out/ng20-hdr10-1000nit-1080p24.mkv"
ff -filter_complex "$(sed_pattern 24 smpte2084)" "${tone[@]}" -c:v libx265 -preset medium -crf 18 -pix_fmt yuv420p10le \
    -x265-params "$(x265)" "$out/ng20-hdr10-nometa-1080p24.mkv"
ff -filter_complex "$(sed_pattern 50 arib-std-b67)" "${tone[@]}" -c:v libx265 -preset medium -crf 18 -pix_fmt yuv420p10le \
    -x265-params "$(x265)" "$out/ng20-hlg-1080p50.mkv"
# BT.2020 = 9, HLG (ARIB STD-B67) = 18, BT.2020 non-constant = 9; Display P3 (SMPTE EG 432-1) = 12
ff -i "$media/film-1080p-hevc-10bit.mkv" -map 0 -c copy \
    -bsf:v hevc_metadata=colour_primaries=9:transfer_characteristics=18:matrix_coefficients=9 \
    -color_primaries bt2020 -color_trc arib-std-b67 -colorspace bt2020nc "$out/ng20-hlg-film-1080p24.mkv"
ff -i "$media/film-1080p24.mkv" -map 0:v:0 -map 0:a:0 -t 20 -c copy -bsf:v h264_metadata=colour_primaries=12 \
    -color_primaries smpte432 "$out/ng20-p3-film-1080p24.mkv"
ff -i "$media/film-1080p24.mkv" -map 0:v:0 -map 0:a:0 -t 8 -vf "scale=1280:720:flags=bicubic,format=gbrp" -r 25 \
    -c:v libx264rgb -preset medium -crf 16 -g 50 -c:a aac -b:a 128k "$out/ng20-rgb-720p25.mkv"
(cd "$out" && sha256sum ./*.mkv > SHA256SUMS.txt)
for f in "$out"/*.mkv; do
    printf '%s  ' "$(basename "$f")"
    ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,pix_fmt,width,height,r_frame_rate,color_space,color_transfer,color_primaries -of csv=p=0 "$f"
done
