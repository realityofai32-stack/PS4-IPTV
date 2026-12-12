#!/usr/bin/env python3
"""1.0.0: puts the owner's console screenshots (PS4 Share button, copied to USB) in place of the PC renderings.

Usage: import_console_screenshots.py <name>=<capture file> [...]
  <name> is one of the README screenshots (docs/screenshots/1.0.0/<name>.jpg), e.g. home=/path/V7_20261212.png.
Each picture is re-encoded from its pixels only, with no metadata (no EXIF, no camera or console data, no comment),
scaled to 1920 x 1080 if it is larger (PS4 Pro), and written as docs/screenshots/1.0.0/<name>.jpg (quality 92).
Afterwards: scripts/marketing/make_launch_graphics.py <new folder> rebuilds the banner and the comparison graphic.
Every picture must be looked at for private data before it is published (docs/release-1.0.0/SCREENSHOTS.md)."""
import os
import sys

from PIL import Image

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
SHOTS = os.path.join(REPO, 'docs', 'screenshots', '1.0.0')
NAMES = ('home', 'livetv', 'movies', 'movie_details', 'livetv_channels', 'stremio_catalog', 'source_selector',
         'playback_options', 'subtitle_style', 'video_enhancement', 'appearance', 'source_types')
STRIPS = ('source_types',)   # a band of the screen, 1920 pixels wide (the owner cropped it)


def main():
    pairs = [a.split('=', 1) for a in sys.argv[1:]]
    if not pairs or any(len(p) != 2 or p[0] not in NAMES for p in pairs):
        sys.exit(__doc__ + '\nnames: ' + ', '.join(NAMES))
    for name, path in pairs:
        src = Image.open(path)
        src.load()
        im = src.convert('RGB')
        if name in STRIPS:
            if im.size[0] != 1920:
                sys.exit(f'{path}: {im.size[0]} pixels wide, expected 1920')
        elif im.size != (1920, 1080):
            if im.size[0] * 9 != im.size[1] * 16 or im.size[0] < 1920:
                sys.exit(f'{path}: {im.size[0]} x {im.size[1]}, expected a 16:9 picture of at least 1920 x 1080')
            im = im.resize((1920, 1080), Image.LANCZOS)
        clean = Image.new('RGB', im.size)   # pixels only: nothing of the source file's metadata is carried over
        clean.paste(im)
        out = os.path.join(SHOTS, name + '.jpg')
        clean.save(out, 'JPEG', quality=92, optimize=True)
        print(f'{name}: {os.path.basename(path)} {src.size[0]}x{src.size[1]} -> {out}')


if __name__ == '__main__':
    main()
