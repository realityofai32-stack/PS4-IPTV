#!/usr/bin/env python3
"""NG24: where a Matroska film stores its subtitle text, and whether V7 (mpv 0.34.1) can show it.

    mkv_subprobe.py --xtream <movie id> [--ext mkv] [options]     a film of your Xtream account (asks for the
                                                                   address, user name and password; shows none)
    mkv_subprobe.py <file or http(s) URL> [options]

Options:
    --at <seconds>     also read the film from this time (repeatable; e.g. where V7 resumed)
    --windows <n>      places spread over the whole file to read (default 20)
    --mb <megabytes>   read at each place (default 6)
    --out <file>       also write the report to this file
    --json             the report as JSON

What it reads: the file's header (Info, Tracks, Cues) and, with HTTP byte ranges, a few megabytes at the start, at
<windows> places spread over the file, at its end and at each --at time; about 150 MB for a 2-hour film with the
defaults. It sends nothing anywhere but to the film's own server, keeps nothing, and never prints the address, the
user name or the password (they are in Xtream film addresses).

Why: V7's log line "V7: subtitle stream N: X packets from the file" counts the subtitle blocks mpv's demuxer met
while it read the film in order. X = 0 with dialogue on screen means the text is not where the film's time is in the
file. On the PC (tests/v7-ng24/mkv_layouts.py, NG24.md) V7 reads 0 packets after a resume for each of these: text
stored at the start of the file (all of it read only when a film is played from its very start), at the end, under
track numbers the Tracks element does not declare, or not at all. This tool tells them apart.
"""
import argparse
import getpass
import json
import os
import struct
import sys
import urllib.error
import urllib.request

ID_EBML, ID_SEGMENT, ID_INFO, ID_TRACKS, ID_CUES, ID_CLUSTER, ID_SEEKHEAD = (
    0x1A45DFA3, 0x18538067, 0x1549A966, 0x1654AE6B, 0x1C53BB6B, 0x1F43B675, 0x114D9B74)
ID_TIMECODESCALE, ID_DURATION, ID_MUXINGAPP, ID_WRITINGAPP = 0x2AD7B1, 0x4489, 0x4D80, 0x5741
ID_TRACKENTRY, ID_TRACKNUMBER, ID_TRACKTYPE, ID_CODECID, ID_LANGUAGE, ID_NAME = 0xAE, 0xD7, 0x83, 0x86, 0x22B59C, 0x536E
ID_FLAGLACING, ID_FLAGDEFAULT, ID_FLAGFORCED, ID_FLAGENABLED, ID_CONTENTENCODINGS = 0x9C, 0x88, 0x55AA, 0xB9, 0x6D80
ID_CODECPRIVATE = 0x63A2
ID_CONTENTENCODING, ID_CE_TYPE, ID_CE_SCOPE, ID_CONTENTCOMPRESSION, ID_CC_ALGO = 0x6240, 0x5033, 0x5032, 0x5034, 0x4254
ID_CONTENTENCRYPTION = 0x5035
ID_CUEPOINT, ID_CUETIME, ID_CUETRACKPOSITIONS, ID_CUETRACK, ID_CUECLUSTERPOSITION = 0xBB, 0xB3, 0xB7, 0xF7, 0xF1
ID_CUEDURATION = 0xB2
ID_SEEK, ID_SEEKID, ID_SEEKPOSITION = 0x4DBB, 0x53AB, 0x53AC
ID_TIMECODE, ID_SIMPLEBLOCK, ID_BLOCKGROUP = 0xE7, 0xA3, 0xA0
ID_BLOCK, ID_BLOCKDURATION, ID_REFERENCEBLOCK = 0xA1, 0x9B, 0xFB
CLUSTER_MAGIC = b'\x1f\x43\xb6\x75'
TRACK_TYPES = {1: 'video', 2: 'audio', 17: 'subtitle'}
USER_AGENT = 'libmpv'   # what V7's mpv sends when the profile sets no User-Agent
SECRETS = []            # never printed: replaced by [hidden] in every message


def scrub(text):
    for s in SECRETS:
        if s:
            text = text.replace(s, '[hidden]')
    return text


