// NG27 torrent logic (src/torrent, no engine): magnet links and Stremio torrent sources (torrent/magnet.h), which
// file of a torrent plays (torrent/file_pick.h: fileIdx, file name, episodes, samples, subtitles beside the video),
// and the playback deadlines (torrent/stream_plan.h: window ahead of the read position, file ends, readiness).

#include <set>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/torrent/file_pick.h"
#include "../../src/torrent/magnet.h"
#include "../../src/torrent/stream_plan.h"

namespace {
    const std::string HASH = "c9e15763f722f23e98a29decdfae341b98d53056";
}

TEST(torrent_info_hashes) {
    std::string hex;
    CHECK(torrent::parseInfoHash("C9E15763F722F23E98A29DECDFAE341B98D53056", hex));
    CHECK_EQ(hex, HASH);
    // the same hash in base32
    CHECK(torrent::parseInfoHash("ZHQVOY7XELZD5GFCTXWN7LRUDOMNKMCW", hex));
    CHECK_EQ(hex, HASH);
    CHECK(torrent::parseInfoHash("zhqvoy7xelzd5gfctxwn7lrudomnkmcw", hex));
    CHECK_EQ(hex, HASH);
    CHECK(!torrent::parseInfoHash("c9e15763f722f23e98a29decdfae341b98d5305", hex));    // 39 digits
    CHECK(!torrent::parseInfoHash("g9e15763f722f23e98a29decdfae341b98d53056", hex));   // not hex
    CHECK(!torrent::parseInfoHash("ZHQVOY7XELZD5GFCTXWN7LRUDOMNKMC1", hex));           // '1' is not base32
    CHECK(!torrent::parseInfoHash("", hex));
    std::string v2;
    CHECK(torrent::parseInfoHashV2("1220" + HASH + "0123456789abcdef01234567", v2));
    CHECK_EQ(v2.size(), (size_t) 64);
    CHECK(!torrent::parseInfoHashV2("1120" + HASH + "0123456789abcdef01234567", v2));  // not SHA-256
    CHECK(!torrent::parseInfoHashV2(HASH, v2));
}

TEST(torrent_trackers) {
    CHECK(torrent::trackerAllowed("udp://tracker.example.org:1337/announce"));
    CHECK(torrent::trackerAllowed("https://tracker.example.org/announce"));
    CHECK(torrent::trackerAllowed("HTTP://tracker.example.org:80/announce"));
    CHECK(!torrent::trackerAllowed("wss://tracker.example.org"));       // WebTorrent: no WebRTC here
    CHECK(!torrent::trackerAllowed("file:///etc/passwd"));
    CHECK(!torrent::trackerAllowed("udp://"));
    CHECK(!torrent::trackerAllowed("udp:///announce"));
    CHECK(!torrent::trackerAllowed("udp://host:1/a b"));
    CHECK(!torrent::trackerAllowed("udp://host:1/a\nb"));
    CHECK(!torrent::trackerAllowed("http://" + std::string(400, 'a')));
    torrent::Ref r;
    for (int i = 0; i < 60; i++) {
        torrent::addTracker(r, "udp://t" + std::to_string(i % 50) + ".example.org:80/announce");
    }
    CHECK_EQ(r.trackers.size(), torrent::MAX_TRACKERS);   // duplicates once, at most MAX_TRACKERS
    std::set<std::string> unique(r.trackers.begin(), r.trackers.end());
    CHECK_EQ(unique.size(), r.trackers.size());
}

