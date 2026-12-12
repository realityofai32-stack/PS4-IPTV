// Stream facts, ranking, source descriptions and recovery (iptv/stream_facts, stream_quality rank, app/stream_choice,
// app/source_info), the add-on protocol's headers / default video / inline streams, the faint light behind posters,
// untagged track languages, and the Downloads selection.

#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/app/source_info.h"
#include "../../src/app/stream_choice.h"
#include "../../src/core/url.h"
#include "../../src/downloads/selection.h"
#include "../../src/i18n/i18n.h"
#include "../../src/images/ambient.h"
#include "../../src/iptv/stream_facts.h"
#include "../../src/iptv/stremio.h"
#include "../../src/player/stability.h"
#include "../../src/player/tracks.h"
#include "../../src/storage/settings_store.h"

namespace F = streamfacts;
namespace Q = quality;

TEST(facts_only_safe_request_headers) {
    CHECK(F::headerAllowed("Referer", "https://example.org/page"));
    CHECK(F::headerAllowed("Authorization", "Bearer abc"));
    CHECK(F::headerAllowed("X-Custom-Token", ""));
    // a line break would add a header of its own
    CHECK(!F::headerAllowed("Referer", "a\r\nHost: other"));
    CHECK(!F::headerAllowed("Referer", "a\nb"));
    CHECK(!F::headerAllowed("Bad Name", "x") && !F::headerAllowed("", "x") && !F::headerAllowed("A:B", "x"));
    for (const char *own: {"Host", "range", "Connection", "Content-Length", "Transfer-Encoding", "Proxy-Authorization"}) {
        CHECK(!F::headerAllowed(own, "x"));   // the connection's own
    }
    CHECK(!F::headerAllowed("X", std::string(F::MAX_HEADER_VALUE + 1, 'a')));
}

TEST(facts_stremio_headers_are_sent_or_the_stream_is_skipped) {
    stremio::Streams s;
    CHECK(stremio::parseStreams(R"({"streams":[
        {"url":"https://h/1","behaviorHints":{"notWebReady":true,"proxyHeaders":{"request":{"User-Agent":"UA","Referer":"https://r/, x"}}}},
        {"url":"https://h/2","behaviorHints":{"proxyHeaders":{"request":{"Host":"other"}}}},
        {"url":"https://h/3","behaviorHints":{"proxyHeaders":{"request":{"Cookie":"a\r\nX: y"}}}},
        {"infoHash":"aa"},{"nzbUrl":"https://h/n"},{"rarUrls":[{"url":"https://h/r"}]},{"externalUrl":"https://h"}]})", s));
    CHECK_EQ(s.playable.size(), (size_t) 1);
    CHECK_EQ(s.skipped, 6);
    CHECK_EQ(s.playable[0].userAgent, std::string("UA"));
    CHECK(s.playable[0].headers == F::Headers({{"Referer", "https://r/, x"}}));   // the comma stays in the value
}

TEST(facts_scheme_is_lower_case_for_the_player) {
    CHECK_EQ(url::lowerScheme("HTTPS://Host/Path?T=A://B"), std::string("https://Host/Path?T=A://B"));
    CHECK_EQ(url::lowerScheme("httpS://h"), std::string("https://h"));
    for (const char *same: {"http://H/A", "/USB0/Film.MKV", "C:/x", "", "://X", "A B://x", "Film: One"}) {
        CHECK_EQ(url::lowerScheme(same), std::string(same));
    }
    // (found by fuzzing) an add-on's "httpS://" stream was listed, but FFmpeg has no such protocol
    stremio::Streams s;
    CHECK(stremio::parseStreams("{\"streams\":[{\"url\":\"httpS://H/A.mp4\"}]}", s) && s.playable.size() == 1);
    CHECK_EQ(s.playable[0].url, std::string("https://H/A.mp4"));
}

