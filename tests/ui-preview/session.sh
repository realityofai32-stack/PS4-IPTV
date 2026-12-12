#!/usr/bin/env bash
# session.sh <xtream|stremio|recovery|switch|gap|public|torrent|lab|account|paged|sources> <script> <outdir> [lang] [accent]: a fresh preview profile, the mock source, the frames
# NG27-FIX1 "account": no source yet; a stand-in for Stremio's account service (scripts/download-test-server.py,
# synthetic account) whose add-ons are this preview's own; the phone's approval of the sign-in code comes
# PREVIEW_APPROVE_AFTER s (default 8) after the app asked for a code. "stremio" starts from two add-on sources saved
# by a build before NG27-FIX1 (they become one Stremio source at start).
# NG26: PREVIEW_NO_ENHANCE=1 starts with Premium's processing off (the PC's FFmpeg has no v7video filter: mpv would drop the video)
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; repo="$(cd "$here/../.." && pwd)"
b="${V7_TEST_OUT:-$repo/build/ui-preview${PREVIEW_SAN:+-san}}"; art="$repo/build/ui-preview/art"; port=18777
video="${PREVIEW_VIDEO:-$repo/build/v7-hwdec-player-1-media/01 Movie 1080p24 AAC.mp4}"   # NG20: PREVIEW_VIDEO for other pictures
if [[ "${KEEP_DATA:-0}" != 1 && -d "$b/data" ]]; then
    archive="$(mktemp -d "$b/session-data-XXXXXX")"
    mv "$b/data" "$archive/"
fi
mkdir -p "$b/data"
python3 -I - "$b/data" "$1" "$port" "${4:-tr}" "${5:-blue}" <<'PY'
import json, sys, os
d, kind, port, lang, accent = sys.argv[1:6]
base = f'http://127.0.0.1:{port}'
x = {'id': 'p1', 'sourceType': 'xtream', 'name': 'Ev', 'server': base, 'username': 'u', 'password': 'p'}
a = {'id': 'p2', 'sourceType': 'stremio', 'name': 'Açık Filmler', 'playlistUrl': base + '/a/manifest.json'}
s = {'id': 'p3', 'sourceType': 'stremio', 'name': 'Medya Sunucum', 'playlistUrl': base + '/b/manifest.json', 'addonRole': 'streams'}
for p in (x, a, s):
    p.update({'createdAt': 1, 'lastUsedAt': 1, 'lastStatus': ''})
if os.environ.get('PREVIEW_DEMO_NAMES') == 'en':   # 1.0.0: English names of the demonstration profile (README shots)
    x['name'], a['name'], s['name'] = 'Demo TV', 'Open Films', 'My Media Server'
active = 'p1' if kind == 'xtream' else 'p2'
if kind == 'recovery':   # one add-on whose links expire (mock_source.py /x)
    a['playlistUrl'] = base + '/x/manifest.json'
    s['playlistUrl'] = base + '/none/manifest.json'
if kind == 'switch':   # its best stream dies while it plays, the second one works (mock_source.py /y)
    a['playlistUrl'] = base + '/y/manifest.json'
    s['playlistUrl'] = base + '/none/manifest.json'
if kind == 'gap':   # an HLS stream with a missing segment (mock_source.py /z, PREVIEW_GAP_SEGMENT)
    a['playlistUrl'] = base + '/z/manifest.json'
    s['playlistUrl'] = base + '/none/manifest.json'
if kind == 'public':   # the copied start of a real HLS stream (mock_source.py /h, PREVIEW_PUBLIC_HLS)
    a['playlistUrl'] = base + '/h/manifest.json'
    s['playlistUrl'] = base + '/none/manifest.json'
if kind == 'paged':   # NG28: a large add-on catalog in pages, WebP posters, some failing once (mock_source.py /p)
    a['playlistUrl'] = base + '/p/manifest.json'
    s['playlistUrl'] = base + '/none/manifest.json'
if kind == 'torrent':   # NG27: a torrent add-on and a local seeder (mock_source.py /t, tests/torrent/seed_tool.cpp)
    a['playlistUrl'] = base + '/t/manifest.json'
    s['playlistUrl'] = base + '/none/manifest.json'
if kind == 'lab':   # NG27: the console test's torrent lab (scripts/hwtest/torrent-lab.py, PREVIEW_LAB_URL), as the console uses it
    a['playlistUrl'] = os.environ['PREVIEW_LAB_URL']
    a['name'] = 'V7 Lab'
    s['playlistUrl'] = base + '/none/manifest.json'