class Source:
    """random access to a file or an HTTP(S) URL, in cached 256 KiB pages"""
    PAGE = 256 * 1024

    def __init__(self, where):
        self.where = where
        self.url = where.startswith(('http://', 'https://'))
        self.pages = {}
        self.fetched = 0
        self.requests = 0
        if self.url:
            self.size = self._http_size()
        else:
            self.file = open(where, 'rb')
            self.size = os.fstat(self.file.fileno()).st_size

    def _get(self, a, b):
        req = urllib.request.Request(self.where, headers={'Range': 'bytes=%d-%d' % (a, b), 'User-Agent': USER_AGENT})
        self.requests += 1
        return urllib.request.urlopen(req, timeout=60)

    def _http_size(self):
        with self._get(0, 0) as r:
            cr = r.headers.get('Content-Range', '')
            if r.status != 206 or '/' not in cr:
                raise SystemExit('the server does not answer byte ranges (HTTP %d): the film cannot be probed '
                                 'without reading all of it' % r.status)
            total = cr.rsplit('/', 1)[1]
            return int(total) if total.isdigit() else 1 << 62

    def _page(self, n):
        if n not in self.pages:
            a = n * self.PAGE
            b = min(self.size, a + self.PAGE) - 1
            if self.url:
                for attempt in range(3):
                    try:
                        with self._get(a, b) as r:
                            data = r.read()
                        break
                    except (urllib.error.URLError, OSError):
                        if attempt == 2:
                            raise
            else:
                self.file.seek(a)
                data = self.file.read(b - a + 1)
            self.fetched += len(data)
            self.pages[n] = data
            if len(self.pages) > 256:   # 64 MiB at most in memory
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
        if unknown or stop <= at:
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
        t = {'lacing': 1, 'language': 'eng', 'name': '', 'encodings': [], 'enabled': 1, 'codec_private': 0}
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
            elif cid == ID_FLAGENABLED:
                t['enabled'] = uint(src, ca, cb)
            elif cid == ID_CODECPRIVATE:
                t['codec_private'] = cb - ca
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


class Window:
    def __init__(self, label, start):
        self.label = label
        self.start = start
        self.end = start
        self.clusters = 0
        self.first_tc = self.last_tc = None
        self.blocks = {}          # track number -> blocks met
        self.malformed = 0
        self.video_times = []     # (file position, time) of the video blocks met

    def as_dict(self):
        return {'from': self.label, 'byte': self.start, 'bytes_read': self.end - self.start,
                'clusters': self.clusters, 'first_cluster_s': self.first_tc, 'last_cluster_s': self.last_tc,
                'blocks_per_track': self.blocks, 'malformed_blocks': self.malformed}


class SubStats:
    def __init__(self):
        self.simple_key = self.simple_nokey = self.group_plain = self.group_ref = 0
        self.dur_missing = self.dur_zero = self.dur_set = self.laced = 0
        self.not_utf8 = self.empty = 0
        self.placed = []          # (file position, block time) of every block met
        self.samples = []

    def blocks(self):
        return self.simple_key + self.simple_nokey + self.group_plain + self.group_ref

    def nokey(self):
        return self.simple_nokey + self.group_ref


def block_header(src, a, b):
    """(track number, relative time, flags, payload start), or None when the header does not fit the block"""
    try:
        tnum, l, _ = vint(src, a, False)
    except (EOFError, ValueError):
        return None
    if a + l + 3 > b:
        return None
    head = src.read(a + l, 3)
    return tnum, struct.unpack('>h', head[:2])[0], head[2], a + l + 3


def lacing_ok(src, flags, payload, end):
    """whether a laced block's lace sizes fit the block (mpv drops the rest of the cluster otherwise)"""
    lace = (flags >> 1) & 3
    if lace == 0:
        return True
    if payload >= end:
        return False
    count = src.read(payload, 1)[0] + 1
    return count >= 1 and (lace != 2 or (end - payload - 1) % count == 0)