TEST(facts_stremio_default_video_and_inline_streams) {
    stremio::MetaPlay p;
    CHECK(stremio::parseMetaPlay(R"({"meta":{"id":"m1","type":"movie","behaviorHints":{"defaultVideoId":"m1:main"},
        "videos":[{"id":"m1:main","streams":[{"url":"https://h/v"},{"infoHash":"x"}]},{"id":"m1:extra"}]}})", p));
    CHECK_EQ(p.defaultVideoId, std::string("m1:main"));
    CHECK_EQ(p.inlineStreams.size(), (size_t) 1);
    CHECK(p.inlineStreams["m1:main"].playable.size() == 1 && p.inlineStreams["m1:main"].skipped == 1);
    // a series' default video only opens a page: its episodes are asked for by their own ids
    CHECK(stremio::parseMetaPlay(R"({"meta":{"id":"s","type":"series","behaviorHints":{"defaultVideoId":"s:1:1"},
        "videos":[{"id":"s:1:1"},{"id":"s:1:2","streams":[]}]}})", p));
    CHECK(p.defaultVideoId.empty() && p.inlineStreams.empty());
    CHECK(!stremio::parseMetaPlay("{}", p) && !stremio::parseMetaPlay("[", p));
}

namespace {
    const char *MASTER =
            "#EXTM3U\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"T\xC3\xBCrk\xC3\xA7" "e, 5.1\",LANGUAGE=\"tr\",URI=\"a.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"s\",NAME=\"x\",LANGUAGE=\"en\"\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=18000000,RESOLUTION=3840x2160,CODECS=\"hvc1.2.4.L150,mp4a.40.2\",VIDEO-RANGE=PQ\n2160.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=9000000,AVERAGE-BANDWIDTH=7000000,RESOLUTION=1920x1080,FRAME-RATE=23.976,CODECS=\"avc1.640028,mp4a.40.2\"\r\n1080.m3u8\r\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=12000000,RESOLUTION=1920x1080,CODECS=\"hvc1.1.6.L120,mp4a.40.2\"\n1080h.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=3000000,RESOLUTION=1280x720,CODECS=\"avc1.4d401f,mp4a.40.2\"\n720.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=128000,CODECS=\"mp4a.40.2\"\naudio.m3u8\n";
}

TEST(facts_hls_takes_the_best_variant_this_console_plays) {
    F::HlsMaster m;
    CHECK(F::parseHls(MASTER, m));
    CHECK_EQ(m.variants.size(), (size_t) 5);
    CHECK(m.audioLanguages.size() == 1 && m.audioLanguages[0] == "tr");   // the comma inside the quoted name is no separator
    CHECK(m.subtitleLanguages.size() == 1 && m.subtitleLanguages[0] == "en");
    CHECK(m.variants[1].average == 7000000 && std::fabs(m.variants[1].fps - 23.976) < 0.001);
    CHECK_EQ(F::variantFit(m.variants[0]), 0);   // 4K HEVC Main 10 HDR: mpv's own choice (the highest bitrate)
    CHECK_EQ(F::variantFit(m.variants[1]), 2);
    CHECK_EQ(F::variantFit(m.variants[2]), 1);
    CHECK_EQ(F::variantFit(m.variants[4]), 0);   // audio only
    CHECK_EQ(F::bestVariant(m, 0), 1);           // H.264 before a higher-bitrate HEVC
    CHECK_EQ(F::variantLimit(m, 0), (int64_t) 9000000);
    CHECK_EQ(F::bestVariant(m, 5), 3);           // a 5 Mbit/s network: 720p
    CHECK_EQ(F::bestVariant(m, 1), 3);           // too slow for all: the lightest that plays
    // H.264 High 10 is not decodable by the hardware path; only unplayable variants: mpv's own choice stays
    F::HlsMaster hard;
    CHECK(F::parseHls("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=5,RESOLUTION=1920x1080,CODECS=\"avc1.6e0028\"\nx\n", hard));
    CHECK(F::variantLimit(hard, 0) == 0 && F::bestVariant(hard, 0) == -1);
    // media playlists and damaged ones have no variants
    CHECK(!F::parseHls("#EXTM3U\n#EXTINF:4,\nseg.ts\n", m) && !F::parseHls("<html>", m) && !F::parseHls("", m));
    CHECK(!F::parseHls("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=-1,CODECS=\"open\nx\n", m));
    CHECK(F::looksLikeHls("https://h/a/index.M3U8?token=1") && !F::looksLikeHls("https://h/a.mp4?x=.m3u8"));
}

