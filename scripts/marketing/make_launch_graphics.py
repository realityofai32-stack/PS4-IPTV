#!/usr/bin/env python3
"""R100: the 1.0.0 launch graphics (README banner, Lite vs Premium, Patreon cover and product image, Reddit image).

Usage: make_launch_graphics.py <new output folder>
Built only from the repository's own material: the edition icons (assets/icon0.png = Lite, silver;
assets/icon0-premium.png = Premium, gold), Inter 4.1 (OFL, scripts/marketing/fonts: Display Bold for the titles,
SemiBold and Medium for the text) and the README screenshots in docs/screenshots/1.0.0 (the owner's PS4 captures, see
docs/screenshots/1.0.0/CREDITS.txt). Each picture slot names its screenshot and the ones to use in its place when that
screenshot is not published (shot() below). Needs Pillow."""
import os
import sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
SHOTS = os.path.join(REPO, 'docs', 'screenshots', '1.0.0')
BG = (8, 9, 11)
TEXT = (236, 238, 241)
MUTED = (150, 155, 163)
SILVER = ((232, 235, 239), (142, 147, 155))
GOLD = ((246, 222, 166), (184, 146, 74))


FONTS = os.path.join(REPO, 'scripts', 'marketing', 'fonts')
# 'display': the titles (Inter Display Bold at 0.8 of the size the earlier serif titles had: the same visual height)
DISPLAY_SCALE = 0.8


def font(name, size):
    path = {'display': 'InterDisplay-Bold.ttf', 'medium': 'Inter-Medium.ttf', 'semibold': 'Inter-SemiBold.ttf'}[name]
    if name == 'display':
        size = round(size * DISPLAY_SCALE)
    return ImageFont.truetype(os.path.join(FONTS, path), size)


