#!/usr/bin/env python3
"""NG23: how a Matroska file stores its subtitle tracks, and whether mpv 0.34.1 (V7's player) can show them.

    mkv_subprobe.py <file or http(s) URL> [--at <seconds> ...] [--mb <megabytes per window>] [--json]

Reads only what it needs (HTTP Range requests on a URL: the EBML header, Info, Tracks, Cues, then a window of
clusters at the start and at each --at time, found through the Cues). Nothing is written and nothing is sent anywhere
but to the file's own server; the URL is never printed (its host and path can hold an account).

Per subtitle track it reports, over the clusters read:
  - blocks as SimpleBlock (keyframe flag set / not set) and as BlockGroup (with / without ReferenceBlock),
    BlockDuration missing / 0 / set, laced blocks, the size, whether the text is UTF-8, and the first few lines;
  - ContentEncoding (zlib, header stripping, LZO, encryption);
and the file's MuxingApp / WritingApp.

What mpv 0.34.1 does with each (demux/demux_mkv.c, demux/demux.c, sub/sd_ass.c), and what V7 NG23 changes:
  - packets not marked keyframe (SimpleBlock without the flag, or a BlockGroup with a ReferenceBlock): after any seek
    mpv serves from its demuxer cache, the track waits for a keyframe that never comes: no subtitle until the next
    seek the cache cannot serve (FFmpeg itself marks every subtitle packet a keyframe; mpv's own Matroska demuxer
    does not). NG23's libmpv marks them;
  - laced subtitle blocks: dropped by mpv ("Subtitles use Matroska lacing");
  - BlockDuration 0: never drawn by stock mpv (NG22's sd_ass patch shows them for their reading time);
  - text not in UTF-8: broken letters in stock mpv (NG22 reads it in the track's code page);
  - no subtitle block at all in the windows read: the file carries no text there (nothing a player can show).
"""
import argparse
import json
import os
import struct
import sys
import urllib.request

ID_EBML, ID_SEGMENT, ID_INFO, ID_TRACKS, ID_CUES, ID_CLUSTER, ID_SEEKHEAD = (
    0x1A45DFA3, 0x18538067, 0x1549A966, 0x1654AE6B, 0x1C53BB6B, 0x1F43B675, 0x114D9B74)
ID_TIMECODESCALE, ID_DURATION, ID_MUXINGAPP, ID_WRITINGAPP = 0x2AD7B1, 0x4489, 0x4D80, 0x5741
ID_TRACKENTRY, ID_TRACKNUMBER, ID_TRACKTYPE, ID_CODECID, ID_LANGUAGE, ID_NAME = 0xAE, 0xD7, 0x83, 0x86, 0x22B59C, 0x536E
ID_FLAGLACING, ID_FLAGDEFAULT, ID_FLAGFORCED, ID_CONTENTENCODINGS = 0x9C, 0x88, 0x55AA, 0x6D80
ID_CONTENTENCODING, ID_CE_TYPE, ID_CE_SCOPE, ID_CONTENTCOMPRESSION, ID_CC_ALGO = 0x6240, 0x5033, 0x5032, 0x5034, 0x4254
ID_CONTENTENCRYPTION = 0x5035
ID_CUEPOINT, ID_CUETIME, ID_CUETRACKPOSITIONS, ID_CUETRACK, ID_CUECLUSTERPOSITION = 0xBB, 0xB3, 0xB7, 0xF7, 0xF1
ID_CUEDURATION, ID_CUERELATIVEPOSITION = 0xB2, 0xF0
ID_SEEK, ID_SEEKID, ID_SEEKPOSITION = 0x4DBB, 0x53AB, 0x53AC
ID_TIMECODE, ID_SIMPLEBLOCK, ID_BLOCKGROUP = 0xE7, 0xA3, 0xA0
ID_BLOCK, ID_BLOCKDURATION, ID_REFERENCEBLOCK = 0xA1, 0x9B, 0xFB
TRACK_TYPES = {1: 'video', 2: 'audio', 17: 'subtitle'}