TEST(facts_server_answers) {
    using State = F::Check::State;
    CHECK(F::checkOf(206, "video/x-matroska", 123, "\x1A\x45").state == State::Available);
    CHECK_EQ(F::checkOf(206, "video/mp4", 123, "x").size, (int64_t) 123);
    CHECK(F::checkOf(403, "", 0, "").state == State::Refused && F::checkOf(401, "", 0, "").state == State::Refused);
    CHECK(F::checkOf(404, "", 0, "").state == State::Gone && F::checkOf(410, "", 0, "").state == State::Gone);
    CHECK(F::checkOf(503, "", 0, "").state == State::Unknown);            // it may work later
    CHECK(F::checkOf(200, "text/html", 0, "<html>").state == State::Unknown);   // a page is not a stream
    F::Check hls = F::checkOf(200, "text/html", 999, MASTER);             // a playlist sent with a wrong type
    CHECK(hls.state == State::Available && hls.hls && hls.size == 0 && hls.master.variants.size() == 5);
}

TEST(rank_detail_delivered_not_resolution) {
    Q::Advertised uhd = Q::parse("4K", "Movie.2160p.x265", "");
    Q::Advertised fhd = Q::parse("1080p", "Movie.1080p.H264", "");
    Q::Advertised hd = Q::parse("720p", "Movie.720p.H264", "");
    CHECK(Q::deliveredHeight(fhd, 10) == 1080);
    CHECK(Q::deliveredHeight(uhd, 2.3) < 1080);                           // 2160p starved of bits
    CHECK(Q::deliveredHeight(fhd, 1.8) < Q::deliveredHeight(hd, 4));      // a starved 1080p against a good 720p
    CHECK(Q::deliveredHeight(fhd, 0) == 0 && Q::deliveredHeight(Q::parse("", "", ""), 5) == 0);
    Q::RankOptions o;
    o.mbps = {2.3, 12};
    CHECK_EQ(Q::rank({uhd, fhd}, o)[0], (size_t) 1);
    // the IPTV case: 1080p at 2 Mbit/s loses to 1080p at 12 and to a good 720p
    o.mbps = {2.0, 12, 4};
    std::vector<size_t> r = Q::rank({fhd, fhd, hd}, o);
    CHECK(r[0] == 1 && r[1] == 2 && r[2] == 0);
    // unknown bitrates: the order of before
    CHECK(Q::rank({hd, fhd}, Q::RankOptions()) == Q::rankAuto({hd, fhd}, ""));
}

TEST(rank_preferences_network_and_penalties) {
    Q::Advertised dub = Q::parse("720p", "Film 720p H264 Dublaj", "");
    Q::Advertised best = Q::parse("1080p", "Film 1080p BluRay H264", "");
    Q::RankOptions o;
    o.audioLanguage = "tur";
    o.mbps = {3, 20};
    CHECK_EQ(Q::rank({dub, best}, o)[0], (size_t) 0);                     // balanced: the Turkish dub
    o.preference = Q::Preference::Picture;
    CHECK_EQ(Q::rank({dub, best}, o)[0], (size_t) 1);
    Q::Advertised light = Q::parse("1080p", "Film 1080p H264", "");
    o = Q::RankOptions();
    o.mbps = {20, 5};
    CHECK_EQ(Q::rank({best, light}, o)[0], (size_t) 0);
    o.preference = Q::Preference::Light;
    CHECK_EQ(Q::rank({best, light}, o)[0], (size_t) 1);
    o.preference = Q::Preference::Balanced;
    o.limitMbps = 10;                                                     // the network stalled at 10 Mbit/s
    CHECK_EQ(Q::rank({best, light}, o)[0], (size_t) 1);
    o.limitMbps = 0;
    o.penalties = {300, 0};                                               // the server said it is gone
    CHECK_EQ(Q::rank({best, light}, o)[0], (size_t) 1);
    // an unsupported codec never wins because of its bitrate
    Q::Advertised av1 = Q::parse("1080p", "Film 1080p AV1", "");
    o = Q::RankOptions();
    o.mbps = {60, 2};
    CHECK_EQ(Q::rank({av1, light}, o)[0], (size_t) 1);
}

