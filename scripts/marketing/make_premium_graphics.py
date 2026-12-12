#!/usr/bin/env python3
"""V7 Player 1.0.0 launch graphics, second set: what Premium does, shown with genuine results.

Usage: make_premium_graphics.py <art dir> <new output folder>

<art dir> (made by the steps in scripts/marketing/motion-demo/README.md, nothing here is invented):
  orbit-{off,on}-{1..5}.png   five consecutive 59.94 Hz refreshes of Tears of Steel, Motion Smoothing off / on
                              (V7 Player's engine, v7_motion_render)
  restore-{sunset,fog}-{off,on}.png  320x180 crops of one frame: a 2.5 Mbit/s IPTV-style stream, before / after
                              Picture Restoration (V7 Player's engine)
  night-momentary.csv         seconds, momentary loudness (LUFS) with Night Mode off, on
  measurements.json           the measured numbers the pictures quote
  sintel-*.png, tos-bridge.png  film stills used as artwork (Blender Foundation, CC BY 3.0)
Palette, fonts and icons: make_launch_graphics.py (black, silver, gold; Inter 4.1). Needs Pillow."""
import csv
import json
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
import make_launch_graphics as g  # noqa: E402
from PIL import Image, ImageDraw, ImageFilter  # noqa: E402

ART = ''
GOLD_LINE = (184, 145, 63)      # validated against the background (dataviz validator, dark mode)
SILVER_LINE = (111, 132, 163)   # the "before" baseline; both lines are labelled directly
FAINT = (118, 123, 131)
CARD = (16, 17, 20)
RULE = (40, 42, 47)
CREDIT_SINTEL = 'Sintel © Blender Foundation · durian.blender.org · CC BY 3.0'
CREDIT_TOS = 'Tears of Steel © Blender Foundation · mango.blender.org · CC BY 3.0'


def art(name):
    return Image.open(os.path.join(ART, name)).convert('RGB')


def fill(im, w, h, focus=(0.5, 0.5)):
    """scaled to cover w x h, cropped around focus"""
    s = max(w / im.width, h / im.height)
    im = im.resize((round(im.width * s), round(im.height * s)), Image.LANCZOS)
    x = int((im.width - w) * focus[0])
    y = int((im.height - h) * focus[1])
    return im.crop((x, y, x + w, y + h))


def fade(base, still, x0, side='left', width=0.55, strength=1.0):
    """the still on the right part of base, fading into the background towards `side`"""
    w, h = still.size
    mask = Image.new('L', (w, h), 255)
    d = ImageDraw.Draw(mask)
    edge = int(w * width)
    for x in range(edge):
        a = int(255 * (x / edge) ** 1.6 * strength)
        xx = x if side == 'left' else w - 1 - x
        d.line((xx, 0, xx, h), fill=a)
    bottom = Image.linear_gradient('L').resize((w, h))  # 0 at the top, 255 at the bottom
    mask = Image.composite(Image.new('L', (w, h), 0), mask, bottom.point(lambda v: max(0, v - 150) * 2))
    base.paste(still, (x0, 0), mask)


def tracked(d, xy, text, fnt, fill_, spacing):
    x, y = xy
    for ch in text:
        d.text((x, y), ch, font=fnt, fill=fill_)
        x += d.textlength(ch, font=fnt) + spacing
    return x


def credit(d, w, h, text, right=True, size=15):
    f = g.font('medium', size)
    x = w - 24 - d.textlength(text, font=f) if right else 24
    d.text((x, h - 20 - size), text, font=f, fill=FAINT)


def pill(d, xy, text, fnt, gold=True):
    x, y = xy
    tw = d.textlength(text, font=fnt)
    hgt = fnt.size + 18
    d.rounded_rectangle((x, y, x + tw + 36, y + hgt), hgt // 2, fill=(30, 26, 18) if gold else (26, 28, 32),
                        outline=g.GOLD[1] if gold else (80, 84, 92), width=2)
    d.text((x + 18, y + 7), text, font=fnt, fill=g.GOLD[0] if gold else g.TEXT)
    return x + tw + 36


