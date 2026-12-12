#!/usr/bin/env bash
# NG19 validation media (subtitles, interlaced video, formats the renderer or the decoder may not handle). Written into
# the Validation media folder next to the NG7-NG18 files; src/player/bench/media_files.inc lists their sizes.
#   ng19-film-pgs-1080p24.mkv   25 s of film-1080p24.mkv (Sintel trailer, CC BY 3.0; video and sound copied) with a
#                               Blu-ray (PGS) track made by tools/make_pgs.py from media/pgs-events.json, repeated
#   ng19-film-pgs-1080p24.sup   the same PGS stream as a sidecar file (FFmpeg's sup demuxer, NG19's display sets)
#   ng19-film-pgs-1080p24.smi   SAMI in Windows-1254 (Turkish), lower-case tag after a blank line: V7's conversion
#   ng19-dvb-576i25.mkv         25 s of the test kit's MPEG-2 576i25 SD.ts (V7's own test pattern) with a DVB
#                               subtitle track (the PGS pictures at 720x576, encoded by FFmpeg's dvbsub encoder)
#   ng19-dvb-576i25.idx / .sub  the same pictures as a VobSub pair (DVD subtitles; tools/make_vobsub.py)
#   ng19-1080i50.ts             25 s of the test kit's H264 1080i50 12Mbps.ts (V7's own test pattern), copied
#   ng19-444-720p25.mkv         20 s of film-1080p24.mkv at 1280x720, H.264 High 4:4:4 (screen recordings, some
#                               anime encodes): the format the console's renderer may have no shader for
#   ng19-av1-360p.mkv           10 s test pattern in AV1 with an AAC tone: no AV1 decoder on the console
#   make_media.sh <work dir> <validation media dir (validation-media-ng7: film-1080p24.mkv)> <test kit media dir> <out dir>
# (the files of <out dir> are then copied into the Validation media folder on the USB drive)
set -euo pipefail
export LC_ALL=C
repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
work="${1:?work dir}"; media="${2:?validation media dir}"; kit="${3:?test kit media dir}"; out="${4:?out dir}"
mkdir -p "$work" "$out"
film="$media/film-1080p24.mkv"
for f in "$film" "$kit/MPEG-2 576i25 SD.ts" "$kit/H264 1080i50 12Mbps.ts"; do
    [[ -f "$f" ]] || { echo "FAIL: missing $f" >&2; exit 1; }
done
ff() { ffmpeg -nostdin -v error -y "$@"; }

# the events three times (0-10, 10-20, 20-30 s): a 20 s step sees each kind twice
python3 - "$repo/tests/v7-ng19/media/pgs-events.json" "$work/events.json" <<'EOF'
import json, sys
events = json.load(open(sys.argv[1], encoding="utf-8"))
out = []
for k in range(3):
    for e in events:
        e = dict(e)
        e["start"] += 10 * k
        e["end"] += 10 * k
        out.append(e)
json.dump(out, open(sys.argv[2], "w", encoding="utf-8"), ensure_ascii=False, indent=1)
EOF
python3 "$repo/tests/v7-ng19/tools/make_pgs.py" "$work/pgs1080.sup" 1920 1080 "$work/events.json" >/dev/null
python3 "$repo/tests/v7-ng19/tools/make_pgs.py" "$work/pgs576.sup" 720 576 "$work/events.json" >/dev/null

ff -i "$film" -i "$work/pgs1080.sup" -t 25 -map 0:v -map 0:a -map 1:0 -c copy -metadata:s:s:0 language=tur \
    -metadata title="V7 NG19 film with Blu-ray subtitles (Sintel trailer, CC BY 3.0)" "$out/ng19-film-pgs-1080p24.mkv"
cp "$work/pgs1080.sup" "$out/ng19-film-pgs-1080p24.sup"

python3 - "$out/ng19-film-pgs-1080p24.smi" <<'EOF'
import sys
cues = [(1000, "Şimdi değil, İstanbul'a gidiyoruz."), (4000, "Çığ düştü: ağaçlar, öğle güneşi."),
        (7000, "Işık söndü mü? Gözlüğüm nerede?"), (10000, "İyi geceler, sevgili dinleyiciler.")]
lines = ["", "<sami>", "<head><title>V7 NG19</title><style type=\"text/css\"><!--",
         "P { font-family: sans-serif; }", ".TRCC { Name: Turkish; lang: tr-TR; SAMIType: CC; }", "--></style></head>",
         "<body>"]
for k in range(2):
    for ms, text in cues:
        start = ms + 12000 * k
        lines.append(f"<SYNC Start={start}><P Class=TRCC>{text}")
        lines.append(f"<SYNC Start={start + 2500}><P Class=TRCC>&nbsp;")
lines += ["</body>", "</sami>", ""]
open(sys.argv[1], "wb").write("\r\n".join(lines).encode("cp1254"))
EOF

ff -i "$kit/MPEG-2 576i25 SD.ts" -fix_sub_duration -i "$work/pgs576.sup" -t 25 -map 0:v -map 0:a -map 1:0 \
    -c:v copy -c:a copy -c:s dvbsub -metadata:s:s:0 language=tur \
    -metadata title="V7 NG19 576i25 with DVB subtitles (V7 test pattern)" "$out/ng19-dvb-576i25.mkv"
ff -i "$kit/MPEG-2 576i25 SD.ts" -i "$work/pgs576.sup" -t 25 -map 0:v -map 1:0 -c:v copy -c:s dvdsub \
    "$work/dvd576.mkv"
python3 "$repo/tests/v7-ng19/tools/make_vobsub.py" "$work/dvd576.mkv" "$out/ng19-dvb-576i25" >/dev/null

ff -i "$kit/H264 1080i50 12Mbps.ts" -t 25 -map 0 -c copy -f mpegts "$out/ng19-1080i50.ts"

ff -i "$film" -t 20 -map 0:v -map 0:a -vf scale=1280:720 -c:v libx264 -preset medium -crf 20 -pix_fmt yuv444p \
    -profile:v high444 -c:a copy -metadata title="V7 NG19 H.264 High 4:4:4 (Sintel trailer, CC BY 3.0)" \
    "$out/ng19-444-720p25.mkv"

ff -f lavfi -i testsrc2=s=640x360:r=25:d=10 -f lavfi -i sine=frequency=440:duration=10 -c:v libaom-av1 \
    -cpu-used 8 -b:v 300k -c:a aac -b:a 96k -metadata title="V7 NG19 AV1 test pattern" "$out/ng19-av1-360p.mkv"

for f in ng19-film-pgs-1080p24.mkv ng19-dvb-576i25.mkv ng19-1080i50.ts ng19-444-720p25.mkv ng19-av1-360p.mkv; do
    printf '%s: ' "$f"
    ffprobe -v error -show_entries stream=codec_name,pix_fmt,field_order -of csv=p=0 "$out/$f" | tr '\n' ' '
    echo
done
(cd "$out" && sha256sum ng19-*)
