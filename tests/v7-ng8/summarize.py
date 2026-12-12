#!/usr/bin/env python3
"""NG8: compare interp_eval CSV files (one per variant): per clip and the mean of the differences to the first.
Usage: summarize.py base.csv other.csv ..."""
import csv, sys
COLS = ["name", "w", "h", "step", "pictures", "psnr", "psnr_uv", "ssim", "grid", "broken", "flicker", "shimmer",
        "ghost", "analyse_ms", "render_ms", "blend_psnr", "blend_ssim"]
SHOW = ["psnr", "psnr_uv", "ssim", "grid", "broken", "flicker", "shimmer", "ghost", "analyse_ms", "render_ms"]
def load(p):
    rows = {}
    for r in csv.reader(open(p)):
        d = dict(zip(COLS, r))
        rows[d["name"]] = {k: float(d[k]) for k in SHOW}
    return rows
files = sys.argv[1:]
data = [load(p) for p in files]
names = [n for n in data[0] if all(n in d for d in data)]
print("%-16s %-22s" % ("clip", "variant") + "".join("%9s" % k[:9] for k in SHOW))
for n in names:
    for p, d in zip(files, data):
        print("%-16s %-22s" % (n, p.split("/")[-1][:22]) + "".join("%9.3f" % d[n][k] for k in SHOW))
print("mean difference to %s:" % files[0].split("/")[-1])
for p, d in zip(files[1:], data[1:]):
    print("%-39s" % p.split("/")[-1][:39] + "".join("%+9.3f" % (sum(d[n][k] - data[0][n][k] for n in names) / len(names)) for k in SHOW))
