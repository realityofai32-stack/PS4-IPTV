#!/usr/bin/env python3
"""V7 Player 1.0.0 launch material: the Motion Smoothing comparison video (24 FPS film vs 60 FPS).

Usage: compose_motion_video.py <workdir> <outdir>
<workdir>/shots/<name>/{off,on}.y4m come from render_shots.sh (V7 Player's own engine, 60000/1001). Both sides of every
shot are the same refreshes of the same film at the same speed: off = the film frame a 59.94 Hz screen shows with
Motion Smoothing off, on = V7 Player's output. The panels are composited in YUV 4:2:0 at 1:1 (no scaling, no colour
conversion) and only the frame around them is drawn here (Pillow, Inter 4.1 from scripts/marketing/fonts).

Writes <outdir>/V7-Motion-Smoothing-24-vs-60-2160p60.mp4 (YouTube master), ...-1080p60.mp4 (GitHub / Patreon) and the
overlay PNGs."""
import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..'))
import make_launch_graphics as g  # noqa: E402  (palette, fonts, icons)
from PIL import Image, ImageDraw  # noqa: E402

W, H = 3840, 2160
PANEL_TOP, PANEL_H = 540, 1080
RATE = '60000/1001'
# RGB pictures to the panels' YUV (BT.709, limited range), not FFmpeg's BT.601 default
YUV = 'scale=out_color_matrix=bt709:out_range=tv'

FILMS = {
    'bbb': 'Big Buck Bunny  ·  © 2008 Blender Foundation  ·  peach.blender.org  ·  CC BY 3.0',
    'tos': 'Tears of Steel  ·  © 2012 Blender Foundation  ·  mango.blender.org  ·  CC BY 3.0',
    'sintel': 'Sintel  ·  © 2010 Blender Foundation  ·  durian.blender.org  ·  CC BY 3.0',
}
SHOTS = [('bbb-meadow', 'bbb'), ('tos-walk', 'tos'), ('tos-orbit', 'tos'), ('bbb-bunny', 'bbb'),
         ('sintel-dragon', 'sintel'), ('sintel-desert', 'sintel')]
INTRO_S, OUTRO_S = 3.0, 6.0

DISCLAIMER = [
    'Rendered on a PC by V7 Player 1.0.0’s own motion-smoothing code. On the PS4 the same calculation runs on the '
    'graphics processor and draws identical frames. Not a recording of a PS4.',
    'Left: each film frame held for as long as a 60 Hz TV shows it.  Right: the frames V7 Player generates in between. '
    '59.94 frames a second, as the PS4 sends to a TV.',
]


def tracked(d, xy, text, fnt, fill, spacing):
    x, y = xy
    for ch in text:
        d.text((x, y), ch, font=fnt, fill=fill)
        x += d.textlength(ch, font=fnt) + spacing
    return x


def tracked_width(d, text, fnt, spacing):
    return sum(d.textlength(ch, font=fnt) + spacing for ch in text) - spacing


def gold_rule(d, x0, x1, y, width=3):
    d.line((x0, y, x1, y), fill=g.GOLD[1], width=width)


def frame_overlay(path):
    im = Image.new('RGBA', (W, H), g.BG + (255,))
    d = ImageDraw.Draw(im)
    # the panels: fully transparent, so their pixels are never touched
    d.rectangle((0, PANEL_TOP, W - 1, PANEL_TOP + PANEL_H - 1), fill=(0, 0, 0, 0))
    # header
    tracked(d, (120, 150), 'V7 PLAYER PREMIUM', g.font('semibold', 40), g.GOLD[0], 10)
    base = Image.new('RGB', (W, H))
    g.gradient_text(base, (114, 205), 'Motion Smoothing', g.font('display', 170), g.SILVER)
    mask = Image.new('L', (W, H), 0)
    ImageDraw.Draw(mask).text((114, 205), 'Motion Smoothing', font=g.font('display', 170), fill=255)
    im.paste(base, (0, 0), mask)
    sub = g.font('medium', 52)
    line = 'The same film, frame for frame, at the same speed'
    d.text((W - 120 - d.textlength(line, font=sub), 268), line, font=sub, fill=g.MUTED)
    # panel labels
    lab, rate = g.font('semibold', 46), g.font('medium', 46)
    x = tracked(d, (120, 452), 'ORIGINAL', lab, g.TEXT, 6)
    d.text((x + 26, 452), '24 FPS film', font=rate, fill=g.MUTED)
    d.ellipse((1920 + 120, 466, 1920 + 120 + 26, 492), fill=g.GOLD[1])
    x = tracked(d, (1920 + 170, 452), 'V7 MOTION SMOOTHING', lab, g.GOLD[0], 6)
    d.text((x + 26, 452), '60 FPS', font=rate, fill=g.MUTED)
    gold_rule(d, 1920 + 120, 1920 + 1800, 528, 4)
    d.line((120, 528, 1800, 528), fill=(70, 74, 82), width=4)
    # divider between the panels (2 px of each side)
    d.rectangle((1918, PANEL_TOP, 1921, PANEL_TOP + PANEL_H - 1), fill=g.BG + (255,))
    # footer: notes (the film credit is its own overlay)
    small = g.font('medium', 34)
    for i, t in enumerate(DISCLAIMER):
        d.text((120, 1850 + i * 56), t, font=small, fill=(118, 123, 131))
    ic = g.icon(True, 120)
    im.paste(ic, (W - 120 - 120, 1680), ic)
    d.text((W - 120 - 120 - 30 - d.textlength('V7 Player Premium', font=g.font('semibold', 46)), 1694),
           'V7 Player Premium', font=g.font('semibold', 46), fill=g.TEXT)
    d.text((W - 120 - 120 - 30 - d.textlength('for jailbroken PS4', font=g.font('medium', 34)), 1754),
           'for jailbroken PS4', font=g.font('medium', 34), fill=g.MUTED)
    im.save(path)