TEST(rank_bitrate_estimates) {
    Q::Advertised a = Q::parse("", "Film 1080p \xF0\x9F\x92\xBE 11.4 GB", "");
    CHECK(std::fabs(Q::estimateMbps(a, 0, 7140) - 13.7) < 0.1);
    CHECK(std::fabs(Q::estimateMbps(a, 5355000000ll, 7140) - 6.0) < 0.1); // the file's own size first
    CHECK(Q::estimateMbps(a, 0, 0) == 0);                                 // no runtime: unknown, not guessed
    CHECK(Q::estimateMbps(a, 900ll << 30, 2700) == 0);                    // a size no film has: unknown
    CHECK(std::fabs(Q::parse("", "12,5 Mbps", "").mbps - 12.5) < 0.01);
    CHECK(std::fabs(Q::parse("", "8500 kbps", "").mbps - 8.5) < 0.01);
    CHECK(Q::parse("", "AAC 320 kbps", "").mbps == 0);                    // an audio bitrate
    CHECK(std::fabs(Q::parse("1080p 59.94fps", "", "").fps - 59.94) < 0.01 && Q::parse("1080p", "", "").fps == 0);
}

TEST(rank_turkish_words) {
    auto tur = [](const char *text) {
        Q::Advertised a = Q::parse("", text, "");
        return std::find(a.languages.begin(), a.languages.end(), "tur") != a.languages.end();
    };
    CHECK(tur("T\xC3\x9CRK\xC3\x87" "E 1080p") && tur("Dublajl\xC4\xB1 1080p") && tur("1080p Dual TR-EN"));
    CHECK(!tur("1080p TR") && !tur("TR Altyaz\xC4\xB1l\xC4\xB1"));        // a bare "TR" does not say audio
}

namespace {
    sources::StreamOption option(const char *url, const char *addon, const char *text, int64_t size = 0) {
        sources::StreamOption o;
        o.url = url;
        o.addonId = addon;
        o.addon = addon;
        o.description = text;
        o.videoSize = size;
        return o;
    }
}

TEST(choice_reliability_relinks_and_tried) {
    streamchoice::Reliability r;
    CHECK(r.penalty("a") == 0);
    for (int i = 0; i < 9; i++) {
        r.failed("a");
    }
    CHECK(r.penalty("a") == 4.5);   // capped: it can still win when the others are worse
    for (int i = 0; i < 3; i++) {
        r.played("a");
    }
    CHECK(r.penalty("a") == 0);
    r.stalled(0.1, 100);            // says nothing about the network
    CHECK(r.limitMbps(100) == 0);
    r.stalled(8, 100);
    r.stalled(12, 110);             // the lower one stays
    CHECK(r.limitMbps(120) == 8);
    CHECK(r.limitMbps(100 + streamchoice::NETWORK_MEMORY + 1) == 0);
    r.stalled(12, 100 + streamchoice::NETWORK_MEMORY + 2);   // the old one has expired
    CHECK(r.limitMbps(100 + streamchoice::NETWORK_MEMORY + 3) == 12);

    streamchoice::Relinks l;
    CHECK(!l.allow(false, 100) && !l.allow(true, 2));   // another error; refused at once (not an expired link)
    for (int i = 0; i < streamchoice::MAX_RELINKS; i++) {
        CHECK(l.allow(true, 60));
    }
    CHECK(!l.allow(true, 60));      // bounded
    l.reset();
    CHECK(l.allow(true, 60));

    // a fresh link of the same stream counts as tried; streams that say the same are only told apart by address
    std::vector<sources::StreamOption> o = {option("u1?new", "a", "1080p x"), option("u2", "a", "720p"),
                                            option("u3", "a", "720p")};
    std::set<size_t> tried = streamchoice::triedOptions(o, {"u1?old", "u2"},
                                                        {streamchoice::pickKey(o[0]), streamchoice::pickKey(o[1])});
    CHECK(tried == std::set<size_t>({0, 1}));
}

