#!/usr/bin/env python3
"""V7 Player hardware test kit for the PS4 (docs/engineering/HARDWARE_TEST_KIT.md).

Everything a console test round needs, made on this PC, with no third-party media:
  - test videos generated with FFmpeg (moving test pattern, a big clock, a frame counter, a one-second sync flash +
    beep, the file's own description burned in; spoken track names via flite): H.264 1080p24/50/60, 1080i50, 720p50,
    4K; a bitrate ladder; HEVC 8-bit / 10-bit / HDR10 / 4K HDR10; VP9, AV1, MPEG-2; AC-3, E-AC-3, AAC, DTS, TrueHD,
    Opus, FLAC 5.1 channel walks; files with several audio and subtitle tracks; series episodes
  - subtitle fixtures: Turkish in Windows-1254, UTF-8, UTF-8 with BOM, UTF-16, ASS, WebVTT, MicroDVD; English; whose
    cues say when they must appear (timing test against the clock in the picture)
  - HLS: three qualities, alternative TR / EN audio, fMP4 + HEVC, AES-128; a live HLS window and a paced MPEG-TS
    channel; failures on demand (slow, dropped connection, stall, 404, 500, redirect, HTML)
  - a Stremio-compatible add-on (catalog, meta, streams, subtitles) and a subtitles-only add-on
  - an M3U playlist + XMLTV guide, a USB folder (local files, subtitle sidecars, .strm links, the playlist)
  - a checklist web page (phone or PC) that stores results, and a log of every request the console makes

Optional: --open-movies downloads Blender Foundation open movies (CC BY) for real-content tests.

Commands (scripts/hwtest/v7-testkit.sh runs this with python3 -I):
  start [--usb DIR] [--port N] [--bind IP]    prepare (missing files only), write the USB folder if given, serve
  prepare [--only GROUP ...] [--open-movies]  generate media, subtitles, HLS (idempotent)
  usb DIR [--lite]                            write <DIR>/V7-TestKit/ and <DIR>/V7 Test Kanallari.m3u
  serve [--port N] [--bind IP]                LAN test server (never on a public address unless --allow-public)
  check                                       self-test of every server route from this PC
  collect [DIR]                               session report: results, requests, the console logs on the USB drive
Generated files: build/hwtest/ (git-ignored).
"""

import argparse
import datetime
import gzip
import hashlib
import html
import http.server
import ipaddress
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile

KIT_VERSION = 1
REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
KIT = os.path.join(REPO, 'build', 'hwtest')
MEDIA = os.path.join(KIT, 'media')
HLS = os.path.join(KIT, 'hls')
LIVE = os.path.join(KIT, 'live')
SUBS = os.path.join(KIT, 'subs')
ART = os.path.join(KIT, 'art')
WORK = os.path.join(KIT, 'work')
OPEN = os.path.join(KIT, 'open-movies')
SESSIONS = os.path.join(KIT, 'sessions')
FONT = os.path.join(REPO, 'third_party', 'fonts-fallback', 'DejaVuSans.ttf')
FONT_BOLD = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'
DEFAULT_PORT = 7777
USB_DIR = 'V7-TestKit'
PLAYLIST_FILE = 'V7 Test Kanallari.m3u'


def log(msg):
    print(msg, flush=True)


# ---------------------------------------------------------------------------------------------------- media matrix
# video: codec, w, h, fps, kbps (+ noise, bits, hdr, interlaced). audio: kind (voice-tr / voice-en / commentary / test /
# walk51), codec, lang, title, default. subs: fixture file in SUBS, lang, title, forced, sdh, default.

def V(codec, w, h, fps, kbps, **kw):
    d = dict(codec=codec, w=w, h=h, fps=fps, kbps=kbps, noise=0, bits=8, hdr=False, interlaced=False)
    d.update(kw)
    return d


def A(kind, codec, lang='', title='', default=False, kbps=0):
    return dict(kind=kind, codec=codec, lang=lang, title=title, default=default, kbps=kbps)


def S(fixture, lang, title, forced=False, sdh=False, default=False):
    return dict(fixture=fixture, lang=lang, title=title, forced=forced, sdh=sdh, default=default)


F01 = '01 Altyazi Testleri'
F02 = '02 Coklu Ses ve Altyazi'
F03 = '03 H.264'
F04 = '04 Bit Hizi'
F05 = '05 HEVC ve HDR'
F06 = '06 Diger Kodekler'
F07 = '07 Ses Kodekleri'
F08 = '08 Ag Akislari'

TEST_AUDIO = [A('voice-en', 'aac', 'eng', 'English', True, 160)]

MEDIA_LIST = [
    # --- subtitles (local files + sidecars), the file the subtitle add-on tests play too
    dict(id='S01', group='subs', folder=F01, file='Altyazi Testi.mkv', seconds=120,
         label='Altyazi zamanlama testi · H.264 720p24 · 2.5 Mbps',
         video=V('h264', 1280, 720, '24', 2500), audio=[A('voice-tr', 'aac', 'tur', 'Türkçe', True, 128)]),
    dict(id='S02', group='subs', folder=F01, file='Film (2024).mkv', seconds=40,
         label='Altyazi dosya eslestirme testi · H.264 720p24',
         video=V('h264', 1280, 720, '24', 1500), audio=[A('voice-tr', 'aac', 'tur', 'Türkçe', True, 128)]),
    # --- several audio and subtitle tracks
    dict(id='T01', group='tracks', folder=F02, file='Coklu Ses ve Altyazi.mkv', seconds=120,
         label='MKV · 3 ses (TR 2.0, EN AC-3 5.1, yorum) · 5 altyazi',
         video=V('h264', 1920, 1080, '24', 5000),
         audio=[A('voice-tr', 'aac', 'tur', 'Türkçe', True, 160), A('walk51', 'ac3', 'eng', 'English 5.1'),
                A('commentary', 'aac', 'eng', 'Commentary', False, 128)],
         subs=[S('emb_tr.srt', 'tur', 'Türkçe', default=True), S('emb_tr_forced.srt', 'tur', 'Türkçe (zorunlu)', forced=True),
               S('emb_en.srt', 'eng', 'English'), S('emb_en_sdh.srt', 'eng', 'English SDH', sdh=True),
               S('emb_tr.ass', 'tur', 'Türkçe (ASS)')]),
    dict(id='T02', group='tracks', folder=F02, file='Coklu Ses ve Altyazi.mp4', seconds=60,
         label='MP4 · 2 ses (TR, EN) · 2 mov_text altyazi',
         video=V('h264', 1920, 1080, '24', 4000),
         audio=[A('voice-tr', 'aac', 'tur', 'Türkçe', True, 160), A('voice-en', 'aac', 'eng', 'English', False, 160)],
         subs=[S('emb_tr.srt', 'tur', 'Türkçe'), S('emb_en.srt', 'eng', 'English')]),
    # --- H.264
    dict(id='V01', group='h264', folder=F03, file='H264 1080p24 8Mbps.mkv', seconds=60,
         label='H.264 High · 1080p 23.976 fps · 8 Mbps · AAC 2.0',
         video=V('h264', 1920, 1080, '24000/1001', 8000, noise=6), audio=TEST_AUDIO),
    dict(id='V02', group='h264', folder=F03, file='H264 1080p50 12Mbps.ts', seconds=60,
         label='H.264 High · 1080p 50 fps · 12 Mbps · MPEG-TS',
         video=V('h264', 1920, 1080, '50', 12000, noise=6), audio=TEST_AUDIO),
    dict(id='V03', group='h264', folder=F03, file='H264 1080p60 15Mbps.mp4', seconds=60,
         label='H.264 High · 1080p 60 fps · 15 Mbps · MP4',
         video=V('h264', 1920, 1080, '60', 15000, noise=6), audio=TEST_AUDIO),
    dict(id='V04', group='h264', folder=F03, file='H264 1080i50 12Mbps.ts', seconds=60,
         label='H.264 · 1080i50 interlaced (TFF) · 12 Mbps · broadcast style',
         video=V('h264', 1920, 1080, '50', 12000, noise=6, interlaced=True), audio=[A('test', 'mp2', 'tur', '', True)]),
    dict(id='V05', group='h264', folder=F03, file='H264 720p50 6Mbps.ts', seconds=60,
         label='H.264 · 720p 50 fps · 6 Mbps · MPEG-TS',
         video=V('h264', 1280, 720, '50', 6000, noise=6), audio=TEST_AUDIO),
    dict(id='V06', group='h264', folder=F03, file='H264 2160p30 25Mbps.mp4', seconds=30,
         label='H.264 · 4K 2160p 30 fps · 25 Mbps (expected too heavy)',
         video=V('h264', 3840, 2160, '30', 25000, noise=4), audio=TEST_AUDIO),
    # --- bitrate ladder (1080p24 H.264, high-entropy picture so the bitrate is really used)
    *[dict(id='B%02d' % m, group='bitrate', folder=F04, file='Bit Hizi %02d Mbps 1080p24.mkv' % m, seconds=30,
           label='H.264 1080p24 · %d Mbps (bit hizi merdiveni)' % m,
           video=V('h264', 1920, 1080, '24000/1001', m * 1000, noise=16), audio=TEST_AUDIO) for m in (5, 10, 20, 40)],
    # --- HEVC / HDR
    dict(id='H01', group='hevc', folder=F05, file='HEVC 1080p24 8bit 6Mbps.mkv', seconds=60,
         label='HEVC Main · 1080p24 · 8-bit · 6 Mbps',
         video=V('hevc', 1920, 1080, '24000/1001', 6000, noise=6), audio=TEST_AUDIO),
    dict(id='H02', group='hevc', folder=F05, file='HEVC 1080p24 10bit 6Mbps.mkv', seconds=60,
         label='HEVC Main10 · 1080p24 · 10-bit SDR · 6 Mbps',
         video=V('hevc', 1920, 1080, '24000/1001', 6000, noise=6, bits=10), audio=TEST_AUDIO),
    dict(id='H03', group='hevc', folder=F05, file='HEVC 1080p24 HDR10 8Mbps.mkv', seconds=60,
         label='HEVC Main10 · 1080p24 · HDR10 (PQ, BT.2020) · 8 Mbps',
         video=V('hevc', 1920, 1080, '24000/1001', 8000, noise=6, bits=10, hdr=True), audio=TEST_AUDIO),
    dict(id='H04', group='hevc', folder=F05, file='HEVC 2160p24 HDR10 20Mbps.mkv', seconds=30,
         label='HEVC Main10 · 4K 2160p24 · HDR10 · 20 Mbps (expected too heavy)',
         video=V('hevc', 3840, 2160, '24', 20000, noise=4, bits=10, hdr=True), audio=TEST_AUDIO),
    dict(id='H05', group='hevc', folder=F05, file='HEVC 1080p60 8bit 10Mbps.mp4', seconds=30,
         label='HEVC Main · 1080p 60 fps · 10 Mbps · MP4 (hvc1)',
         video=V('hevc', 1920, 1080, '60', 10000, noise=6), audio=TEST_AUDIO),
    # --- other video codecs
    dict(id='P01', group='codecs', folder=F06, file='VP9 1080p30 6Mbps.webm', seconds=30,
         label='VP9 · 1080p30 · 6 Mbps · WebM + Opus',
         video=V('vp9', 1920, 1080, '30', 6000, noise=4), audio=[A('voice-en', 'opus', 'eng', 'English', True)]),
    dict(id='A01', group='codecs', folder=F06, file='AV1 1080p24.mkv', seconds=30,
         label='AV1 · 1080p24 (expected unsupported: no AV1 decoder on the console)',
         video=V('av1', 1920, 1080, '24', 4000, noise=4), audio=[A('voice-en', 'opus', 'eng', 'English', True)]),
    dict(id='M01', group='codecs', folder=F06, file='MPEG-2 576i25 SD.ts', seconds=30,
         label='MPEG-2 · 576i25 SD (DVB) · 5 Mbps · MP2',
         video=V('mpeg2', 720, 576, '50', 5000, noise=3, interlaced=True), audio=[A('test', 'mp2', 'tur', '', True)]),
    # --- audio codecs (5.1 channel walk: each speaker names itself; a stereo downmix plays them all)
    *[dict(id='C%02d' % i, group='audio', folder=F07, file='Ses %s.%s' % (name, ext), seconds=36,
           label='Ses testi · %s · kanal yuruyusu (FL FR C LFE SL SR)' % name,
           video=V('h264', 1280, 720, '24', 1500), audio=[A('walk51' if '5.1' in name else 'voice-en', codec, 'eng',
                                                            name, True)])
      for i, (name, codec, ext) in enumerate([('AC-3 5.1', 'ac3', 'mkv'), ('E-AC-3 5.1', 'eac3', 'mkv'),
                                              ('AAC 5.1', 'aac', 'mp4'), ('DTS 5.1', 'dts', 'mkv'),
                                              ('TrueHD 5.1', 'truehd', 'mkv'), ('Opus 5.1', 'opus', 'mkv'),
                                              ('FLAC 5.1', 'flac', 'mkv'), ('MP3 Stereo', 'mp3', 'mp4'),
                                              ('MP2 Stereo', 'mp2', 'ts')], start=1)],
    # --- series episodes (Stremio test add-on only)
    *[dict(id='E%d%d' % (s, e), group='series', folder=None, file='episode_s%02de%02d.mkv' % (s, e), seconds=25,
           label='V7 Test Dizisi · S%02dE%02d' % (s, e), video=V('h264', 1280, 720, '24', 1500),
           audio=[A('voice-tr', 'aac', 'tur', 'Türkçe', True, 128)]) for s in (1, 2) for e in (1, 2, 3)],
]
MEDIA_BY_ID = {m['id']: m for m in MEDIA_LIST}
GROUPS = ['subs', 'tracks', 'h264', 'bitrate', 'hevc', 'codecs', 'audio', 'series', 'hls', 'live', 'art']

VOICES = {'voice-tr': ('Turkish audio track', 880), 'voice-en': ('English audio track', 1320),
          'commentary': ('Commentary track', 660), 'test': ('Test audio', 1000)}
WALK = [('FL', 'Front left'), ('FR', 'Front right'), ('FC', 'Center'), ('LFE', 'Low frequency'),
        ('SL', 'Surround left'), ('SR', 'Surround right')]

HDR10_X265 = ('hdr10=1:repeat-headers=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:'
              'master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1000,400')

# CC BY open movies (Blender Foundation): real pictures and sound for the same pipeline. IMDb ids let a user's own
# subtitle add-on (e.g. OpenSubtitles v3) answer for them.
OPEN_MOVIES = [
    dict(id='tt1254207', name='Big Buck Bunny (2008)', file='bbb_sunflower_1080p_60fps_normal.mp4',
         url='https://download.blender.org/demo/movies/BBB/bbb_sunflower_1080p_60fps_normal.mp4.zip',
         note='Blender Foundation, CC BY 3.0 · H.264 1080p60'),
    dict(id='tt1727587', name='Sintel (2010)', file='Sintel.2010.1080p.mkv',
         url='https://download.blender.org/durian/movies/Sintel.2010.1080p.mkv',
         note='Blender Foundation, CC BY 3.0 · 1080p'),
    dict(id='tt2285752', name='Tears of Steel (2012)', file='tears_of_steel_1080p.mov',
         url='https://download.blender.org/demo/movies/ToS/tears_of_steel_1080p.mov.zip',
         note='Blender Foundation, CC BY 3.0 · H.264 1080p24'),
]


# ---------------------------------------------------------------------------------------------------- helpers

