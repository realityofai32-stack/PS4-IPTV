#!/usr/bin/env python3
"""1.0.0: the owner's console screenshots (release-screenshots/, never committed) made publishable.

Usage: redact_console_screenshots.py <release-screenshots folder> <new output folder>

The screenshots show the owner's own Stremio catalogue: posters, episode stills and a film frame of third-party works
that V7 Player has no rights to. Each of them is blurred until it is a soft colour field (nothing of the artwork or of
a face can be recognised); V7 Player's own interface, the texts and the layout stay as captured. Nothing is added or
replaced. Pictures that cannot be cleaned that way are not used: commercial TV channels and a live broadcast, a film
download (docs/release-1.0.0/SCREENSHOTS.md). The rectangles are measured on 1920 x 1080 captures.
Output: <name>.png per picture (lossless; import_console_screenshots.py re-encodes them without metadata) and
check-<name>.png with every blurred rectangle outlined, for review."""
import os
import sys

from PIL import Image, ImageDraw, ImageFilter

# (capture time in the file name, README name, [rectangles: x0, y0, x1, y1, corner radius, blur radius]); the source
# types strip (no artwork) and the playback options (a film frame) are handled below
POSTER, STILL, FRAME = 10, 6, 0


def grid(xs, ys, radius=POSTER):
    return [(x0, y0, x1, y1, radius, 36) for (y0, y1) in ys for (x0, x1) in xs]


S = 4 / 3   # the rectangles below were measured on 1440 x 810 copies


def scaled(rects):
    return [(round(x0 * S), round(y0 * S), round(x1 * S), round(y1 * S), r, b) for (x0, y0, x1, y1, r, b) in rects]


CONTINUE = [(72, 557, 173, 705, POSTER, 30), (733, 557, 834, 705, POSTER, 30)]
PICTURES = [
    ('20261211224540', 'home', scaled([(960, 139, 1183, 470, POSTER, 40)] + CONTINUE)),
    ('20261211224615', 'movie_details', scaled([(71, 127, 214, 339, POSTER, 36)]
                                               + [(82, y, 179, y + 55, STILL, 24) for y in (431, 503, 575, 647)])),
    ('20261211230514', 'source_selector', scaled(CONTINUE)),
    ('20261211231956', 'stremio_catalog', scaled(
        [(69, 259, 253, 535, POSTER, 40)]   # inside the focus ring (kept)
        + grid([(268, 445), (465, 642), (661, 838), (858, 1035), (1054, 1231), (1251, 1428)], [(264, 529)])
        + grid([(72, 249), (268, 445), (465, 642), (661, 838), (858, 1035), (1054, 1231), (1251, 1428)], [(606, 724)]))),
    ('20261211232118', 'movies', scaled(grid(
        [(346, 471), (493, 618), (640, 765), (787, 911), (934, 1058), (1080, 1205), (1227, 1351)],
        [(165, 352), (431, 618), (697, 728)]))),
    ('20261211232446', 'video_enhancement', []),
    ('20261211230416', 'appearance', []),
]
# withdrawn before publication: they show what the developer watched (Continue Watching, resume points, a paused
# film). Kept here so that the measured areas stay on record; not written.
WITHDRAWN = {'home', 'movie_details', 'source_selector', 'playback_options'}
# the playback options over a film frame: the whole picture is blurred, then V7's own controls are put back
FRAME_SHOT = ('20261211231003', 'playback_options')
FRAME_AREA = (0, 105, 1440, 705)
FRAME_PANEL = (903, 309, 1369, 591)   # the options panel: opaque, put back whole (rounded)
# the texts, buttons and the seek bar over the picture: only their bright pixels are put back
FRAME_TEXT = [(62, 652, 492, 728), (618, 656, 828, 720), (1096, 664, 1372, 738), (66, 596, 122, 618),
              (1296, 596, 1372, 618), (66, 624, 1374, 640)]
FRAME_TRACK = (96, 841, 1824, 847)   # 1920 x 1080 pixels
FRAME_DISC = (960, 916, 40)


