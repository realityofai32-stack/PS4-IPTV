#!/usr/bin/env bash
# Seeking in fragmented-MP4 HLS with FFmpeg 5.0 (V7 NG8). After a seek the HLS demuxer restarts its byte position at 0
# and (1) does not serve the playlist's init segment again, and (2) the mov demuxer still holds the fragment index of
# the segments read before: the new segment's moof lands on an offset it has already read, so the old fragment's
# sample table is used for the new data ("partial file", garbage NAL sizes, then end of file). Every seek that mpv's
# cache cannot answer fails that way, including a resume position given at open.
# Upstream fixes, applied here to an unpacked ffmpeg-5.0 tree (the current directory):
#   libavformat/hls.c  hls_read_seek(): reset cur_init_section           (FFmpeg 6.1)
#   libavformat/mov.c  mov_read_packet(): pb->pos == 0 discards the fragment index, the index entries and the
#                      current samples, then reads the root again        (FFmpeg 8.0; ctts_index is 5.0's tts_index)
#   libavformat/mov.c  mov_switch_root(): target -1 = read the root at the current position (FFmpeg 8.0, needed above)
# V7 NG18 (own change, FFmpeg 5.0 to 8.0 all behave the same): after a seek hls_read_packet() drops packets of the
# seek stream until a keyframe whose dts is at or after the target. A segment's keyframe starts the segment, so its
# dts is just before any target inside it (and before the segment's own start once the stream's start time is added),
# and the whole segment was dropped: every resume that mpv's cache could not answer started one segment late (8 s ->
# 10 s; NG17-FIX4 console run, tests/v7-ng18/HLS-RESUME.md). A backward seek (mpv's exact and keyframe seeks ask for
# one) now keeps the target segment's first keyframe; mpv's exact seek decodes forward from it to the target.
set -euo pipefail
python3 -I - <<'PY'
import sys
def patch(path, anchor, add, after=True, marker="V7 NG8"):
    s = open(path).read()
    if marker in s:
        return
    if s.count(anchor) != 1:
        sys.exit(f"{path}: unexpected source")
    s = s.replace(anchor, anchor + add if after else add + anchor)
    open(path, "w").write(s)
patch("libavformat/hls.c", "        ff_read_frame_flush(pls->ctx);\n",
      "        /* Reset the init segment so it's re-fetched and served appropriately (FFmpeg 6.1, V7 NG8) */\n"
      "        pls->cur_init_section = NULL;\n")
patch("libavformat/mov.c", "    mov->fc = s;\n retry:\n", """\
    if (s->pb->pos == 0) {   /* the HLS demuxer seeked: what was read before does not apply (FFmpeg 8.0, V7 NG8) */
        if (mov->frag_index.allocated_size > 0) {
            for (int k = 0; k < mov->frag_index.nb_items; k++)
                av_freep(&mov->frag_index.item[k].stream_info);
            av_freep(&mov->frag_index.item);
            mov->frag_index.nb_items = 0;
            mov->frag_index.allocated_size = 0;
            mov->frag_index.current = -1;
            mov->frag_index.complete = 0;
        }
        for (int k = 0; k < s->nb_streams; k++) {
            AVStream *avst = s->streams[k];
            MOVStreamContext *msc = avst->priv_data;
            FFStream *avsti = ffstream(avst);
            mov_current_sample_set(msc, 0);
            msc->ctts_index = 0;
            if (avsti->index_entries_allocated_size > 0) {
                av_freep(&avsti->index_entries);
                avsti->index_entries_allocated_size = 0;
                avsti->nb_index_entries = 0;
            }
        }
        if ((ret = mov_switch_root(s, -1, -1)) < 0)
            return ret;
    }
""")
def replace(path, old, new):
    s = open(path).read()
    if new in s:
        return
    if s.count(old) != 1:
        sys.exit(f"{path}: unexpected source")
    open(path, "w").write(s.replace(old, new))
replace("libavformat/mov.c", "    if (avio_seek(s->pb, target, SEEK_SET) != target) {\n        av_log(mov->fc, AV_LOG_ERROR, \"root atom offset",
        "    if (target >= 0 && avio_seek(s->pb, target, SEEK_SET) != target) {   /* V7 NG8 */\n        av_log(mov->fc, AV_LOG_ERROR, \"root atom offset")
replace("libavformat/mov.c", "    if (index < 0 || index >= mov->frag_index.nb_items)\n        index = search_frag_moof_offset(&mov->frag_index, target);\n    if (index < mov->frag_index.nb_items &&\n",
        "    if ((index < 0 && target >= 0) || index >= mov->frag_index.nb_items)\n        index = search_frag_moof_offset(&mov->frag_index, target);\n    if (index >= 0 && index < mov->frag_index.nb_items &&\n")
patch("libavformat/hls.c", """                    if (ts_diff >= 0 && (pls->seek_flags  & AVSEEK_FLAG_ANY ||
""", """                    /* a backward seek keeps the target segment's first keyframe of the seek stream although it starts
                     * before the target: the player decodes forward from it (V7 NG18) */
                    if (!(pls->seek_flags & AVSEEK_FLAG_ANY) && (pls->seek_flags & AVSEEK_FLAG_BACKWARD) &&
                        pls->seek_stream_index >= 0 && (pls->pkt->flags & AV_PKT_FLAG_KEY))
                        ts_diff = 0;
""", after=False, marker="V7 NG18")
if "V7 NG18" not in open("libavformat/hls.c").read():
    sys.exit("libavformat/hls.c not patched (NG18)")
for path, needle in (("libavformat/hls.c", "cur_init_section = NULL;\n"), ("libavformat/mov.c", "s->pb->pos == 0"),
                     ("libavformat/mov.c", "if (target >= 0 && avio_seek"), ("libavformat/mov.c", "(index < 0 && target >= 0)")):
    if "V7 NG8" not in open(path).read() or needle not in open(path).read():
        sys.exit(f"{path} not patched")
PY