def run(cmd, quiet=True):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if p.returncode != 0:
        tail = '\n'.join(p.stderr.strip().splitlines()[-25:])
        raise RuntimeError('command failed (%d): %s\n%s' % (p.returncode, ' '.join(cmd[:12]) + ' ...', tail))
    return p.stdout


def ffmpeg(args):
    run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-nostdin', '-y'] + args)


def fps_value(fps):
    if '/' in fps:
        a, b = fps.split('/')
        return float(a) / float(b)
    return float(fps)


def esc_path(p):
    # a path inside a filtergraph option value
    return p.replace('\\', '\\\\').replace(':', '\\:').replace("'", "\\'")


def recipe_hash(obj):
    return hashlib.sha256(json.dumps(obj, sort_keys=True).encode()).hexdigest()[:16]


def up_to_date(path, recipe):
    stamp = path + '.recipe'
    return os.path.exists(path) and os.path.exists(stamp) and open(stamp).read().strip() == recipe_hash(recipe)


def mark_done(path, recipe):
    with open(path + '.recipe', 'w') as f:
        f.write(recipe_hash(recipe) + '\n')


def quote_path(rel):
    return '/'.join(urllib.parse.quote(p) for p in rel.split('/'))


# ---------------------------------------------------------------------------------------------------- subtitles

TR_LINES = ['Pijamalı hasta yağız şoföre çabucak güvendi.',
            'PİJAMALI HASTA YAĞIZ ŞOFÖRE ÇABUCAK GÜVENDİ.',
            'Ğ ğ · Ü ü · Ş ş · İ i · I ı · Ö ö · Ç ç',
            'Işıkları kapat, İstanbul\'a gidiyoruz.']
EN_LINES = ['The quick brown fox jumps over the lazy dog.', 'THE QUICK BROWN FOX JUMPS OVER THE LAZY DOG.']


def cue_times(seconds, first=5, every=10, length=3):
    out = []
    t = first
    while t + length <= seconds:
        out.append((t, t + length))
        t += every
    return out


def ts_srt(t):
    ms = int(round(t * 1000))
    return '%02d:%02d:%02d,%03d' % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)


def ts_vtt(t):
    return ts_srt(t).replace(',', '.')