TEST(torrent_magnet_links) {
    torrent::Ref r;
    CHECK(torrent::parseMagnet("magnet:?xt=urn:btih:" + HASH + "&dn=Big+Buck+Bunny%20(2008)"
                               "&tr=udp%3A%2F%2Ftracker.example.org%3A1337%2Fannounce"
                               "&tr=wss%3A%2F%2Fignored.example.org&tr.1=http%3A%2F%2Ft2.example.org%2Fannounce&so=2,4-6",
                               r));
    CHECK_EQ(r.infoHash, HASH);
    CHECK_EQ(r.name, std::string("Big Buck Bunny (2008)"));
    CHECK_EQ(r.trackers.size(), (size_t) 2);
    CHECK_EQ(r.trackers[0], std::string("udp://tracker.example.org:1337/announce"));
    CHECK_EQ(r.fileIdx, 2);
    CHECK_EQ(torrent::key(r), HASH + "/2");
    // base32, upper-case scheme, numbered xt, v2 hash
    torrent::Ref b;
    CHECK(torrent::parseMagnet("MAGNET:?xt.1=urn:btih:ZHQVOY7XELZD5GFCTXWN7LRUDOMNKMCW", b));
    CHECK_EQ(b.infoHash, HASH);
    CHECK_EQ(b.fileIdx, -1);
    torrent::Ref v2only;
    CHECK(torrent::parseMagnet("magnet:?xt=urn:btmh:1220" + HASH + "0123456789abcdef01234567", v2only));
    CHECK(v2only.infoHash.empty() && v2only.infoHashV2.size() == 64);
    CHECK_EQ(torrent::torrentKey(v2only), v2only.infoHashV2);
    // not magnets / no hash
    torrent::Ref none;
    CHECK(!torrent::parseMagnet("https://example.org/?xt=urn:btih:" + HASH, none));
    CHECK(!torrent::parseMagnet("magnet:?dn=nothing", none));
    CHECK(!torrent::parseMagnet("magnet:?xt=urn:btih:12345", none));
    CHECK(!torrent::parseMagnet("magnet:?", none));
    CHECK(torrent::parseMagnet("magnet:?xt=urn:btih:" + HASH + "&so=%", none) && none.fileIdx == -1);   // broken "so"
    // the canonical address: identity without trackers, the engine's form with them; parses back to the same
    std::string identity = torrent::canonicalMagnet(r);
    CHECK_EQ(identity, "magnet:?xt=urn:btih:" + HASH + "&so=2");
    std::string full = torrent::canonicalMagnet(r, true);
    torrent::Ref back;
    CHECK(torrent::parseMagnet(full, back));
    CHECK_EQ(back.infoHash, r.infoHash);
    CHECK_EQ(back.fileIdx, r.fileIdx);
    CHECK(back.trackers == r.trackers);
    CHECK(torrent::canonicalMagnet(torrent::Ref()).empty());
    // peers to ask directly (x.pe, BEP 9): kept with the trackers, never in the identity
    torrent::Ref p;
    CHECK(torrent::parseMagnet("magnet:?xt=urn:btih:" + HASH + "&x.pe=127.0.0.1:6881&x.pe=%5B%3A%3A1%5D%3A7000"
                               "&x.pe=bad&x.pe=host:0&x.pe=host:70000&x.pe=a:b:1&x.pe=127.0.0.1:6881", p));
    CHECK(p.peers == std::vector<std::string>({"127.0.0.1:6881", "[::1]:7000"}));
    CHECK_EQ(torrent::canonicalMagnet(p), "magnet:?xt=urn:btih:" + HASH);
    torrent::Ref p2;
    CHECK(torrent::parseMagnet(torrent::canonicalMagnet(p, true), p2) && p2.peers == p.peers);
    CHECK(!torrent::peerAllowed("user@host:80"));
    CHECK(!torrent::peerAllowed("h&x=1:80"));
    CHECK(!torrent::peerAllowed("h%3A:80"));
    CHECK(torrent::canonicalMagnet(p, true).find("&x.pe=127.0.0.1:6881") != std::string::npos);
    CHECK(!torrent::peerAllowed("[::1:80"));
    CHECK(torrent::peerAllowed("peer.example.org:51413"));
    CHECK_EQ(torrent::percentDecode("a%2Fb%zz%4"), std::string("a/b%zz%4"));
}

TEST(torrent_stremio_sources) {
    torrent::Ref r;
    r.infoHash = HASH;
    torrent::addStremioSources(r, {"tracker:udp://tracker.example.org:1337/announce", "dht:" + HASH,
                                   "tracker:wss://no.example.org", "tracker: http://t2.example.org/announce ",
                                   "something:else"});
    CHECK_EQ(r.trackers.size(), (size_t) 2);
    CHECK_EQ(r.trackers[1], std::string("http://t2.example.org/announce"));
}

