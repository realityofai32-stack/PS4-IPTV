#!/usr/bin/env python3
"""NG20-FIX1, PC: the console's colour captures (capture-colour-hlg / -hdr10 / -p3 of the Validation's Captures ZIP)
against colour.cl's processor twin and mpv 0.34.1's own mapping of the very same source pictures.

    check_console_captures.py <folder with the captures' .y4m and .txt> <media folder> <new output folder>

For every converted picture it decodes the same source picture here (FFmpeg's software decoders give the console's
pixels; the picture is the one at the capture's media time) and runs colour_check in its console= mode. It also writes,
for each step, a PNG of the first pair: left as NG20 showed it (only described), right as NG20-FIX1 converts it.
Exit 0 when every converted picture passes.
"""
import pathlib
import re
import subprocess
import sys

REPO = pathlib.Path(__file__).resolve().parents[2]
CASES = {  # step -> (media file, colour_check case, depth)
    "capture-colour-hlg": ("ng20-hlg-film-1080p24.mkv", "hlg", 10),
    "capture-colour-hdr10": ("ng20-hdr10-1000nit-1080p24.mkv", "pq1000", 10),
    "capture-colour-p3": ("ng20-p3-film-1080p24.mkv", "p3", 8),
}
W, H = 1920, 1080


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, **kw)


def frames_of(y4m: pathlib.Path):
    data = y4m.read_bytes()
    head = data[:data.index(b"\n")].decode()
    w = int(re.search(r" W(\d+)", head)[1])
    h = int(re.search(r" H(\d+)", head)[1])
    size = w * h * 3 // 2
    out, at = [], data.index(b"\n") + 1
    while at < len(data):
        assert data[at:at + 6] == b"FRAME\n", "not a plain Y4M stream"
        out.append(data[at + 6:at + 6 + size])
        at += 6 + size
    return w, h, out


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    captures, media, out = (pathlib.Path(a).resolve() for a in sys.argv[1:])
    out.mkdir()
    tool = out / "colour_check"
    run(["g++", "-std=c++17", "-O2", "-I", str(REPO / "src"), "-o", str(tool),
         str(REPO / "tests/v7-ng20fix1/colour_check.cpp")])
    failures = checked = 0
    for step, (file, case, depth) in CASES.items():
        ys = sorted(captures.glob(f"*-{step}.y4m"))
        if not ys:
            print(f"{step}: no capture")
            failures += 1
            continue
        y4m = ys[-1]
        index = [line.split() for line in y4m.with_suffix(".txt").read_text().splitlines() if not line.startswith("#")]
        w, h, pictures = frames_of(y4m)
        assert (w, h) == (W, H) and len(pictures) == len(index), f"{y4m.name}: unexpected size or index"
        rate = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                               "stream=r_frame_rate", "-of", "csv=p=0", str(media / file)],
                              check=True, capture_output=True, text=True).stdout.strip()
        num, den = (int(x) for x in rate.split("/"))
        for (n, time, kind), picture in zip(index, pictures):
            if kind != "converted":
                continue
            frame = round(float(time) * num / den)
            src = out / f"{step}-{frame}.src"
            fmt = "yuv420p10le" if depth > 8 else "yuv420p"
            run(["ffmpeg", "-v", "error", "-nostdin", "-i", str(media / file), "-vf", f"select=eq(n\\,{frame})",
                 "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", fmt, str(src)])
            con = out / f"{step}-{frame}.console.yuv"
            con.write_bytes(picture)
            r = subprocess.run([str(tool), str(src), str(W), str(H), str(depth), "1", case, f"console={con}"],
                               capture_output=True, text=True)
            print(f"{step} picture {n} (media {float(time):.3f} s, source picture {frame}):")
            print("  " + r.stdout.strip().replace("\n", "\n  "))
            checked += 1
            failures += r.returncode != 0
        # the first pair side by side, as the console shows it (BT.709 limited)
        pair = out / f"{step}-pair.y4m"
        pair.write_bytes(y4m.read_bytes()[:y4m.read_bytes().index(b"\n") + 1 + 2 * (6 + W * H * 3 // 2)])
        run(["ffmpeg", "-v", "error", "-nostdin", "-y", "-i", str(pair), "-vf",
             "scale=960:540:in_color_matrix=bt709:in_range=tv,tile=2x1", "-frames:v", "1", str(out / f"{step}-pair.png")])
    print(f"{checked} converted pictures checked, {failures} failed")
    sys.exit(1 if failures or checked == 0 else 0)


if __name__ == "__main__":
    main()
