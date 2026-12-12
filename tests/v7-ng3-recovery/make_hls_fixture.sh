#!/usr/bin/env bash
# Generate the synthetic fMP4 HLS test with English default and Turkish alternate audio.
set -euo pipefail
[[ $# == 1 ]] || { echo "Usage: bash $0 <new output directory>" >&2; exit 2; }
mkdir "$1"
cd "$1"
ffmpeg -v error -nostdin -n \
    -f lavfi -i 'testsrc2=s=640x360:r=24:d=24' \
    -f lavfi -i 'sine=frequency=440:sample_rate=48000:duration=24' \
    -f lavfi -i 'sine=frequency=660:sample_rate=48000:duration=24' \
    -map 0:v -map 1:a -map 2:a -pix_fmt yuv420p \
    -c:v libx264 -preset fast -threads:v 2 -crf 24 -g 48 -keyint_min 48 -sc_threshold 0 -c:a aac -b:a 64k \
    -f hls -hls_time 2 -hls_playlist_type vod -hls_segment_type fmp4 -master_pl_name master.m3u8 \
    -hls_fmp4_init_filename 'init_%v.mp4' -hls_segment_filename 'chunk_%v_%03d.m4s' \
    -var_stream_map 'v:0,agroup:aud,name:video a:0,agroup:aud,language:eng,name:English,default:yes a:1,agroup:aud,language:tur,name:Turkish,default:no' \
    'stream_%v.m3u8'
ffprobe -v error -show_entries stream=codec_name,codec_type:stream_tags=language -of compact master.m3u8
