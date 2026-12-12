#!/usr/bin/env python3
"""Simulation (not a console measurement): a film at Match screen with the player's scheduling, from real per-pair
costs (pair_times V7_CSV) scaled to the console's measured pair p50.

  sim_match.py <pairs.csv> <scale> [workers=5] [room=7] [fps=23.976] [hz=59.94]

Model: pictures arrive as soon as the lookahead has room (decoding is not the limit); a pair is one job, oldest first;
its pictures are drawn one after another (motion, then per picture: preparation, then pixels). "split": the pixels of a
picture are 4 bands that idle workers take (parts first, as TaskPool::parallel). mpv shows each picture at its time;
when a picture is not ready it waits, and everything after it moves by the wait (as mpv does until it drops). Counts
the waits the ladder counts (> 15 % of a source interval) and 24-picture windows with 6 or more of them.
"""
import csv, heapq, math, sys


def load(path, scale):
    pairs = []
    for row in csv.reader(open(path)):
        motion, cut = float(row[1]) * scale, row[2] == '1'
        pics = [(float(row[i]) * scale, float(row[i + 1]) * scale) for i in range(3, len(row), 2)]
        pairs.append((motion, cut, pics))
    return pairs


def simulate(pairs, split, workers=5, room=7, fps=24000 / 1001, hz=60000 / 1001, step=0.25):
    n = len(pairs)
    interval = 1000 / fps
    # output times (ms of media) of each pair's pictures at Match: the grid of the screen inside [i, i+1) intervals
    outs = []
    for i in range(n):
        t0, t1 = i * interval, (i + 1) * interval
        k0 = math.ceil(t0 * hz / 1000 - 1e-9)
        times = []
        k = k0
        while k * 1000 / hz < t1 - 1e-9:
            times.append(k * 1000 / hz)
            k += 1
        outs.append(times)
    ready = [[None] * len(o) for o in outs]   # wall time each picture (index 0 = the source itself) is ready
    # state of the simulation
    clock = 0.0
    offset = 200.0           # wall = media + offset (mpv starts once the first pictures are there)
    posted = 0               # pairs handed to the pool
    queue = []               # (pair) waiting for a worker
    busy = [None] * workers  # (kind, data, remaining)
    bands = []               # (pair, picture, remaining band count) parts waiting
    progress = {}            # pair -> state: [phase, picture index, bands outstanding]
    shown_group = -1
    pending_wait = 0.0       # of the group mpv is waiting for
    stalls = []
    # a worker's job: ('pair', i) walks: motion -> for each output j: prep -> pixels (serial or split)
    def plan(i):
        motion, cut, pics = pairs[i]
        ops = [('motion', motion)]
        if not cut:
            for j in range(len(outs[i])):
                prep, pix = pics[j] if j < len(pics) else pics[-1] if pics else (0, 0)
                ops.append(('prep', prep))
                ops.append(('pix', pix, j))
        return ops
    state = {}
    while shown_group < n - 1:
        # post pairs while there is room: groups queued = posted - shown_group - 1 (+1 held)
        while posted < n and posted - shown_group < room:
            state[posted] = {'ops': plan(posted), 'at': 0, 'left': None, 'bands': 0}
            queue.append(posted)
            posted += 1
        # free workers take band parts first, then the oldest pair
        for w in range(workers):
            if busy[w] is None:
                if bands:
                    pi, j, dur = bands.pop(0)
                    busy[w] = ['band', (pi, j), dur]
                elif queue:
                    pi = queue.pop(0)
                    busy[w] = ['pair', pi, None]
        # advance every worker by one step
        for w in range(workers):
            job = busy[w]
            if job is None:
                continue
            if job[0] == 'band':
                job[2] -= step
                if job[2] <= 0:
                    pi, j = job[1]
                    state[pi]['bands'] -= 1
                    busy[w] = None
                continue
            pi = job[1]
            st = state[pi]
            ops = st['ops']
            if st['at'] >= len(ops):
                busy[w] = None
                continue
            op = ops[st['at']]
            if st['left'] is None:
                if op[0] == 'pix' and split and op[1] > 0:
                    part = op[1] / 4 + 0.05
                    for _ in range(3):
                        bands.append((pi, op[2], part))
                    st['bands'] = 3
                    st['left'] = part   # this worker's own band
                    st['waitbands'] = True
                else:
                    st['left'] = op[1]
                    st['waitbands'] = False
            if st['left'] > 0:
                st['left'] -= step
                if st['left'] > 0:
                    continue
            if st.get('waitbands') and st['bands'] > 0:
                # the calling thread takes bands nobody started
                mine = [b for b in bands if b[0] == pi]
                if mine:
                    bands.remove(mine[0])
                    st['bands'] -= 1
                    st['left'] = mine[0][2]
                continue
            if op[0] == 'pix':
                ready[pi][op[2]] = clock
            st['at'] += 1
            st['left'] = None
            if st['at'] >= len(ops):
                for j in range(len(outs[pi])):
                    if ready[pi][j] is None:
                        ready[pi][j] = clock   # a cut: the source picture stands in when the pair is done
                busy[w] = None
        clock += step
        # mpv shows pictures in order: the next one due
        g = shown_group + 1
        if g < n:
            done = all(r is not None for r in ready[g])
            due_first = outs[g][0] + offset if outs[g] else g * interval + offset
            if clock >= due_first:
                # each picture of the group: if not ready at its time, mpv waits
                waited = 0.0
                for j, t in enumerate(outs[g]):
                    due = t + offset
                    r = ready[g][j]
                    if r is None or r > due:
                        if r is None:
                            break
                        waited += r - due
                        offset += r - due
                else:
                    stalls.append(waited + pending_wait)
                    pending_wait = 0.0
                    shown_group = g
                    continue
                # not complete yet: wait (time passes, offset grows by the step)
                offset += step
                pending_wait += step
    noticeable = [s > max(2, 0.15 * interval) for s in stalls]
    windows = 0
    i = 0
    while i + 24 <= len(noticeable):
        if sum(noticeable[i:i + 24]) >= 6:
            windows += 1
            i += 24
        else:
            i += 1
    total = sum(stalls)
    return sum(noticeable), windows, total, max(stalls) if stalls else 0


def main():
    path, scale = sys.argv[1], float(sys.argv[2])
    workers = int(sys.argv[3]) if len(sys.argv) > 3 else 5
    room = int(sys.argv[4]) if len(sys.argv) > 4 else 7
    pairs = load(path, scale)
    for split in (False, True):
        n, windows, total, worst = simulate(pairs, split, workers, room)
        print(f"{'split' if split else 'one worker'}: {n} noticeable waits, {windows} step-down windows, "
              f"mpv waited {total:.0f} ms in all (worst {worst:.0f} ms); scale {scale}, {workers} workers, room {room}")


main()
