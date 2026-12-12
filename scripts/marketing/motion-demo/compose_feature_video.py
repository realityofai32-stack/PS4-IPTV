#!/usr/bin/env python3
"""V7 Player 1.0.0 launch material: "Picture & Sound", genuine before / after of Premium's other three features.

Usage: compose_feature_video.py <workdir> <outdir>
Needs (made as in scripts/marketing/motion-demo/README.md):
  <workdir>/restore/sunset/full-{off,on}.y4m   a 2.5 Mbit/s IPTV-style encode of Sintel, Picture Restoration off / on
  <workdir>/audio/{dlg,night}-video.mkv         the film's own pictures for the two audio clips
  <workdir>/audio/{dlg,night}-clip-{off,on}.wav the clips' sound through V7 Player's audio chain (audio_fx plan(6))
Sound is left exactly as the chain makes it (no level matching). 1920x1080, 24 fps (the film's rate), AAC stereo."""
import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..'))
import make_launch_graphics as g  # noqa: E402
from PIL import Image, ImageDraw  # noqa: E402

W, H = 1920, 1080
FPS = '24'
YUV = 'scale=out_color_matrix=bt709:out_range=tv'
PANEL = (240, 250, 1440, 613)   # x, y, w, h of the film (2.35:1)
CREDIT = 'Sintel  ·  © 2010 Blender Foundation  ·  durian.blender.org  ·  CC BY 3.0'
FAINT = (118, 123, 131)


def tracked(d, xy, text, fnt, fill, spacing):
    x, y = xy
    for ch in text:
        d.text((x, y), ch, font=fnt, fill=fill)
        x += d.textlength(ch, font=fnt) + spacing


def pill(d, xy, text, fnt, on):
    x, y = xy
    tw = d.textlength(text, font=fnt)
    hh = fnt.size + 22
    d.rounded_rectangle((x, y, x + tw + 48, y + hh), hh // 2, fill=(34, 28, 16) if on else (26, 28, 32),
                        outline=g.GOLD[1] if on else (90, 94, 102), width=3)
    d.text((x + 24, y + 8), text, font=fnt, fill=g.GOLD[0] if on else g.TEXT)


def overlay(path, title, state, on, caption, note, holes):
    im = Image.new('RGBA', (W, H), g.BG + (255,))
    d = ImageDraw.Draw(im)
    for x, y, w, h in holes:
        d.rectangle((x, y, x + w - 1, y + h - 1), fill=(0, 0, 0, 0))
    tracked(d, (240, 70), 'V7 PLAYER PREMIUM', g.font('semibold', 24), g.GOLD[0], 6)
    base = Image.new('RGB', (W, H))
    mask = Image.new('L', (W, H), 0)
    g.gradient_text(base, (236, 104), title, g.font('display', 96), g.SILVER)
    ImageDraw.Draw(mask).text((236, 104), title, font=g.font('display', 96), fill=255)
    im.paste(base, (0, 0), mask)
    if state:
        f = g.font('semibold', 40)
        pill(d, (W - 240 - d.textlength(state, font=f) - 48, 118), state, f, on)
    d.text((240, 900), caption, font=g.font('semibold', 30), fill=g.TEXT)
    d.text((240, 950), note, font=g.font('medium', 21), fill=FAINT)
    d.text((240, 990), CREDIT, font=g.font('medium', 21), fill=FAINT)
    im.save(path)


