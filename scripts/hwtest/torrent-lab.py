#!/usr/bin/env python3
"""NG27 console test: a controlled torrent environment on the PC's local network (docs/ng27/CONSOLE-TEST.md, part 4).

Everything is generated here and stays on the local network: no third-party service, no copyrighted media.
  - content (made once with the PC's ffmpeg: test pattern + tone, Turkish / English subtitle files written here)
      V7.Lab.Film.2026.1080p.WEB.x264-V7LAB/       an 8-minute 1080p film (.mkv) and its Turkish subtitles
      V7.Lab.Series.S01.1080p.WEB.x264-V7LAB/      a season pack: three 3-minute episodes, Turkish subtitles, a Sample
  - two seeders (tests/torrent/seed_tool.cpp, libtorrent) on this PC's address: no DHT, LSD or UPnP of their own
  - one HTTP server on this PC's address:
      /manifest.json ...   a Stremio add-on "V7 Lab (local test)": catalog, meta, stream and subtitles resources
      /announce            a tracker that knows only the two lab torrents (compact peers: the seeders)
      /subs/<id>.en.srt    the add-on's English subtitles; /poster.jpg
The console installs the add-on by its address (printed at start). Ctrl+C stops everything. What is printed is also
written to <work>/session-<time>.log (bring it back with the console's reports).

Usage: python3 scripts/hwtest/torrent-lab.py [--ip <this PC's LAN address>] [--port 18800] [--seed-kib 0]
       [--work build/hwtest/torrent-lab]
  --ip        found by asking the system which local address would reach the network (no packet is sent)
  --seed-kib  each seeder's upload limit in KiB/s (0 = none). 1024 shows buffering on the console's screen.
Needs: ffmpeg, and build/torrent-tests/torrent_seed (tests/torrent/build.sh --no-run).
"""
import argparse
import json
import os
import signal
import socket
import subprocess
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
SEEDER = os.path.join(REPO, 'build', 'torrent-tests', 'torrent_seed')
FILM = 'V7.Lab.Film.2026.1080p.WEB.x264-V7LAB'
PACK = 'V7.Lab.Series.S01.1080p.WEB.x264-V7LAB'
EPISODES = 3

TR_FILM = ('1\n00:00:02,000 --> 00:00:40,000\nV7 Lab: torrent altyazısı (Türkçe)\nÇiğdem, şu ışığı söndürür müsün?\n\n'
           '2\n00:00:41,000 --> 00:07:50,000\nYerel ağdan oynatılıyor · {0}\n\n')
EN_ADDON = '1\n00:00:02,000 --> 00:07:50,000\nV7 Lab: subtitle from the add-on (English) · {0}\n\n'


def local_address():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(('192.0.2.1', 9))   # TEST-NET-1: only picks the route, sends nothing
        return s.getsockname()[0]
    finally:
        s.close()


def ffmpeg(args):
    subprocess.run(['ffmpeg', '-nostdin', '-loglevel', 'error', '-y'] + args, check=True)


def video(path, seconds, rate_mbit):
    ffmpeg(['-f', 'lavfi', '-i', 'testsrc2=size=1920x1080:rate=24', '-f', 'lavfi', '-i',
            'sine=frequency=440:sample_rate=48000', '-t', str(seconds), '-c:v', 'libx264', '-preset', 'veryfast',
            '-profile:v', 'high', '-pix_fmt', 'yuv420p', '-b:v', f'{rate_mbit}M', '-g', '48', '-c:a', 'aac', '-b:a',
            '160k', '-ac', '2', path])


