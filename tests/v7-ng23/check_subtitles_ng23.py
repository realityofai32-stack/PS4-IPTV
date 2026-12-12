#!/usr/bin/env python3
# NG23, PC: the subtitle cases NG23's libmpv (scripts/mpv-ps4/demux-v7.patch on top of NG22's sd_ass-v7.patch) fixes,
# in the console's mpv 0.34.1 + FFmpeg 5.0 with V7's options (tests/v7-ng22/test_sub_mpv.cpp), over HTTP like an Xtream
# film: once with NG22's libmpv ("ng22": the checkpoint the console ran) and once with NG23's ("ng23").
#   check_subtitles_ng23.py <ng22 exe> <ng23 exe> <ng22 media dir> <nokey media dir> <log dir>
# <ng22 media dir>: tests/v7-ng22/make_sub_media.sh's films; <nokey media dir>: the same normal film rewritten by
# tests/v7-ng23/sub_variants.py (ng23-nokey-simple.mkv, ng23-nokey-ref.mkv).
import os
import re
import socket
import subprocess
import sys
import time

ng22, ng23, media, nokey, logs = sys.argv[1:6]
here = os.path.dirname(os.path.abspath(__file__))
os.makedirs(logs, exist_ok=True)
failures = 0


def srt(path):
    out = []
    for block in open(path, encoding='utf-8').read().strip().split('\n\n'):
        lines = block.split('\n')
        m = re.match(r'(\d+):(\d+):(\d+),(\d+) --> (\d+):(\d+):(\d+),(\d+)', lines[1])
        g = [int(x) for x in m.groups()]
        out.append((g[0] * 3600 + g[1] * 60 + g[2] + g[3] / 1000, g[4] * 3600 + g[5] * 60 + g[6] + g[7] / 1000,
                    '\n'.join(lines[2:])))
    return out


TUR = srt(os.path.join(media, 'ng22-subs-tur.srt'))
ENG = srt(os.path.join(media, 'ng22-subs-eng.srt'))


class Server:
    def __init__(self, folder, rate=0):
        s = socket.socket()
        s.bind(('127.0.0.1', 0))
        self.port = s.getsockname()[1]
        s.close()
        cmd = [sys.executable, '-I', os.path.join(here, '..', 'v7-ng22', 'serve_range.py'), folder, str(self.port)]
        if rate:
            cmd.append(str(rate))
        self.proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            try:
                socket.create_connection(('127.0.0.1', self.port), 0.1).close()
                return
            except OSError:
                time.sleep(0.05)
        raise RuntimeError('server did not start')

    def url(self, name):
        return 'http://127.0.0.1:%d/%s' % (self.port, name)

    def stop(self):
        self.proc.kill()
        self.proc.wait()


def run(exe, name, url, steps):
    log = os.path.join(logs, name + '.log')
    with open(log, 'w') as f:
        subprocess.run(['timeout', '240', exe, url] + steps, stdout=f, stderr=subprocess.STDOUT, check=False)
    shown, msgs = [], []
    for line in open(log, encoding='utf-8', errors='replace'):
        line = line.rstrip('\n')
        if line.startswith('sub '):
            _, at, *text = line.split(' ', 2)
            shown.append((float(at), text[0] if text else ''))
        elif line.startswith('msg '):
            msgs.append(line)
    return shown, msgs


def one_line(text):
    return text.replace('\n', ' ')


def check(ok, what):
    global failures
    print(('ok   ' if ok else 'FAIL ') + what)
    failures += 0 if ok else 1


def lines_after(shown, cues, a, b, slack=0.6):
    """the cues starting in [a, b) whose exact text was shown within slack s of their start; and all of them"""
    want = [(s, t) for s, e, t in cues if a <= s < b]
    got = [(at, t) for at, t in shown if t != '-']
    return [t for s, t in want if any(abs(at - s) <= slack and gt == one_line(t) for at, gt in got)], want


def stalls_after(name, t):
    out = []
    for line in open(os.path.join(logs, name + '.log'), encoding='utf-8', errors='replace'):
        if line.startswith('stall '):
            _, at, d = line.split()
            if float(at) >= t:
                out.append(float(d))
    return out


# 1. subtitle packets the file does not mark keyframe, then a seek mpv serves from its cache (the JW3 session's
# pattern: resume, play, seek back a few seconds): stock mpv 0.34.1 never shows the track again; NG23 shows every line
srv = Server(nokey)
try:
    for variant in ('nokey-simple', 'nokey-ref'):
        url = srv.url('ng23-%s.mkv' % variant)
        steps = ['opt:speed=2', 'cp:1254', 'start:100', 'sid:1@load', 'seek:104@112', 'end@135']
        for kind, exe in (('ng22', ng22), ('ng23', ng23)):
            shown, msgs = run(exe, '%s-cacheseek-%s' % (variant, kind), url, steps)
            got, want = lines_after([x for x in shown if x[0] >= 112.5], TUR, 113, 134)
            if kind == 'ng22':
                check(not got and want, '%s, cache seek (NG22 libmpv): the failure mode, no line after the seek '
                      '(%d expected, %d shown)' % (variant, len(want), len(got)))
            else:
                check(len(got) == len(want) and want, '%s, cache seek (NG23): every line after the seek (%d of %d)'
                      % (variant, len(got), len(want)))
