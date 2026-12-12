#!/usr/bin/env python3
"""Side-by-side crops of interp_eval dumps (V7_DUMP_AT: the same picture for every variant).

visual.py <out.png> <clip> <crop size> <label>=<dump dir> ...   (the first variant chooses the crop: its worst error)
Columns: real picture, each variant, blend; enlarged 2x without smoothing so block edges stay visible."""
import sys
from PIL import Image, ImageDraw


def load(path):
    return Image.open(path).convert("L")


def main():
    out, clip, size = sys.argv[1], sys.argv[2], int(sys.argv[3])
    variants = [a.split("=", 1) for a in sys.argv[4:]]
    err = load(f"{variants[0][1]}/{clip}-err.pgm")
    w, h = err.size
    best, at = -1, (0, 0)
    px = err.load()
    step = 16
    sums = [[0] * (w // step + 1) for _ in range(h // step + 1)]
    for y in range(0, h, 8):
        for x in range(0, w, 8):
            sums[y // step][x // step] += px[x, y]
    cells = size // step
    for cy in range(0, max(1, h // step - cells)):
        for cx in range(0, max(1, w // step - cells)):
            s = sum(sum(row[cx:cx + cells]) for row in sums[cy:cy + cells])
            if s > best:
                best, at = s, (cx * step, cy * step)
    box = (at[0], at[1], at[0] + size, at[1] + size)
    columns = [("real", load(f"{variants[0][1]}/{clip}-real.pgm"))]
    columns += [(label, load(f"{d}/{clip}-out.pgm")) for label, d in variants]
    columns.append(("blend (a+b)/2", load(f"{variants[0][1]}/{clip}-blend.pgm")))
    scale, pad, top = 2, 8, 22
    sheet = Image.new("L", (len(columns) * (size * scale + pad) + pad, size * scale + top + pad), 255)
    draw = ImageDraw.Draw(sheet)
    for i, (label, img) in enumerate(columns):
        x = pad + i * (size * scale + pad)
        sheet.paste(img.crop(box).resize((size * scale, size * scale), Image.NEAREST), (x, top))
        draw.text((x, 5), label, fill=0)
    sheet.save(out)
    print(f"{out}: {clip} crop at {at[0]},{at[1]} size {size}")


if __name__ == "__main__":
    main()
