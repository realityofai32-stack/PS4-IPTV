#!/usr/bin/env python3
"""NG23, PC: Matroska files whose subtitle packets are not marked keyframe, made in place from a normal one (every
size stays the same, so Cues and cluster positions stay valid).

    sub_variants.py nokey-simple <in.mkv> <out.mkv> <track number>
        each BlockGroup of the track becomes a SimpleBlock without the keyframe flag, followed by an EBML Void element
        filling the rest of the group (the line keeps its text; its duration is gone, as in a SimpleBlock)
    sub_variants.py nokey-ref <in.mkv> <out.mkv> <track number>
        each BlockDuration of the track becomes a ReferenceBlock of the same size (the BlockGroup is then a
        non-keyframe in mpv's demux_mkv.c; the duration is gone)
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'v7-ng22'))
from sub_media import ebml_vint, walk  # noqa: E402


def size_field(value, length):
    """an EBML size of exactly `length` bytes"""
    assert value < (1 << (7 * length)) - 1
    out = bytearray(value.to_bytes(length, 'big'))
    out[0] |= 0x80 >> (length - 1)
    return bytes(out)


def rewrite(path_in, path_out, track, mode):
    buf = bytearray(open(path_in, 'rb').read())
    changed = [0]

    def group(eid, data, stop):
        if eid != 0xA0:
            return
        found = {}

        def child(cid, cdata, cstop):
            found.setdefault(cid, (cdata, cstop))
        walk(buf, data, stop, child)
        if 0xA1 not in found:
            return
        bdata, bstop = found[0xA1]
        tnum, _, _ = ebml_vint(buf, bdata, False)
        if tnum != track:
            return
        if mode == 'nokey-ref':
            if 0x9B not in found:
                return
            ddata, dstop = found[0x9B]
            # the BlockDuration element starts 2 bytes before its data (1-byte ID 0x9B, 1-byte size for n <= 8)
            assert buf[ddata - 2] == 0x9B and buf[ddata - 1] & 0x80
            buf[ddata - 2] = 0xFB                       # ReferenceBlock, same size
            n = dstop - ddata
            buf[ddata:dstop] = (-1 & ((1 << (8 * n)) - 1)).to_bytes(n, 'big')   # -1: the block before
            changed[0] += 1
            return
        # nokey-simple: [A3 size block-payload-with-flags&~0x80] [EC size zeros] in place of the whole group
        gstart = data
        # find the group's own header start: ID A0 (1 byte) + its size field
        for back in range(2, 10):
            if buf[data - back] == 0xA0:
                _, sl, _ = ebml_vint(buf, data - back + 1, False)
                if 1 + sl == back:
                    gstart = data - back
                    break
        else:
            raise SystemExit('BlockGroup header not found')
        total = stop - gstart
        payload = bytes(buf[bdata:bstop])
        # flags byte: after track number (vint) and 2-byte timecode
        _, tl, _ = ebml_vint(buf, bdata, False)
        payload = bytearray(payload)
        payload[tl + 2] &= 0x7F                         # keyframe flag off
        for sl in range(1, 9):   # the Block's own size length fits the same payload
            if len(payload) < (1 << (7 * sl)) - 1:
                break
        simple = bytes([0xA3]) + size_field(len(payload), sl) + bytes(payload)
        rest = total - len(simple)
        assert 2 <= rest < 128, rest
        void = bytes([0xEC]) + size_field(rest - 2, 1) + bytes(rest - 2)
        new = simple + void
        assert len(new) == total
        buf[gstart:stop] = new
        changed[0] += 1

    def cluster(eid, data, stop):
        if eid == 0x1F43B675:
            walk(buf, data, stop, group)

    def segment(eid, data, stop):
        if eid == 0x18538067:
            walk(buf, data, stop, cluster)
    walk(buf, 0, len(buf), segment)
    if not changed[0]:
        raise SystemExit('nothing changed')
    open(path_out, 'wb').write(buf)
    print('%s: %d blocks of track %d (%s)' % (os.path.basename(path_out), changed[0], track, mode))


if __name__ == '__main__':
    rewrite(sys.argv[2], sys.argv[3], int(sys.argv[4]), sys.argv[1])