finally:
    srv.stop()
srv = Server(media)
try:
    # the same film with keyframe-marked subtitles (as most files are): NG23 shows exactly what NG22 shows
    url = srv.url('ng22-subs-normal.mkv')
    steps = ['opt:speed=2', 'cp:1254', 'start:100', 'sid:1@load', 'seek:104@112', 'end@135']
    a, _ = run(ng22, 'normal-cacheseek-ng22', url, steps)
    b, msgs = run(ng23, 'normal-cacheseek-ng23', url, ['keep'] + steps)
    texts = lambda x: [t for _, t in x if t != '-']
    check(texts(a) == texts(b) and len(a) == len(b) and all(abs(x[0] - y[0]) < 0.3 for x, y in zip(a, b)),
          'normal film, cache seek: NG23 (keeping both tracks read) shows exactly what NG22 shows')
    check(any('V7: subtitle stream' in m and '(0 not marked keyframe there)' in m for m in msgs),
          'NG23: what each track carried is in the log when the film closes')
finally:
    srv.stop()


# 2. language changes on a slow stream (1.5 MB/s, the film's bit rate times 4), as V7 runs a film: the track V7
# would choose is selected hidden (NG22's standby), turned on, then English, then Turkish again
slow = Server(media, 1500000)
try:
    url = slow.url('ng22-subs-normal.mkv')
    steps = ['cp:1254', 'opt:sub-visibility=no', 'sid:1@load', 'set:sub-visibility=yes@10', 'sid:2@15.5',
             'sid:1@22', 'end@40']
    shown22, _ = run(ng22, 'switch-ng22', url, steps)
    shown23, msgs = run(ng23, 'switch-ng23', url, ['keep'] + steps)
    s22 = stalls_after('switch-ng22', 15.5)
    s23 = stalls_after('switch-ng23', 15.5)
    check(len(s22) >= 2, 'language changes (NG22): a stall after each (%d stalls, %.2f s)' % (len(s22), sum(s22)))
    check(not s23, 'language changes (NG23): no stall after them (%d, %.2f s)' % (len(s23), sum(s23)))
    got, want = lines_after(shown23, ENG, 15.5, 22)
    check(want and len(got) == len(want), 'NG23: English from the change on (%d of %d)' % (len(got), len(want)))
    # the Turkish line on screen at the change back (it began before 22 s) is shown at once
    on_screen = [t for s, e, t in TUR if s <= 22.0 < e]
    first_after = next(((at, t) for at, t in shown23 if at >= 22.0 and t != '-'), None)
    check(on_screen and first_after and first_after[1] == one_line(on_screen[0]) and first_after[0] < 22.3,
          'NG23: back to Turkish, the line on screen then is shown at once (%s)' % (first_after,))
    got, want = lines_after(shown23, TUR, 22.5, 39)
    check(want and len(got) == len(want), 'NG23: every later Turkish line (%d of %d)' % (len(got), len(want)))
    check(sum('chosen, read already' in m for m in msgs) == 2, 'NG23: both changes used the track read already (log)')
finally:
    slow.stop()

# 3. a track never chosen before, chosen after a minute: the line on screen at that moment is there (its packets
# were read from the start; the decoder starts 10 s before the playing position), and a cache seek after the change
fast = Server(media)
try:
    url = fast.url('ng22-subs-normal.mkv')
    t = next(s for s, e, x in ENG if s > 60) + 0.5   # inside an English line
    steps = ['keep', 'opt:speed=2', 'cp:1254', 'sid:1@load', 'sid:2@%.2f' % t, 'seek:%.2f@%.2f' % (t - 8, t + 6),
             'end@%.2f' % (t + 25)]
    shown, msgs = run(ng23, 'late-choice-ng23', url, steps)
    on_screen = [x for s, e, x in ENG if s <= t < e]
    first_after = next(((at, x) for at, x in shown if at >= t and x != '-'), None)
    check(on_screen and first_after and first_after[1] == one_line(on_screen[0]) and first_after[0] < t + 0.3,
          'NG23: a track first chosen after %.0f s shows the line on screen then (%s)' % (t, first_after))
    after_seek = [x for x in shown if x[0] >= t - 8.2]
    got, want = lines_after([x for x in after_seek if x[0] < t + 25], ENG, t - 8, t + 24)
    check(want and len(got) >= len(want) - 1, 'NG23: after a cache seek back, the chosen track goes on (%d of %d)'
          % (len(got), len(want)))
    # 4. a seek far ahead (outside the cache: mpv reads anew), then a change: still no refresh, lines shown
    steps = ['keep', 'opt:speed=2', 'cp:1254', 'sid:1@load', 'seek:180@8', 'sid:2@190', 'end@215']
    shown, msgs = run(ng23, 'far-seek-ng23', url, steps)
    got, want = lines_after(shown, ENG, 190.5, 214)
    check(want and len(got) == len(want) and any('chosen, read already' in m for m in msgs),
          'NG23: after a seek outside the cache, a change shows every line (%d of %d)' % (len(got), len(want)))
finally:
    fast.stop()

print('%d failures' % failures)
sys.exit(1 if failures else 0)
