// NG27 app logic around torrents (no engine): how torrents rank next to direct links (stream_choice.h:
// torrentPenalty), the same torrent from two add-ons (merge joins their trackers), seeders as add-ons state them.

#include <string>
#include <vector>

#include "check.h"
#include "../../src/app/source_info.h"
#include "../../src/app/stream_choice.h"
#include "../../src/core/hash.h"
#include "../../src/iptv/stream_quality.h"

namespace {
    sources::StreamOption direct(const std::string &name, const std::string &url) {
        sources::StreamOption o;
        o.name = name;
        o.url = url;
        o.addonId = "a";
        return o;
    }

    sources::StreamOption torrentOption(const std::string &name, const std::string &hash, int seeders) {
        sources::StreamOption o;
        o.name = name;
        o.description = seeders >= 0 ? "Release \xF0\x9F\x91\xA4 " + std::to_string(seeders) : "Release";
        o.torrent.infoHash = hash;
        o.torrent.fileIdx = 0;
        o.url = torrent::canonicalMagnet(o.torrent);
        o.addonId = "t";
        return o;
    }
}

TEST(ng27_seeders_as_stated) {
    CHECK_EQ(quality::parse("Torrentio 1080p", "Film \xF0\x9F\x91\xA4 154 \xF0\x9F\x92\xBE 2.1 GB", "").seeders, 154);
    CHECK_EQ(quality::parse("", "\xF0\x9F\x91\xA5 12", "").seeders, 12);
    CHECK_EQ(quality::parse("", "\xF0\x9F\x91\xA4\xEF\xB8\x8F 7", "").seeders, 7);   // with a variation selector
    CHECK_EQ(quality::parse("", "Seeders: 33", "").seeders, 33);
    CHECK_EQ(quality::parse("", "seeds 0", "").seeders, 0);
    CHECK_EQ(quality::parse("1080p", "Film.2008.1080p", "").seeders, -1);
    CHECK_EQ(quality::parse("", "\xF0\x9F\x91\xA4 none", "").seeders, -1);
}

TEST(ng27_torrents_rank_below_direct_links) {
    quality::Advertised many;
    many.seeders = 300;
    quality::Advertised few;
    few.seeders = 3;
    quality::Advertised none;
    none.seeders = 0;
    quality::Advertised unknown;
    sources::StreamOption d = direct("1080p", "https://x.example.com/a.mkv");
    sources::StreamOption t = torrentOption("1080p", "c9e15763f722f23e98a29decdfae341b98d53056", 300);
    CHECK_EQ(streamchoice::torrentPenalty(d, many), 0.0);
    double pMany = streamchoice::torrentPenalty(t, many);
    double pFew = streamchoice::torrentPenalty(t, few);
    double pNone = streamchoice::torrentPenalty(t, none);
    double pUnknown = streamchoice::torrentPenalty(t, unknown);
    CHECK(pMany > 0 && pMany < pUnknown && pUnknown < pFew && pFew < pNone);
    CHECK(pNone < 40);   // a debrid link that is not cached stays below a torrent nobody seeds

    // the same quality: the direct link first; a torrent with many seeders before one with few
    std::vector<sources::StreamOption> list = {
            torrentOption("1080p", "1111111111111111111111111111111111111111", 2),
            torrentOption("1080p", "2222222222222222222222222222222222222222", 500),
            direct("1080p", "https://x.example.com/a.mkv"),
    };
    streamchoice::Context c;
    std::vector<size_t> order = streamchoice::order(list, c);
    CHECK(order.size() == 3 && order[0] == 2 && order[1] == 1 && order[2] == 0);
    // a much better picture still wins over a direct link (the penalty is modest)
    list.push_back(torrentOption("2160p HDR", "3333333333333333333333333333333333333333", 800));
    list.push_back(direct("480p", "https://x.example.com/low.mp4"));
    order = streamchoice::order(list, c);
    CHECK(order.size() == 5 && order[0] == 2);
}

TEST(ng27_same_torrent_from_two_addons) {
    sources::StreamOption a = torrentOption("1080p", "c9e15763f722f23e98a29decdfae341b98d53056", 100);
    a.torrent.trackers = {"udp://one.example.org:80"};
    sources::StreamOption b = a;
    b.addonId = "other";
    b.torrent.trackers = {"udp://two.example.org:80", "udp://one.example.org:80"};
    b.torrent.peers = {"192.0.2.1:6881"};
    std::vector<sources::StreamOption> all;
    streamchoice::merge(all, {a});
    streamchoice::merge(all, {b});
    CHECK_EQ(all.size(), (size_t) 1);
    if (all.size() == 1) {
        CHECK(all[0].torrent.trackers == std::vector<std::string>({"udp://one.example.org:80", "udp://two.example.org:80"}));
        CHECK(all[0].torrent.peers == std::vector<std::string>({"192.0.2.1:6881"}));
        CHECK_EQ(all[0].addonId, std::string("t"));   // the first add-on keeps it
    }
    // another file of the same torrent is another source
    sources::StreamOption c = a;
    c.torrent.fileIdx = 3;
    c.url = torrent::canonicalMagnet(c.torrent);
    streamchoice::merge(all, {c});
    CHECK_EQ(all.size(), (size_t) 2);
}

