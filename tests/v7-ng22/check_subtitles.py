#!/usr/bin/env python3
# NG22, PC: the console's subtitle failures as repeatable cases. Plays the films of make_sub_media.sh over HTTP
# (serve_range.py, optionally rate limited) through the console's mpv 0.34.1 + FFmpeg 5.0 with V7's options
# (test_sub_mpv.cpp), once with mpv's own sub/sd_ass.c ("stock") and once with V7's (sd_ass-v7.patch: "v7"), and
# checks what reached the screen: every expected line with its exact text, when, and how long playback stalled.
#   check_subtitles.py <stock exe> <v7 exe> <media dir> <log dir>
import os
import re
import socket
import subprocess
import sys
import time

stock, v7, media, logs = sys.argv[1:5]
# NG23: the harness also prints what mpv says when the file closes ("msg close"), sd_ass.c's summary among it
# ("..., 0 not in UTF-8 (read as Windows-1254)"): the checks below match V7's warnings by their exact text
here = os.path.dirname(os.path.abspath(__file__))
os.makedirs(logs, exist_ok=True)


def srt(path):
    """[(start, end, text)] of an SRT file (UTF-8)"""
    out = []
    for block in open(path, encoding="utf-8").read().strip().split("\n\n"):
        lines = block.split("\n")
        m = re.match(r"(\d+):(\d+):(\d+),(\d+) --> (\d+):(\d+):(\d+),(\d+)", lines[1])
        g = [int(x) for x in m.groups()]
        out.append((g[0] * 3600 + g[1] * 60 + g[2] + g[3] / 1000, g[4] * 3600 + g[5] * 60 + g[6] + g[7] / 1000,
                    "\n".join(lines[2:])))
    return out


TUR = srt(os.path.join(media, "ng22-subs-tur.srt"))
ENG = srt(os.path.join(media, "ng22-subs-eng.srt"))


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Server:
    def __init__(self, rate=0):
        self.port = free_port()
        args = [sys.executable, "-I", os.path.join(here, "serve_range.py"), media, str(self.port)]
        if rate:
            args.append(str(rate))
        self.proc = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", self.port), 0.1).close()
                return
            except OSError:
                time.sleep(0.05)
        raise RuntimeError("server did not start")

    def url(self, name):
        return f"http://127.0.0.1:{self.port}/{name}"

    def stop(self):
        self.proc.kill()
        self.proc.wait()