def frame_box(im, img, xy, outline=(46, 49, 55), radius=10):
    fr = g.framed(img, radius, outline)
    im.paste(fr, xy, fr)


BENEFITS = [
    ('Motion Smoothing', '24 FPS films at a fluid 60 FPS',
     'V7 draws the frames in between, on the PS4’s graphics processor'),
    ('Picture Restoration', 'Cleaner low-bitrate streams',
     'Smooths blocking and banding, keeps the real detail'),
    ('Dialogue Enhancement', 'Voices clearer over music',
     'Dialogue 4 to 5 dB further above music and effects'),
    ('Night Mode', 'Loud scenes tamed, quiet ones lifted',
     'The gap between quiet and loud nearly halved'),
]


def banner(out):
    w, h = 1600, 500
    im = g.canvas(w, h)
    still = fill(art('sintel-city.png'), 960, h, (0.45, 0.35))
    fade(im, still, w - 960)
    ic = g.icon(False, 112)
    im.paste(ic, (90, 70), ic)
    d = ImageDraw.Draw(im)
    g.gradient_text(im, (88, 200), 'V7 Player', g.font('display', 112), g.SILVER)
    d.text((92, 338), 'Live TV, films, series and Stremio for jailbroken PS4', font=g.font('semibold', 30), fill=g.TEXT)
    x = pill(d, (92, 396), 'Lite: free', g.font('semibold', 20), gold=False)
    pill(d, (x + 14, 396), 'Premium: 60 FPS Motion Smoothing, Picture Restoration, clearer dialogue',
         g.font('semibold', 20))
    credit(d, w, h, CREDIT_SINTEL)
    im.save(os.path.join(out, 'banner.png'), optimize=True)


