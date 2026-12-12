#!/usr/bin/env python3
"""Local source for the PC previews: an Xtream server, add-ons (/a, /b and the test cases /h /x /y /z), artwork and
one generated video. NG28: /p, a large catalog in pages with WebP posters.
Listens on 127.0.0.1 only, unless MOCK_HOST names this PC's network address (1.0.0: console screenshots with the
demonstration source, tests/ui-preview/console-demo.sh). Names are the films of the artwork (build/ui-preview/art, CREDITS.txt); nothing here is a
real provider. Usage: mock_source.py <port> <art dir> <video file>"""
import json, re, sys, os, time, urllib.parse
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler

PORT, ART, VIDEO = int(sys.argv[1]), sys.argv[2], sys.argv[3]
HOST = os.environ.get('MOCK_HOST', '127.0.0.1')
BASE = f'http://{HOST}:{PORT}'
TITLES = ['Charge', 'Sprite Fright', 'Sintel: Ejderhanın İzinde', 'Sintel', 'Cosmos Laundromat', 'Big Buck Bunny',
          'Cosmos Laundromat: First Cycle', 'Metropolis', 'Metropolis (Restorasyon)', 'The Big Parade',
          'Braveheart (1925)', 'Stella Maris', 'Pals', 'North of Nome', 'Animal Crackers', 'The Bad Man']
YEARS = [2022, 2021, 2010, 2010, 2015, 2008, 2015, 1927, 2010, 1925, 1925, 1925, 1925, 1925, 1930, 1930]
PLOT = ('Enerjinin tükendiği bir gelecekte yaşlı bir adam, tek bir pil için korunan bir fabrikaya sızar. '
        'İçeride onu bekleyen güvenlik robotu ise beklediğinden çok daha insandır.')
CATS = ['Yeni Eklenenler', 'Bilim Kurgu', 'Animasyon', 'Klasikler', 'Aile']
# 1.0.0: PREVIEW_DEMO_NAMES=en serves the demonstration catalog in English (README screenshots); otherwise Turkish
ENGLISH = os.environ.get('PREVIEW_DEMO_NAMES') == 'en'
EN = [('Sintel: Ejderhanın İzinde', 'Sintel: The Dragon Quest'), ('Metropolis (Restorasyon)', 'Metropolis (Restored)'),
      (PLOT, 'In a future where energy has run out, an old man sneaks into a factory guarded for a single battery. '
             'The security robot waiting inside is far more human than he expected.'),
      ('Yeni Eklenenler', 'New Arrivals'), ('Bilim Kurgu', 'Science Fiction'), ('Animasyon', 'Animation'),
      ('Klasikler', 'Classics'), ('Aile', 'Family'), ('Ulusal', 'National'), ('Spor', 'Sports'), ('Haber', 'News'),
      ('Belgesel', 'Documentary'), ('Çocuk', 'Kids'), ('Kanal Bir HD', 'Channel One HD'),
      ('Spor Merkezi FHD', 'Sports Center FHD'), ('Haber 24', 'News 24'), ('Belgesel Doğa', 'Nature Documentary'),
      ('Çizgi Dünyası', 'Cartoon World'), ('Müzik TV', 'Music TV'), ('Anadolu Haber', 'Anatolia News'),
      ('Futbol Plus', 'Football Plus'), ('Tarih TV', 'History TV'), ('Minikler', 'Little Ones'),
      (' Dizisi', ' Series'), ('Bölüm ', 'Episode '), ('Ada Yılmaz, Deniz Kaya', 'Ada Lee, Dennis Kay'),
      ('Büyük Katalog', 'Big Catalog'), ('Büyük Diziler', 'Big Series'), ('Açık Filmler', 'Open Films'),
      ('Medya Sunucum', 'My Media Server'), ('Diziler', 'Series'), ('Uyarlanabilir akış', 'Adaptive stream'),
      ('Türkçe Dublaj', 'English audio'), ('TR Altyazılı', 'English subtitles'), ('Kısa Film', 'Short Film'),
      ('Dram', 'Drama')]