TEST(choice_order_uses_checks) {
    std::vector<sources::StreamOption> o = {option("gone", "a", "Film 1080p H264"), option("ok", "b", "Film 720p H264")};
    std::map<std::string, F::Check> checks;
    checks["gone"].state = F::Check::State::Gone;
    streamchoice::Context c;
    CHECK_EQ(streamchoice::order(o, c)[0], (size_t) 0);
    c.checks = &checks;
    CHECK_EQ(streamchoice::order(o, c)[0], (size_t) 1);
    // a size the server confirmed replaces the claimed one
    c.runtimeSeconds = 7200;
    checks["ok"].state = F::Check::State::Available;
    checks["ok"].size = 9000000000ll;
    o[1].videoSize = 1;
    CHECK(std::fabs(streamchoice::mbpsOf(o[1], c) - 10) < 0.01);
}

TEST(source_info_never_mixes_or_invents) {
    i18n::setLanguage(i18n::Language::English);
    streamchoice::Context c;
    c.runtimeSeconds = 7140;
    sources::StreamOption o = option("u", "Addon", "Film.1080p.BluRay.H264.DTS.5.1 Dublaj \xF0\x9F\x92\xBE 11.4 GB");
    sourceinfo::Info i = sourceinfo::describe(o, c, nullptr, true);
    CHECK(i.trust == F::Trust::Claimed);
    CHECK(i.title.find("1080p") == 0 && i.title.find("\xE2\x89\x88 14 Mbit/s") != std::string::npos);
    CHECK(i.detail.find("Addon") == 0 && i.detail.find("11 GB") != std::string::npos);
    CHECK(i.status == i18n::tr("quality.hardware") && !i.problem);
    // nothing said: nothing invented
    i = sourceinfo::describe(option("u", "Addon", ""), c, nullptr, false);
    CHECK(i.trust == F::Trust::Unknown && i.title == i18n::tr("source.quality_unknown") && i.status.empty());
    // measured here replaces the claim (a "4K" that is really 1080p)
    Q::Verified v;
    v.width = 1920;
    v.height = 800;
    v.videoCodec = "h264";
    v.bitDepth = 8;
    i = sourceinfo::describe(option("u", "A", "4K 2160p HEVC HDR"), c, &v, false);
    CHECK(i.trust == F::Trust::Measured && i.title.find("4K") == std::string::npos && i.title.find("1920") == 0);
    CHECK(i.status == i18n::tr("quality.hardware"));
    v.videoCodec = "H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10";   // a newer mpv's long name
    i = sourceinfo::describe(option("u", "A", ""), c, &v, false);
    CHECK(i.title.find(" \xC2\xB7 H.264") != std::string::npos && i.title.find("AVC") == std::string::npos);
    CHECK(i.status == i18n::tr("quality.hardware"));
    CHECK(Q::codecLabel("hevc") == "HEVC" && Q::codecLabel("theora") == "theora");
    // the server's playlist, and its answers
    std::map<std::string, F::Check> checks;
    checks["u"] = F::checkOf(200, "", 0, MASTER);
    c.checks = &checks;
    i = sourceinfo::describe(option("u", "A", "4K"), c, nullptr, false);
    CHECK(i.trust == F::Trust::Checked && i.title == "1080p \xC2\xB7 H.264 \xC2\xB7 7.0 Mbit/s");
    checks["u"] = F::checkOf(404, "", 0, "");
    i = sourceinfo::describe(o, c, nullptr, false);
    CHECK(i.problem && i.status.find(i18n::tr("source.gone")) == 0 && i.trust == F::Trust::Claimed);
    i = sourceinfo::describe(option("x", "A", "1080p AV1"), c, nullptr, false);
    CHECK(i.problem && i.status == i18n::tr("quality.unsupported"));
}

