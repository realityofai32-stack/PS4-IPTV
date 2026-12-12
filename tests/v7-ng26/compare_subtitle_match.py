# NG26: compares mpv's frame with the preview's picture for each style and language (run_subtitle_match.sh).
#   compare_subtitle_match.py <out dir> <style>...
# Prints one line per picture and writes <out>/<lang>/<style>-compare.png (mpv | preview | difference x4, cropped to
# the text). Exit 1 if any picture fails the limits below.
import sys
from PIL import Image, ImageChops

MAX_SHARE = 0.005   # of the text area's pixels more than BIG levels apart
BIG = 24
MAX_MEAN = 2.0

out, styles = sys.argv[1], sys.argv[2:]
failed = 0
for lang in ('en', 'tr'):
    for code in styles:
        a = Image.frombytes('RGB', (1920, 1080), open(f'{out}/{lang}/{code}-mpv.rgb', 'rb').read())
        b = Image.frombytes('RGB', (1920, 1080), open(f'{out}/{lang}/{code}-preview.rgb', 'rb').read())
        bg = Image.new('RGB', a.size, a.getpixel((2, 2)))
        # the text area: where either picture differs from the plain background, grown by 8 px
        box = None
        for im in (a, b):
            bb = ImageChops.difference(im, bg).getbbox()
            if bb:
                box = bb if box is None else (min(box[0], bb[0]), min(box[1], bb[1]), max(box[2], bb[2]), max(box[3], bb[3]))
        if box is None:
            print(f'{lang} {code}: nothing drawn by either  FAIL')
            failed += 1
            continue
        box = (max(0, box[0] - 8), max(0, box[1] - 8), min(1920, box[2] + 8), min(1080, box[3] + 8))
        ca, cb = a.crop(box), b.crop(box)
        d = ImageChops.difference(ca, cb)
        px = list(d.getdata())
        n = len(px)
        big = sum(1 for p in px if max(p) > BIG)
        mean = sum(sum(p) for p in px) / (3.0 * n)
        mx = max(max(p) for p in px)
        ok = big / n <= MAX_SHARE and mean < MAX_MEAN
        failed += 0 if ok else 1
        print(f'{lang} {code}: area {box[2] - box[0]}x{box[3] - box[1]} at {box[0]},{box[1]}  mean {mean:.3f}  '
              f'max {mx}  >{BIG}: {100.0 * big / n:.3f} %  {"ok" if ok else "FAIL"}')
        w, h = ca.size
        sheet = Image.new('RGB', (w, h * 3))
        sheet.paste(ca, (0, 0))
        sheet.paste(cb, (0, h))
        sheet.paste(d.point(lambda v: min(255, v * 4)), (0, 2 * h))
        sheet.save(f'{out}/{lang}/{code}-compare.png')
print('subtitle preview vs playback:', 'PASS' if failed == 0 else f'FAIL ({failed})')
sys.exit(1 if failed else 0)