def scan(src, window, start, end, budget, tc_scale, tracks, subs, stats):
    """walks clusters from start (a Cluster element) until budget bytes are read"""
    stop_at = start + budget
    for eid, da, db, unknown in elements(src, start, end):
        if da > stop_at:
            break
        if eid != ID_CLUSTER:
            if eid in (ID_CUES, ID_SEEKHEAD, ID_TRACKS, ID_INFO, 0xEC, 0x1254C367, 0x1941A469, 0x1043A770):
                window.end = db
                continue
            break   # not Matroska any more: stop here
        window.clusters += 1
        ctc = 0
        for cid, ca, cb, _ in elements(src, da, db):
            if ca > stop_at + 8 * 1024 * 1024:
                break
            if cid == ID_TIMECODE:
                ctc = uint(src, ca, cb)
                t = ctc * tc_scale / 1e9
                window.first_tc = t if window.first_tc is None else window.first_tc
                window.last_tc = t
                continue
            if cid == ID_SIMPLEBLOCK:
                group = None
                bstart, bend = ca, cb
            elif cid == ID_BLOCKGROUP:
                group = {'dur': None, 'ref': False}
                bstart = bend = None
                for gid, ga, gb, _ in elements(src, ca, cb):
                    if gid == ID_BLOCK:
                        bstart, bend = ga, gb
                    elif gid == ID_BLOCKDURATION:
                        group['dur'] = uint(src, ga, gb)
                    elif gid == ID_REFERENCEBLOCK:
                        group['ref'] = True
                if bstart is None:
                    continue
            else:
                continue
            head = block_header(src, bstart, bend)
            if head is None:
                window.malformed += 1
                continue
            tnum, rel, flags, payload = head
            window.blocks[tnum] = window.blocks.get(tnum, 0) + 1
            t = (ctc + rel) * tc_scale / 1e9
            if tracks.get(tnum, {}).get('type') == 'video':
                window.video_times.append((ca, t))
            if not lacing_ok(src, flags, payload, bend):
                window.malformed += 1
            if tnum not in subs:
                continue
            s = stats[tnum]
            if group is None:
                if flags & 0x80:
                    s.simple_key += 1
                else:
                    s.simple_nokey += 1
                s.dur_missing += 1
                dur = None
            else:
                if group['ref']:
                    s.group_ref += 1
                else:
                    s.group_plain += 1
                dur = group['dur']
                if dur is None:
                    s.dur_missing += 1
                elif dur == 0:
                    s.dur_zero += 1
                else:
                    s.dur_set += 1
                dur = None if dur is None else dur * tc_scale / 1e9
            if (flags >> 1) & 3:
                s.laced += 1
            data = src.read(payload, min(bend - payload, 400))
            if not data.strip(b'\0 \r\n'):
                s.empty += 1
            try:
                data.decode('utf-8')
            except UnicodeDecodeError:
                s.not_utf8 += 1
            s.placed.append((ca, t))
            if len(s.samples) < 3:
                line = data.decode('utf-8', 'replace').replace('\r', ' ').replace('\n', ' / ')
                s.samples.append('%.3f%s %s' % (t, '' if dur is None else ' +%.3f' % dur, line[:60]))
        window.end = db
        if unknown:
            break


def find_cluster(src, at, end, limit=8 * 1024 * 1024):
    """the first Cluster element starting at or after at (checked: its first child is a Timecode or a CRC-32)"""
    pos = at
    while pos < min(end, at + limit):
        chunk = src.read(pos, 256 * 1024 + 3)
        i = chunk.find(CLUSTER_MAGIC)
        while i >= 0:
            cand = pos + i
            try:
                size, sl, _ = vint(src, cand + 4, False)
                child, _, _ = vint(src, cand + 4 + sl, True)
                if child in (ID_TIMECODE, 0xBF):
                    return cand
            except (EOFError, ValueError):
                pass
            i = chunk.find(CLUSTER_MAGIC, i + 1)
        if len(chunk) < 4:
            break
        pos += len(chunk) - 3
    return None


def time_at(points, pos):
    """film time of the video at a file position, from (position, time) points sorted by position"""
    if not points:
        return None
    lo, hi = 0, len(points) - 1
    if pos <= points[0][0]:
        return points[0][1]
    if pos >= points[-1][0]:
        return points[-1][1]
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if points[mid][0] <= pos:
            lo = mid
        else:
            hi = mid
    (p0, t0), (p1, t1) = points[lo], points[hi]
    return t0 + (t1 - t0) * (pos - p0) / max(1, p1 - p0)