EN.sort(key=lambda p: -len(p[0]))   # longer phrases first ("Spor Merkezi FHD" before "Spor")
EN_MAP = {json.dumps(tr)[1:-1]: json.dumps(en)[1:-1] for tr, en in EN}
EN_RE = re.compile('|'.join(re.escape(k) for k in EN_MAP))   # one pass: a replaced text is never replaced again


def english(data):
    return EN_RE.sub(lambda m: EN_MAP[m.group(0)], data.decode('utf-8')).encode('utf-8')

def poster(i):
    return f'{BASE}/art/poster{i % 16:02d}.jpg'

def movies():
    return [{'stream_id': 1000 + i, 'name': TITLES[i % 16] + ('' if i < 16 else f' {i // 16 + 1}'),
             'stream_icon': poster(i), 'rating': str(6 + (i * 7 % 30) / 10), 'added': str(1700000000 - i * 86400),
             'category_id': str(i % 5 + 1), 'container_extension': 'mp4', 'year': str(YEARS[i % 16])} for i in range(64)]

def series():
    return [{'series_id': 500 + i, 'name': TITLES[(i + 3) % 16] + ' Dizisi', 'cover': poster(i + 3), 'plot': PLOT,
             'genre': 'Bilim Kurgu, Dram', 'rating': '8.1', 'last_modified': str(1700000000 - i * 3600),
             'releaseDate': f'{2015 + i % 9}-03-01', 'category_id': str(i % 5 + 1)} for i in range(24)]

def xtream(q):
    a = q.get('action', [''])[0]
    if not a:
        return {'user_info': {'auth': 1, 'status': 'Active', 'username': 'u', 'max_connections': '1',
                              'active_cons': '0', 'exp_date': '1900000000', 'allowed_output_formats': ['ts', 'm3u8']},
                'server_info': {'url': HOST, 'port': str(PORT), 'server_protocol': 'http',
                                'timestamp_now': int(time.time()), 'timezone': 'Europe/Istanbul'}}
    if a in ('get_live_categories', 'get_vod_categories', 'get_series_categories'):
        names = ['Ulusal', 'Spor', 'Haber', 'Belgesel', 'Çocuk'] if 'live' in a else CATS
        return [{'category_id': str(i + 1), 'category_name': n, 'parent_id': 0} for i, n in enumerate(names)]
    if a == 'get_live_streams':
        return [{'num': i + 1, 'stream_id': 1 + i, 'name': n, 'stream_icon': '', 'category_id': str(i % 5 + 1),
                 'epg_channel_id': '', 'tv_archive': 0} for i, n in enumerate(
                     ['Kanal Bir HD', 'Spor Merkezi FHD', 'Haber 24', 'Belgesel Doğa', 'Çizgi Dünyası', 'Müzik TV',
                      'Anadolu Haber', 'Futbol Plus', 'Tarih TV', 'Minikler'] * 4)]
    if a == 'get_vod_streams':
        return movies()
    if a == 'get_series':
        return series()
    if a == 'get_vod_info':
        i = int(q['vod_id'][0]) - 1000
        m = movies()[i]
        return {'info': {'plot': PLOT, 'genre': 'Bilim Kurgu, Kısa Film', 'director': 'Hjalti Hjalmarsson',
                         'cast': 'Ada Yılmaz, Deniz Kaya', 'releasedate': f"{m['year']}-12-15", 'cover_big': poster(i),
                         'duration_secs': 7140, 'rating': m['rating'], 'bitrate': 2100,
                         'video': {'codec_name': 'h264', 'width': 1920, 'height': 1080},
                         'audio': {'codec_name': 'aac', 'channels': 2, 'tags': {'language': 'tur'}}},
                'movie_data': {'stream_id': 1000 + i, 'name': m['name'], 'container_extension': 'mp4'}}
    if a == 'get_series_info':
        i = int(q['series_id'][0]) - 500
        eps = {str(s): [{'id': str(s * 1000 + i * 100 + e), 'season': s, 'episode_num': e, 'container_extension': 'mp4',
                         'title': f'Bölüm {e}', 'info': {'plot': PLOT, 'duration_secs': 2700, 'movie_image': poster(e)}}
                        for e in range(1, 9)] for s in (1, 2, 3)}
        return {'info': series()[i], 'episodes': eps, 'seasons': []}
    return []

