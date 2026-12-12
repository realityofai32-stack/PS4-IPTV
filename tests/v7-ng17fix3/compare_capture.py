#!/usr/bin/env python3
"""NG17-FIX3: a Validation capture (capture/<session>-<step>.y4m + .txt from the report ZIP) against the real pictures.

  compare_capture.py <capture.y4m> <capture.txt> <truth video> <truth fps, e.g. 60000/1001 or 50>

For every made picture and substitute: the truth picture at its media time (exact only when the time falls on a truth
frame: "exact"; otherwise the nearest one, "near", which proves little), Y-PSNR of the picture against it and of the
nearer captured source picture against it (what repeating would show). A made picture below its repeat baseline is
worse than doing nothing. Limits: luma only; a number, not a look (ghosts, flicker and broken thin lines need the frames
themselves: open the .y4m in a player frame by frame); the capture is what the processing handed to mpv, before the
GPU's scaling and the screen (scanout is not seen); the truth file must start at media time 0 like the source.
Needs only ffmpeg.
"""
import math
import subprocess
import sys
from fractions import Fraction


def read_y4m(path):
    data = open(path, 'rb').read()
    head, _, rest = data.partition(b'\n')
    fields = {f[:1]: f[1:] for f in head.split()[1:]}
    w, h = int(fields[b'W']), int(fields[b'H'])
    size = w * h * 3 // 2
    frames, at = [], 0
    while at < len(rest):
        line_end = rest.index(b'\n', at)
        at = line_end + 1
        frames.append(rest[at:at + w * h])   # luma only
        at += size
    return w, h, frames


def read_index(path):
    rows = []
    for line in open(path):
        if line.startswith('#') or not line.strip():
            continue
        p = line.split()
        rows.append({'time': float(p[1]), 'kind': p[2], 'pair': int(p[3]), 'phase': float(p[4])})
    return rows


def truth_frames(video, indices, w, h):
    """luma of the truth video's frames with these indices (decoded in one ffmpeg pass)"""
    if not indices:
        return {}
    wanted = sorted(set(indices))
    expr = '+'.join(f'eq(n\\,{i})' for i in wanted)
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-i', video, '-vf', f"select='{expr}',scale={w}:{h},format=yuv420p,extractplanes=y",
                          '-vsync', '0', '-f', 'rawvideo', '-'], check=True, capture_output=True).stdout
    one = w * h
    return {i: raw[k * one:(k + 1) * one] for k, i in enumerate(wanted) if (k + 1) * one <= len(raw)}


def psnr(a, b):
    if len(a) != len(b) or not a:
        return float('nan')
    se = sum((x - y) * (x - y) for x, y in zip(a, b))
    return float('inf') if se == 0 else 10 * math.log10(255 * 255 * len(a) / se)


def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    w, h, frames = read_y4m(sys.argv[1])
    rows = read_index(sys.argv[2])
    fps = float(Fraction(sys.argv[4]))
    if len(rows) != len(frames):
        sys.exit(f'{len(frames)} frames but {len(rows)} index lines')
    wanted = {}
    for i, r in enumerate(rows):
        if r['kind'] != 'source':
            pos = r['time'] * fps
            wanted[i] = (round(pos), abs(pos - round(pos)) < 0.1)
    truth = truth_frames(sys.argv[3], [n for n, _ in wanted.values()], w, h)
    print('frame  time_s     kind        phase  truth_frame  match  psnr_dB  repeat_dB  verdict')
    worse = 0
    for i, (n, exact) in sorted(wanted.items()):
        r = rows[i]
        sources = [k for k in range(len(rows)) if rows[k]['kind'] == 'source']
        before = [k for k in sources if rows[k]['time'] < r['time']]
        after = [k for k in sources if rows[k]['time'] > r['time']]
        near = (before[-1] if r['phase'] <= 0.5 and before else after[0] if after else before[-1] if before else None)
        t = truth.get(n)
        made = psnr(frames[i], t) if t else float('nan')
        rep = psnr(frames[near], t) if t and near is not None else float('nan')
        verdict = ('-' if not exact or math.isnan(rep) or math.isnan(made) else 'same as repeat' if abs(made - rep) < 0.01
                   else 'WORSE THAN REPEAT' if made < rep else 'better')
        worse += verdict == 'WORSE THAN REPEAT'
        print(f"{i:5d}  {r['time']:9.4f}  {r['kind']:10s}  {r['phase']:5.3f}  {n:11d}  {'exact' if exact else 'near':5s}  "
              f"{made:7.2f}  {rep:9.2f}  {verdict}")
    print(f'{len(wanted)} made/substitute pictures, {worse} worse than repeating the nearer source (exact matches only)')


if __name__ == '__main__':
    main()
