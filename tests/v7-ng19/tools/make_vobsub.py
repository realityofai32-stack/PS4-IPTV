#!/usr/bin/env python3
"""NG19: a VobSub pair (.idx + .sub, as DVD rips carry them) from a Matroska file with a dvd_subtitle track.

FFmpeg has no VobSub muxer, but its DVD (vob) muxer writes the subpictures as MPEG program stream packets, which is
what a VobSub .sub file is. This copies the track into such a .sub with FFmpeg, then writes the .idx: the track's
header (size, palette) from the Matroska codec data and one "timestamp: ..., filepos: ..." line per subpicture, the
position of the pack whose packet starts it.

usage: make_vobsub.py <in.mkv with a dvd_subtitle track> <out stem>   ->  <stem>.idx, <stem>.sub
"""

import json
import struct
import subprocess
import sys
from pathlib import Path


def main():
    src, stem = sys.argv[1], sys.argv[2]
    sub_path, idx_path = Path(stem + ".sub"), Path(stem + ".idx")
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", src, "-map", "0:s:0", "-c:s", "copy", "-f", "vob",
                    str(sub_path)], check=True)
    probe = json.loads(subprocess.run(["ffprobe", "-v", "error", "-select_streams", "s:0", "-show_streams",
                                       "-show_data", "-of", "json", src], check=True, capture_output=True,
                                      text=True).stdout)
    extradata = probe["streams"][0].get("extradata", "")
    # ffprobe prints extradata as a hex dump: "00000000: 7369 7a65 ...  size: 720x576."
    raw = bytearray()
    for line in extradata.splitlines():
        hexpart = line.split(":", 1)[1][:41] if ":" in line else ""
        raw += bytes.fromhex(hexpart.replace(" ", ""))
    header = raw.decode("latin-1").strip("\0").strip()
    if "palette:" not in header:
        sys.exit("the track has no VobSub header (size / palette)")

    data = sub_path.read_bytes()
    entries = []
    pos = 0
    while True:
        pack = data.find(b"\x00\x00\x01\xba", pos)
        if pack < 0:
            break
        stuffing = data[pack + 13] & 7
        pes = pack + 14 + stuffing
        if data[pes:pes + 4] == b"\x00\x00\x01\xbb":   # the system header (first pack)
            pes += 6 + struct.unpack(">H", data[pes + 4:pes + 6])[0]
        nxt = data.find(b"\x00\x00\x01\xba", pack + 4)
        if data[pes:pes + 4] == b"\x00\x00\x01\xbd":
            flags = data[pes + 7]
            hlen = data[pes + 8]
            if flags & 0x80:   # a PTS: the first packet of a subpicture
                p = data[pes + 9:pes + 14]
                pts = ((p[0] >> 1) & 7) << 30 | p[1] << 22 | (p[2] >> 1) << 15 | p[3] << 7 | p[4] >> 1
                substream = data[pes + 9 + hlen]
                if substream == 0x20:
                    entries.append((pts / 90000.0, pack))
        pos = pack + 4 if nxt < 0 else nxt
    if not entries:
        sys.exit("no subpictures found")

    def stamp(t):
        ms = int(round(t * 1000))
        return f"{ms // 3600000:02d}:{ms // 60000 % 60:02d}:{ms // 1000 % 60:02d}:{ms % 1000:03d}"

    lines = ["# VobSub index file, v7", "# made by tests/v7-ng19/tools/make_vobsub.py", header, "",
             "id: en, index: 0"]
    lines += [f"timestamp: {stamp(t)}, filepos: {p:09x}" for t, p in entries]
    idx_path.write_text("\n".join(lines) + "\n", encoding="ascii")
    print(f"{idx_path}: {len(entries)} subpictures; {sub_path}: {len(data)} bytes")


if __name__ == "__main__":
    main()