def run(exe, name, url, steps):
    log = os.path.join(logs, name + ".log")
    with open(log, "w") as f:
        subprocess.run(["timeout", "180", exe, url] + steps, stdout=f, stderr=subprocess.STDOUT, check=False)
    shown = []
    result = {}
    msgs = []
    for line in open(log, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        if line.startswith("sub "):
            _, at, *text = line.split(" ", 2)
            shown.append((float(at), text[0] if text else ""))
        elif line.startswith("#RESULT"):
            result = dict(kv.split("=", 1) for kv in line.split()[1:])
        elif line.startswith("msg "):
            msgs.append(line)
    return shown, result, msgs


failures = 0


def check(ok, what):
    global failures
    print(("ok   " if ok else "FAIL ") + what)
    failures += 0 if ok else 1


def texts(shown):
    """the texts shown, in order ("-" = nothing on screen; the harness prints a text on one line)"""
    return [t for _, t in shown if t != "-"]


def one_line(text):
    return text.replace("\n", " ")


def expected_between(cues, a, b):
    return [t for s, e, t in cues if s >= a and e <= b]


def same_lines(shown, cues, a, b, slack=0.6):
    """the cues fully inside [a, b] not shown with their exact text within slack seconds of their time"""
    got = [(at, t) for at, t in shown if t != "-"]
    return [t for s, e, t in cues if s >= a and e <= b
            and not any(abs(at - s) <= slack and gt == one_line(t) for at, gt in got)]


fast = Server()
try:
    common = ["opt:speed=4"]
    # 1. a well-formed track: V7's decoder shows exactly what mpv's does
    stock_normal, res, _ = run(stock, "normal-stock", fast.url("ng22-subs-normal.mkv"), common + ["sid:1@load", "end@60"])
    missing = same_lines(stock_normal, TUR, 0, 59)
    check(not missing and res.get("end") == "pos", f"normal SubRip (stock): every line on time with its text "
          f"({len(expected_between(TUR, 0, 59))} expected, missing {missing})")
    v7_normal, res, msgs = run(v7, "normal-v7", fast.url("ng22-subs-normal.mkv"), common + ["cp:1254", "sid:1@load", "end@60"])
    check(texts(stock_normal) == texts(v7_normal) and len(stock_normal) == len(v7_normal) and
          all(abs(a[0] - b[0]) < 0.3 for a, b in zip(stock_normal, v7_normal)) and
          not any("V7: lines with no time" in m or "V7: text not in UTF-8" in m for m in msgs),
          "normal SubRip (v7): exactly what mpv shows (same lines, same times), nothing changed")
    # 2. native ASS: untouched
    shown, res, msgs = run(v7, "ass-v7", fast.url("ng22-subs-ass.mkv"), common + ["cp:1254", "sid:1@load", "end@60"])
    check(not same_lines(shown, TUR, 0, 59) and not any("V7: text not in UTF-8" in m for m in msgs),
          "ASS track: shown as mpv shows it, nothing recoded")
    # 3. BlockDuration 0 (the console's silent case): mpv shows nothing, V7 shows every line until the next
    shown, res, msgs = run(stock, "zerodur-stock", fast.url("ng22-subs-zerodur.mkv"), common + ["sid:1@load", "end@60"])
    check(not texts(shown), f"zero-duration track (stock): reproduces the console, nothing shown ({len(texts(shown))})")
    shown, res, msgs = run(v7, "zerodur-v7", fast.url("ng22-subs-zerodur.mkv"), common + ["cp:1254", "sid:1@load", "end@60"])
    missing = same_lines(shown, TUR, 0, 59)
    check(not missing, f"zero-duration track (v7): every line on time with its text (missing {missing})")
    ends = [(shown[i][0], shown[i + 1][0]) for i in range(len(shown) - 1) if shown[i][1] != "-"]
    check(ends and all(1.0 <= b - a <= 7.5 for a, b in ends), "zero-duration track (v7): each line 1.5-7 s, never past the next")
    check(any("V7: lines with no time on screen" in m for m in msgs) and
          any("V7: first line at" in m for m in msgs), "zero-duration track (v7): the log says why and when")
    # 4. Windows-1254 bytes: mojibake with mpv, Turkish letters with V7
    shown, res, _ = run(stock, "cp1254-stock", fast.url("ng22-subs-cp1254.mkv"), common + ["sid:1@load", "end@60"])
    check(texts(shown) and same_lines(shown, TUR, 0, 59), "Windows-1254 track (stock): reproduces the broken letters")
    shown, res, msgs = run(v7, "cp1254-v7", fast.url("ng22-subs-cp1254.mkv"), common + ["cp:1254", "sid:1@load", "end@60"])
    missing = same_lines(shown, TUR, 0, 59)
    check(not missing and any("V7: text not in UTF-8: read as Windows-1254" in m for m in msgs),
          f"Windows-1254 track (v7): exact Turkish text (missing {missing})")
    # 5. English beside it: never recoded (UTF-8 stays as it is whatever the code page)
    shown, res, msgs = run(v7, "eng-v7", fast.url("ng22-subs-cp1254.mkv"), common + ["cp:1252", "sid:2@load", "end@60"])
    check(not same_lines(shown, ENG, 0, 59) and not any("V7: text not in UTF-8" in m for m in msgs),
          "English UTF-8 track next to it: unchanged")
    # 6. a seek into the middle of a line (resume) shows that line
    cue = next(c for c in TUR if c[0] > 100)
    target = round((cue[0] + cue[1]) / 2, 2)
    for kind, exe, f in (("stock", stock, "normal"), ("v7", v7, "zerodur")):
        shown, res, _ = run(exe, f"seek-{f}-{kind}", fast.url(f"ng22-subs-{f}.mkv"),
                            common + ["cp:1254", "sid:1@load", f"seek:{target}@5", f"end@{target + 3}"]
                            if kind == "v7" else common + ["sid:1@load", f"seek:{target}@5", f"end@{target + 3}"])
        after = [t for at, t in shown if at >= target - 0.1 and t != "-"]
        if kind == "v7" and target - cue[0] > 1.5:
            # a zero-duration line is shown for its reading time from its start: the seek may land after it
            check(not after or after[0] != one_line(cue[2]), f"seek into a line ({f}, {kind}): already over")
        else:
            check(bool(after) and after[0] == one_line(cue[2]), f"seek into a line ({f}, {kind}): that line is shown")
finally:
    fast.stop()

# 7. the console's stalls: turning subtitles on while a network film plays (1.5 MB/s, about the film's 2.8 Mbit/s
# times 4). NG21 selected the track (mpv reads ~10 s again); NG22 had it selected and hidden from the start.
slow = Server(1500000)
try:
    shown, res, _ = run(v7, "switch-on-ng21", slow.url("ng22-subs-normal.mkv"), ["sid:1@15.5", "end@30"])
    ng21_stalls = int(res.get("stalls", "0"))
    ng21_stall_s = float(res.get("stall_s", "0"))
    shown, res, _ = run(v7, "switch-on-ng22", slow.url("ng22-subs-normal.mkv"),
                        ["opt:sub-visibility=no", "sid:1@load", "set:sub-visibility=yes@15.5", "end@30"])
    ng22_stalls = int(res.get("stalls", "0"))
    after = [(at, t) for at, t in shown if at >= 15.5]
    check(ng21_stalls >= 2, f"turning on by selecting (NG21): a stall after the switch ({ng21_stalls} stalls, "
          f"{ng21_stall_s:.2f} s)")
    check(ng22_stalls <= 1 and not same_lines(after, TUR, 15.5, 29.5),
          f"turning on a hidden track (NG22): no stall after the start ({ng22_stalls}), every later line shown")
finally:
    slow.stop()

print(f"{failures} failures")
sys.exit(1 if failures else 0)
