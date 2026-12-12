#!/usr/bin/env python3
"""Focus audit on the real interface: `check <button>` in a script means "this press must visibly move the focus".
A frame before and after every such press is compared:
  a direction   something must LIGHT UP: pixels that take the focus colour (the accent, or the red of a destructive
                button). "Something changed" is not enough: when the next control draws no focus, the previous one
                still loses its own (HW3's Download Season button). A list that scrolled keeps its focused row where it
                was: then the page must have changed a lot and the focus colour must still be there.
  other buttons the frame must change (a check box, a mode, a closed dialog).
The default accent (V7 White since NG16-FIX1) is expected. Usage: focus_audit.py <xtream|stremio> <script> <outdir>"""
import glob, os, subprocess, sys
from PIL import Image, ImageChops

kind, script, out = sys.argv[1:4]
here = os.path.dirname(os.path.abspath(__file__))
os.makedirs(out, exist_ok=True)
for f in glob.glob(os.path.join(out, '*.png')):
    os.remove(f)

def lit(im):
    """a mask of the pixels in the focus colours"""
    out = Image.new('L', im.size, 0)
    # V7 White (NG16-FIX1 default accent: tight, the text is near-white too), the danger red
    # + its muted fill (47, 47, 51): the top navigation's focus is that soft pill, without a ring
    for colour, tolerance in (((226, 229, 234), 6), ((47, 47, 51), 1), ((248, 112, 116), 26)):
        bands = [c.point(lambda v, w=w: 255 if abs(v - w) <= tolerance else 0) for c, w in zip(im.split(), colour)]
        out = ImageChops.lighter(out, ImageChops.darker(ImageChops.darker(bands[0], bands[1]), bands[2]))
    return out

checks, lines, name = [], [], 'start'
for raw in open(script, encoding='utf-8'):
    line = raw.split('#')[0].strip()
    if line.startswith('name '):
        name = line[5:]
    elif line.startswith('check '):
        button = line.split()[1]
        i = len(checks)
        checks.append((name, button))
        lines += [f'shot c{i:03d}a', f'press {button} 1', 'wait 0.7', f'shot c{i:03d}b']
    elif line:
        lines.append(line)
expanded = os.path.join(out, 'expanded.txt')
open(expanded, 'w').write('\n'.join(lines) + '\n')
env = dict(os.environ, PREVIEW_TIMEOUT='500')
r = subprocess.run([os.path.join(here, 'session.sh'), kind, expanded, out], env=env, stdout=subprocess.PIPE,
                   stderr=subprocess.STDOUT, text=True)
if r.returncode:
    print(r.stdout[-3000:])
    sys.exit('the preview failed')
failed = 0
for i, (n, button) in enumerate(checks):
    a, b = (Image.open(os.path.join(out, f'c{i:03d}{x}.png')).convert('RGB') for x in 'ab')
    for im in (a, b):
        im.paste((0, 0, 0), (1700, 40, 1920, 120))          # the clock
    changed = sum(ImageChops.difference(a, b).convert('L').histogram()[24:])
    la, lb = lit(a), lit(b)
    new = sum(ImageChops.subtract(lb, la).histogram()[128:])
    if button in ('up', 'down', 'left', 'right'):
        ok = new >= 100 or (changed > 200000 and sum(lb.histogram()[128:]) >= 150)
    else:
        ok = changed >= 300
    failed += not ok
    print(f"{'ok  ' if ok else 'FAIL'} {n}: {button} ({changed} px changed, {new} newly lit)")
print(f'{len(checks)} focus moves, {failed} without a visible change')
sys.exit(1 if failed else 0)
