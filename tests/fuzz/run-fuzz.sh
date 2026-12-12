#!/usr/bin/env bash
# Coverage-guided fuzzing (libFuzzer, LLVM 12 from toolchain/) with UndefinedBehaviorSanitizer and libstdc++'s
# bounds assertions, then every corpus input replayed under GCC's AddressSanitizer + UBSan (LLVM 12's ASan runtime
# predates the host glibc's thread-local storage layout and cannot start here).
# Usage: tests/fuzz/run-fuzz.sh [seconds per target, default 60]   (FUZZ_ONLY=fuzz_subtitles: one target)
set -euo pipefail
export LC_ALL=C
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
CXX="$REPO/toolchain/llvm-12.0.1/bin/clang++"
OUT="${V7_TEST_OUT:-$REPO/build/fuzz}"
SECONDS_EACH="${1:-60}"
S="$REPO/src"
mkdir -p "$OUT"
FLAGS=(-std=c++17 -O1 -g -fsanitize=fuzzer,undefined -fno-sanitize-recover=all -D_GLIBCXX_ASSERTIONS -I "$S")
ASAN=(-std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
      -Wno-maybe-uninitialized -I "$S")
build() {
    local name="$1"; shift
    [[ -z "${FUZZ_ONLY:-}" || "$name" == "$FUZZ_ONLY" ]] || return 0   # one target: only that one is built
    "$CXX" "${FLAGS[@]}" -o "$OUT/$name" "$REPO/tests/fuzz/$name.cpp" "$@"
    g++ "${ASAN[@]}" -o "$OUT/$name-asan" "$REPO/tests/fuzz/$name.cpp" "$REPO/tests/fuzz/replay_main.cpp" "$@"
}
build fuzz_stalker "$S/iptv/stalker.cpp" "$S/iptv/xtream.cpp" "$S/core/json.cpp" "$S/core/utf8.cpp" "$S/core/url.cpp" \
    "$S/core/hash.cpp" "$S/i18n/i18n.cpp" "$S/i18n/strings_en.cpp" "$S/i18n/strings_tr.cpp" "$S/platform/log.cpp" \
    "$S/platform/redact.cpp" "$S/platform/fs.cpp" "$S/platform/clock.cpp"
build fuzz_redact "$S/platform/redact.cpp"
build fuzz_keyboard "$S/platform/keyboard_logic.cpp" "$S/platform/input_actions.cpp" "$S/ui/keyboard_model.cpp" "$S/core/utf8.cpp" "$S/i18n/i18n.cpp" \
    "$S/platform/log.cpp" "$S/platform/redact.cpp" "$S/platform/fs.cpp" "$S/platform/clock.cpp" \
    "$S/i18n/strings_en.cpp" "$S/i18n/strings_tr.cpp"
build fuzz_paths "$S/media/local_media.cpp" "$S/platform/fs.cpp" "$S/player/protocols.cpp"
build fuzz_parsers "$S/iptv/m3u.cpp" "$S/iptv/xtream.cpp" "$S/core/json.cpp" "$S/core/utf8.cpp" "$S/core/url.cpp" \
    "$S/core/hash.cpp" "$S/i18n/i18n.cpp" "$S/i18n/strings_en.cpp" "$S/i18n/strings_tr.cpp" "$S/platform/log.cpp" \
    "$S/platform/redact.cpp" "$S/platform/fs.cpp" "$S/platform/clock.cpp" "$S/network/http_policy.cpp" \
    "$S/player/mpv_log_filter.cpp" "$S/iptv/catalog.cpp" "$S/iptv/search_index.cpp"
build fuzz_media "$S/iptv/xmltv.cpp" "$S/iptv/epg.cpp" "$S/iptv/stalker.cpp" "$S/iptv/mediabrowser.cpp" "$S/iptv/stremio.cpp" "$S/iptv/stream_facts.cpp" "$S/iptv/archive_org.cpp" "$S/media/user_playlists.cpp" \
    "$S/platform/startup_state.cpp" "$S/storage/settings_store.cpp" "$S/storage/profile_store.cpp" \
    "$S/downloads/download_model.cpp" "$S/iptv/m3u.cpp" "$S/iptv/xtream.cpp" "$S/iptv/catalog.cpp" "$S/iptv/search_index.cpp" \
    "$S/core/json.cpp" "$S/core/utf8.cpp" "$S/core/url.cpp" "$S/core/hash.cpp" "$S/i18n/i18n.cpp" "$S/i18n/strings_en.cpp" \
    "$S/i18n/strings_tr.cpp" "$S/platform/log.cpp" "$S/platform/redact.cpp" "$S/platform/fs.cpp" "$S/platform/clock.cpp" \
    "$S/player/display.cpp" "$S/player/protocols.cpp" "$S/player/tracks.cpp" "$S/player/subtitle_style.cpp" "$S/player/audio_fx.cpp"
