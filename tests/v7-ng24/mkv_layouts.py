#!/usr/bin/env python3
"""NG24, PC: one normal Matroska film rewritten with its subtitle blocks stored in the ways a provider's file can
store them, to see what V7 (mpv 0.34.1) and FFmpeg do with each, and what tests/v7-ng24/mkv_subprobe.py reports.

    mkv_layouts.py <in.mkv> <out dir> [<layout> ...]

The input must have one video track; every block is kept byte for byte except where a layout says otherwise. The
output is written from scratch: SeekHead, the input's Info and Tracks as they are, Clusters in the layout's order,
Cues for every video keyframe (as mkvmerge writes them, for the video track only). Layouts:
  interleaved      the blocks in their own order, in clusters as the input had them (the writer's control)
  subs-at-start    every subtitle block in clusters of their own before the first video cluster
  subs-at-end      every subtitle block in clusters of their own after the last video cluster
  subs-late-60     every subtitle block 60 s of film after its own time in the file (clusters of their own)
  subs-early-60    every subtitle block 60 s of film before its own time in the file (clusters of their own)
  undeclared       the subtitle blocks carry track numbers the Tracks element does not declare (+10)
  empty            no subtitle block at all (the tracks are declared, nothing is stored)
"""
import os
import struct
import sys

LAYOUTS = ('interleaved', 'subs-at-start', 'subs-at-end', 'subs-late-60', 'subs-early-60', 'undeclared', 'empty')
ID_SEGMENT, ID_SEEKHEAD, ID_INFO, ID_TRACKS, ID_CUES, ID_CLUSTER = (
    0x18538067, 0x114D9B74, 0x1549A966, 0x1654AE6B, 0x1C53BB6B, 0x1F43B675)
ID_TIMECODESCALE, ID_TRACKENTRY, ID_TRACKNUMBER, ID_TRACKTYPE = 0x2AD7B1, 0xAE, 0xD7, 0x83
ID_TIMECODE, ID_SIMPLEBLOCK, ID_BLOCKGROUP, ID_BLOCK = 0xE7, 0xA3, 0xA0, 0xA1


def read_vint(buf, at, keep_marker):
    first = buf[at]
    length, mask = 1, 0x80
    while length <= 8 and not first & mask:
        mask >>= 1
        length += 1
    value = first if keep_marker else first & (mask - 1)
    for b in buf[at + 1:at + length]:
        value = (value << 8) | b
    unknown = not keep_marker and value == (1 << (7 * length)) - 1
    return value, length, unknown


def children(buf, start, end):
    at = start
    while at < end:
        eid, il, _ = read_vint(buf, at, True)
        size, sl, unknown = read_vint(buf, at + il, False)
        data = at + il + sl
        stop = end if unknown else data + size
        yield eid, at, data, stop
        at = stop


def uint(buf, a, b):
    return int.from_bytes(buf[a:b], 'big') if b > a else 0