def make_content(work):
    film_dir = os.path.join(work, 'content', FILM)
    if not os.path.isfile(os.path.join(film_dir, FILM + '.mkv')):
        os.makedirs(film_dir, exist_ok=True)
        print('making the film (8 minutes, 1080p)...', flush=True)
        video(os.path.join(film_dir, FILM + '.mkv.tmp.mkv'), 480, 4)
        os.replace(os.path.join(film_dir, FILM + '.mkv.tmp.mkv'), os.path.join(film_dir, FILM + '.mkv'))
        with open(os.path.join(film_dir, FILM + '.tr.srt'), 'w', encoding='utf-8') as f:
            f.write(TR_FILM.format('film'))
    pack_dir = os.path.join(work, 'content', PACK)
    last = os.path.join(pack_dir, f'V7.Lab.Series.S01E{EPISODES:02d}.1080p.WEB.x264-V7LAB.mkv')
    if not os.path.isfile(last):
        os.makedirs(os.path.join(pack_dir, 'Sample'), exist_ok=True)
        for e in range(1, EPISODES + 1):
            name = f'V7.Lab.Series.S01E{e:02d}.1080p.WEB.x264-V7LAB'
            print(f'making episode {e} (3 minutes, 1080p)...', flush=True)
            video(os.path.join(pack_dir, name + '.tmp.mkv'), 180, 3)
            os.replace(os.path.join(pack_dir, name + '.tmp.mkv'), os.path.join(pack_dir, name + '.mkv'))
            with open(os.path.join(pack_dir, name + '.tr.srt'), 'w', encoding='utf-8') as f:
                f.write(TR_FILM.format(f'bölüm {e}'))
        ffmpeg(['-f', 'lavfi', '-i', 'testsrc2=size=640x360:rate=24', '-t', '5', '-c:v', 'libx264',
                os.path.join(pack_dir, 'Sample', 'sample.mkv')])
    poster = os.path.join(work, 'poster.jpg')
    if not os.path.isfile(poster):
        ffmpeg(['-f', 'lavfi', '-i', 'testsrc2=size=300x450:rate=1', '-frames:v', '1', poster])
    return os.path.join(work, 'content')


class Tee:
    def __init__(self, *streams):
        self.streams = streams

    def write(self, text):
        for s in self.streams:
            s.write(text)
            s.flush()

    def flush(self):
        for s in self.streams:
            s.flush()