def comparison(out):
    w, h = 1600, 940
    im = g.canvas(w, h, (60, 52, 34), (0.75, 0.45), 0.25)
    d = ImageDraw.Draw(im)
    tf = g.font('display', 64)
    t = 'Choose your edition'
    d.text(((w - d.textlength(t, font=tf)) / 2, 40), t, font=tf, fill=g.TEXT)
    # Lite
    x0, y0, x1, y1 = 60, 150, 700, 830
    d.rounded_rectangle((x0, y0, x1, y1), 28, fill=CARD, outline=(70, 73, 80), width=3)
    ic = g.icon(False, 84)
    im.paste(ic, (x0 + 40, y0 + 40), ic)
    d.text((x0 + 146, y0 + 42), 'V7 PLAYER', font=g.font('semibold', 18), fill=g.MUTED)
    g.gradient_text(im, (x0 + 144, y0 + 58), 'Lite', g.font('display', 66), g.SILVER)
    pf = g.font('semibold', 50)
    g.gradient_text(im, (x1 - 44 - d.textlength('Free', font=pf), y0 + 46), 'Free', pf, g.SILVER)
    sf = g.font('medium', 19)
    d.text((x1 - 44 - d.textlength('open source', font=sf), y0 + 108), 'open source', font=sf, fill=g.MUTED)
    d.line((x0 + 40, y0 + 158, x1 - 40, y0 + 158), fill=RULE, width=2)
    d.text((x0 + 44, y0 + 182), 'The complete player', font=g.font('semibold', 26), fill=g.TEXT)
    y = y0 + 236
    for line in g.LITE:
        g.check(d, x0 + 46, y + 5, 19, g.SILVER[1])
        d.text((x0 + 82, y), line, font=g.font('medium', 23), fill=g.TEXT)
        y += 44
    # Premium
    x0, y0, x1, y1 = 740, 150, 1540, 830
    d.rounded_rectangle((x0, y0, x1, y1), 28, fill=CARD, outline=(150, 120, 60), width=3)
    head = fill(art('sintel-hut.png'), x1 - x0 - 6, 170, (0.5, 0.40))
    hm = Image.new('L', head.size, 0)
    ImageDraw.Draw(hm).rounded_rectangle((0, 0, head.width - 1, head.height + 40), 25, fill=255)
    grad = Image.linear_gradient('L').resize(head.size).point(lambda v: int(255 - v * 0.75))
    hm = Image.composite(hm, Image.new('L', head.size, 0), grad)
    dark = Image.new('RGB', head.size, CARD)
    im.paste(Image.blend(dark, head, 0.55), (x0 + 3, y0 + 3), hm)
    ic = g.icon(True, 84)
    im.paste(ic, (x0 + 40, y0 + 40), ic)
    d.text((x0 + 146, y0 + 42), 'V7 PLAYER', font=g.font('semibold', 18), fill=g.GOLD[0])
    g.gradient_text(im, (x0 + 144, y0 + 58), 'Premium', g.font('display', 66), g.GOLD)
    g.gradient_text(im, (x1 - 44 - d.textlength('$9.99', font=pf), y0 + 46), '$9.99', pf, g.GOLD)
    t = 'one-time purchase'
    d.text((x1 - 44 - d.textlength(t, font=sf), y0 + 108), t, font=sf, fill=g.TEXT)
    d.line((x0 + 40, y0 + 158, x1 - 40, y0 + 158), fill=(70, 60, 40), width=2)
    d.text((x0 + 44, y0 + 182), 'Everything in Lite, plus a better picture and sound', font=g.font('semibold', 26),
           fill=g.TEXT)
    y = y0 + 240
    for name, benefit, proof in BENEFITS:
        g.check(d, x0 + 46, y + 8, 24, g.GOLD[1])
        d.text((x0 + 88, y), name, font=g.font('semibold', 30), fill=g.GOLD[0])
        nx = x0 + 88 + d.textlength(name, font=g.font('semibold', 30)) + 16
        d.text((nx, y + 6), benefit, font=g.font('medium', 23), fill=g.TEXT)
        d.text((x0 + 88, y + 44), proof, font=g.font('medium', 20), fill=g.MUTED)
        y += 98
    d.text((x0 + 44, y1 - 58), 'Includes every Premium 1.x update', font=g.font('semibold', 21), fill=g.GOLD[0])
    note = ('Both editions run the same player and share the same data folder. '
            'Lite is free on GitHub; Premium is sold on Patreon.')
    nf = g.font('medium', 22)
    d.text(((w - d.textlength(note, font=nf)) / 2, 858), note, font=nf, fill=g.MUTED)
    credit(d, w, h, 'Premium artwork: ' + CREDIT_SINTEL)
    im.save(os.path.join(out, 'lite-vs-premium.png'), optimize=True)


def patreon_product(out):
    w, h = 1920, 1080
    im = g.canvas(w, h)
    still = fill(art('sintel-hut.png'), 1180, h, (0.55, 0.45))
    fade(im, still, w - 1180, width=0.6)
    d = ImageDraw.Draw(im)
    ic = g.icon(True, 150)
    im.paste(ic, (120, 110), ic)
    tracked(d, (124, 300), 'V7 PLAYER', g.font('semibold', 30), g.GOLD[0], 8)
    g.gradient_text(im, (114, 340), 'Premium', g.font('display', 190), g.GOLD)
    d.text((122, 520), 'A better picture and sound on your PS4', font=g.font('semibold', 40), fill=g.TEXT)
    y = 620
    for name, benefit, _ in BENEFITS:
        g.check(d, 126, y + 10, 28, g.GOLD[1])
        d.text((176, y), name, font=g.font('semibold', 36), fill=g.GOLD[0])
        d.text((176 + d.textlength(name, font=g.font('semibold', 36)) + 20, y + 7), benefit,
               font=g.font('medium', 28), fill=g.TEXT)
        y += 70
    x = pill(d, (122, 930), '$9.99  one-time purchase', g.font('semibold', 28))
    pill(d, (x + 16, 930), 'Every 1.x update included', g.font('semibold', 28), gold=False)
    credit(d, w, h, 'Artwork: ' + CREDIT_SINTEL, size=17)
    im.save(os.path.join(out, 'patreon-product.png'), optimize=True)