# NG28: a large add-on catalog in pages ("/p": 600 films, 240 series, 50 a page, Stremio's skip=), posters as WebP
# (each title its own address; every ninth poster answers 503 the first time it is asked for, as a busy image host)
PAGE, BIG_MOVIES, BIG_SERIES = 50, 600, 240
asked_once, webp_cache = set(), {}

def paged_metas(kind, skip):
    total = BIG_MOVIES if kind == 'movie' else BIG_SERIES
    return [{'id': f'pv{kind[0]}{i}', 'type': kind, 'name': f'{TITLES[i % 16]} #{i + 1}',
             'poster': f'{BASE}/webp/poster{i % 16:02d}-{kind[0]}{i}.webp', 'releaseInfo': str(YEARS[i % 16]),
             'imdbRating': str(6.1 + i % 3)} for i in range(skip, min(total, skip + PAGE))]

def webp_of(name):
    if name not in webp_cache:
        from PIL import Image   # Pillow: the artwork's JPEG made WebP once
        import io
        out = io.BytesIO()
        Image.open(os.path.join(ART, name)).convert('RGB').save(out, 'WEBP', quality=80)
        webp_cache[name] = out.getvalue()
    return webp_cache[name]

def manifest(which):
    if which == 'p':
        return {'id': 'preview.paged', 'version': '1.0.0', 'name': 'Büyük Katalog', 'resources': ['catalog', 'meta', 'stream'],
                'types': ['movie', 'series'], 'idPrefixes': ['pv'],
                'catalogs': [{'type': 'movie', 'id': 'big', 'name': 'Büyük Katalog', 'extra': [{'name': 'skip'}]},
                             {'type': 'series', 'id': 'bigs', 'name': 'Büyük Diziler', 'extra': [{'name': 'skip'}]}]}
    return {'id': f'preview.{which}', 'version': '1.0.0', 'name': 'Açık Filmler' if which == 'a' else 'Medya Sunucum',
            'resources': ['catalog', 'meta', 'stream'], 'types': ['movie', 'series'], 'idPrefixes': ['pv'],
            'catalogs': ([{'type': 'movie', 'id': 'open', 'name': 'Açık Filmler'},
                          {'type': 'series', 'id': 'series', 'name': 'Diziler'},
                          {'type': 'movie', 'id': 'classic', 'name': 'Klasikler'}] if which != 'b' else [])}

def metas(kind, first):
    return [{'id': f'pv{kind[0]}{i}', 'type': kind, 'name': TITLES[i % 16], 'poster': poster(i),
             'releaseInfo': str(YEARS[i % 16]), 'imdbRating': str(6.1 + i % 3)} for i in range(first, first + 12)]

def streams(which):
    u = f'{BASE}/video.mp4'
    if which == 'a':
        return [{'url': u + '?1', 'name': '1080p', 'description': 'Charge.2022.1080p.BluRay.H264.DTS.5.1.mkv\n💾 11.4 GB 🇹🇷 Türkçe Dublaj',
                 'behaviorHints': {'filename': 'Charge.2022.1080p.BluRay.x264.DTS.mkv', 'videoSize': 12240656794}},
                {'url': u + '?2', 'name': '4K', 'description': 'Charge.2022.2160p.WEBRip.x265.10bit.HDR.AAC2.0\n💾 1.9 GB'},
                {'url': u + '?3', 'name': '1080p', 'description': 'Charge 2022 1080p WEB-DL H.264 AAC\n💾 4.6 GB TR Altyazılı'},
                {'infoHash': 'ff' * 20, 'name': 'not playable here'},
                {'externalUrl': 'https://example.com', 'name': 'website'}]
    return [{'url': u + '?4', 'name': '720p', 'description': 'Charge.2022.720p.WEB-DL.H264\n💾 1.6 GB'},
            {'url': f'{BASE}/hls/master.m3u8', 'name': 'HLS', 'description': 'Uyarlanabilir akış'}]