build fuzz_subtitles "$S/player/subtitle_text.cpp" "$S/player/subtitle_files.cpp" "$S/player/external_subtitles.cpp" \
    "$S/player/subtitle_layers.cpp" \
    "$S/player/tracks.cpp" "$S/iptv/stream_quality.cpp" "$S/iptv/stremio.cpp" "$S/iptv/stream_facts.cpp" "$S/iptv/archive_org.cpp" "$S/iptv/m3u.cpp" "$S/iptv/xtream.cpp" \
    "$S/iptv/catalog.cpp" "$S/iptv/search_index.cpp" "$S/iptv/episode_query.cpp" "$S/media/local_media.cpp" "$S/player/protocols.cpp" \
    "$S/core/json.cpp" "$S/core/utf8.cpp" "$S/core/url.cpp" "$S/core/hash.cpp" "$S/core/format.cpp" \
    "$S/i18n/i18n.cpp" "$S/i18n/strings_en.cpp" "$S/i18n/strings_tr.cpp" "$S/platform/log.cpp" \
    "$S/platform/redact.cpp" "$S/platform/fs.cpp" "$S/platform/clock.cpp"
build fuzz_hwdec "$S/player/hwdec/hwdec_core.cpp"
# seeds: the protocol's own shapes
seeds="$OUT/seeds-stalker"
mkdir -p "$seeds"
printf '%s' '{"js":{"token":"ABC","random":"x"}}' > "$seeds/token"
printf '%s' '{"js":{"total_items":3,"max_page_items":14,"data":[{"id":"1","name":"A","cmd":"ffmpeg http://h/1","tv_genre_id":"2","logo":"/l.png","series":[3,1,2],"is_series":"1","added":"2021-05-01 10:00:00","year":"2019-01-02","rating_imdb":"7.5"}]}}' > "$seeds/page"
printf '%s' '{"js":[{"id":"*","title":"All"},{"id":7,"title":"News"}]}' > "$seeds/cats"
printf '%s' '{"js":{"cmd":"ffmpeg http://s/play/live.php?mac=00:1A:79:00:00:01&play_token=Z","error":""}}' > "$seeds/link"
printf '%s' '{"js":{"data":[{"id":"9:1","name":"Season 1","series":[1,2],"cmd":"c"}]}}' > "$seeds/seasons"
printf '%s' 'http://portal.example.com:8080/stalker_portal/c/' > "$seeds/portal"
printf '%s' '00-1a-79-AB-cd-EF' > "$seeds/mac"
seedsr="$OUT/seeds-redact"; mkdir -p "$seedsr"
printf '%s' 'http://u:p@h.example.com/live/user/pass/1.ts?token=abc&e=1' > "$seedsr/a"
printf '%s' 'https://r.example.com/r?to=https%3A%2F%2Fh%2Fget.php%3Fusername%3Dx%26password%3Dy' > "$seedsr/b"
seedsp="$OUT/seeds-paths"; mkdir -p "$seedsp"
printf '%s' '/data/../mnt/usb0/./a//b.mkv' > "$seedsp/a"
printf '%s' 'https://user:pw@host:443/x' > "$seedsp/b"
seedsx="$OUT/seeds-parsers"; mkdir -p "$seedsx"
printf '%s' '#EXTM3U x-tvg-url="http://e.example.com/epg.xml"
#EXTINF:-1 tvg-id="a" tvg-logo="http://l.example.com/a.png" group-title="News",Channel A
#EXTVLCOPT:http-user-agent=Mozilla
http://s.example.com/live/u/p/1.ts
#EXTINF:-1,B
https://s.example.com/b.m3u8?token=x' > "$seedsx/m3u"
printf '%s' '{"user_info":{"auth":1,"status":"Active","exp_date":"1999999999","max_connections":"2"},"server_info":{"url":"h","port":"80","server_protocol":"http"}}' > "$seedsx/auth"
printf '%s' '[{"stream_id":1,"name":"A","stream_icon":"file:///x","category_id":"2","num":1,"added":"1600000000"}]' > "$seedsx/live"
printf '%s' '{"info":{"name":"S","cover":"c","backdrop_path":["b"]},"episodes":{"1":[{"id":"9","episode_num":1,"title":"E","container_extension":"mkv","info":{"duration_secs":3600}}]}}' > "$seedsx/series"
printf '%s' 'Glyph 0x627 not found, selecting one more font for (sans-serif, 400, 0)' > "$seedsx/glyph"
printf '%s' 'fontselect: Using default font: (Arial, 400, 0) -> /x/subfont.ttf, 0, (none)' > "$seedsx/fontselect"
seedsm="$OUT/seeds-media"; mkdir -p "$seedsm"
printf '%s' '<?xml version="1.0" encoding="UTF-8"?><tv><channel id="a.tr"><display-name lang="tr">A</display-name></channel><programme start="20251117200000 +0300" stop="20251117210000 +0300" channel="a.tr"><title lang="tr">Haber &amp; Spor</title><desc><![CDATA[x]]></desc></programme></tv>' > "$seedsm/xmltv"
printf '%s' '{"Items":[{"Name":"M","Id":"m1","Type":"Movie","ProductionYear":2001,"RunTimeTicks":72000000000,"ImageTags":{"Primary":"t"},"UserData":{"PlaybackPositionTicks":10}}],"TotalRecordCount":1,"StartIndex":0}' > "$seedsm/jellyfin"
printf '%s' '{"id":"org.example","version":"1.0.0","name":"A","resources":["catalog",{"name":"stream","types":["movie"]}],"types":["movie"],"catalogs":[{"type":"movie","id":"top","extra":[{"name":"skip"}]}]}' > "$seedsm/manifest"
printf '%s' '{"streams":[{"infoHash":"0123456789abcdef0123456789abcdef01234567"},{"ytId":"x"},{"url":"https://cdn.example.com/a.mp4","behaviorHints":{"proxyHeaders":{"request":{"User-Agent":"A"}}}}]}' > "$seedsm/streams"
printf '%s' '#EXTM3U
#EXTINF:-1 tvg-id="a" v7-source="p1" v7-channel="101",A
http://s.example.com/a.ts' > "$seedsm/playlist"
printf '%s' '{"version":2,"accentColor":"green","language":"tr","playlistOrder":["a.m3u"],"hiddenPlaylists":["b.m3u"]}' > "$seedsm/settings"
printf '%s' 'build=0.4.1-abc
phase=starting
stage=player
skip=keyboard
skip-starts=3
failed=1' > "$seedsm/startup"
seedss="$OUT/seeds-subtitles"; mkdir -p "$seedss"
printf '1\r\n00:00:05,000 --> 00:00:08,000\r\nPijamal\xfd hasta ya\xf0\xfdz \xfeof\xf6re\r\n\r\n' > "$seedss/srt1254"
printf '\xff\xfe1\x00\n\x000\x000\x00:\x000\x000\x00' > "$seedss/utf16"
printf 'WEBVTT\n\n00:01.000 --> 00:02.000\n\xc5\x9eimdi\n' > "$seedss/vtt"
printf '[Script Info]\nScriptType: v4.00+\n[Events]\nDialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,Merhaba\n' > "$seedss/ass"
printf '{100}{200}Merhaba|d\xfcnya\r\n' > "$seedss/microdvd"
# NG19: the formats FFmpeg reads itself, and picture subtitles (palette + pixels: see fuzz_subtitles.cpp)
printf '\r\n<sami>\r\n<body><SYNC Start=1000><P>\xdeimdi\r\n<SYNC Start=2000><P>&nbsp;\r\n</body></sami>\r\n' > "$seedss/sami"
printf '[INFORMATION]\n[TITLE]x\n[END INFORMATION]\n00:00:01.00,00:00:02.50\nMerhaba[br]d\xfcnya\n\n' > "$seedss/subviewer"
printf '[10][25]Bir\n[30][45]Iki\n[50][65]Uc\n' > "$seedss/mpl2"
printf '00:00:01:Bir\n00:00:03=Iki|satir\n0:00:05 Uc\n' > "$seedss/vplayer"
printf 'Film.mkv\nFilm.sup\nFilm.en.idx\nFilm.en.sub\nFilm.de.IDX\nFilm.smi\nFilm.txt\n' > "$seedss/pictures"
printf '\x00\x03\x08\x04\x00\x00\x00\x00\xff\xff\xff\xff\xff\x00\x00\x00\x80\x10\x10\x10\x00\x01\x02\x03\x01\x01\x02\x00' > "$seedss/picture"
printf '%s' '{"subtitles":[{"id":"1","url":"https://s.example.com/a.srt","lang":"tur","m":"h"},{"id":"2","url":"ftp://x","lang":"eng","SubEncoding":"CP1254"}]}' > "$seedss/addon"
printf '%s' 'Movie.2019.mkv
Movie.2019.tr.srt
movie.2019.EN.SDH.srt
Movie.2019.Turkish.forced.ass
V7 Test
Test.Movie.2160p.WEB-DL.DV.HDR10.HEVC.DDP5.1.Atmos-GRP
Test.Movie.2160p.mkv' > "$seedss/names"
printf '%s' '# a link
https://cdn.example.com/movie.m3u8' > "$seedss/strm"
printf '%s' '{"response":{"docs":[{"identifier":"his_girl_friday","title":"His Girl Friday","year":"1940","description":"<p>A &amp; B</p>","licenseurl":"http://creativecommons.org/licenses/publicdomain/"}]}}' > "$seedss/ia-search"
printf '%s' '{"metadata":{"title":"Sita","date":"2008","runtime":"1:22:00","subject":"animation; musical","licenseurl":"http://creativecommons.org/publicdomain/zero/1.0/"},"files":[{"name":"a_1080p.mp4","format":"h.264 MPEG4","size":"4428800000","height":"1080"},{"name":"subs/a_tr.srt","format":"SubRip"}]}' > "$seedss/ia-meta"
printf '%s' 'catalog/movie/ia-popular/search=his%20girl&skip=50.json' > "$seedss/ia-plan"
printf '%s' 'Kurtlar Vadisi 2. Sezon 5. B\xc3\xb6l\xc3\xbcm' > "$seedss/episode-query"
printf '%s' '{"id":"m","resources":["catalog","stream"],"catalogs":[{"type":"movie","id":"s","extra":[{"name":"search","isRequired":true}]}]}' > "$seedss/manifest-search"
seedsh="$OUT/seeds-hwdec"; mkdir -p "$seedsh"
for sps in 67640028acd940780227e5c044000003000400000300c83c60c658 674d401feca02802dd80880000030008000003019078c18cb0 \
           67640028acd94078044fde0220000003002000000643e2c5b2c0 676e0028a6cd940780227e5c0440000003004000000c83c60c6580; do
    printf '%s' "$sps" | xxd -r -p > "$seedsh/sps-${sps:0:12}"