def enc_id(eid):
    return eid.to_bytes((eid.bit_length() + 7) // 8, 'big')


def enc_size(n):
    for length in range(1, 9):
        if n < (1 << (7 * length)) - 1:
            out = bytearray(n.to_bytes(length, 'big'))
            out[0] |= 0x80 >> (length - 1)
            return bytes(out)
    raise ValueError(n)


def element(eid, payload):
    return enc_id(eid) + enc_size(len(payload)) + payload


def uint_el(eid, v):
    return element(eid, v.to_bytes(max(1, (v.bit_length() + 7) // 8), 'big'))


class Block:
    """one SimpleBlock or BlockGroup: raw bytes, where its Block header's track number and timecode sit"""

    def __init__(self, raw, hdr, track, tc, keyframe):
        self.raw = bytearray(raw)
        self.hdr = hdr          # offset of the Block header (track number vint) inside raw
        self.track = track
        self.tc = tc            # absolute, in timecode-scale units
        self.keyframe = keyframe

    def placed(self, cluster_tc, track=None):
        out = bytearray(self.raw)
        tnum, tl, _ = read_vint(out, self.hdr, False)
        new = self.track if track is None else track
        enc = bytearray(new.to_bytes(tl, 'big'))
        enc[0] |= 0x80 >> (tl - 1)
        out[self.hdr:self.hdr + tl] = enc
        rel = self.tc - cluster_tc
        assert -32768 <= rel <= 32767, rel
        out[self.hdr + tl:self.hdr + tl + 2] = struct.pack('>h', rel)
        return bytes(out)


def parse(path):
    buf = open(path, 'rb').read()
    header_end = None
    seg = None
    for eid, at, data, stop in children(buf, 0, len(buf)):
        if eid == ID_SEGMENT:
            seg = (data, stop)
            header_end = at
            break
    assert seg, 'no Segment'
    info = tracks = None
    tc_scale = 1000000
    types = {}
    clusters = []
    for eid, at, data, stop in children(buf, seg[0], seg[1]):
        if eid == ID_INFO:
            info = buf[at:stop]
            for fid, _, fa, fb in children(buf, data, stop):
                if fid == ID_TIMECODESCALE:
                    tc_scale = uint(buf, fa, fb)
        elif eid == ID_TRACKS:
            tracks = buf[at:stop]
            for tid, _, ta, tb in children(buf, data, stop):
                if tid != ID_TRACKENTRY:
                    continue
                num = typ = None
                for fid, _, fa, fb in children(buf, ta, tb):
                    if fid == ID_TRACKNUMBER:
                        num = uint(buf, fa, fb)
                    elif fid == ID_TRACKTYPE:
                        typ = uint(buf, fa, fb)
                types[num] = typ
        elif eid == ID_CLUSTER:
            ctc = 0
            blocks = []
            for cid, cat, ca, cb in children(buf, data, stop):
                if cid == ID_TIMECODE:
                    ctc = uint(buf, ca, cb)
                elif cid == ID_SIMPLEBLOCK:
                    tnum, tl, _ = read_vint(buf, ca, False)
                    rel = struct.unpack('>h', buf[ca + tl:ca + tl + 2])[0]
                    flags = buf[ca + tl + 2]
                    blocks.append(Block(buf[cat:cb], ca - cat, tnum, ctc + rel, bool(flags & 0x80)))
                elif cid == ID_BLOCKGROUP:
                    for gid, gat, ga, gb in children(buf, ca, cb):
                        if gid == ID_BLOCK:
                            tnum, tl, _ = read_vint(buf, ga, False)
                            rel = struct.unpack('>h', buf[ga + tl:ga + tl + 2])[0]
                            blocks.append(Block(buf[cat:cb], ga - cat, tnum, ctc + rel, True))
            clusters.append((ctc, blocks))
    return buf[:header_end], info, tracks, tc_scale, types, clusters


def sub_clusters(blocks, span=30000):
    """subtitle blocks in clusters of their own, a cluster holding the blocks of `span` timecode units at most (the
    int16 range of a cluster is 32767)"""
    out = []
    for b in sorted(blocks, key=lambda b: b.tc):
        if out and b.tc - out[-1][0] <= span:
            out[-1][1].append(b)
        else:
            out.append((b.tc, [b]))
    return out


def layout(name, types, clusters, tc_ms):
    video = [n for n, t in types.items() if t == 1]
    subs = {n for n, t in types.items() if t == 17}
    assert len(video) == 1 and subs, 'need one video track and subtitle tracks'
    plain = [(ctc, [b for b in blocks if b.track not in subs]) for ctc, blocks in clusters]
    sub_blocks = [b for _, blocks in clusters for b in blocks if b.track in subs]
    retrack = {}
    if name == 'interleaved':
        return clusters, retrack
    if name == 'undeclared':
        retrack = {n: n + 10 for n in subs}
        return clusters, retrack
    if name == 'empty':
        return plain, retrack
    if name == 'subs-at-start':
        return sub_clusters(sub_blocks) + plain, retrack
    if name == 'subs-at-end':
        return plain + sub_clusters(sub_blocks), retrack
    shift = 60000 / tc_ms * (1 if name == 'subs-late-60' else -1)
    # each cluster sorted by the film time it is stored at: video and audio at their own, subtitles shifted (stable
    # sort: a subtitle cluster goes after the plain cluster of the same time)
    keyed = [(c[0], 0, n, c) for n, c in enumerate(plain)]
    keyed += [(sc[0] + shift, 1, n, sc) for n, sc in enumerate(sub_clusters(sub_blocks, 0))]   # one a block
    return [k[3] for k in sorted(keyed, key=lambda k: k[:3])], retrack


def write(path, ebml, info, tracks, clusters, retrack, video_track):
    def cluster_bytes(ctc, blocks):
        body = uint_el(ID_TIMECODE, ctc) + b''.join(
            b.placed(ctc, retrack.get(b.track)) for b in blocks)
        return element(ID_CLUSTER, body)

    blobs = [cluster_bytes(ctc, blocks) for ctc, blocks in clusters]

    def seekhead(info_at, tracks_at, cues_at):
        def seek(eid, pos):
            return element(0x4DBB, element(0x53AB, enc_id(eid)) + element(0x53AC, pos.to_bytes(8, 'big')))
        return element(ID_SEEKHEAD, seek(ID_INFO, info_at) + seek(ID_TRACKS, tracks_at) + seek(ID_CUES, cues_at))

    sh_len = len(seekhead(0, 0, 0))   # fixed size (8-byte positions)
    info_at = sh_len
    tracks_at = info_at + len(info)
    pos = tracks_at + len(tracks)
    cue_points = []
    for (ctc, blocks), blob in zip(clusters, blobs):
        key = [b for b in blocks if b.track == video_track and b.keyframe]
        if key:
            cue_points.append(element(0xBB, uint_el(0xB3, key[0].tc) + element(
                0xB7, uint_el(0xF7, video_track) + uint_el(0xF1, pos))))
        pos += len(blob)
    cues = element(ID_CUES, b''.join(cue_points))
    body = seekhead(info_at, tracks_at, pos) + info + tracks
    with open(path, 'wb') as f:
        f.write(ebml)
        f.write(enc_id(ID_SEGMENT) + enc_size(len(body) + sum(map(len, blobs)) + len(cues)))
        f.write(body)
        for blob in blobs:
            f.write(blob)
        f.write(cues)


def main():
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    src, out = sys.argv[1], sys.argv[2]
    names = sys.argv[3:] or LAYOUTS
    ebml, info, tracks, tc_scale, types, clusters = parse(src)
    video = [n for n, t in types.items() if t == 1][0]
    os.makedirs(out, exist_ok=True)
    base = os.path.splitext(os.path.basename(src))[0]
    for name in names:
        if name not in LAYOUTS:
            raise SystemExit('unknown layout ' + name)
        cl, retrack = layout(name, types, clusters, tc_scale / 1e6)
        path = os.path.join(out, '%s-%s.mkv' % (base, name))
        write(path, ebml, info, tracks, cl, retrack, video)
        print(path)


if __name__ == '__main__':
    main()