def patreon_cover(out):
    w, h = 1600, 400
    im = g.canvas(w, h)
    still = fill(art('sintel-city.png'), 1000, h, (0.45, 0.30))
    fade(im, still, w - 1000)
    d = ImageDraw.Draw(im)
    ic = g.icon(True, 96)
    im.paste(ic, (80, 80), ic)
    g.gradient_text(im, (200, 78), 'V7 Player', g.font('display', 100), g.SILVER)
    d.text((204, 196), 'Media and streaming for jailbroken PS4', font=g.font('semibold', 30), fill=g.TEXT)
    pill(d, (204, 254), 'Premium: 60 FPS Motion Smoothing  ·  Picture Restoration  ·  Dialogue  ·  Night Mode',
         g.font('semibold', 20))
    credit(d, w, h, CREDIT_SINTEL)
    im.save(os.path.join(out, 'patreon-cover.png'), optimize=True)


def feature_head(im, d, kicker, title, sub):
    tracked(d, (80, 60), kicker, g.font('semibold', 22), g.GOLD[0], 6)
    g.gradient_text(im, (76, 92), title, g.font('display', 92), g.SILVER)
    d.text((80, 196), sub, font=g.font('medium', 28), fill=g.MUTED)


def motion(out):
    w, h = 1600, 900
    im = g.canvas(w, h, (60, 52, 34), (0.8, 0.2), 0.18)
    d = ImageDraw.Draw(im)
    feature_head(im, d, 'V7 PLAYER PREMIUM', 'Motion Smoothing',
                 'Five refreshes of a 60 Hz TV, 1/12 of a second of Tears of Steel')
    tw, th, gap, x0 = 222, 185, 16, 330
    rows = [('Original', '24 FPS film', 'off', ['frame 144', 'frame 144', 'frame 145', 'frame 145', 'frame 145']),
            ('V7 Motion Smoothing', '60 FPS', 'on', ['new frame'] * 5)]
    for r, (label, rate, k, tags) in enumerate(rows):
        y = 276 + r * (th + 84)
        gold = k == 'on'
        ly = y + 40
        for part in (['V7 Motion', 'Smoothing'] if gold else [label]):
            d.text((80, ly), part, font=g.font('semibold', 28), fill=g.GOLD[0] if gold else g.TEXT)
            ly += 36
        d.text((80, ly + 4), rate, font=g.font('medium', 24), fill=g.MUTED)
        for i in range(5):
            fr = art(f'orbit-{k}-{i + 1}.png').crop((150, 130, 150 + 780, 130 + 648))
            fr = fr.resize((tw, th), Image.LANCZOS)
            frame_box(im, fr, (x0 + i * (tw + gap), y), (150, 120, 60) if gold else (60, 63, 70))
            tag = tags[i]
            f = g.font('semibold', 19)
            col = g.GOLD[0] if gold else (g.MUTED if i in (1, 3, 4) else g.TEXT)
            if not gold and i in (1, 3, 4):
                tag += ' again'
            d.text((x0 + i * (tw + gap) + (tw - d.textlength(tag, font=f)) / 2, y + th + 10), tag, font=f, fill=col)
    d.text((80, 800), 'Left to right: consecutive refreshes. With Motion Smoothing every refresh shows a new picture; '
                      'without it each film frame repeats two or three times.',
           font=g.font('medium', 21), fill=g.TEXT)
    d.text((80, 836), 'Frames rendered on a PC by V7 Player 1.0.0’s motion engine; the PS4 draws the same frames '
                      'on its graphics processor. Not a PS4 capture.', font=g.font('medium', 16), fill=FAINT)
    credit(d, w, h, CREDIT_TOS)
    im.save(os.path.join(out, 'premium-motion-smoothing.png'), optimize=True)