done
printf '\x00\x00\x00\x01\x67\x64\x00\x28\xac\xd9\x40\x78\x02\x27\xe5\xc0\x44\x00\x00\x00\x01\x65\x88\x84' > "$seedsh/au"
rc=0
for t in fuzz_stalker:seeds-stalker fuzz_redact:seeds-redact fuzz_keyboard: fuzz_paths:seeds-paths fuzz_parsers:seeds-parsers fuzz_media:seeds-media fuzz_subtitles:seeds-subtitles fuzz_hwdec:seeds-hwdec; do
    name="${t%%:*}"; seed="${t#*:}"
    [[ -n "${FUZZ_ONLY:-}" && "$name" != "$FUZZ_ONLY" ]] && continue
    corpus="$OUT/corpus-$name"; mkdir -p "$corpus"
    args=("$corpus")
    [[ -n "$seed" ]] && args+=("$OUT/$seed")
    # inputs that once failed (tests/fuzz/regressions/<target>-*) are replayed every run
    short="${name#fuzz_}"
    reg="$OUT/regressions-$name"
    rm -rf "$reg"; mkdir -p "$reg"
    cp "$REPO/tests/fuzz/regressions/$short"-* "$reg/" 2>/dev/null || true
    args+=("$reg")
    log="$OUT/$name.log"
    if "$OUT/$name" "${args[@]}" -max_total_time="$SECONDS_EACH" -max_len=8192 -print_final_stats=1 \
        -artifact_prefix="$OUT/crash-$name-" > "$log" 2>&1 \
        && ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 "$OUT/$name-asan" "${args[@]}" > "$log.asan" 2>&1; then
        echo "ok    $name: $(grep -o 'stat::number_of_executed_units: [0-9]*' "$log" | awk '{print $2}') runs, \
$(grep -o 'cov: [0-9]*' "$log" | tail -1) edges, corpus $(ls "$corpus" | wc -l); ASan replay: $(tail -1 "$log.asan")"
    else
        echo "FAIL  $name (see $log)"; tail -30 "$log"; rc=1
    fi
done
exit $rc