TEST(torrent_file_kinds) {
    CHECK(torrent::isVideo("Film/Film.2008.1080p.MKV"));
    CHECK(torrent::isVideo("a.m2ts"));
    CHECK(!torrent::isVideo("Film/Film.nfo"));
    CHECK(!torrent::isVideo("mkv/readme"));
    CHECK(torrent::isSubtitle("Subs/2_English.srt"));
    CHECK(torrent::isSubtitle("a.ASS"));
    CHECK(!torrent::isSubtitle("a.mkv"));
    CHECK(torrent::isExtra("Film/Sample/film-sample.mkv"));
    CHECK(torrent::isExtra("Film/Film.Trailer.mp4"));
    CHECK(torrent::isExtra("Film/Extras/Making of.mkv"));
    CHECK(!torrent::isExtra("Samples.Of.Life.2019.mkv"));   // "Samples" is not "sample"
    CHECK(!torrent::isExtra("Film.2008.mkv"));
}

TEST(torrent_episode_names) {
    using E = std::vector<std::pair<int, int>>;
    CHECK(torrent::episodesIn("Show.S01E02.1080p.WEB.x264.mkv") == E({{1, 2}}));
    CHECK(torrent::episodesIn("show s1e2.mkv") == E({{1, 2}}));
    CHECK(torrent::episodesIn("Show.S01.E02.mkv") == E({{1, 2}}));
    CHECK(torrent::episodesIn("Show.S01E01E02.mkv") == E({{1, 1}, {1, 2}}));
    CHECK(torrent::episodesIn("Show.S01E01-E03.mkv") == E({{1, 1}, {1, 2}, {1, 3}}));
    CHECK(torrent::episodesIn("Show.S01E01-03.mkv") == E({{1, 1}, {1, 2}, {1, 3}}));
    CHECK(torrent::episodesIn("Show 1x02 Title.avi") == E({{1, 2}}));
    CHECK(torrent::episodesIn("Film.1920x1080.mkv").empty());
    CHECK(torrent::episodesIn("Film.DD5.1x264.mkv").empty());
    CHECK(torrent::episodesIn("Film.2008.1080p.x265.mkv").empty());
    CHECK(torrent::episodesIn("Show Season 2 Episode 5.mp4") == E({{2, 5}}));
    CHECK(torrent::episodesIn("Show/Season 01/Show - E03 - Title.mkv") == E({{1, 3}}));
    CHECK(torrent::episodesIn("Show/Season 1/Show - 04.mkv") == E({{1, 4}}));
    CHECK(torrent::episodesIn("Show.S02.1080p.WEB/Show.Episode.6.mkv") == E({{2, 6}}));
    CHECK(torrent::episodesIn("Dizi/2. Sezon/Dizi 7. B\xC3\xB6l\xC3\xBCm.mp4") == E({{2, 7}}));
    CHECK(torrent::episodesIn("Dizi/Sezon 3/Dizi Bolum 8.mp4") == E({{3, 8}}));
    CHECK(torrent::episodesIn("Film.2008.1080p.mkv").empty());
    CHECK(torrent::episodesIn("Show/Season 1/Show.mkv").empty());   // a folder alone says no episode
}