ASKS = [0]
EXPIRED = []
FIRST = []
SENT = [0]

def recovery_streams(mid):
    """/x: a link that expires while it plays and needs a request header, or (odd titles) an HLS stream whose
    highest-bitrate variant is a decoy this console could not play (really a 1280 px video)"""
    if int(mid[3:].split(':')[0]) % 4 == 3:   # an HLS stream whose playlist takes very long, and a plain file
        return [{'url': f'{BASE}/hlsx/master.m3u8?slow', 'name': 'HLS'}, {'url': f'{BASE}/video.mp4?9', 'name': '480p'}]
    if int(mid[3:].split(':')[0]) % 2:
        return [{'url': f'{BASE}/hlsx/master.m3u8', 'name': 'HLS'}]
    ASKS[0] += 1
    return [{'url': f'{BASE}/exp/{ASKS[0]}.mp4', 'name': '1080p', 'description': 'Film 1080p H264',
             'behaviorHints': {'notWebReady': True, 'proxyHeaders': {'request': {'X-Key': 'a, b'}}}}]

GAP_SEGMENT = os.environ.get('PREVIEW_GAP_SEGMENT', '')   # the segment /z does not have
DEAD = []
DYING_SENT = [0]

def gap_streams():
    """/z: an HLS stream with one segment that the server does not have (the player has to go on with the next one)"""
    return [{'url': f'{BASE}/hlsgap/good.m3u8', 'name': '1080p', 'description': 'Film 1080p H264 HLS'}]

PUBLIC = os.path.realpath(os.environ['PREVIEW_PUBLIC_HLS']) if os.environ.get('PREVIEW_PUBLIC_HLS') else ''

def public_streams():
    """/h: the copied start of a real, public HLS test stream (mirror_hls.py, PREVIEW_PUBLIC_HLS = its folder)"""
    return [{'url': f'{BASE}/pubhls/master.m3u8', 'name': '1080p', 'description': 'Film 1080p H264 HLS'}]

def switch_streams():
    """/y: the best stream dies while it plays and answers nothing but errors from then on; the second one works"""
    return [{'url': f'{BASE}/dying/1.mp4', 'name': '1080p',
             'description': 'Film 1080p H264 T\u00fcrk\u00e7e Dublaj\n\U0001F4BE 4.1 GB'},
            {'url': f'{BASE}/backup/1.mp4', 'name': '720p', 'description': 'Film 720p H264\n\U0001F4BE 1.2 GB'}]

TORRENT_INFO = os.environ.get('PREVIEW_TORRENT_INFO', '')   # NG27: the seeder's hash and files (tests/torrent/seed_tool.cpp)
TORRENT_PEER = int(os.environ.get('PREVIEW_TORRENT_PEER', '0') or 0)

def torrent_streams():
    """/t: the local seeder's torrent as a Torrentio-like add-on sends it (hash, file index, its tracker), and a torrent
    nobody seeds (it ranks last)"""
    files, h = [], ''
    for line in open(TORRENT_INFO, encoding='utf-8'):
        part = line.rstrip('\n').split(' ', 3)
        if part[0] == 'hash':
            h = part[1]
        elif part[0] == 'file':
            files.append((int(part[1]), int(part[2]), part[3]))
    film = max(files, key=lambda f: f[1])
    name = film[2].rsplit('/', 1)[-1]
    return [{'name': 'Yerel Torrent\n1080p', 'title': f'{name}\n\U0001F464 25 \U0001F4BE {film[1] // 1048576} MB',
             'infoHash': h, 'fileIdx': film[0], 'sources': [f'tracker:{BASE}/announce', f'dht:{h}'],
             'behaviorHints': {'bingeGroup': 'local|1080p', 'filename': name}},
            {'name': 'Yerel Torrent\n720p', 'title': 'Charge.2022.720p.WEB\n\U0001F464 0', 'infoHash': 'ee' * 20,
             'fileIdx': 0, 'sources': [f'tracker:{BASE}/announce']}]