def card(path, lines):
    im = g.canvas(W, H, (60, 52, 36), (0.5, 0.45), 0.30)
    d = ImageDraw.Draw(im)
    ic = g.icon(True, 160)
    im.paste(ic, ((W - 160) // 2, 250), ic)
    y = 450
    for text, size, kind, colour in lines:
        f = g.font(kind, size)
        x = (W - d.textlength(text, font=f)) // 2
        if colour == 'silver':
            g.gradient_text(im, (x, y), text, f, g.SILVER)
        elif colour == 'gold':
            g.gradient_text(im, (x, y), text, f, g.GOLD)
        else:
            d.text((x, y), text, font=f, fill=colour)
        y += int(size * (0.8 if kind == 'display' else 1.0)) + 34
    im.save(path)


def ff(args):
    subprocess.run(['ffmpeg', '-nostdin', '-v', 'error', '-y'] + args, check=True)


LOSSLESS = ['-c:v', 'libx264', '-preset', 'ultrafast', '-qp', '0', '-pix_fmt', 'yuv420p', '-r', FPS,
            '-c:a', 'pcm_s16le', '-ar', '48000', '-ac', '2']


def still_seg(png, seconds, out):
    ff(['-loop', '1', '-framerate', FPS, '-t', str(seconds), '-i', png,
        '-f', 'lavfi', '-t', str(seconds), '-i', 'anullsrc=r=48000:cl=stereo',
        '-vf', f'{YUV},format=yuv420p,setsar=1', '-map', '0:v', '-map', '1:a'] + LOSSLESS + [out])


def film_seg(video, wav, ov, out):
    x, y, w, h = PANEL
    graph = (f'[0:v]scale={w}:{h}:flags=lanczos,setsar=1,pad={W}:{H}:{x}:{y}:color=0x08090B[p];'
             f'[1:v]{YUV},format=yuva420p[o];[p][o]overlay=format=yuv420:shortest=1,setsar=1[v]')
    ff(['-i', video, '-loop', '1', '-framerate', FPS, '-i', ov, '-i', wav, '-filter_complex', graph,
        '-map', '[v]', '-map', '2:a', '-shortest'] + LOSSLESS + [out])


def restore_seg(work, ov, seconds, out):
    d = os.path.join(work, 'restore', 'sunset')
    # 320 x 180 pixels of the frame (1500, 140) shown at 3x: 960 x 540 each, side by side
    crop = 'crop=320:180:1500:140,scale=960:540:flags=neighbor,setsar=1'
    graph = (f'[0:v]{crop}[a];[1:v]{crop}[b];[a][b]hstack=2,pad={W}:{H}:0:300:color=0x08090B[p];'
             f'[2:v]{YUV},format=yuva420p[o];[p][o]overlay=format=yuv420:shortest=1,setsar=1[v]')
    ff(['-f', 'yuv4mpegpipe', '-r', FPS, '-i', os.path.join(d, 'full-off.y4m'),
        '-f', 'yuv4mpegpipe', '-r', FPS, '-i', os.path.join(d, 'full-on.y4m'),
        '-loop', '1', '-framerate', FPS, '-i', ov,
        '-f', 'lavfi', '-t', str(seconds), '-i', 'anullsrc=r=48000:cl=stereo',
        '-filter_complex', graph, '-map', '[v]', '-map', '3:a', '-t', str(seconds)] + LOSSLESS + [out])


def main():
    work, out = sys.argv[1], sys.argv[2]
    ovd = os.path.join(out, 'feature-overlays')
    seg = os.path.join(work, 'feature-segments')
    os.makedirs(ovd, exist_ok=True)
    os.makedirs(seg, exist_ok=True)
    a = os.path.join(work, 'audio')
    parts = []

    p = os.path.join(ovd, 'intro.png')
    card(p, [('V7 PLAYER PREMIUM', 34, 'semibold', g.GOLD[0]), ('Picture & Sound', 150, 'display', 'silver'),
             ('Picture Restoration  ·  Dialogue Enhancement  ·  Night Mode', 40, 'medium', g.TEXT),
             ('Genuine before and after. Best with headphones or your TV’s speakers.', 28, 'medium', g.MUTED)])
    parts.append(os.path.join(seg, '00-intro.mkv'))
    still_seg(p, 4, parts[-1])

    p = os.path.join(ovd, 'restore.png')
    im = Image.new('RGBA', (W, H), g.BG + (255,))
    overlay(p, 'Picture Restoration', '', False,
            'Left: the stream as received.  Right: Picture Restoration.',
            '3× zoom of a 2.5 Mbit/s IPTV-style encode of Sintel. Restored by V7 Player 1.0.0’s own code '
            'on a PC; the PS4 draws the same pixels.', [(0, 300, W, 540)])
    o = Image.open(p)
    d = ImageDraw.Draw(o)
    f = g.font('semibold', 28)
    pill(d, (24, 316), 'Stream as received', f, False)
    pill(d, (984, 316), 'Picture Restoration', f, True)
    o.save(p)
    parts.append(os.path.join(seg, '01-restore.mkv'))
    restore_seg(work, p, 5, parts[-1])

    clips = [('dlg', 'Dialogue Enhancement', 'Listen to the voice over the music: “Get him, Scales! Come on!”'),
             ('night', 'Night Mode', 'A quiet scene, then the chase: listen to how far apart quiet and loud are.')]
    note = ('Sound through V7 Player 1.0.0’s own audio chain (5.1 mixed to stereo), run with FFmpeg on a PC. '
            'Levels not adjusted.')
    n = 2
    for key, title, caption in clips:
        for state, on in (('OFF', False), ('ON', True)):
            p = os.path.join(ovd, f'{key}-{state.lower()}.png')
            overlay(p, title, f'{title} {state}' if key == 'night' else f'Enhancement {state}', on,
                    caption, note, [PANEL])
            parts.append(os.path.join(seg, f'{n:02d}-{key}-{state.lower()}.mkv'))
            film_seg(os.path.join(a, f'{key}-video.mkv'), os.path.join(a, f'{key}-clip-{state.lower()}.wav'), p,
                     parts[-1])
            n += 1

    p = os.path.join(ovd, 'outro.png')
    card(p, [('V7 Player Premium', 120, 'display', 'gold'),
             ('Motion Smoothing  ·  Picture Restoration  ·  Dialogue Enhancement  ·  Night Mode', 34, 'medium',
              g.TEXT),
             ('One-time purchase on Patreon  ·  V7 Player Lite is free on GitHub', 32, 'semibold', g.GOLD[0]),
             ('Film: Sintel (2010) © Blender Foundation, CC BY 3.0. V7 Player is not affiliated with the '
              'Blender Foundation or Sony.', 22, 'medium', FAINT)])
    parts.append(os.path.join(seg, '99-outro.mkv'))
    still_seg(p, 5, parts[-1])

    lst = os.path.join(seg, 'list.txt')
    with open(lst, 'w') as f:
        f.writelines(f"file '{os.path.abspath(x)}'\n" for x in parts)
    final = os.path.join(out, 'V7-Premium-Picture-and-Sound-1080p.mp4')
    ff(['-f', 'concat', '-safe', '0', '-i', lst,
        '-vf', 'settb=1/24,setpts=N,setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv',
        '-af', 'aresample=async=0', '-c:v', 'libx264', '-preset', 'slow', '-crf', '15', '-profile:v', 'high',
        '-pix_fmt', 'yuv420p', '-r', FPS, '-g', '12', '-bf', '2', '-flags', '+cgop', '-c:a', 'aac', '-b:a', '320k',
        '-ar', '48000', '-movflags', '+faststart', final])
    print(final)


if __name__ == '__main__':
    main()