class Source:
    """random access to a file or an HTTP(S) URL, in cached 256 KiB pages"""
    PAGE = 256 * 1024

    def __init__(self, where):
        self.where = where
        self.url = where.startswith(('http://', 'https://'))
        self.pages = {}
        self.fetched = 0
        if self.url:
            self.size = self._http_size()
        else:
            self.file = open(where, 'rb')
            self.size = os.fstat(self.file.fileno()).st_size

    def _http_size(self):
        req = urllib.request.Request(self.where, headers={'Range': 'bytes=0-0', 'User-Agent': 'V7-subprobe'})
        with urllib.request.urlopen(req, timeout=30) as r:
            cr = r.headers.get('Content-Range', '')
            if r.status != 206 or '/' not in cr:
                raise SystemExit('the server does not answer byte ranges (HTTP %d): cannot probe without reading '
                                 'the whole file' % r.status)
            total = cr.rsplit('/', 1)[1]
            return int(total) if total.isdigit() else 1 << 62

    def _page(self, n):
        if n not in self.pages:
            a = n * self.PAGE
            b = min(self.size, a + self.PAGE) - 1
            if self.url:
                req = urllib.request.Request(self.where, headers={'Range': 'bytes=%d-%d' % (a, b),
                                                                  'User-Agent': 'V7-subprobe'})
                with urllib.request.urlopen(req, timeout=60) as r:
                    data = r.read()
            else:
                self.file.seek(a)
                data = self.file.read(b - a + 1)
            self.fetched += len(data)
            self.pages[n] = data
            if len(self.pages) > 512:   # 128 MiB at most in memory
                self.pages.pop(next(iter(self.pages)))
        return self.pages[n]

    def read(self, at, n):
        out = bytearray()
        while n > 0 and at < self.size:
            page = self._page(at // self.PAGE)
            off = at % self.PAGE
            chunk = page[off:off + n]
            if not chunk:
                break
            out += chunk
            at += len(chunk)
            n -= len(chunk)
        return bytes(out)


def vint(src, at, keep_marker):
    first = src.read(at, 1)
    if not first:
        raise EOFError
    first = first[0]
    length, mask = 1, 0x80
    while length <= 8 and not first & mask:
        mask >>= 1
        length += 1
    if length > 8:
        raise ValueError('bad EBML number at %d' % at)
    rest = src.read(at + 1, length - 1)
    value = first if keep_marker else first & (mask - 1)
    for b in rest:
        value = (value << 8) | b
    unknown = not keep_marker and value == (1 << (7 * length)) - 1
    return value, length, unknown


def elements(src, start, end):
    """(id, data start, data end, unknown size) of the children in [start, end)"""
    at = start
    while at < end:
        try:
            eid, il, _ = vint(src, at, True)
            size, sl, unknown = vint(src, at + il, False)
        except (EOFError, ValueError):
            return
        data = at + il + sl
        stop = end if unknown else min(end, data + size)
        yield eid, data, stop, unknown
        if unknown:
            return
        at = stop


def uint(src, a, b):
    v = 0
    for x in src.read(a, b - a):
        v = (v << 8) | x
    return v


def text(src, a, b):
    return src.read(a, b - a).decode('utf-8', 'replace').rstrip('\0')


def parse_tracks(src, a, b):
    tracks = {}
    for eid, da, db, _ in elements(src, a, b):
        if eid != ID_TRACKENTRY:
            continue
        t = {'lacing': 1, 'language': 'eng', 'name': '', 'encodings': []}
        for cid, ca, cb, _ in elements(src, da, db):
            if cid == ID_TRACKNUMBER:
                t['number'] = uint(src, ca, cb)
            elif cid == ID_TRACKTYPE:
                t['type'] = TRACK_TYPES.get(uint(src, ca, cb), str(uint(src, ca, cb)))
            elif cid == ID_CODECID:
                t['codec'] = text(src, ca, cb)
            elif cid == ID_LANGUAGE:
                t['language'] = text(src, ca, cb)
            elif cid == ID_NAME:
                t['name'] = text(src, ca, cb)
            elif cid == ID_FLAGLACING:
                t['lacing'] = uint(src, ca, cb)
            elif cid == ID_FLAGDEFAULT:
                t['default'] = uint(src, ca, cb)
            elif cid == ID_FLAGFORCED:
                t['forced'] = uint(src, ca, cb)
            elif cid == ID_CONTENTENCODINGS:
                for eid2, ea, eb, _ in elements(src, ca, cb):
                    if eid2 != ID_CONTENTENCODING:
                        continue
                    enc = {'type': 0, 'scope': 1}
                    for fid, fa, fb, _ in elements(src, ea, eb):
                        if fid == ID_CE_TYPE:
                            enc['type'] = uint(src, fa, fb)
                        elif fid == ID_CE_SCOPE:
                            enc['scope'] = uint(src, fa, fb)
                        elif fid == ID_CONTENTCOMPRESSION:
                            enc['compression'] = 0
                            for gid, ga, gb, _ in elements(src, fa, fb):
                                if gid == ID_CC_ALGO:
                                    enc['compression'] = uint(src, ga, gb)
                        elif fid == ID_CONTENTENCRYPTION:
                            enc['encrypted'] = True
                    t['encodings'].append(enc)
        if 'number' in t:
            tracks[t['number']] = t
    return tracks


def encoding_name(enc):
    if enc.get('encrypted') or enc['type'] == 1:
        return 'encrypted'
    return {0: 'zlib', 1: 'bzlib', 2: 'LZO', 3: 'header stripping'}.get(enc.get('compression', -1), 'unknown')


class TrackStats:
    def __init__(self):
        self.simple_key = self.simple_nokey = self.group_plain = self.group_ref = 0
        self.dur_missing = self.dur_zero = self.dur_set = self.laced = 0
        self.not_utf8 = self.empty = 0
        self.first = None
        self.last = None
        self.samples = []

    def blocks(self):
        return self.simple_key + self.simple_nokey + self.group_plain + self.group_ref

    def nokey(self):
        return self.simple_nokey + self.group_ref

    def as_dict(self):
        return {k: v for k, v in self.__dict__.items()}


def read_block_header(src, a, b):
    tnum, l, _ = vint(src, a, False)
    head = src.read(a + l, 3)
    rel = struct.unpack('>h', head[:2])[0]
    flags = head[2]
    return tnum, rel, flags, a + l + 3


def scan_clusters(src, start, end, budget, tc_scale, subs, stats, windows_seen):
    """walks clusters from start until budget bytes are read; fills stats for subtitle tracks"""
    at = start
    read_until = start + budget
    first_tc = last_tc = None
    clusters = 0
    for eid, da, db, unknown in elements(src, start, end):
        if da > read_until:
            break
        if eid != ID_CLUSTER:
            continue
        clusters += 1
        ctc = 0
        for cid, ca, cb, _ in elements(src, da, db):
            if ca > read_until + 8 * 1024 * 1024:
                break
            if cid == ID_TIMECODE:
                ctc = uint(src, ca, cb)
                first_tc = ctc if first_tc is None else first_tc
                last_tc = ctc
            elif cid == ID_SIMPLEBLOCK:
                tnum, rel, flags, payload = read_block_header(src, ca, cb)
                if tnum in subs:
                    s = stats[tnum]
                    if flags & 0x80:
                        s.simple_key += 1
                    else:
                        s.simple_nokey += 1
                    s.dur_missing += 1
                    note(src, s, flags, payload, cb, (ctc + rel) * tc_scale / 1e9, None)
            elif cid == ID_BLOCKGROUP:
                block = dur = None
                ref = False
                for gid, ga, gb, _ in elements(src, ca, cb):
                    if gid == ID_BLOCK:
                        block = (ga, gb)
                    elif gid == ID_BLOCKDURATION:
                        dur = uint(src, ga, gb)
                    elif gid == ID_REFERENCEBLOCK:
                        ref = True
                if not block:
                    continue
                tnum, rel, flags, payload = read_block_header(src, block[0], block[1])
                if tnum not in subs:
                    continue
                s = stats[tnum]
                if ref:
                    s.group_ref += 1
                else:
                    s.group_plain += 1
                if dur is None:
                    s.dur_missing += 1
                elif dur == 0:
                    s.dur_zero += 1
                else:
                    s.dur_set += 1
                note(src, s, flags, payload, block[1], (ctc + rel) * tc_scale / 1e9,
                     None if dur is None else dur * tc_scale / 1e9)
        at = db
        if unknown:
            break
    windows_seen.append((None if first_tc is None else first_tc * tc_scale / 1e9,
                         None if last_tc is None else last_tc * tc_scale / 1e9, clusters))
    return at


def note(src, s, flags, payload, end, t, dur):
    if (flags >> 1) & 3:
        s.laced += 1
    data = src.read(payload, min(end - payload, 400))
    if not data.strip(b'\0 \r\n'):
        s.empty += 1
    try:
        data.decode('utf-8')
    except UnicodeDecodeError:
        s.not_utf8 += 1
    s.first = t if s.first is None else min(s.first, t)
    s.last = t if s.last is None else max(s.last, t)
    if len(s.samples) < 4:
        line = data.decode('utf-8', 'replace').replace('\r', ' ').replace('\n', ' / ')
        s.samples.append('%.3f%s %s' % (t, '' if dur is None else '+%.3f' % dur, line[:70]))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('source')
    ap.add_argument('--at', type=float, action='append', default=[], help='also read clusters from this time (s)')
    ap.add_argument('--mb', type=float, default=24, help='megabytes of clusters to read per window (default 24)')
    ap.add_argument('--json', action='store_true')
    args = ap.parse_args()
    src = Source(args.source)
    budget = int(args.mb * 1024 * 1024)

    seg = next(((a, b) for eid, a, b, _ in elements(src, 0, src.size) if eid == ID_SEGMENT), None)
    if not seg:
        raise SystemExit('not a Matroska file (no Segment)')
    s0, s1 = seg
    info, tracks, cues_at, first_cluster = {}, {}, None, None
    tc_scale = 1000000
    for eid, a, b, unknown in elements(src, s0, s1):
        if eid == ID_SEEKHEAD:
            for sid, sa, sb, _ in elements(src, a, b):
                if sid != ID_SEEK:
                    continue
                target_id = pos = None
                for fid, fa, fb, _ in elements(src, sa, sb):
                    if fid == ID_SEEKID:
                        target_id = uint(src, fa, fb)
                    elif fid == ID_SEEKPOSITION:
                        pos = uint(src, fa, fb)
                if target_id == ID_CUES and pos is not None:
                    cues_at = s0 + pos
        elif eid == ID_INFO:
            for fid, fa, fb, _ in elements(src, a, b):
                if fid == ID_TIMECODESCALE:
                    tc_scale = uint(src, fa, fb)
                elif fid == ID_MUXINGAPP:
                    info['muxing_app'] = text(src, fa, fb)
                elif fid == ID_WRITINGAPP:
                    info['writing_app'] = text(src, fa, fb)
                elif fid == ID_DURATION:
                    raw = src.read(fa, fb - fa)
                    info['duration_s'] = round((struct.unpack('>f', raw)[0] if len(raw) == 4 else
                                                struct.unpack('>d', raw)[0]) * tc_scale / 1e9, 3)
        elif eid == ID_TRACKS:
            tracks = parse_tracks(src, a, b)
        elif eid == ID_CUES:
            cues_at = cues_at or (a - 8)
        elif eid == ID_CLUSTER:
            first_cluster = a - 12   # the walk below restarts at the element (header size at most 12)
            # find the real element start: search back for the Cluster ID
            for back in range(4, 16):
                if src.read(a - back, 4) == b'\x1f\x43\xb6\x75':
                    first_cluster = a - back
                    break
            break
        if unknown:
            break
    subs = {n: t for n, t in tracks.items() if t.get('type') == 'subtitle'}

    # Cues: (time s, cluster position) of every cue point, and which tracks have cue entries
    cue_points, cue_tracks, cue_durations = [], {}, 0
    if cues_at is not None:
        for eid, a, b, _ in elements(src, cues_at, min(src.size, cues_at + 64 * 1024 * 1024)):
            if eid != ID_CUES:
                break
            for pid, pa, pb, _ in elements(src, a, b):
                if pid != ID_CUEPOINT:
                    continue
                t = pos = None
                for fid, fa, fb, _ in elements(src, pa, pb):
                    if fid == ID_CUETIME:
                        t = uint(src, fa, fb) * tc_scale / 1e9
                    elif fid == ID_CUETRACKPOSITIONS:
                        trk = None
                        for gid, ga, gb, _ in elements(src, fa, fb):
                            if gid == ID_CUETRACK:
                                trk = uint(src, ga, gb)
                            elif gid == ID_CUECLUSTERPOSITION and pos is None:
                                pos = s0 + uint(src, ga, gb)
                            elif gid == ID_CUEDURATION:
                                cue_durations += 1
                        if trk is not None:
                            cue_tracks[trk] = cue_tracks.get(trk, 0) + 1
                if t is not None and pos is not None:
                    cue_points.append((t, pos))
            break
    cue_points.sort()

    stats = {n: TrackStats() for n in subs}
    windows = []
    starts = []
    if first_cluster is not None:
        starts.append(('start', first_cluster))
    for t in args.at:
        cands = [p for ct, p in cue_points if ct <= t]
        if cands:
            starts.append(('%.1f s' % t, cands[-1]))
        else:
            starts.append(('%.1f s (no cue at or before it: not read)' % t, None))
    for label, pos in starts:
        if pos is None:
            windows.append((label, None, None, 0))
            continue
        seen = []
        scan_clusters(src, pos, s1, budget, tc_scale, subs, stats, seen)
        windows.append((label,) + seen[0])

    findings = []
    for n, t in subs.items():
        s = stats[n]
        label = 'track %d (%s %s%s)' % (n, t.get('codec', '?'), t.get('language', ''),
                                        (" '" + t['name'] + "'") if t.get('name') else '')
        for enc in t['encodings']:
            findings.append('%s: content encoding %s (scope %d)%s' % (
                label, encoding_name(enc), enc['scope'],
                ': mpv 0.34.1 reads zlib, LZO and header stripping' if encoding_name(enc) != 'encrypted'
                else ': encrypted, no player can read it'))
        if not s.blocks():
            findings.append('%s: NO subtitle block in the windows read: the file carries no text there' % label)
            continue
        if s.nokey():
            findings.append('%s: %d of %d blocks are not marked keyframe (%d SimpleBlock without the flag, %d '
                            'BlockGroup with ReferenceBlock): stock mpv 0.34.1 loses the track after a seek served '
                            'from its cache (NG23 fixes this)' % (label, s.nokey(), s.blocks(), s.simple_nokey,
                                                                   s.group_ref))
        if s.laced:
            findings.append('%s: %d laced blocks: mpv drops them ("Subtitles use Matroska lacing")' % (label, s.laced))
        if s.dur_zero:
            findings.append('%s: %d blocks with BlockDuration 0 (NG22 shows them for their reading time)'
                            % (label, s.dur_zero))
        if s.dur_missing and not s.simple_key + s.simple_nokey:
            findings.append('%s: %d BlockGroups without BlockDuration (duration unknown: mpv ends each line at '
                            'the next)' % (label, s.dur_missing))
        if s.simple_key + s.simple_nokey:
            findings.append('%s: %d SimpleBlocks (no duration: mpv ends each line at the next)'
                            % (label, s.simple_key + s.simple_nokey))
        if s.not_utf8:
            findings.append('%s: %d blocks not UTF-8 (NG22 reads them in the track\'s code page)' % (label, s.not_utf8))
        if s.empty:
            findings.append('%s: %d empty blocks' % (label, s.empty))
    if not subs:
        findings.append('no subtitle track in the file')

    result = {
        'size_bytes': src.size, 'read_bytes': src.fetched, 'info': info, 'timecode_scale': tc_scale,
        'tracks': [{k: v for k, v in t.items()} for t in tracks.values()],
        'cue_points': len(cue_points), 'cue_entries_per_track': cue_tracks, 'cue_durations': cue_durations,
        'windows': [{'from': w[0], 'first_cluster_s': w[1], 'last_cluster_s': w[2], 'clusters': w[3]} for w in windows],
        'subtitles': {n: stats[n].as_dict() for n in subs}, 'findings': findings,
    }
    if args.json:
        print(json.dumps(result, indent=1, ensure_ascii=False))
        return
    print('file: %.1f MB, read %.1f MB; muxing app %r, writing app %r; duration %s s; timecode scale %d' % (
        src.size / 1e6, src.fetched / 1e6, info.get('muxing_app'), info.get('writing_app'),
        info.get('duration_s'), tc_scale))
    for t in tracks.values():
        print('  track %d: %-8s %-16s %-4s %s%s%s' % (
            t['number'], t.get('type', '?'), t.get('codec', '?'), t.get('language', ''),
            (repr(t['name']) + ' ') if t.get('name') else '', 'lacing allowed ' if t.get('lacing') else '',
            ('encodings ' + ','.join(encoding_name(e) for e in t['encodings'])) if t['encodings'] else ''))
    print('cues: %d points; entries per track %s; with CueDuration %d' % (len(cue_points), cue_tracks, cue_durations))
    for w in windows:
        print('window from %s: clusters %s, %s s .. %s s' % (w[0], w[3], w[1], w[2]))
    for n, s in stats.items():
        print('subtitle track %d: %d blocks: SimpleBlock key %d / not key %d, BlockGroup %d / with ReferenceBlock %d; '
              'duration set %d, 0 %d, missing %d; laced %d; not UTF-8 %d; empty %d; first %s s, last %s s' % (
                  n, s.blocks(), s.simple_key, s.simple_nokey, s.group_plain, s.group_ref, s.dur_set, s.dur_zero,
                  s.dur_missing, s.laced, s.not_utf8, s.empty, s.first, s.last))
        for line in s.samples:
            print('    ' + line)
    print('findings:')
    for f in findings or ['nothing unusual: mpv 0.34.1 reads these tracks as they are']:
        print('  - ' + f)


if __name__ == '__main__':
    main()