def blur_rect(im, rect):
    x0, y0, x1, y1, radius, strength = rect
    region = im.crop((x0, y0, x1, y1))
    # a strong blur of a small, flattened copy: colour fields only (no detail survives the downscale)
    w, h = region.size
    small = region.resize((max(1, w // 12), max(1, h // 12)), Image.BILINEAR)
    soft = small.resize((w, h), Image.BICUBIC).filter(ImageFilter.GaussianBlur(strength / 3))
    mask = Image.new('L', (w, h), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, w - 1, h - 1), radius=radius, fill=255)
    im.paste(soft, (x0, y0), mask)


def find(folder, stamp):
    for name in os.listdir(folder):
        if stamp in name and name.lower().endswith('.jpg'):
            return os.path.join(folder, name)
    sys.exit(f'no capture {stamp} in {folder}')


def save(im, rects, out, name):
    im.save(os.path.join(out, name + '.png'), optimize=True)
    check = im.copy()
    d = ImageDraw.Draw(check)
    for (x0, y0, x1, y1, *_rest) in rects:
        d.rectangle((x0, y0, x1, y1), outline=(255, 64, 64), width=2)
    check.save(os.path.join(out, 'check-' + name + '.png'), optimize=True)
    print(f'{name}: {len(rects)} area(s) blurred')


def frame_shot(src, out):
    """the playback options over a film frame: the frame blurred, V7's own controls put back"""
    stamp, name = FRAME_SHOT
    im = Image.open(find(src, stamp)).convert('RGB')
    original = im.copy()
    area = tuple(round(v * S) for v in FRAME_AREA)
    blur_rect(im, area + (0, 48))
    panel = tuple(round(v * S) for v in FRAME_PANEL)
    mask = Image.new('L', (panel[2] - panel[0], panel[3] - panel[1]), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, mask.size[0] - 1, mask.size[1] - 1), radius=14, fill=255)
    im.paste(original.crop(panel), panel[:2], mask)
    for r in FRAME_TEXT:
        r = tuple(round(v * S) for v in r)
        piece = original.crop(r)
        # white text and icons: luminance above 150, widened by a pixel for their anti-aliased edges
        bright = piece.convert('L').point(lambda v: 255 if v > 150 else 0).filter(ImageFilter.MaxFilter(3))
        im.paste(piece, r[:2], bright.filter(ImageFilter.GaussianBlur(0.7)))
    # the seek bar's track (4 rows of grey, measured on the capture) and the play button's disc, whole
    im.paste(original.crop(FRAME_TRACK), FRAME_TRACK[:2])
    cx, cy, radius = FRAME_DISC
    disc = Image.new('L', (2 * radius, 2 * radius), 0)
    ImageDraw.Draw(disc).ellipse((0, 0, 2 * radius - 1, 2 * radius - 1), fill=255)
    im.paste(original.crop((cx - radius, cy - radius, cx + radius, cy + radius)), (cx - radius, cy - radius), disc)
    save(im, [area + (0, 48)], out, name)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, out = sys.argv[1], sys.argv[2]
    if os.path.exists(out):
        sys.exit(f'{out} exists already: nothing is overwritten')
    os.makedirs(out)
    for stamp, name, rects in PICTURES:
        if name in WITHDRAWN:
            continue
        im = Image.open(find(src, stamp)).convert('RGB')
        if im.size != (1920, 1080):
            sys.exit(f'{stamp}: {im.size}, expected 1920 x 1080')
        for r in rects:
            blur_rect(im, r)
        save(im, rects, out, name)
    if FRAME_SHOT[1] not in WITHDRAWN:
        frame_shot(src, out)
    # the source types (a strip of 1920 x 501: the owner cropped it; no artwork in it)
    strip = Image.open(find(src, '20261211224523')).convert('RGB')
    strip.save(os.path.join(out, 'source_types.png'), optimize=True)
    print(f'source_types: {strip.size[0]} x {strip.size[1]}, unchanged')


if __name__ == '__main__':
    main()