TEST(torrent_file_choice) {
    using R = torrent::Choice::Reason;
    std::vector<torrent::FileEntry> film = {
            {"Film (2008)/Film.2008.1080p.mkv", 2000000000, false},
            {"Film (2008)/Sample/film-sample.mkv", 30000000, false},
            {"Film (2008)/Film.nfo", 2000, false},
            {"Film (2008)/.pad/0", 4000, true},
            {"Film (2008)/Film.2008.en.srt", 90000, false},
    };
    torrent::Want w;
    torrent::Choice c = torrent::choose(film, w);
    CHECK_EQ(c.index, 0);
    CHECK(c.reason == R::Largest);
    w.fileIdx = 1;   // the source names the sample: it is a video, so it is played as named
    c = torrent::choose(film, w);
    CHECK(c.index == 1 && c.reason == R::SourceIndex);
    w.fileIdx = 2;   // not a video: chosen again
    CHECK_EQ(torrent::choose(film, w).index, 0);
    w.fileIdx = 3;   // a pad file
    CHECK_EQ(torrent::choose(film, w).index, 0);
    w.fileIdx = 99;  // out of range
    CHECK_EQ(torrent::choose(film, w).index, 0);
    w.fileIdx = -1;
    w.filename = "FILM-SAMPLE.mkv";
    c = torrent::choose(film, w);
    CHECK(c.index == 1 && c.reason == R::SourceName);
    // subtitles beside the film
    CHECK(torrent::subtitlesFor(film, 0) == std::vector<int>({4}));

    std::vector<torrent::FileEntry> season = {
            {"Show.S01.1080p/Show.S01E01.1080p.mkv", 1500000000, false},
            {"Show.S01.1080p/Show.S01E02.1080p.mkv", 1400000000, false},
            {"Show.S01.1080p/Show.S01E03.1080p.mkv", 1600000000, false},
            {"Show.S01.1080p/Subs/Show.S01E02.1080p/2_English.srt", 50000, false},
            {"Show.S01.1080p/Subs/Show.S01E02.1080p/21_Turkish.srt", 50000, false},
            {"Show.S01.1080p/Show.S01E03.1080p.tr.srt", 50000, false},
            {"Show.S01.1080p/Show.S01E01.sample.mkv", 20000000, false},
    };
    torrent::Want e;
    e.season = 1;
    e.episode = 2;
    c = torrent::choose(season, e);
    CHECK(c.index == 1 && c.reason == R::Episode);   // not the largest file
    CHECK(torrent::subtitlesFor(season, 1) == std::vector<int>({3, 4}));
    CHECK(torrent::subtitlesFor(season, 2) == std::vector<int>({5}));
    e.episode = 9;   // not in the torrent: never another episode
    c = torrent::choose(season, e);
    CHECK(c.index == -1 && c.reason == R::EpisodeMissing);
    e.fileIdx = 2;   // the source's index wins (add-ons know their torrents)
    CHECK_EQ(torrent::choose(season, e).index, 2);

    // one episode, a name that says nothing
    std::vector<torrent::FileEntry> single = {{"Download/video.mp4", 700000000, false}, {"Download/info.txt", 10, false}};
    torrent::Want one;
    one.season = 3;
    one.episode = 4;
    c = torrent::choose(single, one);
    CHECK(c.index == 0 && c.reason == R::Largest);

    // nothing to play
    std::vector<torrent::FileEntry> music = {{"Album/01.flac", 30000000, false}, {"Album/cover.jpg", 300000, false}};
    c = torrent::choose(music, torrent::Want());
    CHECK(c.index == -1 && c.reason == R::NoVideo);
    CHECK(torrent::choose({}, torrent::Want()).index == -1);
    // only samples: the largest of them
    std::vector<torrent::FileEntry> samples = {{"a-sample.mkv", 10, false}, {"b-sample.mkv", 20, false}};
    CHECK_EQ(torrent::choose(samples, torrent::Want()).index, 1);
    CHECK(torrent::subtitlesFor(samples, 7).empty());
}

TEST(torrent_layout) {
    torrent::Layout l;
    l.fileOffset = 1000;            // a 1000-byte file before it
    l.fileSize = 10 * 1024 * 1024;  // 10 MiB
    l.pieceLength = 256 * 1024;
    l.numPieces = (int) ((l.fileOffset + l.fileSize + l.pieceLength - 1) / l.pieceLength);
    CHECK_EQ(torrent::firstPiece(l), 0);
    CHECK_EQ(torrent::lastPiece(l), 40);
    CHECK_EQ(torrent::pieceAt(l, 0), 0);
    CHECK_EQ(torrent::pieceAt(l, 256 * 1024 - 1000), 1);
    CHECK_EQ(torrent::pieceAt(l, -5), 0);
    CHECK_EQ(torrent::pieceAt(l, l.fileSize + 99), 40);
    int64_t b, e;
    torrent::bytesOf(l, 0, b, e);
    CHECK(b == 0 && e == 256 * 1024 - 1000);
    torrent::bytesOf(l, 40, b, e);
    CHECK(e == l.fileSize && b == 40ll * 256 * 1024 - 1000);
    CHECK_EQ(torrent::pieceAt(torrent::Layout(), 5), 0);
}