class Seeder:
    def __init__(self, content, name, port, address, kib, work):
        self.info = os.path.join(work, name + '.info')
        if os.path.exists(self.info):
            os.remove(self.info)
        self.log = open(os.path.join(work, name + '.seeder.log'), 'w')
        self.proc = subprocess.Popen([SEEDER, content, name, str(port), str(kib), self.info, address],
                                     stdout=self.log, stderr=self.log)
        self.port = port
        self.hash, self.files = '', []
        for _ in range(600):   # hashing a few hundred MB
            if self.proc.poll() is not None:
                sys.exit(f'the seeder for {name} stopped: see {self.log.name}')
            if os.path.exists(self.info) and open(self.info).read().count('\n') >= 2:
                break
            time.sleep(0.2)
        for line in open(self.info, encoding='utf-8'):
            part = line.rstrip('\n').split(' ', 3)
            if part[0] == 'hash':
                self.hash = part[1]
            elif part[0] == 'file':
                self.files.append((int(part[1]), int(part[2]), part[3]))

    def index_of(self, suffix):
        return next(i for i, size, path in self.files if path.endswith(suffix))

    def size_of(self, suffix):
        return next(size for i, size, path in self.files if path.endswith(suffix))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ip', default='')
    ap.add_argument('--port', type=int, default=18800)
    ap.add_argument('--seed-kib', type=int, default=0)
    ap.add_argument('--work', default=os.path.join(REPO, 'build', 'hwtest', 'torrent-lab'))
    a = ap.parse_args()
    if not os.path.isfile(SEEDER):
        sys.exit(f'missing {SEEDER}: run tests/torrent/build.sh --no-run')
    ip = a.ip or local_address()
    if not a.ip and ip.startswith('127.'):
        sys.exit('no local network address found: give --ip')
    os.makedirs(a.work, exist_ok=True)
    session = open(os.path.join(a.work, time.strftime('session-%Y%m%d-%H%M%S.log')), 'w', encoding='utf-8')
    sys.stdout = Tee(sys.__stdout__, session)
    content = make_content(a.work)
    film = Seeder(content, FILM, a.port - 19, ip, a.seed_kib, a.work)
    pack = Seeder(content, PACK, a.port - 18, ip, a.seed_kib, a.work)
    base = f'http://{ip}:{a.port}'
    peers = {film.hash: film.port, pack.hash: pack.port}
    ip_bytes = bytes(int(x) for x in ip.split('.'))

    def tracker(q, client):
        info = q.get('info_hash', [''])[0].encode('latin-1').hex()
        port = peers.get(info)
        print(f'{time.strftime("%H:%M:%S")} tracker: {info[:8]} {q.get("event", [""])[0] or "update"} from {client}, '
              f'downloaded {q.get("downloaded", ["?"])[0]}, left {q.get("left", ["?"])[0]}', flush=True)
        p = ip_bytes + port.to_bytes(2, 'big') if port else b''
        return (b'd8:completei%de10:incompletei0e8:intervali60e5:peers%d:' % (1 if p else 0, len(p)) + p + b'e')

    trackers = [f'tracker:{base}/announce']
    film_mkv = FILM + '.mkv'

    def episode_name(e):
        return f'V7.Lab.Series.S01E{e:02d}.1080p.WEB.x264-V7LAB.mkv'

    def streams(kind, item):
        if kind == 'movie' and item == 'v7lab_film':
            size = film.size_of(film_mkv) // 1048576
            return [{'name': 'V7 Lab\n1080p', 'title': f'{film_mkv}\n\U0001F464 1 \U0001F4BE {size} MB',
                     'infoHash': film.hash, 'fileIdx': film.index_of(film_mkv), 'sources': trackers,
                     'behaviorHints': {'bingeGroup': 'v7lab|1080p', 'filename': film_mkv}},
                    # nobody seeds this one: it ranks last and is never chosen by itself
                    {'name': 'V7 Lab\n720p', 'title': 'V7.Lab.Film.2026.720p (no seeders)\n\U0001F464 0',
                     'infoHash': 'ee' * 20, 'fileIdx': 0, 'sources': trackers}]
        if kind == 'series' and item.startswith('v7lab_series:1:'):
            e = int(item.rsplit(':', 1)[1])
            if not 1 <= e <= EPISODES:
                return []
            s = {'name': 'V7 Lab\n1080p', 'title': f'{PACK}\n\U0001F464 1', 'infoHash': pack.hash, 'sources': trackers,
                 'behaviorHints': {'bingeGroup': 'v7lab|1080p'}}
            if e < EPISODES:   # the last episode without fileIdx / filename: V7 finds it by its S01E03 name
                s['fileIdx'] = pack.index_of(episode_name(e))
                s['behaviorHints']['filename'] = episode_name(e)
            return [s]
        return []

    manifest = {'id': 'org.v7.lab', 'version': '1.0.0', 'name': 'V7 Lab (local test)',
                'description': 'Locally generated test films seeded from this PC (V7 Player console test).',
                'resources': ['catalog', 'meta', 'stream', 'subtitles'], 'types': ['movie', 'series'],
                'idPrefixes': ['v7lab_'],
                'catalogs': [{'type': 'movie', 'id': 'v7lab-films', 'name': 'V7 Lab films'},
                             {'type': 'series', 'id': 'v7lab-series', 'name': 'V7 Lab series'}]}
    film_meta = {'id': 'v7lab_film', 'type': 'movie', 'name': 'V7 Lab Film', 'poster': f'{base}/poster.jpg',
                 'background': f'{base}/poster.jpg', 'releaseInfo': '2026', 'runtime': '8 min',
                 'description': 'A locally generated test pattern, seeded from the PC as a torrent.'}
    series_meta = {'id': 'v7lab_series', 'type': 'series', 'name': 'V7 Lab Series', 'poster': f'{base}/poster.jpg',
                   'background': f'{base}/poster.jpg', 'releaseInfo': '2026',
                   'description': 'Three locally generated episodes in one season-pack torrent.',
                   'videos': [{'id': f'v7lab_series:1:{e}', 'title': f'Episode {e}', 'season': 1, 'episode': e,
                               'released': '2026-01-0%dT00:00:00.000Z' % e} for e in range(1, EPISODES + 1)]}

    class H(BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'

        def log_message(self, *args):
            pass

        def body(self, data, ctype='application/json', status=200):
            self.send_response(status)
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(data)))
            self.send_header('Access-Control-Allow-Origin', '*')
            self.end_headers()
            if self.command != 'HEAD':
                self.wfile.write(data)

        def do_HEAD(self):
            self.do_GET()

        def do_GET(self):
            u = urllib.parse.urlsplit(self.path)
            p = urllib.parse.unquote(u.path)
            parts = [x for x in p.split('/') if x]
            if p != '/announce':
                print(f'{time.strftime("%H:%M:%S")} add-on: {p} from {self.client_address[0]}', flush=True)
            if p == '/announce':
                return self.body(tracker(urllib.parse.parse_qs(u.query, encoding='latin-1'), self.client_address[0]),
                                 'text/plain')
            if p == '/manifest.json':
                return self.body(json.dumps(manifest).encode())
            if p == '/poster.jpg':
                return self.body(open(os.path.join(a.work, 'poster.jpg'), 'rb').read(), 'image/jpeg')
            if len(parts) >= 3 and parts[0] == 'catalog':
                return self.body(json.dumps({'metas': [film_meta] if parts[1] == 'movie' else [series_meta]}).encode())
            if len(parts) == 3 and parts[0] == 'meta':
                item = parts[2][:-5]
                m = film_meta if item == 'v7lab_film' else series_meta if item == 'v7lab_series' else None
                return self.body(json.dumps({'meta': m}).encode() if m else b'{}', status=200 if m else 404)
            if len(parts) == 3 and parts[0] == 'stream':
                return self.body(json.dumps({'streams': streams(parts[1], parts[2][:-5])}).encode())
            if len(parts) >= 3 and parts[0] == 'subtitles':
                item = parts[2][:-5] if parts[2].endswith('.json') else parts[2]
                if not item.startswith('v7lab_'):
                    return self.body(b'{"subtitles": []}')
                key = urllib.parse.quote(item, safe='')
                return self.body(json.dumps({'subtitles': [{'id': 'v7lab-en-' + key, 'lang': 'eng',
                                                            'url': f'{base}/subs/{key}.en.srt'}]}).encode())
            if len(parts) == 2 and parts[0] == 'subs' and parts[1].endswith('.en.srt'):
                item = urllib.parse.unquote(parts[1][:-7])
                return self.body(EN_ADDON.format(item).encode(), 'application/x-subrip')
            return self.body(b'', status=404)

    server = ThreadingHTTPServer((ip, a.port), H)

    def stop(*_):
        threading.Thread(target=server.shutdown, daemon=True).start()
    signal.signal(signal.SIGINT, stop)
    signal.signal(signal.SIGTERM, stop)
    print(f'\nfilm torrent {film.hash[:8]}..., season pack {pack.hash[:8]}... seeded on {ip}', flush=True)
    print(f'ADD-ON ADDRESS (enter it on the console): {base}/manifest.json', flush=True)
    print('Ctrl+C stops the add-on, the tracker and the seeders.\n', flush=True)
    try:
        server.serve_forever()
    finally:
        for s in (film, pack):
            s.proc.terminate()
            s.proc.wait(timeout=10)
        print('stopped', flush=True)


if __name__ == '__main__':
    main()