TEST(ng27_source_list_says_torrent) {
    streamchoice::Context c;
    sources::StreamOption t = torrentOption("1080p", "c9e15763f722f23e98a29decdfae341b98d53056", 154);
    sourceinfo::Info i = sourceinfo::describe(t, c, nullptr, false);
    CHECK(i.status.find("Torrent") != std::string::npos && i.status.find("154") != std::string::npos && !i.problem);
    sources::StreamOption dead = torrentOption("1080p", "1111111111111111111111111111111111111111", 0);
    CHECK(sourceinfo::describe(dead, c, nullptr, false).problem);
    sources::StreamOption unknown = torrentOption("1080p", "2222222222222222222222222222222222222222", -1);
    sourceinfo::Info u = sourceinfo::describe(unknown, c, nullptr, false);
    CHECK(u.status.find("Torrent") != std::string::npos && !u.problem);
    sources::StreamOption d = direct("1080p", "https://x.example.com/a.mkv");
    CHECK(sourceinfo::describe(d, c, nullptr, false).status.find("Torrent") == std::string::npos);
}

// a season pack: the next episode comes from the torrent the last one played from (its data may already be there),
// even when the add-on gives no bingeGroup; remembered by info-hash only (stream_prefs keeps nothing else of it)
TEST(ng27_season_pack_next_episode) {
    sources::StreamOption e1 = torrentOption("1080p", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 40);
    e1.torrent.fileIdx = 3;
    streamchoice::Remembered series = streamchoice::remember(e1, false, 1000);
    CHECK_EQ(series.torrent, std::string("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"));
    CHECK(streamchoice::remember(direct("1080p", "https://x.example.com/a.mkv"), false, 1).torrent.empty());

    std::vector<sources::StreamOption> next = {
            torrentOption("1080p", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", 900),   // better, another release
            torrentOption("720p", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 40),
    };
    next[1].torrent.fileIdx = 4;
    next[1].addonId = "other";   // the same pack from another add-on still counts
    streamchoice::Context c;
    std::vector<size_t> order = streamchoice::order(next, c);
    CHECK(!order.empty() && order[0] == 0);
    CHECK_EQ(streamchoice::choose(next, order, nullptr, &series), (size_t) 1);
    CHECK_EQ(streamchoice::choose(next, order, nullptr, nullptr), (size_t) 0);
    // a bingeGroup of the same add-on still comes first
    series.bingeGroup = "t|1080p";
    series.addon = "t";
    next[0].bingeGroup = "t|1080p";
    CHECK_EQ(streamchoice::choose(next, order, nullptr, &series), (size_t) 0);
}

// the OpenSubtitles hash subtitle add-ons match files by (the published reference: a 64 KiB zero head and tail sum
// to nothing, so the hash is the size; a word's bytes count little-endian)
TEST(ng27_open_subtitles_hash) {
    std::string zeros(65536, '\0');
    CHECK_EQ(hash::openSubtitlesHash(1000000, zeros, zeros), std::string("00000000000f4240"));
    std::string head = zeros;
    head[0] = 1;       // word 0 = 1
    head[15] = 2;      // word 1 = 2 << 56
    CHECK_EQ(hash::openSubtitlesHash(1000000, head, zeros), std::string("02000000000f4241"));
    // overflow wraps (64-bit sum)
    std::string ff(65536, '\xFF');
    CHECK_EQ(hash::openSubtitlesHash(131072, ff, zeros), std::string("000000000001e000"));   // 131072 + 8192 * (2^64 - 1)
    // a small file: the whole file as head and tail
    std::string small(16, '\0');
    small[8] = 5;
    CHECK_EQ(hash::openSubtitlesHash(16, small, small), std::string("000000000000001a"));
    CHECK(hash::openSubtitlesHash(1000000, std::string(100, 'x'), zeros).empty());
    CHECK(hash::openSubtitlesHash(0, "", "").empty());
}

// a stream only some countries may open (behaviorHints.countryWhitelist): the same quality without that limit first
TEST(ng27_country_limited_ranks_lower) {
    std::vector<sources::StreamOption> list = {direct("1080p", "https://x.example.com/a.mkv"),
                                               direct("1080p", "https://x.example.com/b.mkv")};
    list[0].countryLimited = true;
    streamchoice::Context c;
    std::vector<size_t> order = streamchoice::order(list, c);
    CHECK(order.size() == 2 && order[0] == 1 && order[1] == 0);
}