TEST(torrent_deadlines) {
    torrent::Layout l;
    l.fileSize = 1024ll * 1024 * 1024;   // 1 GiB
    l.pieceLength = 1024 * 1024;         // 1 MiB pieces
    l.numPieces = 1024;
    torrent::PlanSettings s;
    std::set<int> have;
    auto has = [&have](int p) { return have.count(p) > 0; };
    double rate = 1e6;                   // 8 Mbit/s film
    // the start: the window (20 s = 20 MB, under the 96 MiB cap), the header and the tail
    std::vector<torrent::Deadline> d = torrent::plan(l, {0}, rate, has, s, true);
    CHECK(!d.empty());
    CHECK(d.size() <= (size_t) torrent::MAX_DEADLINES);
    CHECK_EQ(d[0].piece, 0);
    CHECK_EQ(d[0].ms, 0);
    bool tail = false;
    int highest = 0;
    std::set<int> seen;
    for (size_t i = 0; i < d.size(); i++) {
        tail |= d[i].piece == 1023;
        if (d[i].piece < 900) {
            highest = std::max(highest, d[i].piece);
        }
        CHECK(seen.insert(d[i].piece).second);              // each piece once
        CHECK(i == 0 || d[i - 1].ms <= d[i].ms);            // in deadline order
    }
    CHECK(tail);
    CHECK(highest >= 18 && highest <= 20);                  // about 20 MB ahead
    // later deadlines grow with the distance (half the time playback needs)
    int ms15 = -1;
    for (const auto &x: d) {
        if (x.piece == 15) {
            ms15 = x.ms;
        }
    }
    CHECK(ms15 > 6000 && ms15 < 10000);   // 15 MiB at 1 MB/s = 15.7 s; half = ~7.9 s

    // pieces already there are left out; the first missing ones become urgent
    for (int p = 0; p < 10; p++) {
        have.insert(p);
    }
    d = torrent::plan(l, {0}, rate, has, s, false);
    CHECK_EQ(d[0].piece, 10);
    CHECK_EQ(d[0].ms, 0);
    CHECK_EQ(d[1].ms, 0);
    for (const auto &x: d) {
        CHECK(x.piece >= 10);
    }

    // a seek: two positions, the newer first; both windows, each piece once, the new one urgent
    d = torrent::plan(l, {600ll * 1024 * 1024, 5ll * 1024 * 1024}, rate, has, s, false);
    CHECK_EQ(d[0].piece, 10);   // ms 0 ties: lower piece first
    bool seekStart = false;
    for (const auto &x: d) {
        seekStart |= x.piece == 600 && x.ms == 0;
    }
    CHECK(seekStart);
    CHECK(d.size() <= (size_t) torrent::MAX_DEADLINES);

    // unknown bitrate: the fallback (10 Mbit/s -> 25 MB), a high one is capped at 96 MiB / MAX_DEADLINES
    d = torrent::plan(l, {0}, 0, has, s, false);
    CHECK(!d.empty());
    d = torrent::plan(l, {0}, 50e6, has, s, false);
    CHECK_EQ(d.size(), (size_t) torrent::MAX_DEADLINES);
    // near the end of the file: never past it
    d = torrent::plan(l, {l.fileSize - 10}, rate, has, s, false);
    CHECK(d.size() == 1 && d[0].piece == 1023);
    CHECK(torrent::plan(torrent::Layout(), {0}, rate, has, s, true).empty());

    // NG27-FIX1: the engine's waiting window (what playback needs to go on: 4 s, readyBytes) and two pieces more,
    // never past the file's end
    have.clear();
    torrent::PlanSettings w = s;
    w.aheadSeconds = 4;
    w.minAheadBytes = 1ll << 20;
    w.maxAheadBytes = 24ll << 20;
    d = torrent::plan(l, {100ll * 1024 * 1024}, rate, has, w, false);
    int lastWithout = 0;
    for (const auto &x: d) {
        lastWithout = std::max(lastWithout, x.piece);
    }
    CHECK_EQ(lastWithout, 103);                          // 100 MiB + 4 MB lies in piece 103
    w.extraPieces = 2;
    d = torrent::plan(l, {100ll * 1024 * 1024}, rate, has, w, false);
    int lastWith = 0;
    for (const auto &x: d) {
        lastWith = std::max(lastWith, x.piece);
    }
    CHECK_EQ(lastWith, 105);
    CHECK_EQ(d.size(), (size_t) 6);
    d = torrent::plan(l, {l.fileSize - 10}, rate, has, w, false);
    CHECK(d.size() == 1 && d[0].piece == 1023);
}