def placement(stats_placed, points, duration):
    """where a track's text is in the file compared with its time: 'in place', 'at the start', 'at the end',
    'early'/'late' by about N s, or 'scattered'"""
    offsets = []
    for pos, t in stats_placed:
        vt = time_at(points, pos)
        if vt is not None:
            offsets.append(t - vt)
    if not offsets:
        return 'unknown', None
    offsets.sort()
    med = offsets[len(offsets) // 2]
    times = sorted(t for _, t in stats_placed)
    span = times[-1] - times[0] if times else 0
    positions = [time_at(points, p) or 0 for p, _ in stats_placed]
    if duration and span > 0.25 * duration and max(positions) - min(positions) < 0.05 * duration:
        where = sum(positions) / len(positions)
        return ('at the start' if where < 0.5 * duration else 'at the end'), med
    # a block's offset is uncertain by a cluster (a few seconds of film): 10 s is "in place"
    if sum(abs(o) <= 10 for o in offsets) >= 0.9 * len(offsets):
        return 'in place', med
    if abs(med) > 10 and sum(abs(o - med) <= 15 for o in offsets) >= 0.7 * len(offsets):
        return ('early by about %.0f s' % med if med > 0 else 'late by about %.0f s' % -med), med
    return 'scattered (%.0f to %.0f s from their time, median %.0f s)' % (offsets[0], offsets[-1], med), med


def probe(src, ats, n_windows, window_mb):
    budget = int(window_mb * 1024 * 1024)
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
        elif eid == ID_CLUSTER:
            first_cluster = find_cluster(src, max(s0, a - 16), s1, 64)
            break
        if unknown:
            break
    subs = {n: t for n, t in tracks.items() if t.get('type') == 'subtitle'}
    video = [n for n, t in tracks.items() if t.get('type') == 'video']

    cue_points, cue_tracks = [], {}
    sub_cues = {n: [] for n in subs}
    if cues_at is not None:
        for eid, a, b, _ in elements(src, cues_at, min(src.size, cues_at + 64 * 1024 * 1024)):
            if eid != ID_CUES:
                break
            for pid, pa, pb, _ in elements(src, a, b):
                if pid != ID_CUEPOINT:
                    continue
                t = None
                entries = []
                for fid, fa, fb, _ in elements(src, pa, pb):
                    if fid == ID_CUETIME:
                        t = uint(src, fa, fb) * tc_scale / 1e9
                    elif fid == ID_CUETRACKPOSITIONS:
                        trk = pos = None
                        for gid, ga, gb, _ in elements(src, fa, fb):
                            if gid == ID_CUETRACK:
                                trk = uint(src, ga, gb)
                            elif gid == ID_CUECLUSTERPOSITION:
                                pos = s0 + uint(src, ga, gb)
                        if trk is not None and pos is not None:
                            entries.append((trk, pos))
                for trk, pos in entries:
                    cue_tracks[trk] = cue_tracks.get(trk, 0) + 1
                    if t is None:
                        continue
                    if trk in video or not video:
                        cue_points.append((t, pos))
                    if trk in sub_cues:
                        sub_cues[trk].append((pos, t))
            break
    cue_points.sort()

    stats = {n: SubStats() for n in subs}
    windows = []

    def window(label, pos):
        w = Window(label, pos)
        windows.append(w)
        if pos is not None:
            scan(src, w, pos, s1, budget, tc_scale, tracks, subs, stats)
        return w

    if first_cluster is not None:
        window('start', first_cluster)
    for t in ats:
        cands = [p for ct, p in cue_points if ct <= t]
        window('%.1f s' % t, cands[-1] if cands else None)
    if first_cluster is not None:
        span = s1 - first_cluster
        for i in range(1, n_windows + 1):
            pos = find_cluster(src, first_cluster + span * i // (n_windows + 1), s1)
            if pos is not None and not any(w.start is not None and w.start <= pos < w.end for w in windows):
                window('%d%% of the file' % round(100 * i / (n_windows + 1)), pos)
        tail = find_cluster(src, max(first_cluster, s1 - budget), s1)
        if tail is not None and not any(w.start is not None and w.start <= tail < w.end for w in windows):
            window('end', tail)

    # file position -> film time of the video: Cues, completed by the video blocks met
    points = sorted({(p, t) for t, p in cue_points} | {pt for w in windows for pt in w.video_times})
    duration = info.get('duration_s')

    declared = set(tracks)
    undeclared = {}
    malformed = 0
    for w in windows:
        malformed += w.malformed
        for tnum, n in w.blocks.items():
            if tnum not in declared:
                undeclared[tnum] = undeclared.get(tnum, 0) + n

    verdicts, findings = {}, []
    for n, t in subs.items():
        s = stats[n]
        label = 'track %d (%s %s%s)' % (n, t.get('codec', '?'), t.get('language', ''),
                                        (" '" + t['name'] + "'") if t.get('name') else '')
        for enc in t['encodings']:
            findings.append('%s: content encoding %s%s' % (
                label, encoding_name(enc), ': encrypted, no player can read it' if encoding_name(enc) == 'encrypted'
                else ' (mpv 0.34.1 reads it)'))
        if not t.get('enabled', 1):
            findings.append('%s: marked not enabled (FlagEnabled 0)' % label)
        where_cues = placement(sub_cues[n], points, duration)[0] if sub_cues[n] else None
        if not s.blocks():
            if undeclared:
                verdicts[n] = 'UNDECLARED: no block carries this track number, but %d blocks carry numbers the ' \
                              'Tracks element does not declare (%s): the file is broken (its tracks were ' \
                              'renumbered); no player reading it in order shows them' % (
                                  sum(undeclared.values()), ', '.join(map(str, sorted(undeclared))))
            elif sub_cues[n]:
                verdicts[n] = 'NOT MET: the Cues list %d entries for this track (stored %s), but no block was in ' \
                              'the places read: read more (--windows/--mb) or at a time the Cues give' % (
                                  len(sub_cues[n]), where_cues)
            else:
                verdicts[n] = 'EMPTY: the track is declared but no subtitle block was met in %d places spread ' \
                              'over the file, and the Cues list none: the file carries no text for it (a broken ' \
                              'source; no player can show it)' % len([w for w in windows if w.start is not None])
            continue
        where, med = placement(s.placed, points, duration)
        if where == 'in place':
            verdicts[n] = 'IN PLACE: %d blocks met, each where its time is in the file: a player reading the ' \
                          'film in order gets them (V7 does)' % s.blocks()
        elif where == 'at the start':
            verdicts[n] = 'AT THE START: all %d blocks met are stored before the film (times %.0f-%.0f s): V7 ' \
                          '(mpv) reads them only when a film is played from its very start; after a resume or a ' \
                          'seek it never meets them' % (s.blocks(), min(t for _, t in s.placed),
                                                        max(t for _, t in s.placed))
        elif where == 'at the end':
            verdicts[n] = 'AT THE END: all %d blocks met are stored after the film: a player reading it in order ' \
                          'meets them only at the end' % s.blocks()
        else:
            verdicts[n] = '%s: %d blocks met, stored %s in the file (ahead of or behind where the film is at that ' \
                          'time): a player reading the film in order gets each line at the wrong moment, ' \
                          'and none after a resume until it reaches them' % (
                              where.split()[0].upper(), s.blocks(), where)
        if s.nokey():
            findings.append('%s: %d of %d blocks not marked keyframe (NG23 handles them)' % (label, s.nokey(),
                                                                                         s.blocks()))
        if s.laced:
            findings.append('%s: %d laced blocks: mpv drops them ("Subtitles use Matroska lacing")' % (label, s.laced))
        if s.dur_zero:
            findings.append('%s: %d blocks with BlockDuration 0 (NG22 shows them for their reading time)'
                            % (label, s.dur_zero))
        if s.not_utf8:
            findings.append('%s: %d blocks not UTF-8 (NG22 reads them in the track\'s code page)' % (label, s.not_utf8))
        if s.empty:
            findings.append('%s: %d empty blocks' % (label, s.empty))
    if malformed:
        findings.append('%d malformed blocks (header or lace sizes do not fit): mpv skips the rest of their cluster'
                        % malformed)
    if undeclared:
        findings.append('blocks with undeclared track numbers: %s' % ', '.join(
            '%d x%d' % (k, v) for k, v in sorted(undeclared.items())))
    if not subs:
        findings.append('no subtitle track in the file')

    return {
        'size_bytes': src.size, 'read_bytes': src.fetched, 'info': info, 'timecode_scale': tc_scale,
        'tracks': list(tracks.values()), 'cue_points': len(cue_points), 'cue_entries_per_track': cue_tracks,
        'windows': [w.as_dict() for w in windows],
        'subtitles': {n: {'blocks': stats[n].blocks(), 'not_keyframe': stats[n].nokey(), 'laced': stats[n].laced,
                          'duration_zero': stats[n].dur_zero, 'not_utf8': stats[n].not_utf8,
                          'first_lines': stats[n].samples} for n in subs},
        'verdicts': verdicts, 'findings': findings,
    }


def report(r):
    out = []
    info = r['info']
    out.append('file: %.1f MB, read %.1f MB; muxing app %r, writing app %r; duration %s s' % (
        r['size_bytes'] / 1e6, r['read_bytes'] / 1e6, info.get('muxing_app'), info.get('writing_app'),
        info.get('duration_s')))
    for t in r['tracks']:
        out.append('  track %d: %-8s %-16s %-4s %s%s%s%s' % (
            t['number'], t.get('type', '?'), t.get('codec', '?'), t.get('language', ''),
            (repr(t['name']) + ' ') if t.get('name') else '', 'lacing allowed ' if t.get('lacing') else '',
            'not enabled ' if not t.get('enabled', 1) else '',
            ('encodings ' + ','.join(encoding_name(e) for e in t['encodings'])) if t['encodings'] else ''))
    out.append('cues: %d points for the video; entries per track %s' % (r['cue_points'], r['cue_entries_per_track']))
    for w in r['windows']:
        if w['byte'] is None:
            out.append('  read from %s: no cue at or before it' % w['from'])
            continue
        out.append('  read from %-17s %6.1f MB in: %3d clusters, %s .. %s s; blocks per track %s%s' % (
            w['from'], w['byte'] / 1e6, w['clusters'],
            'None' if w['first_cluster_s'] is None else '%.1f' % w['first_cluster_s'],
            'None' if w['last_cluster_s'] is None else '%.1f' % w['last_cluster_s'],
            dict(sorted(w['blocks_per_track'].items())),
            '; %d malformed' % w['malformed_blocks'] if w['malformed_blocks'] else ''))
    for n, s in r['subtitles'].items():
        out.append('subtitle track %d: %d blocks met' % (n, s['blocks']))
        for line in s['first_lines']:
            out.append('    ' + line)
    out.append('VERDICT:')
    for n, v in r['verdicts'].items():
        out.append('  track %d: %s' % (n, v))
    out.append('other findings:')
    for f in r['findings'] or ['none']:
        out.append('  - ' + f)
    return '\n'.join(out)


def xtream_url(movie_id, ext):
    server = os.environ.get('V7_PROBE_SERVER') or input('Provider address as in V7 (e.g. http://host:port): ')
    user = os.environ.get('V7_PROBE_USER') or input('User name: ')
    password = os.environ.get('V7_PROBE_PASSWORD') or getpass.getpass('Password (not shown): ')
    server = server.strip().rstrip('/')
    if not server.startswith(('http://', 'https://')):
        server = 'http://' + server
    SECRETS.extend([server, server.split('://', 1)[1], user.strip(), password])
    return '%s/movie/%s/%s/%s.%s' % (server, user.strip(), password, movie_id, ext)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('source', nargs='?')
    ap.add_argument('--xtream', metavar='MOVIE_ID')
    ap.add_argument('--ext', default='mkv')
    ap.add_argument('--at', type=float, action='append', default=[])
    ap.add_argument('--windows', type=int, default=20)
    ap.add_argument('--mb', type=float, default=6)
    ap.add_argument('--out')
    ap.add_argument('--json', action='store_true')
    args = ap.parse_args()
    if bool(args.source) == bool(args.xtream):
        ap.error('give a file or URL, or --xtream <movie id>')
    where = xtream_url(args.xtream, args.ext) if args.xtream else args.source
    if where.startswith(('http://', 'https://')):
        SECRETS.append(where)
    try:
        r = probe(Source(where), args.at, args.windows, args.mb)
    except urllib.error.HTTPError as e:
        raise SystemExit('the server answered HTTP %d (%s)' % (e.code, scrub(str(e.reason))))
    except urllib.error.URLError as e:
        raise SystemExit('could not reach the server: %s' % scrub(str(e.reason)))
    except (OSError, ValueError) as e:
        raise SystemExit('failed: %s' % scrub(str(e)))
    if args.xtream:
        r['source'] = 'Xtream movie %s.%s' % (args.xtream, args.ext)
    text_out = json.dumps(r, indent=1, ensure_ascii=False) if args.json else report(r)
    text_out = scrub(text_out)
    print(text_out)
    if args.out:
        with open(args.out, 'w', encoding='utf-8') as f:
            f.write(text_out + '\n')


if __name__ == '__main__':
    main()