def announce(q):
    """a tracker: the seeder's address for the seeder's hash, nobody for any other (bencoded, compact peers)"""
    info = q.get('info_hash', [''])[0]
    seeded = ''
    for line in open(TORRENT_INFO, encoding='utf-8') if TORRENT_INFO else []:
        if line.startswith('hash '):
            seeded = line.split()[1]
    sys.stderr.write(f'ANNOUNCE {info.encode("latin-1").hex()[:8]} event={q.get("event", [""])[0]}\n')
    sys.stderr.flush()
    peers = b''
    if TORRENT_PEER and info.encode('latin-1').hex() == seeded:
        peers = bytes([127, 0, 0, 1]) + TORRENT_PEER.to_bytes(2, 'big')
    return (b'd8:completei%de10:incompletei0e8:intervali60e5:peers%d:' % (1 if peers else 0, len(peers)) + peers + b'e')

class H(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def log_message(self, *a):
        pass

    def body(self, data, ctype='application/json', status=200, extra=None):
        if ENGLISH and ctype == 'application/json':
            data = english(data)
        self.send_response(status)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(len(data)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != 'HEAD':
            self.wfile.write(data)

    def slow(self, data):
        r = self.headers.get('Range', '')
        a = int(r[6:].split('-')[0] or 0) if r.startswith('bytes=') else 0
        self.send_response(206 if r else 200)
        self.send_header('Content-Type', 'video/mp4')
        self.send_header('Accept-Ranges', 'bytes')
        if r:
            self.send_header('Content-Range', f'bytes {a}-{len(data) - 1}/{len(data)}')
        self.send_header('Content-Length', str(len(data) - a))
        self.end_headers()
        try:
            for i in range(a, len(data), 16384):
                self.wfile.write(data[i:min(i + 16384, len(data))])
                time.sleep(0.2)
        except OSError:
            pass

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        u = urllib.parse.urlsplit(self.path)
        p = urllib.parse.unquote(u.path)
        if p == '/announce':
            q = urllib.parse.parse_qs(u.query, encoding='latin-1')
            return self.body(announce(q), 'text/plain')
        if p == '/player_api.php':
            return self.body(json.dumps(xtream(urllib.parse.parse_qs(u.query))).encode())
        if p.startswith('/webp/'):   # NG28
            name = os.path.basename(p)
            jpg = name.split('-')[0] + '.jpg'
            n = int(''.join(ch for ch in name.split('-')[1] if ch.isdigit()) or 0)
            if n % 9 == 4 and name not in asked_once:
                asked_once.add(name)
                sys.stderr.write(f'{time.time():.3f} poster 503 once {name}\n')
                return self.body(b'busy', 'text/plain', status=503)
            sys.stderr.write(f'{time.time():.3f} poster {name}\n')
            return self.body(webp_of(jpg), 'image/webp') if os.path.exists(os.path.join(ART, jpg)) else self.body(b'', status=404)
        if p.startswith('/art/'):
            f = os.path.join(ART, os.path.basename(p))
            return self.body(open(f, 'rb').read(), 'image/jpeg') if os.path.exists(f) else self.body(b'', status=404)
        for w in 'abhtxyzp':
            if p == f'/{w}/manifest.json':
                return self.body(json.dumps(manifest(w)).encode())
            if p.startswith(f'/{w}/catalog/') and w == 'p':   # NG28: /p/catalog/<type>/<id>[/skip=N].json
                parts = p[:-5].split('/')
                skip = int(parts[5][5:]) if len(parts) > 5 and parts[5].startswith('skip=') else 0
                sys.stderr.write(f'{time.time():.3f} catalog {parts[3]}/{parts[4]} skip={skip}\n')
                return self.body(json.dumps({'metas': paged_metas(parts[3], skip)}).encode())
            if p.startswith(f'/{w}/catalog/'):
                kind, cid = p.split('/')[3:5]
                return self.body(json.dumps({'metas': metas(kind, 4 if cid.startswith('classic') else 0)}).encode())
            if p.startswith(f'/{w}/meta/'):
                kind, mid = p.split('/')[3], p.split('/')[4][:-5]
                i = int(mid[3:])
                m = metas(kind, i)[0]
                m.update({'description': PLOT, 'genres': ['Bilim Kurgu', 'Kısa Film'], 'runtime': '119 min',
                          'director': ['Hjalti Hjalmarsson'], 'cast': ['Ada Yılmaz', 'Deniz Kaya'],
                          'background': poster(i)})
                if kind == 'series':
                    m['videos'] = [{'id': f'{mid}:{s}:{e}', 'season': s, 'episode': e, 'title': f'Bölüm {e}',
                                    'overview': PLOT, 'thumbnail': poster(e)} for s in (1, 2) for e in range(1, 9)]
                return self.body(json.dumps({'meta': m}).encode())
            if p.startswith(f'/{w}/stream/'):
                found = (recovery_streams(urllib.parse.unquote(p.split('/')[4][:-5])) if w == 'x'
                         else switch_streams() if w == 'y' else gap_streams() if w == 'z'
                         else public_streams() if w == 'h' else torrent_streams() if w == 't' else streams(w))
                return self.body(json.dumps({'streams': found}).encode())
        if p.startswith('/exp/'):
            n, data = int(p[5:-4]), open(VIDEO, 'rb').read()
            sys.stderr.write(f'EXP {n} key={self.headers.get("X-Key")!r} range={self.headers.get("Range")}\n')
            sys.stderr.flush()
            if not FIRST:
                FIRST.append(n)   # the first link that is played is the one that expires
            if self.headers.get('X-Key') != 'a, b' or (n == FIRST[0] and EXPIRED):
                return self.body(b'', status=403)
            r = self.headers.get('Range', '')
            a = int(r[6:].split('-')[0] or 0) if r.startswith('bytes=') else 0
            self.send_response(206)
            self.send_header('Content-Type', 'video/mp4')
            self.send_header('Content-Range', f'bytes {a}-{len(data) - 1}/{len(data)}')
            self.send_header('Content-Length', str(len(data) - a))
            self.end_headers()
            try:
                for i in range(a, len(data), 65536):
                    SENT[0] += 65536 if n == FIRST[0] else 0
                    if n == FIRST[0] and SENT[0] > 7_000_000:
                        EXPIRED.append(1)     # cut off in the middle; this link is refused from now on
                        self.close_connection = True
                        return
                    self.wfile.write(data[i:i + 65536])
                    time.sleep(0.08)
            except OSError:
                pass
            return
        if p.startswith('/hlsgap/'):
            f = os.path.join(os.path.dirname(ART), 'hls', os.path.basename(p))
            missing = os.path.basename(p) == GAP_SEGMENT
            sys.stderr.write(f'HLSGAP {os.path.basename(p)}{" -> 404" if missing else ""}\n')
            sys.stderr.flush()
            if missing or not os.path.exists(f):
                return self.body(b'', status=404)
            return self.body(open(f, 'rb').read(), 'application/vnd.apple.mpegurl' if f.endswith('m3u8') else 'video/mp2t')
        if p.startswith('/pubhls/'):
            f = os.path.realpath(os.path.join(PUBLIC, p[8:]))
            found = bool(PUBLIC) and f.startswith(PUBLIC + os.sep) and os.path.isfile(f)
            r = self.headers.get('Range', '')
            sys.stderr.write(f'PUBHLS {p[8:]} range={r or "none"}{"" if found else " -> 404"}\n')
            sys.stderr.flush()
            if not found:
                return self.body(b'', status=404)
            if f.endswith(('.ts', '.m4s', 'main.mp4')):   # a slow server: the pieces of the film take this long
                time.sleep(float(os.environ.get('PREVIEW_PUBLIC_DELAY', '0')))
            data = open(f, 'rb').read()
            kind = {'m3u8': 'application/vnd.apple.mpegurl', 'mp4': 'video/mp4', 'ts': 'video/mp2t',
                    'webvtt': 'text/vtt'}.get(f.rsplit('.', 1)[-1], 'application/octet-stream')
            if r.startswith('bytes='):
                a, _, b = r[6:].partition('-')
                a = int(a or 0)
                b = min(int(b) if b else len(data) - 1, len(data) - 1)
                if a > b:
                    return self.body(b'', status=416)
                return self.body(data[a:b + 1], kind, 206, {'Content-Range': f'bytes {a}-{b}/{len(data)}',
                                                            'Accept-Ranges': 'bytes'})
            return self.body(data, kind, 200, {'Accept-Ranges': 'bytes'})
        if p.startswith(('/dying/', '/backup/')):
            data = open(VIDEO, 'rb').read()
            r = self.headers.get('Range', '')
            a = int(r[6:].split('-')[0] or 0) if r.startswith('bytes=') else 0
            dying = p.startswith('/dying/')
            sys.stderr.write(f'{"DYING" if dying else "BACKUP"} range={r or "none"} of {len(data)}'
                             f'{" -> 503" if dying and DEAD else ""}\n')
            sys.stderr.flush()
            if dying and DEAD:
                return self.body(b'', status=503)   # dead for good: retries do not help
            self.send_response(206 if r else 200)
            self.send_header('Content-Type', 'video/mp4')
            self.send_header('Accept-Ranges', 'bytes')
            if r:
                self.send_header('Content-Range', f'bytes {a}-{len(data) - 1}/{len(data)}')
            self.send_header('Content-Length', str(len(data) - a))
            self.end_headers()
            try:
                for i in range(a, len(data), 65536):
                    if dying:
                        DYING_SENT[0] += 65536
                        if DYING_SENT[0] > 7_000_000:
                            DEAD.append(1)
                            self.close_connection = True
                            return
                    self.wfile.write(data[i:i + 65536])
                    time.sleep(0.08)
            except OSError:
                pass
            return
        if p.startswith('/hlsx/'):
            f = os.path.join(os.path.dirname(ART), 'hls', os.path.basename(p))
            if u.query == 'slow':
                time.sleep(12)
            if p.endswith('master.m3u8'):
                return self.body(b'#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=20000000,RESOLUTION=3840x2160,CODECS="hvc1.2.4.L150,mp4a.40.2"\ndecoy.m3u8\n'
                                 b'#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=1920x1080,CODECS="avc1.640028,mp4a.40.2"\ngood.m3u8\n',
                                 'application/vnd.apple.mpegurl')
            return self.body(open(f, 'rb').read(), 'application/vnd.apple.mpegurl' if f.endswith('m3u8') else 'video/mp2t')
        if p == '/hls/master.m3u8':
            return self.body(b'#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=8200000,RESOLUTION=1920x1080,CODECS="avc1.640028,mp4a.40.2",FRAME-RATE=23.976\n/video.mp4\n', 'application/vnd.apple.mpegurl')
        if p.startswith('/video.mp4') or p.startswith(('/movie/', '/series/', '/live/', '/u/')):
            data = open(VIDEO, 'rb').read()
            if p.startswith('/series/') and 'mpv' not in self.headers.get('User-Agent', '').lower():
                return self.slow(data)   # a download that stays active for the preview
            r = self.headers.get('Range', '')
            if r.startswith('bytes='):
                a, _, b = r[6:].partition('-')
                a = int(a or 0)
                b = min(int(b) if b else len(data) - 1, len(data) - 1)
                return self.body(data[a:b + 1], 'video/mp4', 206, {'Content-Range': f'bytes {a}-{b}/{len(data)}',
                                                                  'Accept-Ranges': 'bytes'})
            return self.body(data, 'video/mp4', 200, {'Accept-Ranges': 'bytes'})
        return self.body(b'{}', status=404)

ThreadingHTTPServer((HOST, PORT), H).serve_forever()