TEST(torrent_readiness) {
    torrent::Layout l;
    l.fileSize = 100ll * 1024 * 1024;
    l.pieceLength = 1024 * 1024;
    l.numPieces = 100;
    std::set<int> have;
    auto has = [&have](int p) { return have.count(p) > 0; };
    CHECK_EQ(torrent::contiguousFrom(l, 0, has), (int64_t) 0);
    CHECK_EQ(torrent::readyBytes(l, 0, 1e6), (int64_t) 4000000);            // 4 s of the film
    CHECK_EQ(torrent::readyBytes(l, 0, 0), (int64_t) 5000000);              // fallback 1.25 MB/s
    CHECK_EQ(torrent::readyBytes(l, 0, 100), (int64_t) (1 << 20));          // at least 1 MiB
    CHECK_EQ(torrent::readyBytes(l, 0, 1e9), (int64_t) (24 << 20));         // at most 24 MiB
    CHECK_EQ(torrent::readyBytes(l, l.fileSize - 1000, 1e6), (int64_t) 1000);   // the rest of the file
    have = {0, 1, 3};
    CHECK_EQ(torrent::contiguousFrom(l, 0, has), (int64_t) (2 << 20));
    CHECK_EQ(torrent::contiguousFrom(l, 1024 * 1024 + 10, has), (int64_t) ((1 << 20) - 10));
    CHECK_EQ(torrent::contiguousFrom(l, l.fileSize, has), (int64_t) 0);
    double r = torrent::readiness(l, 0, 1e6, has);
    CHECK(r > 0.5 && r < 0.6);   // 2 MiB of 4 MB
    for (int p = 0; p < 10; p++) {
        have.insert(p);
    }
    CHECK_EQ(torrent::readiness(l, 0, 1e6, has), 1.0);
}

// NG28: what is still missing before Ready, in whole pieces (the player leaves a start that would take minutes)
TEST(torrent_ready_missing) {
    torrent::Layout l;
    l.fileSize = 5712ll * 1000 * 1000;   // the console's film (NG27-FIX1): 5.7 GB in 16 MiB pieces
    l.pieceLength = 16 << 20;
    l.numPieces = (int) ((l.fileSize + l.pieceLength - 1) / l.pieceLength);
    std::set<int> have;
    auto has = [&have](int p) { return have.count(p) > 0; };
    // the start: the first piece (4 s of the film fit in it) and the last one (the tail's 2 MiB): 32 MiB
    CHECK_EQ(torrent::readyMissing(l, 0, 0, 2 << 20, false, has), (int64_t) (32 << 20));
    // the tail already there: only the window
    CHECK_EQ(torrent::readyMissing(l, 0, 0, 2 << 20, true, has), (int64_t) (16 << 20));
    have = {0, l.numPieces - 1};
    CHECK_EQ(torrent::readyMissing(l, 0, 0, 2 << 20, false, has), (int64_t) 0);
    // a jump across a piece edge at a high rate: two pieces of the window
    const int64_t at = 100ll * (16 << 20) - 1000;
    CHECK_EQ(torrent::readyMissing(l, at, 4e6, 2 << 20, true, has), (int64_t) (32 << 20));
    // small pieces: only what the window covers (5 MB at the fallback rate: 5 pieces of 1 MiB), the tail's 2
    torrent::Layout s;
    s.fileSize = 100ll << 20;
    s.pieceLength = 1 << 20;
    s.numPieces = 100;
    std::set<int> none;
    auto nothing = [&none](int p) { return none.count(p) > 0; };
    CHECK_EQ(torrent::readyMissing(s, 0, 0, 2 << 20, false, nothing), (int64_t) (7 << 20));
    // a window that reaches the tail: each piece once
    CHECK_EQ(torrent::readyMissing(s, s.fileSize - (3 << 20), 0, 2 << 20, false, nothing), (int64_t) (3 << 20));
    torrent::Layout empty;
    CHECK_EQ(torrent::readyMissing(empty, 0, 0, 2 << 20, false, nothing), (int64_t) 0);
}