def restoration(out, m):
    w, h = 1600, 900
    im = g.canvas(w, h, (60, 52, 34), (0.8, 0.2), 0.18)
    d = ImageDraw.Draw(im)
    feature_head(im, d, 'V7 PLAYER PREMIUM', 'Picture Restoration',
                 'Blocking and banding from low-bitrate streams, cleaned up')
    # one pair per row: before | after
    tw, th = 480, 270   # 160 x 90 pixels of the frame at 3x
    for r, (name, label) in enumerate([('sunset', 'Sunset sky'), ('fog', 'Fog over snow')]):
        y = 250 + r * (th + 18)
        for c, (k, tag) in enumerate([('off', 'Stream as received'), ('on', 'Picture Restoration')]):
            fr = art(f'restore-{name}-{k}.png').crop((80, 45, 240, 135)).resize((tw, th), Image.NEAREST)
            x = 80 + c * (tw + 24)
            frame_box(im, fr, (x, y), (150, 120, 60) if k == 'on' else (60, 63, 70))
            pill(d, (x + 14, y + 14), tag, g.font('semibold', 18), gold=(k == 'on'))
    blk = m['restoration']['blocking']
    flat = m['restoration']['flat_share']
    px = 1170
    d.text((px, 280), 'MEASURED', font=g.font('semibold', 20), fill=g.GOLD[0])
    rows = [('Blocking', f"{blk['sunset_h264'][0]:.2f}", f"{blk['sunset_h264'][1]:.2f}", 'sunset, H.264'),
            ('Blocking', f"{blk['hut_mpeg2'][0]:.2f}", f"{blk['hut_mpeg2'][1]:.2f}", 'interior, MPEG-2'),
            ('Banding', f"{flat['sunset_h264'][0]:.2f}", f"{flat['sunset_h264'][1]:.2f}",
             f"master {flat['sunset_h264'][2]:.2f}")]
    y = 320
    for name, a, b, note in rows:
        d.text((px, y), name, font=g.font('semibold', 24), fill=g.TEXT)
        d.text((px, y + 34), a, font=g.font('semibold', 34), fill=(150, 155, 163))
        d.text((px + 80, y + 38), '→', font=g.font('semibold', 30), fill=g.MUTED)
        d.text((px + 118, y + 34), b, font=g.font('semibold', 34), fill=g.GOLD[0])
        d.text((px, y + 80), note, font=g.font('medium', 18), fill=g.MUTED)
        y += 128
    d.text((px, y + 4), 'Film grain and texture', font=g.font('medium', 18), fill=g.TEXT)
    d.text((px, y + 28), 'are kept, nothing is sharpened', font=g.font('medium', 18), fill=g.TEXT)
    d.text((80, 828), '3× zoom of one frame of Sintel, encoded like a crowded IPTV channel (H.264, 2.5 Mbit/s). '
                      'Restored by V7 Player 1.0.0’s own code on a PC; the PS4 draws the same pixels.',
           font=g.font('medium', 17), fill=g.TEXT)
    d.text((80, 856), 'Measured with V7 Player’s own picture analysis, 120 frames each. Banding = share of '
                      'exactly flat smooth areas.', font=g.font('medium', 15), fill=FAINT)
    credit(d, w, h, CREDIT_SINTEL)
    im.save(os.path.join(out, 'premium-picture-restoration.png'), optimize=True)