TEST(tracks_untagged_turkish_titles) {
    auto lang = [](const char *tag, const char *title) {
        tracks::Track t;
        t.lang = tag;
        t.title = title;
        return tracks::effectiveLanguage(t);
    };
    CHECK_EQ(lang("", "T\xC3\xBCrk\xC3\xA7" "e Dublaj"), std::string("tur"));
    CHECK_EQ(lang("und", "T\xC3\x9CRK\xC3\x87" "E 5.1"), std::string("tur"));
    CHECK_EQ(lang("", "Turkish (Forced)"), std::string("tur"));
    CHECK_EQ(lang("", "\xC4\xB0NG\xC4\xB0L\xC4\xB0ZCE"), std::string("eng"));
    CHECK_EQ(lang("eng", "T\xC3\xBCrk\xC3\xA7" "e"), std::string("eng"));          // the file's tag is not overridden
    CHECK_EQ(lang("", "English with Turkish subtitles"), std::string(""));   // two languages: unknown
    CHECK_EQ(lang("", "Le film de no"), std::string(""));                    // codes inside a title are words
}

TEST(tracks_audio_of_the_hls_variant_that_plays) {
    auto audio = [](int id, const char *lang, bool selected, bool def = false) {
        tracks::Track t;
        t.id = id;
        t.lang = lang;
        t.selected = selected;
        t.isDefault = def;
        return t;
    };
    // two variants, each with its own copy of the sound: the one mpv selected with the picture
    CHECK_EQ(tracks::chooseAudio({audio(1, "", false), audio(2, "", true)}, "tur"), 2);
    CHECK_EQ(tracks::chooseAudio({audio(1, "", false), audio(2, "", true)}, ""), 2);
    CHECK_EQ(tracks::chooseAudio({audio(1, "tr", false), audio(2, "tr", true)}, "tur"), 2);
    // the preferred language and the default flag stay stronger than mpv's selection
    CHECK_EQ(tracks::chooseAudio({audio(1, "en", true), audio(2, "tr", false)}, "tur"), 2);
    CHECK_EQ(tracks::chooseAudio({audio(1, "tr", false, true), audio(2, "tr", true)}, "tur"), 1);
    CHECK_EQ(tracks::chooseAudio({audio(1, "en", true), audio(2, "de", false, true)}, ""), 2);
    CHECK_EQ(tracks::chooseAudio({audio(1, "en", false), audio(2, "de", false)}, ""), 1);
}

TEST(vod_buffers_keep_the_memory_total) {
    auto mib = [](const stability::Options &list, const char *name) {
        for (const auto &o: list) {
            if (o.first == name) {
                return std::stoi(o.second);
            }
        }
        return -1;
    };
    for (StabilityPreset p: {StabilityPreset::Fast, StabilityPreset::Balanced, StabilityPreset::MaxStability}) {
        stability::Options live = stability::mpvOptions(p), vod = stability::vodOptions(p);
        CHECK_EQ(live.size(), vod.size());   // the same options: no value leaks between a film and a channel
        int before = mib(live, "demuxer-max-bytes") + mib(live, "demuxer-max-back-bytes");
        CHECK_EQ(mib(vod, "demuxer-max-bytes") + mib(vod, "demuxer-max-back-bytes"), before);
        CHECK_EQ(mib(vod, "demuxer-max-bytes"), mib(live, "demuxer-max-bytes") + 32);
    }
}