extra = []
if kind == 'sources':   # NG28-FIX1: Home's source selector: Xtream active, the Stremio source (from the add-on saved by an
    active = 'p1'       # older build), an M3U list and a Stalker portal that cannot be reached here, a helper add-on (never listed)
    extra = [{'id': 'p4', 'sourceType': 'm3u', 'name': 'Sports List' if os.environ.get('PREVIEW_DEMO_NAMES') == 'en'
              else 'Spor Listesi', 'playlistUrl': base + '/none/list.m3u'},
             {'id': 'p5', 'sourceType': 'stalker', 'name': 'Portal', 'server': 'http://127.0.0.1:9/c/',
              'mac': '00:1A:79:00:00:01'}]
    for p in extra:
        p.update({'createdAt': 1, 'lastUsedAt': 1, 'lastStatus': ''})
f = os.path.join(d, 'profiles.json')
if not os.path.exists(f):
    json.dump({'version': 2, 'activeProfileId': '' if kind == 'account' else active,
               'profiles': [] if kind == 'account' else [x, a, s] + extra}, open(f, 'w'))
f = os.path.join(d, 'settings.json')
if not os.path.exists(f):
    json.dump({'version': 2, 'language': lang, 'accentColor': accent, 'audioLanguage': 'tur', 'subtitleLanguage': 'tur',
               'subtitleMode': 'auto', 'torrentDht': False,   # NG27: nothing leaves the PC
               **({'motionSmoothing': 0, 'pictureRestoration': 0}
                                          if os.environ.get('PREVIEW_NO_ENHANCE') == '1' else {})}, open(f, 'w'))
f = os.path.join(d, 'history.json')
if not os.path.exists(f):
    T = ['Charge', 'Sprite Fright', 'Sintel: Ejderhanın İzinde', 'Sintel', 'Cosmos Laundromat', 'Big Buck Bunny', 'Cosmos Laundromat: First Cycle', 'Metropolis']
    if os.environ.get('PREVIEW_DEMO_NAMES') == 'en':
        T[2] = 'Sintel: The Dragon Quest'
    first = int(os.environ.get('PREVIEW_HERO', '0'))
    def items(mk):
        out = []
        for k in range(8):
            i = (first + k) % 8
            if k % 3 == 1:
                out.append({'type': 'series', 'id': str(1000 + i * 100 + 2), 'name': 'Episode 2' if os.environ.get('PREVIEW_DEMO_NAMES') == 'en' else 'Bölüm 2', 'icon': f'{base}/art/poster{(i + 3) % 16:02d}.jpg',
                            'seriesId': str(500 + i), 'seriesName': T[(i + 3) % 8] + (' Series' if os.environ.get('PREVIEW_DEMO_NAMES') == 'en' else ' Dizisi'), 'season': 1, 'episode': 2,
                            'watchedAt': 1764500000 - k, 'activity': 100 - k, 'position': 900, 'duration': 2700, 'watched': False, 'ext': 'mp4'})
            else:
                out.append({'type': 'movie', 'id': str(1000 + i), 'name': T[i], 'icon': f'{base}/art/poster{i:02d}.jpg',
                            'watchedAt': 1764500000 - k, 'activity': 100 - k, 'position': 1800 + 600 * k, 'duration': 7140, 'watched': False, 'ext': 'mp4'})
        return out
    h = items(0)
    json.dump({'version': 2, 'profiles': {'p1': {'seq': 101, 'history': h, 'progress': h}}}, open(f, 'w'))
    json.dump({'version': 1, 'profiles': {'p1': {'movie': [{'id': str(1000 + i), 'name': T[i % 8], 'icon': f'{base}/art/poster{i:02d}.jpg'} for i in range(3, 9)]}}}, open(os.path.join(d, 'favorites.json'), 'w'))
PY
seed=""
if [[ "$1" == torrent ]]; then
    # NG27: a folder of generated files (a 3-minute film, its Turkish subtitles, a sample) seeded on 127.0.0.1
    tdir="$b/torrent-seed"; tname="Charge.2022.1080p.WEB.x264-V7TEST"
    if [[ ! -f "$tdir/$tname/$tname.mkv" ]]; then
        mkdir -p "$tdir/$tname/Sample"
        ffmpeg -nostdin -loglevel error -y -f lavfi -i "testsrc2=size=1920x1080:rate=24" -f lavfi -i "sine=frequency=440:sample_rate=48000" \
            -t 180 -c:v libx264 -preset veryfast -b:v 3M -g 48 -c:a aac -b:a 128k "$tdir/$tname/$tname.mkv"
        ffmpeg -nostdin -loglevel error -y -f lavfi -i "testsrc2=size=640x360:rate=24" -t 5 -c:v libx264 "$tdir/$tname/Sample/sample.mkv"
        printf '1\n00:00:01,000 --> 00:00:30,000\nTorrent altyaz\xc4\xb1s\xc4\xb1: \xc3\xa7al\xc4\xb1\xc5\x9f\xc4\xb1yor\n\n2\n00:00:31,000 --> 00:02:50,000\nYerel e\xc5\x9f, yerel dosya\n' > "$tdir/$tname/$tname.tr.srt"
    fi
    "$repo/build/torrent-tests/torrent_seed" "$tdir" "$tname" 18779 "${PREVIEW_SEED_KIB:-1024}" "$b/torrent-info.txt" 2>"$b/seeder.log" & seed=$!
    for _ in $(seq 100); do [[ -s "$b/torrent-info.txt" ]] && break; sleep 0.1; done
    export PREVIEW_TORRENT_INFO="$b/torrent-info.txt" PREVIEW_TORRENT_PEER=18779