def dialogue(out, m):
    w, h = 1600, 900
    im = g.canvas(w, h, (60, 52, 34), (0.8, 0.2), 0.18)
    d = ImageDraw.Draw(im)
    feature_head(im, d, 'V7 PLAYER PREMIUM', 'Dialogue Enhancement',
                 'Voices lifted above music and effects, on any TV')
    still = fill(art('sintel-city.png'), 470, 430, (0.45, 0.4))
    frame_box(im, still, (1050, 270), (60, 63, 70), 18)
    dm = m['dialogue']
    scenes = [('Chase, “Get him, Scales!”', dm['centre_above_rest_db']),
              ('Battle', dm['battle_centre_above_rest_db'])]
    # one axis: dB of the dialogue channel above (positive) or below (negative) everything else
    zero_x, scale = 330, 48   # px per dB
    y = 300
    d.text((80, y - 8), 'Dialogue above music and effects, Enhancement off / on', font=g.font('semibold', 26),
           fill=g.TEXT)
    y += 56
    for name, v in scenes:
        d.text((80, y), name, font=g.font('semibold', 22), fill=g.MUTED)
        y += 40
        for k, col, lab in [('off', SILVER_LINE, 'Off'), ('on', GOLD_LINE, 'On')]:
            val = v[k]
            x_end = zero_x + val * scale
            x_a, x_b = sorted((zero_x, x_end))
            d.rounded_rectangle((x_a, y, x_b, y + 34), 4, fill=col)
            d.text((80, y + 2), lab, font=g.font('medium', 21), fill=g.TEXT)
            txt = f'{val:+.1f} dB'
            d.text((max(x_b, zero_x) + 12, y + 2), txt, font=g.font('semibold', 22),
                   fill=g.GOLD[0] if k == 'on' else g.TEXT)
            y += 46
        y += 30
    d.line((zero_x, 400, zero_x, y - 30), fill=(90, 94, 102), width=2)
    d.text((80, 760), 'Films carry dialogue in the centre channel. V7 lifts it 4.5 dB and lowers the surrounds 3 dB '
                      'while mixing 5.1 to stereo; stereo tracks get the speech band lifted.',
           font=g.font('medium', 20), fill=g.TEXT)
    d.text((80, 800), 'Measured (EBU R128) on Sintel’s 5.1 track through V7 Player 1.0.0’s own audio chain, '
                      'run with FFmpeg on a PC. Bars: centre channel minus all other channels.',
           font=g.font('medium', 16), fill=FAINT)
    credit(d, w, h, CREDIT_SINTEL)
    im.save(os.path.join(out, 'premium-dialogue-enhancement.png'), optimize=True)


def night(out, m):
    w, h = 1600, 900
    im = g.canvas(w, h, (60, 52, 34), (0.8, 0.2), 0.18)
    d = ImageDraw.Draw(im)
    feature_head(im, d, 'V7 PLAYER PREMIUM', 'Night Mode', 'Quiet scenes lifted, loud scenes tamed')
    rows = []
    with open(os.path.join(ART, 'night-momentary.csv')) as f:
        for t, a, b in csv.reader(f):
            rows.append((float(t), float(a), float(b)))
    # one-second averages (energy) for a readable line
    def smooth(i):
        out_ = []
        for j in range(0, len(rows) - 9, 5):
            seg = rows[j:j + 10]
            import math
            e = sum(10 ** (r[i] / 10) for r in seg) / len(seg)
            out_.append((seg[5][0], 10 * math.log10(e)))
        return out_
    off, on = smooth(1), smooth(2)
    px0, py0, px1, py1 = 160, 300, 1060, 740
    lo, hi = -50, -5
    t0, t1 = off[0][0], off[-1][0]
    X = lambda t: px0 + (t - t0) / (t1 - t0) * (px1 - px0)
    Y = lambda v: py1 - (max(lo, min(hi, v)) - lo) / (hi - lo) * (py1 - py0)
    for v in range(lo, hi + 1, 10):
        d.line((px0, Y(v), px1, Y(v)), fill=(30, 32, 37), width=1)
        lab = f'{v}'
        d.text((px0 - 16 - d.textlength(lab, font=g.font('medium', 18)), Y(v) - 11), lab,
               font=g.font('medium', 18), fill=g.MUTED)
    d.text((px0 - 60, py0 - 46), 'Loudness (LUFS, 1 s)', font=g.font('medium', 18), fill=g.MUTED)
    for s in range(0, int(t1 - t0) + 1, 10):
        t = t0 + s
        lab = f'{int(t) // 60}:{int(t) % 60:02d}'
        d.text((X(t) - 18, py1 + 12), lab, font=g.font('medium', 18), fill=g.MUTED)
    for series, col in [(off, SILVER_LINE), (on, GOLD_LINE)]:
        pts = [(X(t), Y(v)) for t, v in series]
        d.line(pts, fill=col, width=4, joint='curve')
    # direct labels at the right ends
    d.text((px1 + 14, Y(off[-1][1]) - 30), 'Night Mode off', font=g.font('semibold', 20), fill=g.TEXT)
    d.text((px1 + 14, Y(on[-1][1]) + 6), 'Night Mode on', font=g.font('semibold', 20), fill=g.GOLD[0])
    nm = m['night']
    px = 1300
    d.text((px, 300), 'MEASURED', font=g.font('semibold', 20), fill=g.GOLD[0])
    for i, (name, a, b, unit) in enumerate([('Quiet-to-loud range', nm['loudness_range_lu']['off'],
                                             nm['loudness_range_lu']['on'], 'LU'),
                                            ('Loudest peak', nm['true_peak_dbfs']['off'], nm['true_peak_dbfs']['on'],
                                             'dBFS')]):
        y = 340 + i * 150
        d.text((px, y), name, font=g.font('semibold', 22), fill=g.TEXT)
        d.text((px, y + 36), f'{a:.1f}', font=g.font('semibold', 40), fill=(150, 155, 163))
        aw = d.textlength(f'{a:.1f}', font=g.font('semibold', 40))
        d.text((px + aw + 14, y + 42), '→', font=g.font('semibold', 32), fill=g.MUTED)
        d.text((px + aw + 54, y + 36), f'{b:.1f}', font=g.font('semibold', 40), fill=g.GOLD[0])
        d.text((px, y + 92), unit, font=g.font('medium', 18), fill=g.MUTED)
    d.text((80, 800), 'One minute of Sintel (3:55-4:55): a quiet scene, then the chase. Measured (EBU R128) through '
                      'V7 Player 1.0.0’s own audio chain, run with FFmpeg on a PC.',
           font=g.font('medium', 19), fill=g.TEXT)
    credit(d, w, h, CREDIT_SINTEL)
    im.save(os.path.join(out, 'premium-night-mode.png'), optimize=True)