TEST(ambient_edge_light_is_short_and_takes_the_artworks_colours) {
    namespace A = images::ambient;
    CHECK(A::tint({0, 0, 0}).strength == 0);
    CHECK(A::tint({250, 250, 250}).strength <= 1 - A::PALE_CUT + 0.01f);   // no white cloud
    CHECK(A::tint({40, 40, 42}).strength < 1);                             // dark artwork: less light
    A::Tint red = A::tint({200, 40, 30}), blue = A::tint({30, 60, 190});
    CHECK(red.r > red.g && red.r > red.b && blue.b > blue.r && blue.b > blue.g);
    for (float v: {red.r, red.g, red.b, blue.r, blue.g, blue.b}) {
        CHECK(v >= 0 && v <= 255);
    }
    CHECK(A::falloff(0) == 1 && A::falloff((float) A::REACH) == 0 && A::falloff(500) == 0);
    CHECK(A::falloff(A::REACH / 2.0f) < 0.25f);   // most of it is close to the edge

    // a poster that is orange on its left half and blue on its right half
    images::Image img;
    img.w = 120;
    img.h = 180;
    img.rgba.resize((size_t) img.w * (size_t) img.h * 4);
    for (int y = 0; y < img.h; y++) {
        for (int x = 0; x < img.w; x++) {
            uint8_t *p = &img.rgba[((size_t) y * (size_t) img.w + (size_t) x) * 4];
            const uint8_t orange[] = {220, 110, 30, 255}, blue8[] = {30, 70, 200, 255};
            std::copy_n(x < img.w / 2 ? orange : blue8, 4, p);
        }
    }
    images::EdgeColors e = images::edgeColors(img);
    CHECK(e.left[5].r > 200 && e.right[5].b > 190 && e.top[0].r > 200 && e.top[11].b > 190);
    for (auto size: {std::pair<int, int>{342, 513}, {380, 570}, {65, 65}, {20, 30}}) {
        const int w = size.first, h = size.second, tw = w + 2 * A::MARGIN, th = h + 2 * A::MARGIN;
        std::vector<uint8_t> px((size_t) tw * (size_t) th * 4, 77);
        CHECK(A::edgeLight(e, w, h, 12, px.data(), tw * 4));
        auto at = [&](int x, int y) { return &px[((size_t) y * (size_t) tw + (size_t) x) * 4]; };
        int border = 0, strongest = 0;
        for (int x = 0; x < tw; x++) {
            border += at(x, 0)[3] + at(x, th - 1)[3];
        }
        for (int y = 0; y < th; y++) {
            border += at(0, y)[3] + at(tw - 1, y)[3];
            for (int x = 0; x < tw; x++) {
                strongest = std::max<int>(strongest, at(x, y)[3]);
            }
        }
        CHECK(border == 0);   // no rectangle around it
        CHECK(strongest <= (int) (255 * (1 - (1 - A::MAX_ALPHA) * (1 - A::SHADOW_ALPHA))) + 2);
        CHECK(at(tw / 2, th / 2)[3] == 0);   // nothing behind the poster's middle
        if (w > 300) {
            const uint8_t *l = at(A::MARGIN - 2, th / 2), *r = at(A::MARGIN + w + 1, th / 2);
            CHECK(l[0] > l[2] && r[2] > r[0] && l[3] > 20 && r[3] > 20);
            CHECK(at(A::MARGIN + w / 2, A::MARGIN - A::REACH - 2)[3] == 0);   // above: gone after REACH
        }
    }
    images::EdgeColors black{};
    std::vector<uint8_t> small(8);
    CHECK(!A::edgeLight(black, 100, 100, 12, nullptr, 0) && !A::edgeLight(black, 100, 100, 12, small.data(), 4));
}

TEST(downloads_selection_follows_the_list) {
    auto item = [](const char *key, dl::State st, dl::Problem p = dl::Problem::None) {
        dl::Item i;
        i.key = key;
        i.state = st;
        i.problem = p;
        return i;
    };
    std::vector<dl::Item> list = {item("a", dl::State::Downloading), item("b", dl::State::Queued),
                                  item("c", dl::State::Failed), item("d", dl::State::Paused, dl::Problem::RestartNeeded),
                                  item("e", dl::State::Completed)};
    dl::Selection s;
    s.toggle("a");
    s.toggleAll(list);
    CHECK(!s.active() && s.count() == 0);      // nothing happens before it starts
    s.begin("b");
    CHECK(s.active() && s.count() == 1 && s.has("b"));
    s.toggle("a");
    s.toggle("b");
    s.toggle("b");
    CHECK(s.inOrder(list) == std::vector<std::string>({"a", "b"}));
    s.toggleAll(list);
    CHECK(s.count() == 4 && !s.has("e") && s.allSelected(list));   // finished media is never part of it
    dl::Selection::Actions a = s.actions(list);
    CHECK(a.pausable == 2 && a.resumable == 1);                    // "d" would start from 0: the user decides
    list[0].state = dl::State::Completed;                          // finishes meanwhile
    list.erase(list.begin() + 1);                                  // removed meanwhile
    s.refresh(list);
    CHECK(s.inOrder(list) == std::vector<std::string>({"c", "d"}));
    s.toggleAll(list);
    CHECK(s.count() == 0 && s.active());                           // all were selected: cleared
    list = {item("e", dl::State::Completed)};
    s.refresh(list);
    CHECK(!s.active());                                            // nothing left to select
}
