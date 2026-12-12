#!/usr/bin/env python3
"""NG22, PC: helpers for make_sub_media.sh.

    sub_media.py srt <out dir> <seconds>        the subtitle texts (a line every 4 - 9 s, 1.5 - 4 s long, as dialogue)
    sub_media.py zerodur <mkv> <track number>   sets that track's BlockDuration values to 0 in place
    sub_media.py check <out dir>                packets and durations per subtitle track of every ng22-subs-*.mkv
"""
import json
import os
import random
import subprocess
import sys

TUR = ['Gitmem gerek.', 'Şimdi değil, İstanbul\'a dönüyoruz.', 'Ağır ol, çocuk.', 'Işıkları söndür!',
       'Böyle olmamalıydı.', 'Güvendiğin kişi o mu?', 'Öğleden sonra buluşalım.', 'Çık dışarı, hemen!']
ENG = ['I have to go.', 'Not now, we are going back to Istanbul.', 'Easy, kid.', 'Turn off the lights!',
       'It should not have been like this.', 'Is he the one you trust?', 'Meet me in the afternoon.', 'Get out, now!']


def stamp(t):
    ms = int(round(t * 1000))
    return '%02d:%02d:%02d,%03d' % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)


def cues(seconds):
    rnd = random.Random(22)
    t, out = 3.0, []
    while t < seconds - 5:
        d = rnd.uniform(1.5, 4.0)
        out.append((t, t + d))
        t += d + rnd.uniform(2.5, 5.0)
    return out


def write_srt(path, lines, times, encoding):
    with open(path, 'wb') as f:
        for i, (a, b) in enumerate(times):
            text = '%s\n%s --> %s\n%s %d\n\n' % (i + 1, stamp(a), stamp(b), lines[i % len(lines)], i + 1)
            f.write(text.encode(encoding))


def ebml_vint(buf, at, keep_marker):
    first = buf[at]
    length = 1
    mask = 0x80
    while length <= 8 and not first & mask:
        mask >>= 1
        length += 1
    value = first if keep_marker else first & (mask - 1)
    for i in range(1, length):
        value = (value << 8) | buf[at + i]
    unknown = not keep_marker and value == (1 << (7 * length)) - 1
    return value, length, unknown


def walk(buf, start, end, visit):
    at = start
    while at < end:
        eid, il, _ = ebml_vint(buf, at, True)
        size, sl, unknown = ebml_vint(buf, at + il, False)
        data = at + il + sl
        stop = end if unknown else min(end, data + size)
        visit(eid, data, stop)
        at = stop


def zerodur(path, track):
    buf = bytearray(open(path, 'rb').read())
    patched = [0]

    def group(eid, data, stop):
        if eid != 0xA0:
            return
        found = {}

        def child(cid, cdata, cstop):
            found[cid] = (cdata, cstop)
        walk(buf, data, stop, child)
        if 0xA1 in found and 0x9B in found:
            tnum, _, _ = ebml_vint(buf, found[0xA1][0], False)
            if tnum == track:
                a, b = found[0x9B]
                buf[a:b] = bytes(b - a)
                patched[0] += 1

    def cluster(eid, data, stop):
        if eid == 0x1F43B675:
            walk(buf, data, stop, group)

    def segment(eid, data, stop):
        if eid == 0x18538067:
            walk(buf, data, stop, cluster)
    walk(buf, 0, len(buf), segment)
    open(path, 'wb').write(buf)
    print('%s: %d blocks of track %d with BlockDuration 0' % (os.path.basename(path), patched[0], track))
    if patched[0] == 0:
        sys.exit('nothing patched')


def check(folder):
    for name in sorted(os.listdir(folder)):
        if not (name.startswith('ng22-subs-') and name.endswith('.mkv')) or name.endswith('base.mkv'):
            continue
        path = os.path.join(folder, name)
        info = json.loads(subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 's', '-show_entries',
                                          'packet=stream_index,pts_time,duration_time', '-of', 'json', path],
                                         check=True, capture_output=True).stdout)
        per = {}
        for p in info.get('packets', []):
            per.setdefault(p['stream_index'], []).append(float(p.get('duration_time', 0) or 0))
        print(name, ' '.join('stream %d: %d packets, %d of 0 s' % (k, len(v), sum(1 for d in v if d == 0))
                             for k, v in sorted(per.items())))


if __name__ == '__main__':
    if sys.argv[1] == 'srt':
        out, seconds = sys.argv[2], float(sys.argv[3])
        times = cues(seconds)
        write_srt(os.path.join(out, 'ng22-subs-tur.srt'), TUR, times, 'utf-8')
        write_srt(os.path.join(out, 'ng22-subs-tur-cp1254.srt'), TUR, times, 'cp1254')
        write_srt(os.path.join(out, 'ng22-subs-eng.srt'), ENG, times, 'utf-8')
        print('%d lines' % len(times))
    elif sys.argv[1] == 'zerodur':
        zerodur(sys.argv[2], int(sys.argv[3]))
    elif sys.argv[1] == 'check':
        check(sys.argv[2])