def canvas(w, h, glow=None, glow_at=(0.5, 0.5), strength=0.22):
    im = Image.new('RGB', (w, h), BG)
    if glow:
        g = Image.new('L', (w, h), 0)
        d = ImageDraw.Draw(g)
        cx, cy, r = int(w * glow_at[0]), int(h * glow_at[1]), int(max(w, h) * 0.32)
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=int(255 * strength))
        g = g.filter(ImageFilter.GaussianBlur(r // 2))
        im = Image.composite(Image.new('RGB', (w, h), glow), im, g)
    return im


def rounded(im, radius):
    mask = Image.new('L', im.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, im.size[0] - 1, im.size[1] - 1), radius, fill=255)
    out = Image.new('RGBA', im.size)
    out.paste(im.convert('RGB'), (0, 0), mask)
    return out


def icon(premium, size):
    im = Image.open(os.path.join(REPO, 'assets', 'icon0-premium.png' if premium else 'icon0.png')).convert('RGB')
    return rounded(im.resize((size, size), Image.LANCZOS), size // 6)


def shot(names, width):
    """the first of the names published in docs/screenshots/1.0.0 (a name or a list: the slot's own picture first)"""
    names = [names] if isinstance(names, str) else names
    name = next((n for n in names if os.path.exists(os.path.join(SHOTS, n + '.jpg'))), None)
    if name is None:
        sys.exit(f'none of {names} is in {SHOTS}')
    im = Image.open(os.path.join(SHOTS, name + '.jpg')).convert('RGB')
    return im.resize((width, width * 9 // 16), Image.LANCZOS)


def framed(im, radius=14, border=(46, 49, 55)):
    out = rounded(im, radius)
    ImageDraw.Draw(out).rounded_rectangle((0, 0, im.size[0] - 1, im.size[1] - 1), radius, outline=border, width=2)
    return out


def gradient_text(im, xy, text, fnt, colours):
    """text filled with a vertical gradient (silver or gold)"""
    mask = Image.new('L', im.size, 0)
    ImageDraw.Draw(mask).text(xy, text, font=fnt, fill=255)
    box = mask.getbbox()
    if not box:
        return
    top, bottom = box[1], box[3]
    grad = Image.new('RGB', im.size)
    gd = ImageDraw.Draw(grad)
    for y in range(top, bottom + 1):
        t = (y - top) / max(1, bottom - top)
        gd.line((0, y, im.size[0], y), fill=tuple(int(a + (b - a) * t) for a, b in zip(*colours)))
    im.paste(grad, (0, 0), mask)


def check(d, x, y, size, colour):
    d.line((x, y + size * 0.55, x + size * 0.38, y + size * 0.9, x + size, y + size * 0.1), fill=colour,
           width=max(2, size // 6), joint='curve')


def shadow_paste(base, im, xy, blur=24, opacity=150):
    sh = Image.new('L', base.size, 0)
    ImageDraw.Draw(sh).rounded_rectangle((xy[0] + 6, xy[1] + 14, xy[0] + im.size[0] + 6, xy[1] + im.size[1] + 14), 18,
                                         fill=opacity)
    sh = sh.filter(ImageFilter.GaussianBlur(blur))
    base.paste(Image.new('RGB', base.size, (0, 0, 0)), (0, 0), sh)
    base.paste(im, xy, im)


def banner(out):
    w, h = 1600, 500
    im = canvas(w, h, (70, 74, 82), (0.22, 0.5), 0.35)
    shot_im = framed(shot(['home', 'movies'], 720))
    shadow_paste(im, shot_im, (820, (h - shot_im.size[1]) // 2))
    ic = icon(False, 150)
    im.paste(ic, (90, 90), ic)
    d = ImageDraw.Draw(im)
    gradient_text(im, (90, 258), 'V7 Player', font('display', 104), SILVER)
    d.text((94, 390), 'Media & streaming for jailbroken PS4', font=font('semibold', 30), fill=TEXT)
    d.text((94, 434), 'Live TV  ·  Movies  ·  Series  ·  Stremio  ·  Local Media',
           font=font('medium', 20), fill=MUTED)
    im.save(os.path.join(out, 'banner.png'), optimize=True)


LITE = ['Xtream Codes, M3U and Stalker / MAG', 'Jellyfin / Emby and Stremio add-ons', 'Live TV with programme guide',
        'Movies, series and Continue Watching', 'Source recommendations for PS4', 'Torrents and offline downloads',
        'Hardware H.264, HDR10 / HLG tone-mapped', 'Styled subtitles, surround mixed to stereo',
        'Local Media from USB drives']
PREMIUM = ['Motion Smoothing  ·  50 / 60 FPS', 'Picture Restoration', 'Dialogue Enhancement', 'Night Mode']


def card(im, box, premium):
    d = ImageDraw.Draw(im)
    x0, y0, x1, y1 = box
    col = GOLD if premium else SILVER
    d.rounded_rectangle(box, 28, fill=(16, 17, 20), outline=(120, 98, 52) if premium else (70, 73, 80), width=3)
    ic = icon(premium, 96)
    im.paste(ic, (x0 + 44, y0 + 44), ic)
    d.text((x0 + 166, y0 + 44), 'V7 PLAYER', font=font('semibold', 20), fill=MUTED)
    gradient_text(im, (x0 + 164, y0 + 62), 'Premium' if premium else 'Lite', font('display', 72), col)
    price = '$9.99' if premium else 'Free'
    pf = font('semibold', 54)
    pw = d.textlength(price, font=pf)
    gradient_text(im, (x1 - 48 - pw, y0 + 52), price, pf, col)
    sub = 'one-time purchase' if premium else 'open source'
    sf = font('medium', 20)
    d.text((x1 - 48 - d.textlength(sub, font=sf), y0 + 120), sub, font=sf, fill=MUTED)
    d.line((x0 + 44, y0 + 176, x1 - 44, y0 + 176), fill=(40, 42, 47), width=2)
    y = y0 + 206
    tick = col[1]
    if premium:
        d.text((x0 + 48, y), 'Everything in Lite, plus:', font=font('semibold', 26), fill=TEXT)
        y += 58
        for line in PREMIUM:
            check(d, x0 + 50, y + 6, 24, tick)
            d.text((x0 + 92, y), line, font=font('semibold', 30), fill=TEXT)
            y += 62
    else:
        for line in LITE:
            check(d, x0 + 50, y + 5, 20, tick)
            d.text((x0 + 88, y), line, font=font('medium', 24), fill=TEXT)
            y += 46


def comparison(out):
    w, h = 1600, 900
    im = canvas(w, h, (60, 52, 34), (0.75, 0.45), 0.25)
    d = ImageDraw.Draw(im)
    title = 'Choose your edition'
    tf = font('display', 64)
    d.text(((w - d.textlength(title, font=tf)) / 2, 44), title, font=tf, fill=TEXT)
    card(im, (60, 160, 780, 790), False)
    card(im, (820, 160, 1540, 790), True)
    note = ('Both editions run the same player and share the same data folder. '
            'Lite is free on GitHub; Premium is sold on Patreon.')
    nf = font('medium', 22)
    d.text(((w - d.textlength(note, font=nf)) / 2, 826), note, font=nf, fill=MUTED)
    im.save(os.path.join(out, 'lite-vs-premium.png'), optimize=True)


def patreon_cover(out):
    w, h = 1600, 400
    im = canvas(w, h, (74, 60, 30), (0.18, 0.5), 0.35)
    shots = ['video_enhancement', ['movie_details', 'appearance'], ['playback_options', 'movies']]
    for i, name in enumerate(shots):
        s = framed(shot(name, 330))
        shadow_paste(im, s, (880 + i * 170, 50 + i * 55))
    ic = icon(True, 130)
    im.paste(ic, (80, 80), ic)
    gradient_text(im, (236, 78), 'V7 Player', font('display', 92), GOLD)
    ImageDraw.Draw(im).text((242, 190), 'Premium for jailbroken PS4', font=font('semibold', 30), fill=TEXT)
    ImageDraw.Draw(im).text((84, 262), 'Motion Smoothing  ·  Picture Restoration  ·  Dialogue Enhancement  ·  Night Mode',
                            font=font('medium', 20), fill=MUTED)
    im.save(os.path.join(out, 'patreon-cover.png'), optimize=True)


def patreon_product(out):
    w, h = 1920, 1080
    im = canvas(w, h, (74, 60, 30), (0.5, 0.35), 0.3)
    d = ImageDraw.Draw(im)
    ic = icon(True, 220)
    im.paste(ic, ((w - 220) // 2, 90), ic)
    tf = font('display', 120)
    t = 'V7 Player Premium'
    gradient_text(im, ((w - d.textlength(t, font=tf)) / 2, 330), t, tf, GOLD)
    sf = font('semibold', 36)
    s = 'One-time purchase  ·  $9.99'
    d.text(((w - d.textlength(s, font=sf)) / 2, 480), s, font=sf, fill=TEXT)
    x = 160
    for name in ('video_enhancement', ['playback_options', 'appearance'], ['movie_details', 'stremio_catalog']):
        sh = framed(shot(name, 500))
        shadow_paste(im, sh, (x, 620))
        x += 560
    im.save(os.path.join(out, 'patreon-product.png'), optimize=True)


def reddit(out):
    w, h = 1920, 1080
    im = canvas(w, h, (70, 74, 82), (0.5, 0.2), 0.3)
    d = ImageDraw.Draw(im)
    ic = icon(False, 120)
    im.paste(ic, (120, 70), ic)
    gradient_text(im, (270, 64), 'V7 Player 1.0', font('display', 100), SILVER)
    d.text((276, 176), 'Free media & streaming player for jailbroken PS4', font=font('semibold', 32), fill=TEXT)
    big = framed(shot(['home', 'movies'], 1060))
    shadow_paste(im, big, (120, 290))
    y = 290
    for name in (['movie_details', 'video_enhancement'], 'stremio_catalog'):
        s = framed(shot(name, 560))
        shadow_paste(im, s, (1240, y))
        y += 340
    d.text((120, 1000), 'Xtream Codes · M3U · Stalker / MAG · Jellyfin / Emby · Stremio · Local Media',
           font=font('medium', 26), fill=MUTED)
    im.save(os.path.join(out, 'reddit.png'), optimize=True)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = sys.argv[1]
    if os.path.exists(out) and os.listdir(out):
        sys.exit(f'{out} is not empty: choose a new output folder')
    os.makedirs(out, exist_ok=True)
    for make in (banner, comparison, patreon_cover, patreon_product, reddit):
        make(out)
    print('\n'.join(sorted(os.listdir(out))))


if __name__ == '__main__':
    main()