def credit_overlay(path, text):
    im = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.text((120, 1690), 'FILM', font=g.font('semibold', 34), fill=g.GOLD[1])
    d.text((120, 1736), text, font=g.font('medium', 42), fill=g.TEXT)
    im.save(path)


def card(path, outro):
    im = g.canvas(W, H, (60, 52, 36), (0.5, 0.45), 0.30)
    d = ImageDraw.Draw(im)
    ic = g.icon(True, 300)
    if not outro:
        im.paste(ic, ((W - 300) // 2, 520), ic)
        t = 'V7 PLAYER PREMIUM'
        f = g.font('semibold', 52)
        tracked(d, ((W - tracked_width(d, t, f, 14)) // 2, 900), t, f, g.GOLD[0], 14)
        f = g.font('display', 230)
        t = 'Motion Smoothing'
        g.gradient_text(im, ((W - d.textlength(t, font=f)) // 2, 990), t, f, g.SILVER)
        f = g.font('medium', 64)
        t = '24 FPS films at 60 FPS on your PS4'
        d.text(((W - d.textlength(t, font=f)) // 2, 1250), t, font=f, fill=g.TEXT)
        gold_rule(d, W // 2 - 160, W // 2 + 160, 1380, 4)
        f = g.font('medium', 40)
        t = 'Side by side: the original on the left, V7 Player on the right'
        d.text(((W - d.textlength(t, font=f)) // 2, 1430), t, font=f, fill=g.MUTED)
    else:
        im.paste(ic, ((W - 300) // 2, 300), ic)
        f = g.font('display', 190)
        t = 'V7 Player Premium'
        g.gradient_text(im, ((W - d.textlength(t, font=f)) // 2, 660), t, f, g.GOLD)
        f = g.font('medium', 60)
        t = 'Motion Smoothing  ·  Picture Restoration  ·  Dialogue Enhancement  ·  Night Mode'
        d.text(((W - d.textlength(t, font=f)) // 2, 900), t, font=f, fill=g.TEXT)
        gold_rule(d, W // 2 - 160, W // 2 + 160, 1030, 4)
        f = g.font('semibold', 56)
        t = 'One-time purchase on Patreon  ·  V7 Player Lite is free on GitHub'
        d.text(((W - d.textlength(t, font=f)) // 2, 1080), t, font=f, fill=g.GOLD[0])
        f, y = g.font('medium', 36), 1320
        for t in ['Films: Big Buck Bunny (2008), Sintel (2010), Tears of Steel (2012)  ·  © Blender Foundation  ·  '
                  'Creative Commons Attribution 3.0  ·  blender.org',
                  'Unmodified except for V7 Player’s motion smoothing on the right-hand side. '
                  'V7 Player is not affiliated with or endorsed by the Blender Foundation.',
                  'For homebrew on a jailbroken PS4. PlayStation is a trademark of Sony Interactive Entertainment; '
                  'V7 Player is not affiliated with Sony.']:
            d.text(((W - d.textlength(t, font=f)) // 2, y), t, font=f, fill=(118, 123, 131))
            y += 64
    im.save(path)


LOSSLESS = ['-c:v', 'libx264', '-preset', 'ultrafast', '-qp', '0', '-pix_fmt', 'yuv420p', '-r', RATE]
FINAL = ['-c:v', 'libx264', '-preset', 'slow', '-profile:v', 'high', '-pix_fmt', 'yuv420p', '-g', '30', '-bf', '2',
         '-flags', '+cgop', '-colorspace', 'bt709', '-color_primaries', 'bt709', '-color_trc', 'bt709',
         '-color_range', 'tv', '-movflags', '+faststart', '-r', RATE]


def ff(args):
    subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y'] + args, check=True)


def still(png, seconds, out):
    ff(['-loop', '1', '-framerate', RATE, '-t', str(seconds), '-i', png,
        '-vf', f'{YUV},format=yuv420p,setsar=1'] + LOSSLESS + [out])


def shot_segment(work, ov, name, film, out):
    """one shot: both panels 1:1 in YUV, the frame and the film's credit over everything but the panels"""
    d = os.path.join(work, 'shots', name)
    pad = 'pad=1920:1080:(ow-iw)/2:(oh-ih)/2:color=0x08090B,setsar=1'
    graph = (f'[0:v]{pad}[l];[1:v]{pad}[r];[l][r]hstack=2,pad={W}:{H}:0:{PANEL_TOP}:color=0x08090B[p];'
             f'[2:v]{YUV},format=yuva420p[f];[3:v]{YUV},format=yuva420p[c];'
             f'[p][f]overlay=format=yuv420:shortest=1[q];[q][c]overlay=format=yuv420:shortest=1,setsar=1[v]')
    ff(['-f', 'yuv4mpegpipe', '-i', os.path.join(d, 'off.y4m'), '-f', 'yuv4mpegpipe', '-i', os.path.join(d, 'on.y4m'),
        '-loop', '1', '-framerate', RATE, '-i', os.path.join(ov, 'frame.png'),
        '-loop', '1', '-framerate', RATE, '-i', os.path.join(ov, f'credit-{film}.png'),
        '-filter_complex', graph, '-map', '[v]'] + LOSSLESS + [out])


def main():
    work, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    ov = os.path.join(out, 'overlays')
    seg = os.path.join(work, 'segments')
    os.makedirs(ov, exist_ok=True)
    os.makedirs(seg, exist_ok=True)
    frame_overlay(os.path.join(ov, 'frame.png'))
    for k, t in FILMS.items():
        credit_overlay(os.path.join(ov, f'credit-{k}.png'), t)
    card(os.path.join(ov, 'intro.png'), False)
    card(os.path.join(ov, 'outro.png'), True)

    parts = [os.path.join(seg, '00-intro.mkv')]
    if os.environ.get('REUSE_SEGMENTS') and os.path.exists(os.path.join(seg, 'list.txt')):
        parts = [l.strip()[6:-1] for l in open(os.path.join(seg, 'list.txt'))]
    else:
        make_segments(work, ov, seg, parts)
    finish(seg, parts, out)


def make_segments(work, ov, seg, parts):
    still(os.path.join(ov, 'intro.png'), INTRO_S, parts[0])
    for i, (name, film) in enumerate(SHOTS, 1):
        parts.append(os.path.join(seg, f'{i:02d}-{name}.mkv'))
        shot_segment(work, ov, name, film, parts[-1])
    parts.append(os.path.join(seg, '99-outro.mkv'))
    still(os.path.join(ov, 'outro.png'), OUTRO_S, parts[-1])
    lst = os.path.join(seg, 'list.txt')
    with open(lst, 'w') as f:
        f.writelines(f"file '{os.path.abspath(p)}'\n" for p in parts)



def finish(seg, parts, out):
    lst = os.path.join(seg, 'list.txt')
    master = os.path.join(out, 'V7-Motion-Smoothing-24-vs-60-2160p60.mp4')
    # frames by index (the lossless parts keep millisecond timestamps), BT.709 written into the stream
    tags = 'settb=1001/60000,setpts=N,setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv'
    # YouTube master: high bitrate (YouTube encodes again; its 4K60 upload guide asks for 53-68 Mbit/s at least)
    ff(['-f', 'concat', '-safe', '0', '-i', lst, '-map', '0:v', '-vf', tags, '-crf', '9'] + FINAL + [master])
    small = os.path.join(out, 'V7-Motion-Smoothing-24-vs-60-1080p60.mp4')
    ff(['-f', 'concat', '-safe', '0', '-i', lst, '-map', '0:v', '-vf',
        tags + ',scale=1920:1080:flags=lanczos:out_color_matrix=bt709:in_color_matrix=bt709', '-crf', '15']
       + FINAL + [small])
    print(master)
    print(small)


if __name__ == '__main__':
    main()