def ts_ass(t):
    cs = int(round(t * 100))
    return '%d:%02d:%02d.%02d' % (cs // 360000, cs // 6000 % 60, cs // 100 % 60, cs % 100)


def mmss(t):
    return '%02d:%02d' % (t // 60, t % 60)


def make_cues(tag, lines, seconds=120):
    return [(a, b, '%s  %s\n%s' % (tag, mmss(a), lines[i % len(lines)])) for i, (a, b) in enumerate(cue_times(seconds))]


def srt_text(cues):
    return '\r\n'.join('%d\r\n%s --> %s\r\n%s\r\n' % (i + 1, ts_srt(a), ts_srt(b), t.replace('\n', '\r\n'))
                       for i, (a, b, t) in enumerate(cues))


def vtt_text(cues):
    return 'WEBVTT\n\n' + '\n'.join('%s --> %s\n%s\n' % (ts_vtt(a), ts_vtt(b), t) for a, b, t in cues)


def ass_text(cues):
    head = ('[Script Info]\nScriptType: v4.00+\nPlayResX: 1280\nPlayResY: 720\n\n[V4+ Styles]\n'
            'Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, '
            'Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, '
            'MarginR, MarginV, Encoding\n'
            'Style: Default,Arial,40,&H0000FFFF,&H000000FF,&H00000000,&H64000000,0,0,0,0,100,100,0,0,1,2,1,2,40,40,40,1\n'
            'Style: Top,Arial,36,&H00FFFFFF,&H000000FF,&H00000000,&H64000000,1,0,0,0,100,100,0,0,1,2,1,8,40,40,40,1\n\n'
            '[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n')
    rows = []
    for i, (a, b, t) in enumerate(cues):
        style = 'Top' if i % 4 == 3 else 'Default'
        rows.append('Dialogue: 0,%s,%s,%s,,0,0,0,,%s' % (ts_ass(a), ts_ass(b), style, t.replace('\n', '\\N')))
    return head + '\n'.join(rows) + '\n'


def microdvd_text(cues, fps=24):
    return ''.join('{%d}{%d}%s\r\n' % (int(a * fps), int(b * fps), t.replace('\n', '|')) for a, b, t in cues)


def write_bytes(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def make_subtitles():
    os.makedirs(SUBS, exist_ok=True)
    tr = lambda tag: make_cues(tag, TR_LINES)
    # the timing video's sidecars (USB folder 01): name -> bytes
    side = {
        'Altyazi Testi.tr.srt': srt_text(tr('[1254]')).encode('cp1254'),
        'Altyazi Testi.tr.utf8.srt': srt_text(tr('[UTF-8]')).encode('utf-8'),
        'Altyazi Testi.tr.bom.srt': b'\xef\xbb\xbf' + srt_text(tr('[UTF-8 BOM]')).encode('utf-8'),
        'Altyazi Testi.tr.utf16.srt': srt_text(tr('[UTF-16]')).encode('utf-16'),
        'Altyazi Testi.tr.ass': ass_text(tr('[ASS 1254]')).encode('cp1254'),
        'Altyazi Testi.tr.vtt': vtt_text(tr('[WebVTT]')).encode('utf-8'),
        'Altyazi Testi.tr.sub': microdvd_text(tr('[MicroDVD 1254]')).encode('cp1254'),
        'Altyazi Testi.en.srt': srt_text(make_cues('[EN]', EN_LINES)).encode('utf-8'),
        'Altyazi Testi.srt': srt_text(tr('[etiketsiz 1254]')).encode('cp1254'),
    }
    for name, data in side.items():
        write_bytes(os.path.join(SUBS, 'sidecar', name), data)
    # file-name matching (USB folder 01, "Film (2024).mkv")
    match = {
        'Film (2024).tr.forced.srt': ('[forced 1254]', 'cp1254', TR_LINES),
        'Film (2024).en.sdh.srt': ('[EN SDH]', 'utf-8', EN_LINES),
        'film (2024).TR.srt': ('[kucuk harf ad]', 'cp1254', TR_LINES),
        'Film (2024).Turkish.srt': ('[Turkish etiketi]', 'utf-8', TR_LINES),
        'Film (2024) extra.srt': ('[YANLIS: bu dosya yuklenmemeliydi]', 'utf-8', TR_LINES),
        'Baska Film.srt': ('[YANLIS: bu dosya yuklenmemeliydi]', 'utf-8', TR_LINES),
    }
    for name, (tag, enc, lines) in match.items():
        write_bytes(os.path.join(SUBS, 'match', name), srt_text(make_cues(tag, lines, 40)).encode(enc))
    # embedded tracks (MKV / MP4 carry UTF-8)
    emb = {
        'emb_tr.srt': srt_text(make_cues('[gomulu TR]', TR_LINES)),
        'emb_tr_forced.srt': srt_text(make_cues('[gomulu TR zorunlu]', ['(yalnızca yabancı dildeki konuşmalar)'])),
        'emb_en.srt': srt_text(make_cues('[embedded EN]', EN_LINES)),
        'emb_en_sdh.srt': srt_text(make_cues('[embedded EN SDH]', ['[door creaks] ' + EN_LINES[0]])),
        'emb_tr.ass': ass_text(make_cues('[gomulu ASS]', TR_LINES)),
    }
    for name, text in emb.items():
        write_bytes(os.path.join(SUBS, 'embedded', name), text.encode('utf-8'))
    # files the test add-ons offer (served at /subfiles/<name>)
    web = {
        'stream_tr_1254.srt': srt_text(tr('[akis 1254]')).encode('cp1254'),
        'addon_tr_utf16.srt': srt_text(tr('[eklenti UTF-16]')).encode('utf-16'),
        'addon_tr_1254.ass': ass_text(tr('[eklenti ASS 1254]')).encode('cp1254'),
        'addon_en_bom.srt': b'\xef\xbb\xbf' + srt_text(make_cues('[addon EN BOM]', EN_LINES)).encode('utf-8'),
        'addon_en.vtt': vtt_text(make_cues('[addon EN WebVTT]', EN_LINES)).encode('utf-8'),
        'addon_tr_utf8.srt': srt_text(tr('[altyazi eklentisi UTF-8]')).encode('utf-8'),
        'addon_en_gzip.srt': srt_text(make_cues('[subs add-on EN gzip]', EN_LINES)).encode('utf-8'),
        'addon_en_utf8.srt': srt_text(make_cues('[subs add-on EN]', EN_LINES)).encode('utf-8'),
        'addon_tr_1254.srt': srt_text(tr('[altyazi eklentisi 1254]')).encode('cp1254'),
        'addon_tr.html': b'<!doctype html><html><body><h1>Please log in</h1></body></html>',
    }
    for name, data in web.items():
        write_bytes(os.path.join(SUBS, 'web', name), data)
    zbuf = os.path.join(SUBS, 'web', 'addon_tr.zip')
    with zipfile.ZipFile(zbuf, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('altyazi.srt', srt_text(tr('[zip]')).encode('cp1254'))
    # a file above the app's 6 MiB limit
    big = srt_text(make_cues('[buyuk]', TR_LINES, 120)).encode('cp1254')
    write_bytes(os.path.join(SUBS, 'web', 'addon_tr_big.srt'), big * (7 * 1024 * 1024 // len(big) + 1))
    log('subtitles: %d sidecars, %d matching files, %d embedded, %d add-on files' % (len(side), len(match), len(emb),
                                                                                    len(web) + 2))


# ---------------------------------------------------------------------------------------------------- audio

def voice_clip(text, seconds, path):
    if os.path.exists(path):
        return path
    ffmpeg(['-f', 'lavfi', '-i', "flite=text='%s':voice=slt" % text.replace("'", ''),
            '-af', 'apad=whole_dur=%s,atrim=0:%s' % (seconds, seconds), '-ar', '48000', '-ac', '1', path])
    return path


def audio_wav(kind, seconds):
    """A WAV for one audio track: a spoken name every 10 s + a 1 s sync beep (stereo), or the 5.1 channel walk."""
    os.makedirs(WORK, exist_ok=True)
    path = os.path.join(WORK, 'audio_%s_%ds.wav' % (kind, seconds))
    if os.path.exists(path):
        return path
    beep = "aevalsrc='0.22*sin(2*PI*%d*t)*lt(mod(t,1),0.08)':s=48000:d=%d"
    if kind == 'walk51':
        clips = []
        for ch, name in WALK:
            clips.append(voice_clip(name, 2, os.path.join(WORK, 'walk_%s.wav' % ch)))
        cycle = os.path.join(WORK, 'walk_cycle.wav')
        if not os.path.exists(cycle):
            parts = []
            args = []
            for i, c in enumerate(clips):
                args += ['-i', c]
                tone = ',volume=1.0' if i != 3 else ',volume=0.6'
                parts.append('[%d:a]adelay=%d,apad=whole_dur=12,atrim=0:12%s[c%d]' % (i, i * 2000, tone, i))
            lfe = "aevalsrc='0.5*sin(2*PI*60*t)*between(t,6,8)':s=48000:d=12[lfe];[c3][lfe]amix=inputs=2:normalize=0[c3m]"
            graph = ';'.join(parts + [lfe]) + ';[c0][c1][c2][c3m][c4][c5]join=inputs=6:channel_layout=5.1(side):' \
                'map=0.0-FL|1.0-FR|2.0-FC|3.0-LFE|4.0-SL|5.0-SR[out]'
            ffmpeg(args + ['-filter_complex', graph, '-map', '[out]', '-ar', '48000', cycle])
        ffmpeg(['-stream_loop', '-1', '-i', cycle, '-t', str(seconds), '-ar', '48000', path])
        return path
    text, freq = VOICES[kind]
    clip = voice_clip(text, 10, os.path.join(WORK, 'voice_%s.wav' % kind))
    ffmpeg(['-stream_loop', '-1', '-i', clip, '-f', 'lavfi', '-i', beep % (freq, seconds),
            '-filter_complex', '[0:a]atrim=0:%d,asetpts=N/SR/TB[v];[v][1:a]amix=inputs=2:normalize=0,'
            'pan=stereo|c0=c0|c1=c0[out]' % seconds, '-map', '[out]', '-t', str(seconds), '-ar', '48000', path])
    return path


ACODEC = {
    'aac': lambda k, ch: ['aac', '-b:a:{i}', '%dk' % (k or (384 if ch == 6 else 160))],
    'ac3': lambda k, ch: ['ac3', '-b:a:{i}', '640k'],
    'eac3': lambda k, ch: ['eac3', '-b:a:{i}', '640k'],
    'dts': lambda k, ch: ['dca', '-strict', '-2', '-b:a:{i}', '1509k'],
    'truehd': lambda k, ch: ['truehd', '-strict', '-2'],
    'opus': lambda k, ch: ['libopus', '-b:a:{i}', '256k' if ch == 6 else '128k'] + (['-mapping_family', '1'] if ch == 6 else []),
    'flac': lambda k, ch: ['flac'],
    'mp3': lambda k, ch: ['libmp3lame', '-b:a:{i}', '192k'],
    'mp2': lambda k, ch: ['mp2', '-b:a:{i}', '192k'],
}


# ---------------------------------------------------------------------------------------------------- video

def label_file(mid, text):
    """One text file per line (FFmpeg 8's drawtext draws a box glyph for a newline); returns the list of paths."""
    os.makedirs(WORK, exist_ok=True)
    paths = []
    for i, line in enumerate(text.split('\n')):
        path = os.path.join(WORK, 'label_%s_%d.txt' % (mid, i))
        with open(path, 'w', encoding='utf-8') as f:
            f.write(line)
        paths.append(path)
    return paths


def text_lines(paths, font, size, x, y, gap, extra=''):
    """drawtext filters for the lines of label_file(); x / y are expressions or numbers (y of the first line)."""
    return ','.join("drawtext=fontfile='%s':textfile='%s':fontsize=%d:fontcolor=white:x=%s:y=%s%s" % (
        esc_path(font), esc_path(p), size, x, y if i == 0 else '(%s)+%d' % (y, i * (size + gap)), extra)
        for i, p in enumerate(paths))


def video_graph(v, seconds, label_path, out='vout'):
    """The test picture: test pattern, a bar moving at a constant speed (judder), the description, a big clock, the
    frame number and a white square that flashes for 80 ms every second (the audio beeps at the same moment)."""
    w, h = v['w'], v['h']
    rate = v['fps']
    fv = fps_value(rate)
    step = max(2, int(round(960.0 * w / 1920 / fv)))
    bold = FONT_BOLD if os.path.exists(FONT_BOLD) else FONT
    chain = ['testsrc2=size=%dx%d:rate=%s:duration=%d[base]' % (w, h, rate, seconds),
             'color=c=white:size=%dx%d:rate=%s:duration=%d[bar]' % (max(8, w // 64), h, rate, seconds),
             "[base][bar]overlay=x='mod(n*%d,W)':y=0:eval=frame:shortest=1[mv]" % step]
    f = '[mv]'
    if v['noise']:
        f += 'noise=alls=%d:allf=t+u,' % v['noise']
    f += 'drawbox=x=0:y=0:w=iw:h=%d:color=black@0.6:t=fill,' % int(h * 0.15)
    f += text_lines(label_path, FONT, max(12, int(h * 0.034)), str(int(w * 0.03)), str(int(h * 0.025)),
                    int(h * 0.012)) + ','
    f += ("drawtext=fontfile='%s':text='%%{pts\\:hms}':fontsize=%d:fontcolor=white:box=1:boxcolor=black@0.75:"
          "boxborderw=%d:x=(w-tw)/2:y=%d," % (esc_path(bold), int(h * 0.11), max(4, int(h * 0.015)), int(h * 0.42)))
    f += ("drawtext=fontfile='%s':text='%%{n}':fontsize=%d:fontcolor=yellow:box=1:boxcolor=black@0.6:boxborderw=6:"
          "x=%d:y=h-th-%d," % (esc_path(FONT), max(12, int(h * 0.04)), int(w * 0.03), int(h * 0.04)))
    f += "drawbox=x=%d:y=%d:w=%d:h=%d:color=white:t=fill:enable='lt(mod(t,1),0.08)'" % (
        int(w * 0.85), int(h * 0.22), int(h * 0.12), int(h * 0.12))
    if v['interlaced']:
        f += ',tinterlace=mode=interleave_top,setfield=tff'
    if v['hdr']:
        # SDR picture placed in PQ / BT.2020 (reference white 203 cd/m²): a real HDR10 signal for the decoder and
        # display path, not graded HDR content
        f += (',scale=out_color_matrix=bt709:out_range=tv,format=yuv420p,setparams=color_primaries=bt709:'
              'color_trc=bt709:colorspace=bt709:range=tv,zscale=t=linear:npl=203,format=gbrpf32le,'
              'zscale=p=bt2020:t=smpte2084:m=bt2020nc:r=tv:npl=203,format=yuv420p10le')
    elif v['bits'] == 10:
        f += ',format=yuv420p10le'
    else:
        f += ',format=yuv420p'
    chain.append(f + '[%s]' % out)
    return ';'.join(chain)


def video_codec_args(v, container):
    k = v['kbps']
    fv = fps_value(v['fps'])
    gop = str(int(round(fv * (1 if v['interlaced'] else 2))))
    rate = ['-b:v', '%dk' % k, '-maxrate', '%dk' % int(k * 1.5), '-bufsize', '%dk' % (k * 2)]
    if v['codec'] == 'h264':
        a = ['-c:v', 'libx264', '-preset', 'veryfast', '-profile:v', 'high', '-g', gop] + rate
        if v['interlaced']:
            a += ['-flags', '+ilme+ildct', '-x264-params', 'tff=1']
        return a
    if v['codec'] == 'hevc':
        params = 'log-level=error:vbv-maxrate=%d:vbv-bufsize=%d:keyint=%s' % (int(k * 1.5), k * 2, gop)
        if v['hdr']:
            params += ':' + HDR10_X265
        a = ['-c:v', 'libx265', '-preset', 'fast' if v['w'] <= 1920 else 'ultrafast', '-b:v', '%dk' % k,
             '-x265-params', params]
        if v['bits'] == 10:
            a += ['-profile:v', 'main10']
        if v['hdr']:
            a += ['-color_primaries', 'bt2020', '-color_trc', 'smpte2084', '-colorspace', 'bt2020nc']
        if container == 'mp4':
            a += ['-tag:v', 'hvc1']
        return a
    if v['codec'] == 'vp9':
        return ['-c:v', 'libvpx-vp9', '-deadline', 'realtime', '-cpu-used', '8', '-row-mt', '1', '-g', gop] + rate
    if v['codec'] == 'av1':
        return ['-c:v', 'libsvtav1', '-preset', '10', '-crf', '35', '-g', gop]
    if v['codec'] == 'mpeg2':
        return ['-c:v', 'mpeg2video', '-b:v', '%dk' % k, '-maxrate', '%dk' % int(k * 1.6), '-bufsize', '1835k',
                '-flags', '+ilme+ildct', '-top', '1', '-g', '12', '-aspect', '16:9']
    raise ValueError(v['codec'])


def generate_media(m):
    path = os.path.join(MEDIA, m['file'])
    recipe = dict(m, kit=KIT_VERSION)
    if up_to_date(path, recipe):
        return False
    os.makedirs(MEDIA, exist_ok=True)
    t0 = time.time()
    container = m['file'].rsplit('.', 1)[1]
    seconds = m['seconds']
    label = label_file(m['id'], 'V7 TEST %s  ·  %s\n%s' % (m['id'], m['file'], m['label']))
    args = ['-filter_complex', video_graph(m['video'], seconds, label)]
    inputs = []
    maps = ['-map', '[vout]']
    codec_args = []
    meta = []
    for i, a in enumerate(m.get('audio', [])):
        wav = audio_wav(a['kind'], seconds)
        inputs += ['-i', wav]
        maps += ['-map', '%d:a' % (len(inputs) // 2 - 1)]
        ch = 6 if a['kind'] == 'walk51' else 2
        spec = [x.replace('{i}', str(i)) for x in ACODEC[a['codec']](a['kbps'], ch)]
        codec_args += ['-c:a:%d' % i, spec[0]] + spec[1:] + ['-ac:a:%d' % i, str(ch)]
        if a['lang']:
            meta += ['-metadata:s:a:%d' % i, 'language=' + a['lang']]
        if a['title']:
            meta += ['-metadata:s:a:%d' % i, 'title=' + a['title']]
        meta += ['-disposition:a:%d' % i, 'default' if a['default'] else '0']
    for i, s in enumerate(m.get('subs', [])):
        inputs += ['-i', os.path.join(SUBS, 'embedded', s['fixture'])]
        maps += ['-map', '%d:s' % (len(inputs) // 2 - 1)]
        meta += ['-metadata:s:s:%d' % i, 'language=' + s['lang'], '-metadata:s:s:%d' % i, 'title=' + s['title']]
        disp = [d for d, on in (('default', s['default']), ('forced', s['forced']), ('hearing_impaired', s['sdh'])) if on]
        meta += ['-disposition:s:%d' % i, '+'.join(disp) if disp else '0']
    if m.get('subs'):
        codec_args += ['-c:s', 'mov_text' if container == 'mp4' else 'copy']
    vargs = video_codec_args(m['video'], container)
    mux = []
    if container == 'mp4':
        mux = ['-movflags', '+faststart']
    if container == 'ts':
        mux = ['-metadata', 'service_provider=V7 Test', '-metadata', 'service_name=' + m['id']]
    # the inputs (audio WAVs, subtitle files) come first: the filter graph is the video
    ffmpeg(inputs + args + maps + vargs + codec_args + meta + mux + ['-t', str(seconds), path])
    mark_done(path, recipe)
    log('  %-4s %-34s %6.1f MB  %5.0fs' % (m['id'], m['file'], os.path.getsize(path) / 1e6, time.time() - t0))
    return True


# ---------------------------------------------------------------------------------------------------- HLS + live

def generate_hls():
    made = 0
    # three qualities, each labelled with its own height
    out = os.path.join(HLS, 'abr')
    recipe = dict(kind='abr', kit=KIT_VERSION)
    if not up_to_date(os.path.join(out, 'master.m3u8'), recipe):
        shutil.rmtree(out, ignore_errors=True)
        os.makedirs(out)
        graphs, maps, cargs = [], [], []
        for i, (w, h, k) in enumerate([(640, 360, 800), (1280, 720, 3000), (1920, 1080, 6000)]):
            lab = label_file('abr%d' % i, 'V7 TEST HLS  ·  kalite %dp (%d kb/s)\nUyarlanabilir akis: master.m3u8' % (h, k))
            graphs.append(video_graph(V('h264', w, h, '24', k), 120, lab, out='v%d' % i).replace('[base]', '[b%d]' % i)
                          .replace('[bar]', '[r%d]' % i).replace('[mv]', '[m%d]' % i))
            maps += ['-map', '[v%d]' % i, '-map', '0:a']
            cargs += ['-c:v:%d' % i, 'libx264', '-b:v:%d' % i, '%dk' % k, '-maxrate:v:%d' % i, '%dk' % int(k * 1.3),
                      '-bufsize:v:%d' % i, '%dk' % (k * 2)]
        ffmpeg(['-i', audio_wav('voice-en', 120), '-filter_complex', ';'.join(graphs)] + maps + cargs +
               ['-preset', 'veryfast', '-g', '48', '-keyint_min', '48', '-sc_threshold', '0', '-c:a', 'aac', '-b:a', '128k',
                '-f', 'hls', '-hls_time', '4', '-hls_playlist_type', 'vod', '-master_pl_name', 'master.m3u8',
                '-var_stream_map', 'v:0,a:0 v:1,a:1 v:2,a:2', '-hls_segment_filename', os.path.join(out, 'v%v_%03d.ts'),
                os.path.join(out, 'v%v.m3u8')])
        mark_done(os.path.join(out, 'master.m3u8'), recipe)
        made += 1
    # alternative audio renditions (TR / EN)
    out = os.path.join(HLS, 'multiaudio')
    recipe = dict(kind='multiaudio', kit=KIT_VERSION)
    if not up_to_date(os.path.join(out, 'master.m3u8'), recipe):
        shutil.rmtree(out, ignore_errors=True)
        os.makedirs(out)
        lab = label_file('hlsaudio', 'V7 TEST HLS  ·  alternatif ses: Turkce / English\nEXT-X-MEDIA TYPE=AUDIO')
        ffmpeg(['-i', audio_wav('voice-tr', 120), '-i', audio_wav('voice-en', 120),
                '-filter_complex', video_graph(V('h264', 1280, 720, '24', 2500), 120, lab), '-map', '[vout]',
                '-map', '0:a', '-map', '1:a', '-c:v', 'libx264', '-preset', 'veryfast', '-b:v', '2500k', '-g', '48',
                '-sc_threshold', '0', '-c:a', 'aac', '-b:a', '128k', '-f', 'hls', '-hls_time', '4',
                '-hls_playlist_type', 'vod', '-master_pl_name', 'master.m3u8',
                '-var_stream_map', 'v:0,agroup:aud a:0,agroup:aud,language:tur,name:Turkce,default:yes '
                                   'a:1,agroup:aud,language:eng,name:English',
                '-hls_segment_filename', os.path.join(out, 's%v_%03d.ts'), os.path.join(out, 'p%v.m3u8')])
        mark_done(os.path.join(out, 'master.m3u8'), recipe)
        made += 1
    # fMP4 segments with HEVC
    out = os.path.join(HLS, 'fmp4hevc')
    recipe = dict(kind='fmp4hevc', kit=KIT_VERSION)
    if not up_to_date(os.path.join(out, 'index.m3u8'), recipe):
        shutil.rmtree(out, ignore_errors=True)
        os.makedirs(out)
        lab = label_file('hlsfmp4', 'V7 TEST HLS  ·  fMP4 (CMAF) + HEVC 1080p24\n#EXT-X-MAP')
        ffmpeg(['-i', audio_wav('voice-en', 60), '-filter_complex', video_graph(V('hevc', 1920, 1080, '24', 5000), 60, lab),
                '-map', '[vout]', '-map', '0:a', '-c:v', 'libx265', '-preset', 'fast', '-b:v', '5000k', '-tag:v', 'hvc1',
                '-x265-params', 'log-level=error:keyint=48:min-keyint=48:scenecut=0', '-c:a', 'aac', '-b:a', '128k',
                '-f', 'hls', '-hls_time', '4', '-hls_playlist_type', 'vod', '-hls_segment_type', 'fmp4',
                '-hls_fmp4_init_filename', 'init.mp4', '-hls_segment_filename', os.path.join(out, 'seg_%03d.m4s'),
                os.path.join(out, 'index.m3u8')])
        mark_done(os.path.join(out, 'index.m3u8'), recipe)
        made += 1
    # AES-128 (the key is fetched from this server, relative to the playlist)
    out = os.path.join(HLS, 'aes')
    recipe = dict(kind='aes', kit=KIT_VERSION)
    if not up_to_date(os.path.join(out, 'index.m3u8'), recipe):
        shutil.rmtree(out, ignore_errors=True)
        os.makedirs(out)
        key = hashlib.sha256(b'v7-testkit-aes').digest()[:16]   # a public test key: nothing to protect
        write_bytes(os.path.join(out, 'key.bin'), key)
        info = os.path.join(WORK, 'aes_keyinfo.txt')
        with open(info, 'w') as f:
            f.write('key.bin\n%s\n' % os.path.join(out, 'key.bin'))
        lab = label_file('hlsaes', 'V7 TEST HLS  ·  AES-128 sifreli parcalar\n#EXT-X-KEY METHOD=AES-128')
        ffmpeg(['-i', audio_wav('voice-en', 60), '-filter_complex', video_graph(V('h264', 1280, 720, '24', 2500), 60, lab),
                '-map', '[vout]', '-map', '0:a', '-c:v', 'libx264', '-preset', 'veryfast', '-b:v', '2500k', '-g', '48',
                '-sc_threshold', '0', '-c:a', 'aac', '-b:a', '128k', '-f', 'hls', '-hls_time', '4',
                '-hls_playlist_type', 'vod', '-hls_key_info_file', info,
                '-hls_segment_filename', os.path.join(out, 'seg_%03d.ts'), os.path.join(out, 'index.m3u8')])
        mark_done(os.path.join(out, 'index.m3u8'), recipe)
        made += 1
    log('hls: %d made' % made)


def generate_live():
    # a 2-minute 720p50 loop as 4-second HLS segments (the server slides a live window over them) and as one
    # MPEG-TS file (sent at its own bitrate, looped)
    out = os.path.join(LIVE, 'hls')
    recipe = dict(kind='livehls', kit=KIT_VERSION)
    if not up_to_date(os.path.join(out, 'vod.m3u8'), recipe):
        shutil.rmtree(out, ignore_errors=True)
        os.makedirs(out)
        lab = label_file('livehls', 'V7 TEST CANLI HLS  ·  720p50 · 3 Mbps\nKayan pencere, 4 s parcalar, 2 dk dongu')
        ffmpeg(['-i', audio_wav('voice-tr', 120), '-filter_complex', video_graph(V('h264', 1280, 720, '50', 3000), 120, lab),
                '-map', '[vout]', '-map', '0:a', '-c:v', 'libx264', '-preset', 'veryfast', '-b:v', '3000k',
                '-maxrate', '3600k', '-bufsize', '6000k', '-g', '100', '-keyint_min', '100', '-sc_threshold', '0',
                '-c:a', 'aac', '-b:a', '128k', '-f', 'hls', '-hls_time', '4', '-hls_playlist_type', 'vod',
                '-hls_segment_filename', os.path.join(out, 'seg%03d.ts'), os.path.join(out, 'vod.m3u8')])
        mark_done(os.path.join(out, 'vod.m3u8'), recipe)
    out = os.path.join(LIVE, 'ts')
    recipe = dict(kind='livets', kit=KIT_VERSION)
    if not up_to_date(os.path.join(out, 'loop.ts'), recipe):
        os.makedirs(out, exist_ok=True)
        lab = label_file('livets', 'V7 TEST CANLI MPEG-TS  ·  1080i50 · 8 Mbps\nSunucu kendi hizinda gonderir (IPTV kanali gibi)')
        ffmpeg(['-i', audio_wav('voice-tr', 120), '-filter_complex',
                video_graph(V('h264', 1920, 1080, '50', 8000, noise=4, interlaced=True), 120, lab),
                '-map', '[vout]', '-map', '0:a'] + video_codec_args(V('h264', 1920, 1080, '50', 8000, interlaced=True), 'ts') +
               ['-c:a', 'mp2', '-b:a', '192k', '-muxrate', '9500k', '-f', 'mpegts', os.path.join(out, 'loop.ts')])
        mark_done(os.path.join(out, 'loop.ts'), recipe)
    log('live: ready')


def generate_art():
    os.makedirs(ART, exist_ok=True)
    items = [('poster_switch', 'Kaynak\nDegistirme'), ('poster_subs1', 'Altyazi\nSaglayici 1'),
             ('poster_subs2', 'Altyazi\nSaglayici 2'), ('poster_series', 'V7 Test\nDizisi'), ('poster_open', 'Acik\nFilm'),
             ('logo', 'V7\nTEST')]
    for name, text in items:
        path = os.path.join(ART, name + '.png')
        if os.path.exists(path):
            continue
        lab = label_file('art_' + name, text)
        size = '300x300' if name == 'logo' else '400x600'
        fs = 56 if name == 'logo' else 48
        top = '(h-%d)/2' % (len(lab) * (fs + 12) - 12)
        ffmpeg(['-f', 'lavfi', '-i', 'gradients=size=%s:c0=0x1c3d5a:c1=0x6a2c70:duration=1:speed=0' % size,
                '-vf', text_lines(lab, FONT_BOLD if os.path.exists(FONT_BOLD) else FONT, fs, '(w-tw)/2', top, 12),
                '-frames:v', '1', path])
    log('art: ready')


def probe(path):
    out = run(['ffprobe', '-v', 'error', '-show_streams', '-show_format', '-of', 'json', path])
    d = json.loads(out)
    info = dict(file=os.path.basename(path), bytes=os.path.getsize(path),
                seconds=round(float(d['format'].get('duration', 0) or 0), 2),
                kbps=int(int(d['format'].get('bit_rate', 0) or 0) / 1000), streams=[])
    for s in d['streams']:
        e = dict(type=s.get('codec_type'), codec=s.get('codec_name'), profile=s.get('profile', ''))
        if s.get('codec_type') == 'video':
            e.update(w=s.get('width'), h=s.get('height'), fps=s.get('r_frame_rate'), pix_fmt=s.get('pix_fmt'),
                     field_order=s.get('field_order', ''), transfer=s.get('color_transfer', ''),
                     primaries=s.get('color_primaries', ''))
        if s.get('codec_type') == 'audio':
            e.update(channels=s.get('channels'), layout=s.get('channel_layout', ''))
        tags = s.get('tags', {})
        e.update(lang=tags.get('language', ''), title=tags.get('title', ''))
        disp = s.get('disposition', {})
        e['flags'] = [k for k in ('default', 'forced', 'hearing_impaired') if disp.get(k)]
        info['streams'].append(e)
    return info


def write_index():
    index = {}
    for m in MEDIA_LIST:
        p = os.path.join(MEDIA, m['file'])
        if os.path.exists(p):
            index[m['id']] = dict(probe(p), id=m['id'], label=m['label'], group=m['group'])
    with open(os.path.join(KIT, 'media-index.json'), 'w', encoding='utf-8') as f:
        json.dump(index, f, ensure_ascii=False, indent=1)
    return index


def download_open_movies():
    os.makedirs(OPEN, exist_ok=True)
    for mv in OPEN_MOVIES:
        target = os.path.join(OPEN, mv['file'])
        if os.path.exists(target):
            continue
        log('downloading %s (%s) ...' % (mv['name'], mv['note']))
        tmp = target + '.part'
        try:
            src = mv['url']
            dl = tmp + ('.zip' if src.endswith('.zip') else '')
            run(['curl', '-fL', '--retry', '3', '--proto', '=https', '-o', dl, src])
            if src.endswith('.zip'):
                with zipfile.ZipFile(dl) as z:
                    names = [n for n in z.namelist() if n.endswith(mv['file'])]
                    if not names:
                        raise RuntimeError('the archive has no ' + mv['file'])
                    with z.open(names[0]) as zf, open(tmp, 'wb') as out:
                        shutil.copyfileobj(zf, out)
                os.remove(dl)
            os.replace(tmp, target)
        except Exception as e:   # noqa: BLE001 - one movie failing must not stop the others
            log('  not downloaded: %s' % str(e).splitlines()[0])
            for p in (tmp, tmp + '.zip'):
                if os.path.exists(p):
                    os.remove(p)


def prepare(only=None, open_movies=False):
    for tool in ('ffmpeg', 'ffprobe'):
        if not shutil.which(tool):
            sys.exit('%s is missing: sudo apt install ffmpeg' % tool)
    groups = set(only or GROUPS)
    os.makedirs(KIT, exist_ok=True)
    make_subtitles()
    t0 = time.time()
    todo = [m for m in MEDIA_LIST if m['group'] in groups]
    log('media: %d files (only missing or changed ones are encoded; the first run takes 10-20 minutes)' % len(todo))
    for m in todo:
        generate_media(m)
    if 'hls' in groups:
        generate_hls()
    if 'live' in groups:
        generate_live()
    if 'art' in groups:
        generate_art()
    if open_movies:
        download_open_movies()
    index = write_index()
    total = sum(os.path.getsize(os.path.join(dp, f)) for dp, _, fs in os.walk(KIT) for f in fs
                if not dp.startswith(SESSIONS))
    log('prepared in %.0fs: %d media files verified with ffprobe, %.1f GB in %s' % (time.time() - t0, len(index),
                                                                                   total / 1e9, KIT))


# ---------------------------------------------------------------------------------------------------- network

def lan_address():
    try:
        out = run(['ip', '-4', 'route', 'get', '1.1.1.1'])
        m = re.search(r'\bsrc (\d+\.\d+\.\d+\.\d+)', out)
        if m:
            return m.group(1)
    except Exception:   # noqa: BLE001
        pass
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(('192.0.2.1', 9))   # TEST-NET: no packet is sent for a UDP connect
        return s.getsockname()[0]
    finally:
        s.close()


def private(ip):
    a = ipaddress.ip_address(ip)
    return a.is_private or a.is_loopback or a.is_link_local


# ---------------------------------------------------------------------------------------------------- catalog (shared)

def media_url(base, mid):
    return '%s/media/%s' % (base, quote_path(MEDIA_BY_ID[mid]['file']))


def network_links(base):
    """(file name, title, url, expected) for the .strm files and the playlist."""
    m = lambda mid: media_url(base, mid)
    v01 = quote_path(MEDIA_BY_ID['V01']['file'])
    return [
        ('01 HTTP MKV H264 1080p24', 'HTTP · MKV H.264 1080p24', m('V01'), 'plays, seeking works (Range)'),
        ('02 HTTP MP4 H264 1080p60', 'HTTP · MP4 H.264 1080p60', m('V03'), 'plays; compare smoothness with USB'),
        ('03 HTTP TS 1080i50', 'HTTP · TS 1080i50', m('V04'), 'plays; combing on motion (no deinterlacing)'),
        ('04 HLS 3 kalite', 'HLS · 3 kalite (ABR)', base + '/hls/abr/master.m3u8', 'the 1080p label shows'),
        ('05 HLS Coklu Ses TR-EN', 'HLS · Türkçe / English ses', base + '/hls/multiaudio/master.m3u8',
         'Options › Audio lists 2 tracks'),
        ('06 HLS fMP4 HEVC', 'HLS · fMP4 + HEVC', base + '/hls/fmp4hevc/index.m3u8', 'plays (HEVC 1080p24)'),
        ('07 HLS AES-128', 'HLS · AES-128', base + '/hls/aes/index.m3u8', 'plays (key fetched)'),
        ('08 Canli HLS', 'Canlı · HLS kayan pencere', base + '/live/hls/index.m3u8', 'live: no seeking, keeps going'),
        ('09 Canli MPEG-TS', 'Canlı · MPEG-TS 1080i50', base + '/live/ts/stream.ts', 'live channel, keeps going'),
        ('10 Yavas Sunucu 4Mbps', 'Hata · yavaş sunucu (4 Mbit/s)', base + '/fault/slow4/media/' + v01,
         '8 Mbps file over 4 Mbit/s: buffering, then recovers'),
        ('11 Kopan Baglanti', 'Hata · bağlantı kopuyor', base + '/fault/drop/media/' + v01,
         'the connection drops after ~15 s: reconnect, playback continues'),
        ('12 Yanitsiz Sunucu', 'Hata · sunucu yanıt vermiyor', base + '/fault/stall/media/' + v01,
         'error message after the stall timeout, no freeze'),
        ('13 Bulunamadi 404', 'Hata · 404', base + '/fault/404/media/' + v01, 'clear error message'),
        ('14 Sunucu Hatasi 500', 'Hata · 500', base + '/fault/500/media/' + v01, 'clear error message'),
        ('15 Yonlendirme 302', 'Yönlendirme · 302', base + '/fault/redirect/media/' + v01, 'plays (redirect followed)'),
        ('16 HTML Sayfa', 'Hata · HTML sayfası', base + '/fault/html/media/' + v01, 'clear error message, no crash'),
    ]


def short_aliases(base):
    return {'1': media_url(base, 'V01'), '2': base + '/hls/abr/master.m3u8', '3': base + '/live/hls/index.m3u8',
            '4': base + '/live/ts/stream.ts', '5': media_url(base, 'H02'), '6': media_url(base, 'T01')}


def m3u_text(base):
    lines = ['#EXTM3U url-tvg="%s/epg.xml"' % base]
    for i, (_, title, url, _) in enumerate(network_links(base)):
        lines.append('#EXTINF:-1 tvg-id="v7test.%02d" tvg-logo="%s/art/logo.png" group-title="V7 Test",%s' % (
            i + 1, base, title))
        lines.append(url)
    return '\n'.join(lines) + '\n'


def epg_xml(base):
    now = int(time.time())
    start = now - now % 1800 - 7200
    fmt = lambda t: time.strftime('%Y%m%d%H%M%S +0000', time.gmtime(t))
    out = ['<?xml version="1.0" encoding="UTF-8"?>', '<tv generator-info-name="V7 Test Kit">']
    links = network_links(base)
    for i, (_, title, _, _) in enumerate(links):
        out.append('<channel id="v7test.%02d"><display-name>%s</display-name></channel>' % (i + 1, html.escape(title)))
    for i, (_, title, _, expected) in enumerate(links):
        for k in range(0, 52):
            t = start + k * 1800
            out.append('<programme start="%s" stop="%s" channel="v7test.%02d"><title>%s · %02d:%02d</title>'
                       '<desc>%s</desc></programme>' % (fmt(t), fmt(t + 1800), i + 1, html.escape(title),
                                                       time.gmtime(t).tm_hour, time.gmtime(t).tm_min,
                                                       html.escape('Beklenen: ' + expected)))
    out.append('</tv>')
    return '\n'.join(out) + '\n'


def addon_streams(base, vid):
    md = lambda mid: media_url(base, mid)
    if vid == 'v7t:switch':
        return [
            dict(name='V7 Test\n4K HDR10', description='Test.Movie.2160p.WEB-DL.HDR10.HEVC.DDP5.1', url=md('H04'),
                 behaviorHints=dict(filename='Test.Movie.2160p.WEB-DL.HDR10.HEVC.DDP5.1.mkv', bingeGroup='v7t-4k')),
            dict(name='V7 Test\n4K DV', description='Test.Movie.2160p.DV.HEVC.Atmos (the file is really HDR10)',
                 url=md('H04')),
            dict(name='V7 Test\nAV1', description='Test.Movie.1080p.WEB-DL.AV1.Opus', url=md('A01')),
            dict(name='V7 Test\n1080p HEVC 10bit', description='Test.Movie.1080p.BluRay.10bit.x265', url=md('H02')),
            dict(name='V7 Test\n1080p HEVC', description='Test.Movie.1080p.WEB-DL.x265.AAC', url=md('H01')),
            dict(name='V7 Test\n1080p TR Dublaj', description='Test.Movie.1080p.WEB-DL.x264.Turkce.Dublaj',
                 url=md('T01'), behaviorHints=dict(filename='Test.Movie.1080p.WEB-DL.x264.Turkce.Dublaj.mkv')),
            dict(name='V7 Test\n1080p EN', description='Test.Movie.1080p.BluRay.x264.ENG.AAC', url=md('V01')),
            dict(name='V7 Test\n720p', description='Test.Movie.720p.WEB.x264', url=md('V05')),
            dict(name='V7 Test\n1080p (bozuk)', description='Test.Movie.1080p.x264 (404 on purpose)',
                 url=base + '/fault/404/media/missing.mkv'),
        ]
    if vid == 'v7t:fallback':
        # the automatic choice takes the first 1080p (the add-on's order breaks the tie): it is dead, so the player
        # hands over to the next one by itself
        return [dict(name='V7 Test\n1080p', description='Fallback.Test.1080p.WEB-DL.x264 (404 on purpose)',
                     url=base + '/fault/404/media/missing-fallback.mkv'),
                dict(name='V7 Test\n1080p', description='Fallback.Test.1080p.BluRay.x264', url=md('V01'))]
    if vid in ('v7t:subs1', 'v7t:subs2'):
        st = dict(name='V7 Test\n720p', description='Altyazi.Testi.720p.x264', url=md('S01'),
                  behaviorHints=dict(filename='Altyazi.Testi.720p.x264.mkv',
                                     videoSize=os.path.getsize(os.path.join(MEDIA, MEDIA_BY_ID['S01']['file']))
                                     if os.path.exists(os.path.join(MEDIA, MEDIA_BY_ID['S01']['file'])) else 0))
        if vid == 'v7t:subs1':
            st['subtitles'] = [dict(id='st1', url=base + '/subfiles/stream_tr_1254.srt', lang='tur')]
        return [st]
    m = re.match(r'^v7t:series:(\d):(\d)$', vid)
    if m:
        eid = 'E%s%s' % (m.group(1), m.group(2))
        if eid in MEDIA_BY_ID:
            return [dict(name='V7 Test\n720p', description='V7.Test.Dizisi.S%02dE%02d.720p' % (int(m.group(1)), int(m.group(2))),
                         url=md(eid), behaviorHints=dict(bingeGroup='v7t-series-720p'))]
    for mv in OPEN_MOVIES:
        if vid == mv['id'] and os.path.exists(os.path.join(OPEN, mv['file'])):
            return [dict(name='V7 Test\nAcik film', description=mv['note'],
                         url='%s/open/%s' % (base, quote_path(mv['file'])))]
    return []


def alt_streams(base, vid):
    """The second test add-on (/alt): lists nothing, offers other sources for the main add-on's titles."""
    md = lambda mid: media_url(base, mid)
    if vid == 'v7t:switch':
        return [dict(name='V7 Yedek\n720p', description='Test.Movie.720p.WEB.x264 (second add-on)', url=md('V05'))]
    if vid == 'v7t:fallback':
        return [dict(name='V7 Yedek\n720p', description='Fallback.Test.720p.WEB.x264 (second add-on)', url=md('V05'))]
    m = re.match(r'^v7t:series:(\d):(\d)$', vid)
    if m:
        eid = 'E%s%s' % (m.group(1), m.group(2))
        if eid in MEDIA_BY_ID:
            return [dict(name='V7 Yedek\n720p TR Dublaj',
                         description='V7.Test.Dizisi.S%02dE%02d.720p.Turkce.Dublaj (second add-on)' % (
                             int(m.group(1)), int(m.group(2))),
                         url=md(eid), behaviorHints=dict(bingeGroup='v7t-alt-dub'))]
    return []


def addon_subtitles(base, vid, which):
    s = lambda n, lang, sid: dict(id=sid, url='%s/subfiles/%s' % (base, n), lang=lang)
    if which == 'main':
        if vid == 'v7t:subs1':
            return [s('addon_tr_utf16.srt', 'tur', 'a1'), s('addon_tr_1254.ass', 'tur', 'a2'),
                    s('addon_en_bom.srt', 'eng', 'a3'), s('addon_en.vtt', 'eng', 'a4')]
        if vid == 'v7t:subs2':
            return [s('addon_tr.zip', 'tur', 'b1'), s('addon_tr.html', 'tur', 'b2'),
                    dict(id='b3', url=base + '/fault/404/subfiles/addon_en_utf8.srt', lang='eng'),
                    dict(id='b4', url=base + '/fault/stall/subfiles/addon_en_utf8.srt', lang='eng')]
        return []
    if vid == 'v7t:subs1':
        return [s('addon_tr_utf8.srt', 'tur', 'c1'), s('addon_en_gzip.srt', 'eng', 'c2'),
                dict(id='c3', url=base + '/fault/redirect/subfiles/addon_en_utf8.srt', lang='eng')]
    if vid == 'v7t:subs2':
        return [s('addon_tr_big.srt', 'tur', 'd1'), s('addon_tr_1254.srt', 'tur', 'd2'), s('addon_en_utf8.srt', 'eng', 'd3')]
    if vid.startswith('v7t:series:'):
        return [s('addon_tr_1254.srt', 'tur', 'e1')]
    return []


def addon_metas(base):
    poster = lambda n: '%s/art/%s.png' % (base, n)
    movies = [
        dict(id='v7t:fallback', type='movie', name='Otomatik Geçiş Testi', poster=poster('poster_switch'),
             description='İlk seçilen kaynak bozuk (404): oynatıcı kendiliğinden sıradaki kaynağa geçmeli. İkinci '
                         'eklenti (/alt) eklenmişse bir yedek kaynak daha görünür.', releaseInfo='2026'),
        dict(id='v7t:switch', type='movie', name='Kaynak Değiştirme Testi', poster=poster('poster_switch'),
             description='9 akış: 4K HDR10, 4K DV, AV1, HEVC 10-bit, HEVC, 1080p Türkçe dublaj, 1080p İngilizce, 720p, '
                         'bozuk (404). Otomatik seçim ve Seçenekler › Kaynak testi.', releaseInfo='2026'),
        dict(id='v7t:subs1', type='movie', name='Altyazı Sağlayıcı Testi 1', poster=poster('poster_subs1'),
             description='Akışın kendi altyazısı + iki eklentiden 7 dosya (1254, UTF-16, ASS, BOM, WebVTT, gzip, '
                         'yönlendirme). Hepsi yüklenmeli.', releaseInfo='2026'),
        dict(id='v7t:subs2', type='movie', name='Altyazı Sağlayıcı Testi 2', poster=poster('poster_subs2'),
             description='Hatalı sağlayıcılar: zip, HTML, 404, yanıtsız, 7 MB. Yalnızca 2 geçerli dosya yüklenmeli; '
                         'oynatma etkilenmemeli.', releaseInfo='2026'),
    ]
    for mv in OPEN_MOVIES:
        if os.path.exists(os.path.join(OPEN, mv['file'])):
            movies.append(dict(id=mv['id'], type='movie', name=mv['name'], poster=poster('poster_open'),
                               description=mv['note'], releaseInfo=mv['name'][-5:-1]))
    series = [dict(id='v7t:series', type='series', name='V7 Test Dizisi', poster=poster('poster_series'),
                   description='2 sezon × 3 bölüm (25 sn). Sonraki bölüm ve İzlemeye Devam testi.', releaseInfo='2026')]
    return movies, series


def addon_meta(base, mtype, mid):
    movies, series = addon_metas(base)
    for m in movies + series:
        if m['id'] == mid and m['type'] == mtype:
            m = dict(m)
            if mtype == 'series':
                m['videos'] = [dict(id='v7t:series:%d:%d' % (s, e), title='Bölüm %d' % e, season=s, episode=e,
                                    released='2026-0%d-0%dT00:00:00.000Z' % (s, e)) for s in (1, 2) for e in (1, 2, 3)]
            return m
    return None


# ---------------------------------------------------------------------------------------------------- checklist

CHECKLIST = [
    ('setup', 'Setup', [
        ('setup.install', 'Install the test package',
         'Install the checkpoint PKG over V7 Player (the newest docs/checkpoint-v7-media-*.txt names it; Debug Settings › Game › '
         'Package Installer). Your sources and settings stay.',
         'V7 Player opens with your sources; Settings › Diagnostics › Build shows the build id of that file.'),
        ('setup.prefs', 'Playback preferences',
         'Settings › Playback (Oynatma): Preferred audio language = Türkçe; Subtitles (Altyazılar) = On when available '
         '(Varsa açık); Preferred subtitle language = Türkçe.', 'Saved.'),
        ('setup.usb', 'USB drive', 'Plug in the USB drive the kit wrote (folder V7-TestKit).',
         'Home › Local Media (Yerel Medya) lists the USB drive.'),
    ]),
    ('subs', 'Subtitle files on USB (01 Altyazi Testleri)', [
        ('subs.turkish', 'Turkish characters (Windows-1254)',
         'Play "Altyazi Testi". Wait for the first cue at 00:05.',
         'A Turkish subtitle turns on by itself and shows ş ğ ı İ Ş Ğ correctly ("Pijamalı hasta yağız şoföre"). '
         'Wrong: þ ð ý Ý Þ Ð. Take a photo either way.'),
        ('subs.tracks', 'Every subtitle file is a track',
         'Options (Seçenekler) › Subtitles (Altyazılar).',
         '9 external (harici) tracks: [1254], [UTF-8], [UTF-8 BOM], [UTF-16], [ASS 1254], [WebVTT], [MicroDVD 1254], '
         '[EN], [etiketsiz 1254] (the last one is Turkish by its text). Pick each: every one shows correct Turkish '
         '(EN: English).'),
        ('subs.timing', 'Cues appear on time',
         'With any track: each cue starts with its due time, e.g. "[1254]  00:15". Compare with the big clock.',
         'Every cue appears when the clock shows its time (±0.2 s) and stays 3 s.'),
        ('subs.delay', 'Options › Subtitles › Timing',
         'Set Timing (Zamanlama) to "+2 s (later)". Watch the next cue. Then "−2 s (earlier)", then "In sync".',
         '+2 s: the cue "00:25" appears at clock 00:27. −2 s: at 00:23. The value stays when you switch tracks; '
         'another video starts in sync.'),
        ('subs.ass', 'ASS styling', 'Pick "[ASS 1254]".', 'Yellow text; every 4th cue at the top of the picture.'),
        ('subs.match', 'File name matching',
         'Play "Film (2024)". Options › Subtitles.',
         '4 external tracks: [forced 1254], [EN SDH], [kucuk harf ad], [Turkish etiketi]. Never "[YANLIS ...]".'),
    ]),
    ('tracks', 'Several audio and subtitle tracks (02)', [
        ('tracks.mkv', 'MKV with 3 audio + 5 subtitle tracks',
         'Play "Coklu Ses ve Altyazi.mkv". Listen; open Options › Audio, then Subtitles.',
         'Starts with the Turkish voice ("Turkish audio track") and the Turkish subtitle. Audio lists Türkçe, '
         'English 5.1, Commentary; subtitles list 5 tracks (forced and SDH marked).'),
        ('tracks.switch', 'Switch audio during playback',
         'Pick "English 5.1": six voices name the speakers (front left ... surround right).',
         'All six are audible on stereo (the 5.1 track is downmixed); no gap longer than ~0.5 s when switching.'),
        ('tracks.mp4', 'MP4 with mov_text subtitles', 'Play "Coklu Ses ve Altyazi.mp4".',
         'Turkish audio + Turkish subtitle; English selectable.'),
    ]),
    ('decode', 'Decoding on the console (03-07)', [
        ('decode.h264', 'H.264 1080p24 / 1080p50 / 1080p60 / 720p50',
         'Play each file in "03 H.264" for 30 s. Turn on Options › Technical info.',
         'Smooth moving bar; the frame counter never jumps; the white square and the beep stay together. Note '
         'dropped frames from Technical info.'),
        ('decode.interlaced', 'Interlaced 1080i50', 'Play "H264 1080i50 12Mbps.ts".',
         'Plays; combing (comb-like edges) on the moving bar is expected: V7 has no deinterlacer yet. Note it.'),
        ('decode.4k', '4K H.264 and 4K HEVC HDR10', 'Play "H264 2160p30 25Mbps.mp4" and "HEVC 2160p24 HDR10 20Mbps.mkv".',
         'Expected too heavy for software decoding: note the fps / dropped frames and whether the app stays '
         'responsive (Back must work).'),
        ('decode.bitrate', 'Bitrate ladder', 'Play the 5 / 10 / 20 / 40 Mbps files in "04 Bit Hizi".',
         'Note the highest one that plays without dropped frames.'),
        ('decode.hevc', 'HEVC 8-bit / 10-bit / HDR10 / 1080p60', 'Play each file in "05 HEVC ve HDR".',
         '8-bit: plays. 10-bit and HDR10: note picture (normal / washed out / green / black) and smoothness.'),
        ('decode.other', 'VP9, AV1, MPEG-2', 'Play each file in "06 Diger Kodekler".',
         'VP9 and MPEG-2 play. AV1: a clear error message ("cannot play"), no crash.'),
        ('decode.audio', 'Audio codecs', 'Play each file in "07 Ses Kodekleri" for one walk (12 s).',
         'AC-3, E-AC-3, AAC 5.1, DTS, TrueHD, Opus, FLAC: all six speaker names audible (LFE may be silent); '
         'MP3 / MP2: the voice. Note any that is silent or fails.'),
    ]),
    ('net', 'Network streams (08 Ag Akislari, .strm)', [
        ('net.http', 'Direct HTTP (01-03)', 'Play the first three .strm files; seek forward and back.',
         'Each plays; seeking works; Technical info shows the same codec as the USB file.'),
        ('net.hls', 'HLS (04-07)', 'Play 04-07.',
         '04: the label shows "kalite 1080p" after a few seconds. 05: Options › Audio lists Turkce and English. '
         '06 and 07 play.'),
        ('net.live', 'Live (08-09)', 'Play 08 and 09 for 2 minutes each.',
         'Both keep playing across the 2-minute loop (a short glitch at the loop point is OK).'),
        ('net.faults', 'Failures (10-16)', 'Play each; wait up to 60 s.',
         '10: buffering, then plays. 11: a reconnect, then plays on. 12-14, 16: an error message, Back works. '
         '15: plays.'),
        ('net.sidecar', 'A .strm with a local subtitle file', 'Play "Ag Akisi" (it streams from the PC).',
         'Plays over HTTP with the Turkish subtitle from the USB drive ("[1254]").'),
        ('net.address', 'Local Media › Open a stream address', 'Type the address from the kit README (…:7777/1).',
         'The 1080p24 H.264 test video plays; a wrong address shows a message.'),
    ]),
    ('m3u', 'Playlist (My Playlists › Import from USB)', [
        ('m3u.import', 'Import the playlist', 'My Playlists (Listelerim) › Import from USB (USB\'den al) › '
                                              '"V7 Test Kanallari". Open it as a source.',
         '16 channels in group "V7 Test" with the V7 TEST logo (an imported playlist has no programme guide).'),
        ('m3u.zap', 'Zapping', 'Switch between channels 04, 08, 09.', 'Each starts; no stale picture or sound.'),
        ('m3u.guide', 'Optional: the playlist by its address (with a guide)',
         'Add a playlist (M3U) source with the address http://<PC>:7777/v7.m3u.',
         'The same 16 channels; the guide shows half-hour programmes "… · HH:MM" whose text says what to expect.'),
    ]),
    ('stremio', 'Stremio test add-on (sources, subtitles)', [
        ('stremio.add', 'Add the test add-on',
         'Add a source: type Stremio, address http://<PC>:7777 (shown on the kit page). Then add a second Stremio '
         'source: http://<PC>:7777/subs',
         'First: catalogs "V7 Test Kit". Second: "Subtitles add-on" message, it stays a helper (never opens as a '
         'source; your active source stays).'),
        ('stremio.auto', 'Automatic stream choice', 'Open "Kaynak Değiştirme Testi" and play.',
         'Plays the Turkish dub stream ("1080p TR Dublaj", Turkish voice) - not 4K, DV, AV1 or 10-bit.'),
        ('stremio.source', 'Options › Source', 'Options › Source (Kaynak): look at the list.',
         '9 lines; 4K / DV marked "likely too heavy", AV1 "not supported", 10-bit "may not play". The playing one '
         'gets ✓ with measured values (1920×1080, h264 ...).'),
        ('stremio.switch', 'Switch streams', 'Pick "1080p EN", then "720p", then "1080p HEVC".',
         'Each continues from the same position (±2 s); the audio follows your language when the new file has it; '
         'subtitles stay. Afterwards each played line shows ✓.'),
        ('stremio.broken', 'A broken stream', 'Pick "1080p (bozuk)".', 'An error message; Options › Source still works '
                                                                     '(pick another one).'),
        ('stremio.subs1', 'Subtitle providers that work', 'Play "Altyazı Sağlayıcı Testi 1"; wait 15 s; Options › '
                                                          'Subtitles.',
         '8 external tracks: [akis 1254], [eklenti UTF-16], [eklenti ASS 1254], [addon EN BOM], [addon EN WebVTT], '
         '[altyazi eklentisi UTF-8], [subs add-on EN gzip], [subs add-on EN]. Turkish characters correct in all.'),
        ('stremio.subs2', 'Subtitle providers that fail', 'Play "Altyazı Sağlayıcı Testi 2"; wait 30 s.',
         'Playback is never disturbed. Only [altyazi eklentisi 1254] and [subs add-on EN] appear (zip, HTML, 404, '
         'stalled and 7 MB files are refused).'),
        ('stremio.series', 'Series', 'Open "V7 Test Dizisi", play S1 E1 to the end.',
         'Episodes listed per season; the next episode starts; Continue Watching shows the series.'),
    ]),
    ('collection', 'Add-ons together: Discover, search, sources, fallback (media-6)', [
        ('coll.alt', 'Add the second test add-on',
         'Add a Stremio source with the address http://<PC>:7777/alt (shown on the kit page).',
         '"Streams add-on" message; it stays a helper (never opens by itself) and your active source stays.'),
        ('coll.discover', 'Discover', 'Open the V7 Test Kit source, then Home › Discover (Keşfet).',
         'Rows of posters: "V7 Test Kit" movies and series; Left / Right move along a row, Up / Down between rows, '
         'Cross opens the details.'),
        ('coll.details', 'Sources on the details page', 'Open "Kaynak Değiştirme Testi" (do not play yet).',
         'Above the buttons: "10 kaynak, 2 eklentiden · en iyisi 1080p · H.264 · WEB-DL · TR dublaj" (English UI: '
         '"10 sources from 2 add-ons · best ... · TR dub"); the Sources (Kaynaklar) button lists Otomatik + 10 lines '
         'with the add-on names "V7 Test Kit" and "V7 Yedek Kaynak"; 4K / DV / AV1 / 10-bit lines carry their notes.'),
        ('coll.pick', 'Pick a source and remember it',
         'Sources › pick "V7 Yedek Kaynak · 720p". Play 20 s, Circle back. Press Play (Oynat) again.',
         'The 720p file plays both times (Technical info: 1280×720); the second time without asking.'),
        ('coll.auto', 'Back to Automatic', 'Sources › Automatic, then Play.',
         'The Turkish dub stream again ("1080p TR Dublaj").'),
        ('coll.fallback', 'Automatic fallback', 'Open "Otomatik Geçiş Testi" and play.',
         'A notice "Source 1 could not be opened, trying source 2" (Kaynak 1 açılamadı...), then the 1080p film plays '
         'within a few seconds. No error screen.'),
        ('coll.search', 'Search in the add-ons', 'Search: type "geçiş".',
         '"Otomatik Geçiş Testi" in the results ("Searching your add-ons…" shows briefly).'),
        ('coll.episode', 'Episode search', 'Search: type "v7 test s02e03".',
         'First result "V7 Test Dizisi · S02 E03"; Cross opens the series on season 2, episode 3 selected.'),
        ('coll.binge', 'The same source for the next episode',
         'V7 Test Dizisi › S1 E1 › OPTIONS › Choose a source (Kaynak seç) › the "V7 Test Kit · 720p" line (NOT the '
         'TR dublaj one). Let it play to the end (25 s).',
         'S1 E2 starts by itself with the same release: Options › Source has the "V7 Test Kit · 720p" line selected, '
         'although Automatic alone would take the Turkish dub of "V7 Yedek Kaynak".'),
        ('coll.resume', 'Resume later', 'Play "Kaynak Değiştirme Testi" for 1 minute, Circle, go Home.',
         'Continue Watching shows it with its progress; Resume continues at the same second with the same source.'),
        ('coll.archive', 'Internet Archive (needs internet)',
         'Add Source › Stremio › Internet Archive. Open Discover; play a film from "Popular classics"; then search '
         '"nosferatu".',
         'Five rows of classic films with posters; the details page shows the licence (e.g. Public Domain); a film '
         'plays (mostly 480p); the search finds Nosferatu. Report the time from Play to the first picture.'),
    ]),
    ('hwdec', 'Hardware decoding (HWDEC-1 package only, experimental)', [
        ('hw.enable', 'Turn it on',
         'Settings › Playback (Oynatma) › Hardware decoding (Donanımla kod çözme, deneysel) › Turn on (Aç) in the '
         'warning. Also Settings › Diagnostics (Tanılama) › Probe the hardware decoder (Donanım kod çözücüyü yokla).',
         'The setting is on. The probe dialog lists libSceVideodec2 "loaded", H.264 1920x1088 "0x00000000, needs cpu ... '
         'gpu ..." and the HEVC lines (they may say there is no function or a refusal code). PHOTO of the probe dialog.'),
        ('hw.1080p24', 'Movie 1080p24: hardware vs software',
         'USB › 01 Video Testleri › "H264 1080p24 8Mbps": Technical info on (Options › Technical info). Watch 60 s. '
         'Then Options › Decoder (test) › Software, watch 60 s. Note the Dropped line of each.',
         'Hardware: Decoder = "Hardware (PS4) · decode … ms · copy … ms", moving bar and clock smooth, sound in sync. '
         'Software: Decoder = "Software". Write both Dropped values in the note (e.g. "HW 0 / SW 12").'),
        ('hw.1080p60', 'Sports-like 1080p60: hardware vs software',
         'The same with "H264 1080p60 15Mbps" (and the playlist channel 02 HTTP MP4 1080p60).',
         'The main goal: hardware plays 60 fps with fewer drops than software. Note both Dropped values and the decode '
         'ms. PHOTO of the Technical info in hardware.'),
        ('hw.1080p50', 'Broadcast TS 1080p50', 'USB › "H264 1080p50 12Mbps.ts", then "H264 720p50 6Mbps.ts".',
         'Hardware; smooth 50 fps; note Dropped.'),
        ('hw.bitrate', 'Bit rate ladder', 'USB › "Bit Hizi 05 / 10 / 20 / 40 Mbps 1080p24" in hardware, then the '
                                          'highest that stutters in software.',
         'Note the highest bit rate that plays smoothly in each mode.'),
        ('hw.seek', 'Seeking and pausing', 'During "H264 1080p24 8Mbps" in hardware: L2 / R2 ×10, Left / Right ×10 in '
                                           'quick bursts, then pause / play ×10.',
         'Each seek shows a correct picture within ~1 s (no green / grey blocks, no frozen picture); no crash.'),
        ('hw.restart', 'Start and stop repeatedly', 'Open "H264 1080p60 15Mbps", Circle after ~5 s, open it again: '
                                                    '15 times.',
         'Every start shows "Hardware" in Technical info; no crash, no slowdown over the repetitions.'),
        ('hw.switch', 'Source switching', 'Stremio test add-on › "Kaynak Değiştirme Testi" › Options › Source: '
                                          '1080p EN → 720p → 1080p TR Dublaj → 1080p HEVC → 1080p EN.',
         'H.264 sources: Hardware; HEVC: Software (not H.264); each switch keeps the position; no crash.'),
        ('hw.zap', 'Channel switching (live)', 'Live TV with the "V7 Test Kanallari" playlist: zap up / down through '
                                               'all channels twice, quickly; press OPTIONS on a channel to toggle '
                                               'hardware / software.',
         'No crash. Channel 03 / 09 (1080i50, interlaced) and 06 (HEVC) show Software with their reason; the others '
         'Hardware. The OPTIONS toggle switches in place (a toast says which).'),
        ('hw.abr', 'Resolution changes (HLS)', 'Channel 04 HLS 3 kalite: watch 2 minutes (the quality changes).',
         'The picture continues across quality changes (a short hiccup is fine), stays Hardware; no crash.'),
        ('hw.fallback', 'Formats it does not take', 'USB: "H264 2160p30 25Mbps", "H264 1080i50", any HEVC file.',
         'All play exactly as in software: Decoder = "Software · above 1080p" / "· interlaced video" / "Software".'),
        ('hw.network', 'Network interruptions', 'Playlist channels 10 (slow server), 11 (connection drops) and 12 '
                                                '(no answer) in hardware.',
         'The same recovery / error behaviour as in software; no crash; after channel 11 reconnects it is Hardware '
         'again.'),
        ('hw.avsync', 'Sound sync and subtitles', '"H264 1080p60 15Mbps": watch the white flash and the beep; '
                                                  '"Altyazi Testi" in hardware with Turkish subtitles.',
         'Flash and beep together (no visible offset); subtitles shown and timed as in software.'),
        ('hw.home', 'Home screen and back', 'During hardware playback press the PS button, stay on the home screen '
                                            '60 s, return to V7 Player.',
         'Playback continues or recovers by itself; no crash, no frozen picture.'),
        ('hw.soak', 'Long playback', 'Channel 08 (live HLS) or channel 02 on repeat for 30 minutes in hardware.',
         'No crash; Dropped grows slowly or not at all; note the end values.'),
        ('hw.guard', 'Only if it crashed', 'If V7 Player crashed (CE-...) during any of the above: open it again.',
         'A message says hardware decoding was turned off; Settings shows it off. Note what you did right before the '
         'crash and the error code (PHOTO).'),
    ]),
    ('wrap', 'Finish', [
        ('wrap.log', 'Copy the log', 'Settings › Diagnostics (Tanılama) › Copy log to USB (Günlüğü USB\'ye kopyala).',
         'A toast names the file "V7-Player-log-....txt". Bring the USB drive back to the PC and run '
         '"scripts/hwtest/v7-testkit.sh collect".'),
        ('wrap.stable', 'Stability', 'During the whole round.',
         'No crash (CE-...), no frozen screen. If anything crashed: note what you did right before.'),
    ]),
]


# ---------------------------------------------------------------------------------------------------- server

class Session:
    def __init__(self):
        self.id = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
        self.dir = os.path.join(SESSIONS, self.id)
        os.makedirs(self.dir, exist_ok=True)
        self.lock = threading.Lock()
        self.requests = []
        self.results_path = os.path.join(self.dir, 'results.json')
        self.results = {}
        self.started = time.time()
        self.dropped = set()
        self.log = open(os.path.join(self.dir, 'requests.jsonl'), 'a', encoding='utf-8')

    def record(self, entry):
        with self.lock:
            entry['n'] = len(self.requests) + 1
            self.requests.append(entry)
            self.log.write(json.dumps(entry, ensure_ascii=False) + '\n')
            self.log.flush()

    def save_results(self, data):
        with self.lock:
            self.results.update(data)
            with open(self.results_path, 'w', encoding='utf-8') as f:
                json.dump(self.results, f, ensure_ascii=False, indent=1)


SECRET_KEYS = re.compile(r'(?i)(api_?key|token|password|pass|auth)=[^&]*')

CTYPES = {'mkv': 'video/x-matroska', 'mp4': 'video/mp4', 'ts': 'video/mp2t', 'webm': 'video/webm', 'mov': 'video/quicktime',
          'm3u8': 'application/vnd.apple.mpegurl', 'm4s': 'video/iso.segment', 'srt': 'application/x-subrip',
          'vtt': 'text/vtt', 'ass': 'text/x-ssa', 'png': 'image/png', 'bin': 'application/octet-stream',
          'zip': 'application/zip', 'html': 'text/html; charset=utf-8', 'json': 'application/json; charset=utf-8'}


def make_handler(session, public_base):

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        server_version = 'V7TestKit/%d' % KIT_VERSION

        def log_message(self, *args):
            pass

        def base(self):
            host = self.headers.get('Host') or public_base.split('//', 1)[1]
            return 'http://' + host

        # -------------------------------------------------------------- plumbing
        def finish_entry(self, status, sent, extra=None):
            e = dict(t=round(time.time() - session.started, 3), at=datetime.datetime.now().strftime('%H:%M:%S'),
                     client=self.client_address[0], method=self.command,
                     path=SECRET_KEYS.sub(r'\1=…', urllib.parse.unquote(self.path))[:300],
                     range=self.headers.get('Range', ''), status=status, bytes=sent,
                     ms=int((time.time() - self._t0) * 1000), ua=(self.headers.get('User-Agent') or '')[:80])
            if extra:
                e.update(extra)
            session.record(e)

        def send_body(self, status, body, ctype, headers=None):
            if isinstance(body, str):
                body = body.encode('utf-8')
            self.send_response(status)
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Access-Control-Allow-Origin', '*')
            self.send_header('Cache-Control', 'no-store')
            for k, v in (headers or {}).items():
                self.send_header(k, v)
            self.end_headers()
            if self.command != 'HEAD':
                self.wfile.write(body)
            self.finish_entry(status, len(body) if self.command != 'HEAD' else 0)

        def json(self, obj, status=200):
            self.send_body(status, json.dumps(obj, ensure_ascii=False), CTYPES['json'])

        def not_found(self):
            self.send_body(404, 'not found\n', 'text/plain; charset=utf-8')

        def serve_file(self, path, rate=None, drop_after=None, stall=False):
            """A file with Range support. rate: bytes per second; drop_after: close after so many bytes."""
            if not os.path.isfile(path):
                return self.not_found()
            size = os.path.getsize(path)
            start, end = 0, size - 1
            status = 200
            rng = self.headers.get('Range', '')
            m = re.match(r'bytes=(\d*)-(\d*)$', rng.strip())
            if m and (m.group(1) or m.group(2)):
                if m.group(1):
                    start = int(m.group(1))
                    end = int(m.group(2)) if m.group(2) else size - 1
                else:
                    start = max(0, size - int(m.group(2)))
                end = min(end, size - 1)
                if start >= size or start > end:
                    self.send_response(416)
                    self.send_header('Content-Range', 'bytes */%d' % size)
                    self.send_header('Content-Length', '0')
                    self.end_headers()
                    return self.finish_entry(416, 0)
                status = 206
            length = end - start + 1
            self.send_response(status)
            self.send_header('Content-Type', CTYPES.get(path.rsplit('.', 1)[-1].lower(), 'application/octet-stream'))
            self.send_header('Content-Length', str(length))
            self.send_header('Accept-Ranges', 'bytes')
            self.send_header('Access-Control-Allow-Origin', '*')
            if status == 206:
                self.send_header('Content-Range', 'bytes %d-%d/%d' % (start, end, size))
            self.end_headers()
            if self.command == 'HEAD':
                return self.finish_entry(status, 0)
            sent = 0
            note = None
            t0 = time.time()
            try:
                with open(path, 'rb') as f:
                    f.seek(start)
                    while sent < length:
                        chunk = f.read(min(65536, length - sent))
                        if not chunk:
                            break
                        if drop_after is not None and sent + len(chunk) > drop_after:
                            self.wfile.write(chunk[:max(0, drop_after - sent)])
                            sent = drop_after
                            note = 'dropped on purpose'
                            self.connection.shutdown(socket.SHUT_RDWR)
                            break
                        if stall:
                            self.wfile.write(chunk[:10])   # the headers and a few bytes, then silence
                            self.wfile.flush()
                            sent = 10
                            note = 'stalled on purpose'
                            time.sleep(60)
                            break
                        self.wfile.write(chunk)
                        sent += len(chunk)
                        if rate:
                            ahead = sent / rate - (time.time() - t0)
                            if ahead > 0:
                                time.sleep(ahead)
            except (BrokenPipeError, ConnectionResetError, OSError):
                note = note or 'client closed'
            secs = max(0.001, time.time() - t0)
            self.finish_entry(status, sent, dict(note=note, mbps=round(sent * 8 / secs / 1e6, 2)) if note or sent > 1e6
                              else None)
            if note:
                self.close_connection = True

        # -------------------------------------------------------------- routes
        def do_HEAD(self):
            self.do_GET()

        def do_GET(self):
            self._t0 = time.time()
            u = urllib.parse.urlsplit(self.path)
            path = urllib.parse.unquote(u.path)
            try:
                self.route(path, urllib.parse.parse_qs(u.query))
            except (BrokenPipeError, ConnectionResetError):
                pass

        def do_POST(self):
            self._t0 = time.time()
            if self.path != '/api/results':
                return self.not_found()
            n = int(self.headers.get('Content-Length', '0') or 0)
            if n <= 0 or n > 1_000_000:
                return self.send_body(400, 'bad request\n', 'text/plain')
            try:
                data = json.loads(self.rfile.read(n).decode('utf-8'))
                if not isinstance(data, dict):
                    raise ValueError
            except ValueError:
                return self.send_body(400, 'bad json\n', 'text/plain')
            session.save_results({k: v for k, v in data.items() if isinstance(k, str) and len(k) < 64})
            self.json(dict(ok=True))

        def route(self, path, query):
            base = self.base()
            if path == '/' or path == '/index.html':
                return self.send_body(200, checklist_page(base, session), CTYPES['html'])
            if path == '/api/results':
                return self.json(session.results)
            if path == '/api/requests':
                since = int((query.get('since') or ['0'])[0] or 0)
                with session.lock:
                    rows = [r for r in session.requests if r['n'] > since and not r['path'].startswith('/api/')][-200:]
                return self.json(rows)
            if path in ('/manifest.json', '/subs/manifest.json'):
                return self.json(manifest(path.startswith('/subs')))
            if path == '/alt/manifest.json':
                return self.json(alt_manifest())
            m = re.match(r'^/alt/stream/(movie|series)/([^/]+)\.json$', path)
            if m:
                return self.json(dict(streams=alt_streams(base, m.group(2))))
            m = re.match(r'^/catalog/(movie|series)/([^/]+?)(?:/([^/]*))?\.json$', path)
            if m:
                movies, series = addon_metas(base)
                metas = movies if m.group(1) == 'movie' else series
                skip = 0
                if m.group(3):
                    extra = urllib.parse.parse_qs(m.group(3))
                    skip = int((extra.get('skip') or ['0'])[0] or 0)
                    words = (extra.get('search') or [''])[0].strip()
                    if words:
                        fold = lambda t: t.casefold().replace('ı', 'i').replace('i̇', 'i')
                        metas = [x for x in metas if all(w in fold(x['name']) for w in fold(words).split())]
                return self.json(dict(metas=metas[skip:] if skip < len(metas) else []))
            m = re.match(r'^/meta/(movie|series)/(.+)\.json$', path)
            if m:
                meta = addon_meta(base, m.group(1), m.group(2))
                return self.json(dict(meta=meta)) if meta else self.json(dict(meta=None), 404)
            m = re.match(r'^/stream/(movie|series)/([^/]+)\.json$', path)
            if m:
                return self.json(dict(streams=addon_streams(base, m.group(2))))
            m = re.match(r'^/(subs/)?subtitles/(movie|series)/([^/]+?)(?:/([^/]*))?\.json$', path)
            if m:
                which = 'subs' if m.group(1) else 'main'
                return self.json(dict(subtitles=addon_subtitles(base, m.group(3), which)))
            if path.startswith('/subfiles/'):
                return self.subfile(path[len('/subfiles/'):])
            if path.startswith('/media/'):
                return self.serve_file(safe_join(MEDIA, path[7:]))
            if path.startswith('/open/'):
                return self.serve_file(safe_join(OPEN, path[6:]))
            if path.startswith('/hls/'):
                return self.serve_file(safe_join(HLS, path[5:]))
            if path.startswith('/art/'):
                return self.serve_file(safe_join(ART, path[5:]))
            if path == '/live/hls/index.m3u8':
                return self.send_body(200, live_playlist(), CTYPES['m3u8'])
            m = re.match(r'^/live/hls/seg/(\d+)\.ts$', path)
            if m:
                segs = live_segments()
                if not segs:
                    return self.not_found()
                return self.serve_file(os.path.join(LIVE, 'hls', segs[int(m.group(1)) % len(segs)][0]))
            if path == '/live/ts/stream.ts':
                return self.paced_ts()
            if path.startswith('/fault/'):
                return self.fault(path[7:])
            if path == '/v7.m3u':
                return self.send_body(200, m3u_text(base), 'audio/x-mpegurl; charset=utf-8')
            if path == '/epg.xml':
                return self.send_body(200, epg_xml(base), 'application/xml; charset=utf-8')
            alias = short_aliases(base).get(path.strip('/'))
            if alias:
                self.send_response(302)
                self.send_header('Location', alias)
                self.send_header('Content-Length', '0')
                self.end_headers()
                return self.finish_entry(302, 0)
            return self.not_found()

        def subfile(self, name):
            p = safe_join(os.path.join(SUBS, 'web'), name)
            if name == 'addon_en_gzip.srt' and 'gzip' in (self.headers.get('Accept-Encoding') or ''):
                body = gzip.compress(open(p, 'rb').read())
                return self.send_body(200, body, CTYPES['srt'], {'Content-Encoding': 'gzip'})
            if name.endswith('.html'):
                return self.send_body(200, open(p, 'rb').read(), CTYPES['html'])
            return self.serve_file(p)

        def fault(self, rest):
            mode, _, target = rest.partition('/')
            real = target.split('/', 1)
            root = {'media': MEDIA, 'subfiles': os.path.join(SUBS, 'web'), 'hls': HLS}.get(real[0])
            if root is None or len(real) < 2:
                return self.not_found()
            path = safe_join(root, real[1])
            if mode.isdigit():
                return self.send_body(int(mode), 'HTTP %s on purpose\n' % mode, 'text/plain; charset=utf-8')
            if mode == 'redirect':
                self.send_response(302)
                self.send_header('Location', '%s/%s' % (self.base(), quote_path(target)))
                self.send_header('Content-Length', '0')
                self.end_headers()
                return self.finish_entry(302, 0)
            if mode == 'html':
                return self.send_body(200, '<!doctype html><html><body>Not a video</body></html>', CTYPES['html'])
            if mode.startswith('slow'):
                mbit = float(mode[4:] or 4)
                return self.serve_file(path, rate=mbit * 1e6 / 8)
            if mode == 'stall':
                return self.serve_file(path, stall=True)
            if mode == 'drop':
                key = (self.client_address[0], target)
                if key in session.dropped:
                    return self.serve_file(path)   # the reconnect gets the file
                session.dropped.add(key)
                return self.serve_file(path, drop_after=15_000_000)
            return self.not_found()

        def paced_ts(self):
            path = os.path.join(LIVE, 'ts', 'loop.ts')
            if not os.path.isfile(path):
                return self.not_found()
            size = os.path.getsize(path)
            rate = size / 120.0
            self.send_response(200)
            self.send_header('Content-Type', CTYPES['ts'])
            self.send_header('Access-Control-Allow-Origin', '*')
            self.end_headers()   # no length: a live channel, until the client goes
            if self.command == 'HEAD':
                return self.finish_entry(200, 0)
            sent = 0
            t0 = time.time()
            try:
                with open(path, 'rb') as f:
                    while time.time() - t0 < 4 * 3600:
                        chunk = f.read(188 * 348)
                        if not chunk:
                            f.seek(0)
                            continue
                        self.wfile.write(chunk)
                        sent += len(chunk)
                        ahead = (sent - 2 * rate) / rate - (time.time() - t0)   # 2 s head start
                        if ahead > 0:
                            time.sleep(ahead)
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            self.close_connection = True
            self.finish_entry(200, sent, dict(note='live TS ended', seconds=round(time.time() - t0, 1)))

    return Handler


def safe_join(root, rel):
    p = os.path.realpath(os.path.join(root, rel))
    r = os.path.realpath(root)
    return p if p == r or p.startswith(r + os.sep) else os.path.join(r, '__outside__')


def manifest(subs_only):
    if subs_only:
        return dict(id='org.v7player.testkit.subtitles', version='1.0.0', name='V7 Test Altyazi',
                    description='V7 Player hardware test kit: subtitles only', resources=['subtitles'],
                    types=['movie', 'series'], idPrefixes=['v7t:'], catalogs=[])
    prefixes = ['v7t:'] + [mv['id'] for mv in OPEN_MOVIES if os.path.exists(os.path.join(OPEN, mv['file']))]
    return dict(id='org.v7player.testkit', version='1.0.0', name='V7 Test Kit',
                description='V7 Player hardware test kit (generated test media on this PC)',
                resources=['catalog', 'meta', 'stream', 'subtitles'], types=['movie', 'series'], idPrefixes=prefixes,
                catalogs=[dict(type='movie', id='v7test', name='V7 Test Kit',
                               extra=[dict(name='search'), dict(name='skip')]),
                          dict(type='series', id='v7test-series', name='V7 Test Kit',
                               extra=[dict(name='search'), dict(name='skip')])])


def alt_manifest():
    return dict(id='org.v7player.testkit.alt', version='1.0.0', name='V7 Yedek Kaynak',
                description='V7 Player hardware test kit: other sources for the test titles (lists nothing)',
                resources=['stream'], types=['movie', 'series'], idPrefixes=['v7t:'], catalogs=[])


_live_cache = {}


def live_segments():
    path = os.path.join(LIVE, 'hls', 'vod.m3u8')
    if not os.path.exists(path):
        return []
    if path not in _live_cache:
        segs, dur = [], None
        for line in open(path):
            line = line.strip()
            if line.startswith('#EXTINF:'):
                dur = float(line[8:].split(',')[0])
            elif line and not line.startswith('#') and dur is not None:
                segs.append((line, dur))
                dur = None
        _live_cache[path] = segs
    return _live_cache[path]


LIVE_T0 = time.time()


def live_playlist():
    segs = live_segments()
    if not segs:
        return '#EXTM3U\n'
    n = len(segs)
    loop = sum(d for _, d in segs)
    elapsed = time.time() - LIVE_T0
    loops, into = divmod(elapsed, loop)
    k = int(loops) * n
    acc = 0.0
    for _, d in segs:
        if acc + d > into:
            break
        acc += d
        k += 1
    first = max(0, k - 5)
    lines = ['#EXTM3U', '#EXT-X-VERSION:3', '#EXT-X-TARGETDURATION:%d' % int(max(d for _, d in segs) + 0.999),
             '#EXT-X-MEDIA-SEQUENCE:%d' % first, '#EXT-X-DISCONTINUITY-SEQUENCE:%d' % (first // n)]
    for i in range(first, k + 1):
        if i > first and i % n == 0:
            lines.append('#EXT-X-DISCONTINUITY')
        lines.append('#EXTINF:%.3f,' % segs[i % n][1])
        lines.append('seg/%d.ts' % i)
    return '\n'.join(lines) + '\n'


def checklist_page(base, session):
    data = dict(sections=[dict(id=sid, title=title, items=[dict(id=i, title=t, steps=s, expected=e)
                                                            for i, t, s, e in items]) for sid, title, items in CHECKLIST],
                base=base, session=session.id, aliases=short_aliases(base))
    return PAGE.replace('__DATA__', json.dumps(data, ensure_ascii=False).replace('</', '<\\/'))


PAGE = r'''<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>V7 Test Kit</title>
<style>
:root{--bg:#0f1115;--card:#181b22;--text:#e8eaf0;--muted:#9aa3b2;--line:#2a2f3a;--ok:#2fb36b;--fail:#e5484d;--skip:#8a8f98;--accent:#7c5cff}
@media (prefers-color-scheme: light){:root{--bg:#f6f7f9;--card:#fff;--text:#14161a;--muted:#5d6572;--line:#e3e6ea}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text);font:15px/1.45 system-ui,sans-serif}
main{max-width:980px;margin:0 auto;padding:16px}h1{font-size:22px;margin:4px 0 2px}h2{font-size:17px;margin:22px 0 8px}
.sub{color:var(--muted);font-size:13px}.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px 14px;margin:8px 0}
.addr{font:600 18px ui-monospace,monospace;word-break:break-all}.item .t{font-weight:600}.row{display:flex;gap:8px;flex-wrap:wrap;margin-top:8px}
.item p{margin:6px 0}.exp{color:var(--muted)}button{border:1px solid var(--line);background:transparent;color:var(--text);border-radius:8px;padding:7px 12px;font:inherit;cursor:pointer}
button.on.ok{background:var(--ok);border-color:var(--ok);color:#fff}button.on.fail{background:var(--fail);border-color:var(--fail);color:#fff}button.on.skip{background:var(--skip);border-color:var(--skip);color:#fff}
textarea{width:100%;min-height:38px;margin-top:8px;background:transparent;color:var(--text);border:1px solid var(--line);border-radius:8px;padding:6px;font:inherit}
table{width:100%;border-collapse:collapse;font-size:12px}td{border-top:1px solid var(--line);padding:3px 4px;vertical-align:top;word-break:break-all}
.st2{color:var(--ok)}.st4,.st5{color:var(--fail)}.count{color:var(--muted);font-size:13px}
</style></head><body><main>
<h1>V7 Player · hardware test kit</h1><div class="sub" id="meta"></div>
<div class="card"><div class="sub">Stremio test add-on (type this on the console) / subtitles-only add-on / short address</div>
<div class="addr" id="addr"></div></div>
<div id="list"></div>
<h2>Console requests <span class="count" id="rc"></span></h2>
<div class="card"><table id="req"></table></div>
</main><script>
const D = __DATA__;
let R = {};
const $ = s => document.querySelector(s);
$('#meta').textContent = 'Session ' + D.session + ' · results are saved on the PC as you go';
$('#addr').innerHTML = D.base + '<br>' + D.base + '/subs<br>' + D.base + '/alt<br>' + D.base + '/1';
function save(id){fetch('/api/results',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({[id]:R[id]})});}
function render(){
  const out=[];
  for(const s of D.sections){
    const done=s.items.filter(i=>R[i.id]&&R[i.id].state).length;
    out.push('<h2>'+s.title+' <span class="count">'+done+'/'+s.items.length+'</span></h2>');
    for(const i of s.items){
      const r=R[i.id]||{};
      const b=(k,l)=>'<button class="'+k+(r.state===k?' on':'')+'" data-id="'+i.id+'" data-k="'+k+'">'+l+'</button>';
      out.push('<div class="card item"><div class="t">'+i.title+'</div><p>'+i.steps+'</p><p class="exp">Expected: '+i.expected+
        '</p><div class="row">'+b('ok','Pass')+b('fail','Fail')+b('skip','Skip')+'</div><textarea data-note="'+i.id+
        '" placeholder="Note (what you saw)">'+(r.note||'').replace(/</g,'&lt;')+'</textarea></div>');
    }
  }
  $('#list').innerHTML=out.join('');
  document.querySelectorAll('button[data-id]').forEach(el=>el.onclick=()=>{const id=el.dataset.id;R[id]=Object.assign(R[id]||{}, {state:el.dataset.k, at:new Date().toISOString()});save(id);render();});
  document.querySelectorAll('textarea[data-note]').forEach(el=>el.onchange=()=>{const id=el.dataset.note;R[id]=Object.assign(R[id]||{}, {note:el.value});save(id);});
}
let since=0;const rows=[];
async function poll(){
  try{const r=await fetch('/api/requests?since='+since);const list=await r.json();
    for(const e of list){since=Math.max(since,e.n);rows.unshift(e);}
    rows.splice(60);
    $('#rc').textContent=since+' so far';
    $('#req').innerHTML=rows.map(e=>'<tr><td>'+e.at+'</td><td class="st'+String(e.status)[0]+'">'+e.status+'</td><td>'+
      e.path.replace(/</g,'&lt;')+(e.note?' · '+e.note:'')+(e.mbps?' · '+e.mbps+' Mbit/s':'')+'</td></tr>').join('');
  }catch(e){}
  setTimeout(poll,2000);
}
fetch('/api/results').then(r=>r.json()).then(j=>{R=j||{};render();});
poll();
</script></body></html>
'''


def serve(port, bind, allow_public):
    ip = bind or lan_address()
    if not private(ip) and not allow_public:
        sys.exit('refusing to serve on %s: not a private (LAN) address. Use --bind with your LAN address.' % ip)
    if not os.path.exists(os.path.join(KIT, 'media-index.json')):
        log('note: no media yet (run "prepare"); the server starts anyway')
    session = Session()
    base = 'http://%s:%d' % (ip, port)
    httpd = http.server.ThreadingHTTPServer((ip, port), make_handler(session, base))
    httpd.daemon_threads = True

    def stop(*_):
        raise KeyboardInterrupt
    # Ctrl+C, and a stop from a script (a background process starts with SIGINT ignored): the summary is written
    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    with open(os.path.join(session.dir, 'server.json'), 'w') as f:
        json.dump(dict(base=base, kit=KIT_VERSION, started=session.id), f)
    log('')
    log('V7 test kit server: %s   (session %s)' % (base, session.id))
    log('  checklist page (phone / PC):  %s/' % base)
    log('  Stremio add-on (type on PS4): %s' % base)
    log('  subtitles-only add-on:        %s/subs' % base)
    log('  short test address:           %s/1' % base)
    log('  playlist / guide:             %s/v7.m3u   %s/epg.xml' % (base, base))
    log('Stop with Ctrl+C. Requests are logged to %s' % session.dir)
    log('Nothing from the console after a minute? A firewall may block the port: sudo ufw allow %d/tcp' % port)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        log('\nstopping...')
    finally:
        httpd.server_close()
        write_summary(session)


def write_summary(session):
    path = os.path.join(session.dir, 'summary.md')
    by_path = {}
    for r in session.requests:
        if r['path'].startswith('/api/') or r['path'] == '/':
            continue
        key = re.sub(r'/seg/\d+\.ts$', '/seg/*.ts', r['path'].split('?')[0])
        key = re.sub(r'/(v\d_|s\d_|seg_?)\d+\.(ts|m4s)$', r'/\1*.\2', key)
        e = by_path.setdefault(key, dict(n=0, bytes=0, status=set(), notes=set()))
        e['n'] += 1
        e['bytes'] += r.get('bytes', 0)
        e['status'].add(r['status'])
        if r.get('note'):
            e['notes'].add(r['note'])
    with open(path, 'w', encoding='utf-8') as f:
        f.write('# V7 test kit session %s\n\n%d requests from %s\n\n' % (
            session.id, len(session.requests), ', '.join(sorted({r['client'] for r in session.requests})) or '-'))
        f.write('| requests | MB | status | path | notes |\n|---:|---:|---|---|---|\n')
        for k, e in sorted(by_path.items(), key=lambda kv: -kv[1]['n']):
            f.write('| %d | %.1f | %s | `%s` | %s |\n' % (e['n'], e['bytes'] / 1e6, ' '.join(map(str, sorted(e['status']))),
                                                         k, ', '.join(sorted(e['notes']))))
    log('session summary: %s' % path)


# ---------------------------------------------------------------------------------------------------- USB

def write_usb(target_root, ip, port, lite):
    if not os.path.isdir(target_root):
        sys.exit('%s is not a folder (the USB drive\'s mount point, e.g. /media/$USER/STICK)' % target_root)
    if not os.path.exists(os.path.join(KIT, 'media-index.json')):
        sys.exit('run "prepare" first')
    base = 'http://%s:%d' % (ip, port)
    root = os.path.join(target_root, USB_DIR)
    plan = []   # (source, relative target)
    for m in MEDIA_LIST:
        if not m['folder'] or (lite and m['group'] not in ('subs', 'tracks')):
            continue
        src = os.path.join(MEDIA, m['file'])
        if os.path.exists(src):
            plan.append((src, os.path.join(m['folder'], m['file'])))
    for name in sorted(os.listdir(os.path.join(SUBS, 'sidecar'))):
        plan.append((os.path.join(SUBS, 'sidecar', name), os.path.join(F01, name)))
    for name in sorted(os.listdir(os.path.join(SUBS, 'match'))):
        plan.append((os.path.join(SUBS, 'match', name), os.path.join(F01, name)))
    need = sum(os.path.getsize(s) for s, _ in plan)
    free = shutil.disk_usage(target_root).free
    if need > free - 50e6:
        sys.exit('the drive has %.1f GB free, the kit needs %.1f GB: free some space or use --lite' % (free / 1e9, need / 1e9))
    for src, rel in plan:
        dst = os.path.join(root, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.exists(dst) and os.path.getsize(dst) == os.path.getsize(src):
            continue
        shutil.copyfile(src, dst + '.part')
        os.replace(dst + '.part', dst)
    # .strm links to this PC (written for this address), one with a local Turkish subtitle file next to it
    net = os.path.join(root, F08)
    os.makedirs(net, exist_ok=True)
    for old in os.listdir(net):
        if old.endswith('.strm') or old.endswith('.srt'):
            os.remove(os.path.join(net, old))
    for name, title, url, _ in network_links(base):
        with open(os.path.join(net, name + '.strm'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('# V7 test kit: %s\n%s\n' % (title, url))
    with open(os.path.join(net, 'Ag Akisi.strm'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(media_url(base, 'S01') + '\n')
    shutil.copyfile(os.path.join(SUBS, 'sidecar', 'Altyazi Testi.tr.srt'), os.path.join(net, 'Ag Akisi.tr.srt'))
    with open(os.path.join(target_root, PLAYLIST_FILE), 'w', encoding='utf-8', newline='\n') as f:
        f.write(m3u_text(base))
    with open(os.path.join(root, '00 BENI OKU - README.txt'), 'w', encoding='utf-8', newline='\r\n') as f:
        f.write(usb_readme(base))
    log('USB: %d files (%.1f GB) in %s, playlist %s' % (len(plan), need / 1e9, root,
                                                         os.path.join(target_root, PLAYLIST_FILE)))
    log('the .strm links and the playlist point to %s: start the server with the same address' % base)


def offer_usb():
    """The only removable drive mounted under /media/$USER, after a yes on the terminal (never without asking)."""
    if not sys.stdin.isatty():
        return None
    root = os.path.join('/media', os.environ.get('USER', ''))
    drives = [os.path.join(root, d) for d in sorted(os.listdir(root))] if os.path.isdir(root) else []
    drives = [d for d in drives if os.path.ismount(d)]
    if len(drives) != 1:
        if drives:
            log('USB: several drives mounted (%s): use start --usb DIR' % ', '.join(drives))
        return None
    answer = input('Write the test kit to %s (folder %s, nothing else is changed)? [y/N] ' % (drives[0], USB_DIR))
    return drives[0] if answer.strip().lower() in ('y', 'yes', 'e', 'evet') else None


def usb_readme(base):
    return ('V7 Player test kit (USB)\n========================\n\n'
            'TR: Test listesi ve beklenen sonuclar: %s/ (telefonda veya PC\'de acin). Sunucu PC\'de calisirken test edin.\n'
            'EN: Checklist and expected results: %s/ (open it on a phone or PC). Test while the server runs on the PC.\n\n'
            'Stremio test add-on: %s\nSubtitles-only add-on: %s/subs\nShort address (Local Media > Open a stream '
            'address): %s/1\n\nFolders: 01 subtitles, 02 audio/subtitle tracks, 03-07 decoding, 08 network links '
            '(.strm, need the server). The playlist "%s" is at the top of the drive for My Playlists > Import from USB.\n'
            'All videos are generated test patterns (no third-party content).\n' % (base, base, base, base, base,
                                                                                    PLAYLIST_FILE))


# ---------------------------------------------------------------------------------------------------- check / collect

def check(port, bind):
    """Self-test: starts the server on a free local port and fetches every kind of route."""
    ip = bind or '127.0.0.1'
    session = Session()
    httpd = http.server.ThreadingHTTPServer((ip, 0 if not port else port), make_handler(session, 'http://%s' % ip))
    p = httpd.server_address[1]
    base = 'http://%s:%d' % (ip, p)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    fails = 0

    def get(path, want=200, headers=None, check_body=None, limit=2_000_000):
        nonlocal fails
        req = urllib.request.Request(base + path, headers=headers or {})
        try:
            with urllib.request.urlopen(req, timeout=20) as r:
                body = r.read(limit)
                status = r.status
        except urllib.error.HTTPError as e:
            status, body = e.code, b''
        ok = status == want and (check_body is None or check_body(body))
        fails += not ok
        log('  %-4s %3d  %s' % ('ok' if ok else 'FAIL', status, path))
        return body

    log('self-test against %s' % base)
    man = json.loads(get('/manifest.json'))
    assert man['resources']
    sub = json.loads(get('/subs/manifest.json'))
    log('  (subtitles add-on catalogs: %d)' % len(sub['catalogs']))
    cat = json.loads(get('/catalog/movie/v7test.json'))
    get('/catalog/series/v7test-series/skip=0.json')
    get('/meta/series/v7t:series.json', check_body=lambda b: len(json.loads(b)['meta']['videos']) == 6)
    st = json.loads(get('/stream/movie/v7t:switch.json'))
    log('  (switch test: %d streams; catalog: %d movies)' % (len(st['streams']), len(cat['metas'])))
    get('/stream/series/v7t:series:1:2.json', check_body=lambda b: len(json.loads(b)['streams']) == 1)
    get('/alt/manifest.json', check_body=lambda b: json.loads(b)['resources'] == ['stream'])
    get('/alt/stream/movie/v7t:fallback.json', check_body=lambda b: len(json.loads(b)['streams']) == 1)
    get('/catalog/movie/v7test/search=ge%C3%A7i%C5%9F.json',
        check_body=lambda b: [x['id'] for x in json.loads(b)['metas']] == ['v7t:fallback'])
    get('/subtitles/movie/v7t:subs1/filename=Altyazi.Testi.720p.x264.mkv.json',
        check_body=lambda b: len(json.loads(b)['subtitles']) == 4)
    get('/subs/subtitles/movie/v7t:subs2.json', check_body=lambda b: len(json.loads(b)['subtitles']) == 3)
    get('/subfiles/addon_tr_1254.srt', check_body=lambda b: b'\xfe' in b)        # ş in Windows-1254
    get('/subfiles/addon_en_gzip.srt', headers={'Accept-Encoding': 'gzip'}, check_body=lambda b: b[:2] == b'\x1f\x8b')
    get('/fault/redirect/subfiles/addon_en_utf8.srt', check_body=lambda b: b'subs add-on EN' in b)
    get('/fault/404/subfiles/addon_en_utf8.srt', want=404)
    first = MEDIA_BY_ID['V01']['file']
    if os.path.exists(os.path.join(MEDIA, first)):
        get('/media/' + quote_path(first), want=206, headers={'Range': 'bytes=1000-1999'}, check_body=lambda b: len(b) == 1000)
        get('/media/' + quote_path(first), want=416, headers={'Range': 'bytes=999999999999-'})
        get('/1', check_body=lambda b: len(b) > 1000, limit=4096)
    get('/media/..%2f..%2fREADME.md', want=404)
    if os.path.exists(os.path.join(HLS, 'abr', 'master.m3u8')):
        get('/hls/abr/master.m3u8', check_body=lambda b: b.count(b'EXT-X-STREAM-INF') == 3)
        get('/hls/multiaudio/master.m3u8', check_body=lambda b: b'TYPE=AUDIO' in b)
        get('/hls/aes/index.m3u8', check_body=lambda b: b'METHOD=AES-128' in b)
    if live_segments():
        get('/live/hls/index.m3u8', check_body=lambda b: b'#EXT-X-MEDIA-SEQUENCE' in b)
        get('/live/hls/seg/0.ts', check_body=lambda b: b[:1] == b'G')
    get('/v7.m3u', check_body=lambda b: b.count(b'#EXTINF') == len(network_links(base)))
    get('/epg.xml', check_body=lambda b: b'<programme' in b)
    get('/', check_body=lambda b: b'V7 Player' in b)
    httpd.shutdown()
    shutil.rmtree(session.dir, ignore_errors=True)
    log('self-test: %s' % ('all passed' if fails == 0 else '%d FAILED' % fails))
    return fails


def collect(usb_root):
    sessions = sorted(d for d in os.listdir(SESSIONS)) if os.path.isdir(SESSIONS) else []
    if not sessions:
        sys.exit('no server session yet')
    sdir = os.path.join(SESSIONS, sessions[-1])
    copied = []
    if usb_root:
        for name in sorted(os.listdir(usb_root)):
            if name.startswith('V7-Player-log-') and name.endswith('.txt'):
                shutil.copyfile(os.path.join(usb_root, name), os.path.join(sdir, name))
                copied.append(name)
    results = {}
    rp = os.path.join(sdir, 'results.json')
    if os.path.exists(rp):
        results = json.load(open(rp, encoding='utf-8'))
    report = os.path.join(sdir, 'report.md')
    with open(report, 'w', encoding='utf-8') as f:
        f.write('# V7 hardware test report · session %s\n\n' % sessions[-1])
        for sid, title, items in CHECKLIST:
            f.write('## %s\n\n' % title)
            for iid, t, _, _ in items:
                r = results.get(iid, {})
                f.write('- **%s** %s%s\n' % (r.get('state', '—').upper(), t, (' — ' + r['note']) if r.get('note') else ''))
            f.write('\n')
        f.write('## Console logs copied\n\n%s\n\n' % ('\n'.join('- ' + c for c in copied) or '- none'))
        keys = re.compile(r'external subtitle|tracks chosen|stream \d+ of|measured|subtitle timing|ERROR|WARN|'
                          r'file loaded|open (http|https|file)|stream ended|decoder|hwdec|fps')
        # hardware decoding: one row per playback (the player's session line) and per hardware session
        played = re.compile(r'session: video rendered (\d+) frame\(s\).*?([\d.]+) ms mean.*?(\d+) frame\(s\) dropped by '
                            r'mpv, (\d+) by the decoder; decoder (PS4 hardware|software)')
        hwses = re.compile(r'session (\d+) closed: (\d+) pictures, decode avg ([\d.]+) ms max ([\d.]+) ms, copy avg '
                           r'([\d.]+) ms, (\d+) errors, (\d+) skipped')
        rows, hw_rows = [], []
        for c in copied:
            for line in open(os.path.join(sdir, c), encoding='utf-8', errors='replace'):
                m = played.search(line)
                if m:
                    rows.append((c,) + m.groups())
                m = hwses.search(line)
                if m:
                    hw_rows.append((c,) + m.groups())
        if rows or hw_rows:
            f.write('## Playbacks (hardware vs software)\n\n| log | decoder | frames | render ms | dropped (mpv) | '
                    'dropped (decoder) |\n|---|---|---|---|---|---|\n')
            for c, frames, mean, vo, dec, which in rows:
                f.write('| %s | %s | %s | %s | %s | %s |\n' % (c, which, frames, mean, vo, dec))
            if hw_rows:
                f.write('\n| log | hw session | pictures | decode avg ms | decode max ms | copy avg ms | errors | '
                        'skipped |\n|---|---|---|---|---|---|---|---|\n')
                for r in hw_rows:
                    f.write('| %s |\n' % ' | '.join(r))
            f.write('\n')
        for c in copied:
            f.write('### %s (selected lines)\n\n```\n' % c)
            n = 0
            for line in open(os.path.join(sdir, c), encoding='utf-8', errors='replace'):
                if keys.search(line) and n < 400:
                    f.write(line)
                    n += 1
            f.write('```\n\n')
    if os.path.exists(os.path.join(sdir, 'requests.jsonl')) and not os.path.exists(os.path.join(sdir, 'summary.md')):
        s = Session.__new__(Session)
        s.id, s.dir = sessions[-1], sdir
        s.requests = [json.loads(l) for l in open(os.path.join(sdir, 'requests.jsonl'), encoding='utf-8')]
        write_summary(s)
    log('report: %s (%d console log files)' % (report, len(copied)))


# ---------------------------------------------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd')
    p = sub.add_parser('start')
    p.add_argument('--usb')
    p.add_argument('--lite', action='store_true')
    p.add_argument('--port', type=int, default=DEFAULT_PORT)
    p.add_argument('--bind')
    p.add_argument('--allow-public', action='store_true')
    p.add_argument('--open-movies', action='store_true')
    p = sub.add_parser('prepare')
    p.add_argument('--only', nargs='*', choices=GROUPS)
    p.add_argument('--open-movies', action='store_true')
    p = sub.add_parser('usb')
    p.add_argument('dir')
    p.add_argument('--lite', action='store_true')
    p.add_argument('--port', type=int, default=DEFAULT_PORT)
    p.add_argument('--bind')
    p = sub.add_parser('serve')
    p.add_argument('--port', type=int, default=DEFAULT_PORT)
    p.add_argument('--bind')
    p.add_argument('--allow-public', action='store_true')
    p = sub.add_parser('check')
    p.add_argument('--port', type=int, default=0)
    p.add_argument('--bind')
    p = sub.add_parser('collect')
    p.add_argument('dir', nargs='?')
    a = ap.parse_args()
    if a.cmd in (None, 'start'):
        a.port = getattr(a, 'port', DEFAULT_PORT)
        a.bind = getattr(a, 'bind', None)
        prepare(open_movies=getattr(a, 'open_movies', False))
        usb = getattr(a, 'usb', None) or offer_usb()
        if usb:
            write_usb(usb, a.bind or lan_address(), a.port, getattr(a, 'lite', False))
        serve(a.port, getattr(a, 'bind', None), getattr(a, 'allow_public', False))
    elif a.cmd == 'prepare':
        prepare(a.only, a.open_movies)
    elif a.cmd == 'usb':
        write_usb(a.dir, a.bind or lan_address(), a.port, a.lite)
    elif a.cmd == 'serve':
        serve(a.port, a.bind, a.allow_public)
    elif a.cmd == 'check':
        sys.exit(1 if check(a.port, a.bind) else 0)
    elif a.cmd == 'collect':
        collect(a.dir)


if __name__ == '__main__':
    main()