def youtube_thumb(out):
    w, h = 1280, 720
    im = g.canvas(w, h)
    still = fill(art('tos-bridge.png'), w, h, (0.6, 0.5))
    im.paste(Image.blend(Image.new('RGB', (w, h), g.BG), still, 0.72), (0, 0))
    d = ImageDraw.Draw(im)
    d.rectangle((w // 2 - 2, 0, w // 2 + 2, h), fill=GOLD_LINE)
    shade = Image.new('L', (w, h), 0)
    ImageDraw.Draw(shade).rectangle((0, 0, w, 300), fill=170)
    ImageDraw.Draw(shade).rectangle((0, h - 170, w, h), fill=215)
    shade = shade.filter(ImageFilter.GaussianBlur(60))
    im.paste(Image.new('RGB', (w, h), g.BG), (0, 0), shade)
    d = ImageDraw.Draw(im)
    f = g.font('display', 200)
    g.gradient_text(im, (60, 40), '24', f, g.SILVER)
    g.gradient_text(im, (w // 2 + 60, 40), '60', f, g.GOLD)
    d.text((66, 212), 'FPS film', font=g.font('semibold', 40), fill=g.TEXT)
    d.text((w // 2 + 66, 212), 'FPS on PS4', font=g.font('semibold', 40), fill=g.GOLD[0])
    ic = g.icon(True, 84)
    im.paste(ic, (60, h - 120), ic)
    d.text((160, h - 112), 'V7 Player Premium', font=g.font('semibold', 36), fill=g.TEXT)
    d.text((160, h - 68), 'Motion Smoothing, side by side', font=g.font('medium', 26), fill=g.MUTED)
    im.save(os.path.join(out, 'youtube-thumbnail.png'), optimize=True)


def main():
    global ART
    ART, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(ART, 'measurements.json')) as f:
        m = json.load(f)
    banner(out)
    comparison(out)
    patreon_product(out)
    patreon_cover(out)
    motion(out)
    restoration(out, m)
    dialogue(out, m)
    night(out, m)
    youtube_thumb(out)
    for n in sorted(os.listdir(out)):
        print(n)


if __name__ == '__main__':
    main()
