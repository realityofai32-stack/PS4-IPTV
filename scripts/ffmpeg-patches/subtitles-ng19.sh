#!/usr/bin/env bash
# Three subtitle fixes for FFmpeg 5.0 (V7 NG19), applied to an unpacked ffmpeg-5.0 tree (the current directory).
#
# 1. DVB subtitles with 256-colour lines that fill their region (V7 NG19). ETSI EN 300 743 ends an 8-bit/pixel code string
# with two zero bytes. FFmpeg 5.0's dvbsub_read_8bit_string() stops as soon as the line is full and reads only one
# byte after it, so the second zero is taken as the next data type: "Invalid object location!" and the rest of the
# object, usually the whole subtitle, is dropped. Every encoder that ends its strings as the standard says (FFmpeg's
# own since 8.0, 74f470c05c) and crops its regions to the picture hits this on every line.
# Upstream fix (FFmpeg 8.0), applied here to an unpacked ffmpeg-5.0 tree (the current directory):
#   libavcodec/dvbsubdec.c  dvbsub_read_8bit_string(): also read the second zero when it is there
#                           (d5f7a428b1, Marton Balint, "fix 256 color rle decoding"; the one-zero form of FFmpeg's
#                           older encoder still works), and do not read past the segment after the line (aeb6ea51f5
#                           made that read bounds-checked with the bytestream reader)
#
# 2. SubViewer (.sub with [INFORMATION] / "00:00:01.00,00:00:02.50") files show only their first line in mpv.
#    subviewer_read_header() declares `pos` inside its per-line loop: the position taken on the timing line is reset
#    to 0 before the text line on the next pass stores it, so every packet says pos 0. mpv (sub/sd_ass.c,
#    check_packet_seen) skips a converted text packet whose position it has already seen: everything after the first
#    cue is dropped. Still so in FFmpeg master (checked 2026-12-06); own fix: the variable lives across lines.
#
# 3. Blu-ray subtitle files (.sup) lose the subtitle on screen at a seek or a resume. A display set is several segments
#    (composition, window, palette, picture, end), and the sup demuxer returns each segment as its own packet. Every
#    subtitle packet counts as a key frame (libavformat demux.c: ff_is_intra_only() is true for all subtitle codecs),
#    so a seek (FFmpeg's generic index, mpv's packet cache) starts at the last segment before the target, mostly the
#    set's "end" segment without its picture, and nothing shows until the next set. Matroska stores a whole display set
#    in one block, which is why embedded PGS seeks correctly. Still so in FFmpeg master (checked 2026-12-06); own fix:
#    the sup demuxer returns a display set (up to its end segment) as one packet; the PGS decoder reads the segments
#    of a packet in order, as it does for Matroska's blocks.
set -euo pipefail
python3 -I - <<'PY'
import sys
path = "libavcodec/dvbsubdec.c"
s = open(path).read()
old = """    if (*(*srcbuf)++)
        av_log(avctx, AV_LOG_ERROR, "line overflow\\n");

    return pixels_read;
}
"""
new = """    if (*srcbuf < sbuf_end && *(*srcbuf)++)
        av_log(avctx, AV_LOG_ERROR, "line overflow\\n");

    /* the end of 8-bit/pixel_code_string is two zero bytes; FFmpeg's older encoder wrote one (FFmpeg 8.0, V7 NG19) */
    if (*srcbuf < sbuf_end && !**srcbuf)
        (*srcbuf)++;

    return pixels_read;
}
"""
# the 8-bit reader is the only one with this exact tail (the 2- and 4-bit readers use a bit reader)
start = s.index("static int dvbsub_read_8bit_string(")
end = s.index("\n}\n", start) + 3
body = s[start:end]
if "V7 NG19" not in body:
    if body.count(old) != 1 or s.count(old) != 1:
        sys.exit(f"{path}: unexpected source")
    s = s[:start] + body.replace(old, new) + s[end:]
    open(path, "w").write(s)

path = "libavformat/subviewerdec.c"
s = open(path).read()
if "V7 NG19" not in s:
    decl = """    int duration = -1;
    AVPacket *sub = NULL;
"""
    inner = """        char line[2048];
        int64_t pos = 0;
        int len = ff_get_line(s->pb, line, sizeof(line));
"""
    if s.count(decl) != 1 or s.count(inner) != 1:
        sys.exit(f"{path}: unexpected source")
    s = s.replace(decl, decl + "    int64_t pos = 0;   /* the timing line's position, for its text on the next lines (V7 NG19) */\n")
    s = s.replace(inner, """        char line[2048];
        int len = ff_get_line(s->pb, line, sizeof(line));
""")
    open(path, "w").write(s)

path = "libavformat/supdec.c"
s = open(path).read()
if "V7 NG19" not in s:
    tail = """            return ret;
    }

    return 0;
}
"""
    if s.count(tail) != 1:
        sys.exit(f"{path}: unexpected source")
    s = s.replace(tail, """            return ret;
    }

    /* the rest of the display set, up to its end segment (0x80), in the same packet: a packet is then a whole set,
     * as in Matroska, and a seek to any packet finds a complete picture (V7 NG19). The segments' own times are
     * dropped: the set is shown at its composition's time. */
    for (int start = 0, segments = 1; pkt->size - start >= 3 && pkt->data[start] != 0x80 && segments < 512 &&
                                      pkt->size < (16 << 20); segments++) {
        size_t len;
        if (avio_feof(s->pb) || avio_rb16(s->pb) != SUP_PGS_MAGIC)
            break;
        avio_skip(s->pb, 8);
        start = pkt->size;
        if ((ret = av_append_packet(s->pb, pkt, 3)) < 0)
            return ret;
        if (pkt->size - start < 3)
            break;
        len = AV_RB16(pkt->data + start + 1);
        if ((ret = av_append_packet(s->pb, pkt, len)) < 0)
            return ret;
    }

    return 0;
}
""")
    open(path, "w").write(s)
PY