fi
python3 -I "$here/mock_source.py" "$port" "$art" "$video" 2>"$b/server.log" & srv=$!
account=""; approver=""
trap 'kill $srv $seed $account $approver 2>/dev/null || true' EXIT
sleep 0.7
if [[ "$1" == account ]]; then
    python3 -I - "$b" "$port" <<'PY'
import json, sys, urllib.request
b, port = sys.argv[1:3]
base = f'http://127.0.0.1:{port}'
def manifest(w):
    return json.load(urllib.request.urlopen(f'{base}/{w}/manifest.json'))
addons = [{'transportUrl': f'{base}/a/manifest.json', 'manifest': manifest('a'), 'flags': {'official': False, 'protected': False}},
          {'transportUrl': f'{base}/b/manifest.json', 'manifest': manifest('b'), 'flags': {'official': False, 'protected': False}},
          {'transportUrl': 'http://127.0.0.1:11470/local-addon/manifest.json',
           'manifest': {'id': 'org.stremio.local', 'version': '1.10.0', 'name': 'Local Files', 'catalogs': [],
                        'resources': ['meta', 'stream'], 'types': ['movie', 'series', 'other'], 'idPrefixes': ['local:', 'bt:']},
           'flags': {'official': True, 'protected': True}}]
def item(i, kind, name, offset, duration, video, removed=False, mtime='2026-12-09T20:00:00Z', poster=None):
    return {'_id': i, 'name': name, 'type': kind, 'poster': poster or f'{base}/art/poster{int(i[3:]) % 16:02d}.jpg',
            'posterShape': 'poster', 'removed': removed, 'temp': removed, '_ctime': '2026-11-01T10:00:00Z', '_mtime': mtime,
            'state': {'lastWatched': mtime, 'timeWatched': offset, 'timeOffset': offset, 'overallTimeWatched': offset,
                      'timesWatched': 0, 'flaggedWatched': 0, 'duration': duration, 'video_id': video, 'watched': None,
                      'noNotif': False},
            'behaviorHints': {'defaultVideoId': None, 'featuredVideoId': None, 'hasScheduledVideos': False}}
library = [item('pvm1', 'movie', 'Sprite Fright', 1500000, 7140000, 'pvm1', mtime='2026-12-09T21:00:00Z'),
           item('pvs2', 'series', 'Sintel', 900000, 2700000, 'pvs2:1:2', mtime='2026-12-09T20:30:00Z'),
           item('pvm4', 'movie', 'Cosmos Laundromat', 2400000, 7140000, 'pvm4', removed=True),
           item('pvm6', 'movie', 'Big Buck Bunny', 0, 0, None), item('pvm8', 'movie', 'Metropolis', 0, 0, None)]
json.dump(addons, open(f'{b}/stremio-addons.json', 'w'))
json.dump(library, open(f'{b}/stremio-library.json', 'w'))
PY
    rm -f "$b/account.port"
    STREMIO_STANDIN_ADDONS="$b/stremio-addons.json" STREMIO_STANDIN_LIBRARY="$b/stremio-library.json" \
        python3 -I "$repo/scripts/download-test-server.py" "$b/account.port" 2>"$b/account.log" & account=$!
    for _ in $(seq 50); do [[ -s "$b/account.port" ]] && break; sleep 0.1; done
    aurl="http://127.0.0.1:$(tr -d '[:space:]' < "$b/account.port")"
    export V7_STREMIO_API="$aurl/stremioapi" V7_STREMIO_LINK="$aurl/stremiolink"
    # the phone: once the app asked for a code, it is approved after a while
    ( while ! curl -s "$aurl/_log" | grep -q '/stremiolink/api/v2/create'; do sleep 0.3; done
      sleep "${PREVIEW_APPROVE_AFTER:-8}"
      # the stand-in numbers its codes C001, C002...: the newest one
      code="$(curl -s "$aurl/_log" | python3 -I -c 'import json, sys; print("C%03d" % sum(e["path"].endswith("/create") for e in json.load(sys.stdin)))')"
      curl -s "$aurl/_stremiolink_approve?code=$code" >/dev/null ) & approver=$!
fi
"$here/run.sh" "$2" "$3"
