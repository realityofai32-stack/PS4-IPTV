// The add-on collection's host-testable parts: the built-in Internet Archive add-on (iptv/archive_org), episode
// searches (iptv/episode_query), Turkish subtitles vs. Turkish dub in stream texts and the full automatic order
// (iptv/stream_quality), the stream choice with remembered streams and fallbacks (app/stream_choice), the remembered
// streams file (storage/stream_prefs) and the protocol's search catalogs and binge groups (iptv/stremio).

#include <set>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/app/source_info.h"
#include "../../src/app/stream_choice.h"
#include "../../src/core/json.h"
#include "../../src/iptv/archive_org.h"
#include "../../src/iptv/episode_query.h"
#include "../../src/iptv/stream_quality.h"
#include "../../src/iptv/stremio.h"
#include "../../src/storage/stream_prefs.h"

namespace {

    // the shape of archive.org's answers (advancedsearch.php output=json; /metadata/<identifier>), trimmed from real
    // answers of 2026-11-27 (public data)
    const char *IA_SEARCH = R"({"responseHeader":{"status":0},"response":{"numFound":9156,"start":0,"docs":[
        {"identifier":"his_girl_friday","title":"His Girl Friday","year":"1940",
         "description":"<p>A newspaper editor uses every trick in the book &amp; more.</p>",
         "licenseurl":"http://creativecommons.org/licenses/publicdomain/"},
        {"identifier":"Sita_Sings_the_Blues","title":"Sita Sings the Blues","date":"2008-02-01T00:00:00Z",
         "licenseurl":"http://creativecommons.org/publicdomain/zero/1.0/"},
        {"identifier":"bad id with spaces","title":"Skipped"},
        {"identifier":"no_title"}]}})";

    const char *IA_META = R"({"metadata":{"identifier":"Sita_Sings_the_Blues","title":"Sita Sings the Blues",
        "date":"2008","description":"An animated film by <b>Nina Paley</b>.<br>Free to share.",
        "runtime":"1:22:00","subject":["animation","musical"],"creator":"Nina Paley",
        "licenseurl":"http://creativecommons.org/publicdomain/zero/1.0/"},
        "files":[
          {"name":"Sita_Sings_the_Blues_1080p.mp4","format":"h.264 MPEG4","size":"4428800000","height":"1080"},
          {"name":"Sita_Sings_the_Blues_720p.mp4","format":"h.264 MPEG4","size":"2594200000","height":"720"},
          {"name":"Sita_Sings_the_Blues_large.mp4","format":"h.264 MPEG4","size":"872000000","height":"368"},
          {"name":"SITA_SINGS_MOVIE_ONLY.mp4","format":"h.264","size":"507900000","height":"360"},
          {"name":"Sita_Sings_the_Blues.ogv","format":"Ogg Video","size":"352900000","height":"304"},
          {"name":"Sita 4K master.mp4","format":"h.264","size":"9000000000","height":"2160"},
          {"name":"subs/Sita_tr.srt","format":"SubRip","size":"60000"},
          {"name":"SITA_SINGS_MOVIE_ONLY.asr.srt","format":"SubRip","size":"40000"}]})";
}

TEST(archive_plans_requests) {
    using archive::Plan;
    CHECK(archive::isInternal(archive::MANIFEST) && !archive::isInternal("https://archive.org/manifest.json"));
    CHECK(archive::plan("v7://archive.org/manifest.json").kind == Plan::Kind::Manifest);

    Plan c = archive::plan("v7://archive.org/catalog/movie/ia-popular/skip=100.json");
    CHECK(c.kind == Plan::Kind::Catalog);
    CHECK(c.url.find("https://archive.org/advancedsearch.php?q=") == 0);
    CHECK(c.url.find("licenseurl%3A%2A") != std::string::npos);   // licensed items only
    CHECK(c.url.find("format%3A%28%22h.264%22") != std::string::npos);   // with a file the console plays
    CHECK(c.url.find("&page=3&") != std::string::npos && c.url.find("&rows=50&") != std::string::npos);

    // a search: the words only (no query syntax from the user), the licence filter kept
    Plan s = archive::plan("v7://archive.org/catalog/movie/ia-popular/search=His%20Girl%20%22Friday%22%20OR%20x%3A*.json");
    CHECK(s.kind == Plan::Kind::Catalog);
    std::string q = s.url;
    CHECK(q.find("title%3A%28His%20Girl%20Friday%20OR%20x%29") != std::string::npos);
    CHECK(q.find("licenseurl%3A%2A") != std::string::npos);
    CHECK(archive::plan("v7://archive.org/catalog/movie/ia-new/search=x.json").kind == Plan::Kind::None);   // no search
    CHECK(archive::plan("v7://archive.org/catalog/movie/ia-popular/search=%2A%2A.json").kind == Plan::Kind::None);

    Plan m = archive::plan("v7://archive.org/meta/movie/ia%3Ahis_girl_friday.json");
    CHECK(m.kind == Plan::Kind::Meta && m.identifier == "his_girl_friday"
          && m.url == "https://archive.org/metadata/his_girl_friday");
    CHECK(archive::plan("v7://archive.org/stream/movie/ia:his_girl_friday.json").kind == Plan::Kind::Stream);
    // other ids, types, traversal and unknown catalogs are not answered
    CHECK(archive::plan("v7://archive.org/stream/movie/tt0032599.json").kind == Plan::Kind::None);
    CHECK(archive::plan("v7://archive.org/stream/series/ia:x.json").kind == Plan::Kind::None);
    CHECK(archive::plan("v7://archive.org/meta/movie/ia:..%2F..%2Fetc.json").kind == Plan::Kind::None);
    CHECK(archive::plan("v7://archive.org/meta/movie/ia:a%20b.json").kind == Plan::Kind::None);
    CHECK(archive::plan("v7://archive.org/catalog/movie/other.json").kind == Plan::Kind::None);
    CHECK(archive::plan("https://example.com/catalog/movie/ia-popular.json").kind == Plan::Kind::None);

    // the manifest is a valid add-on manifest: movies, its own id prefix, a search catalog
    stremio::Manifest man;
    CHECK(stremio::parseManifest(archive::manifestJson(), man));
    CHECK(man.stream && man.meta && man.catalogs.size() == 5 && man.searchCatalogs.size() == 1);
    CHECK(stremio::answers(man, "stream", "movie", "ia:x") && !stremio::answers(man, "stream", "movie", "tt1"));
    std::string err;
    CHECK(stremio::manifestUrl("v7://archive.org", err) == archive::MANIFEST);
}

TEST(archive_translates_answers) {
    std::string catalog = archive::catalogJson(IA_SEARCH);
    std::vector<iptv::Movie> movies;
    int count = 0;
    CHECK(stremio::parseMovies(catalog, "movie/ia-popular", movies, count));
    CHECK_EQ(movies.size(), (size_t) 2);   // the invalid identifier and the item without a title are left out
    CHECK(movies[0].streamId == "ia:his_girl_friday" && movies[0].title == "His Girl Friday" && movies[0].year == 1940);
    CHECK(movies[0].icon == "https://archive.org/services/img/his_girl_friday");
    CHECK(movies[1].year == 2008);
    CHECK(archive::catalogJson("not json").empty());

    iptv::MovieInfo info;
    CHECK(stremio::parseMovieMeta(archive::metaJson(IA_META, "Sita_Sings_the_Blues"), info));
    CHECK(info.plot.find("An animated film by Nina Paley. Free to share.") == 0);
    CHECK(info.plot.find("Internet Archive \xC2\xB7 CC0 1.0") != std::string::npos);   // the licence is shown
    CHECK(info.durationSeconds == 82 * 60);
    CHECK(info.genre.find("animation") != std::string::npos && info.director == "Nina Paley");

    stremio::Streams s;
    CHECK(stremio::parseStreams(archive::streamsJson(IA_META, "Sita_Sings_the_Blues"), s));
    // the largest file per resolution, highest first, at most 1080p (the 4K master and Ogg Theora are left out), 4 at most
    CHECK_EQ(s.playable.size(), (size_t) 4);
    CHECK(s.playable[0].name == "Internet Archive 1080p" && s.playable[1].name == "Internet Archive 720p");
    CHECK(s.playable[0].url == "https://archive.org/download/Sita_Sings_the_Blues/Sita_Sings_the_Blues_1080p.mp4");
    CHECK(s.playable[0].videoSize == 4428800000ll && s.playable[0].bingeGroup == "archive-1080p");
    CHECK(s.playable[3].filename == "SITA_SINGS_MOVIE_ONLY.mp4" && s.playable[2].name == "Internet Archive 360p");
    // the automatic order follows the resolution (368 -> "360p", 360 -> "360p": the larger file first)
    std::vector<quality::Advertised> adv;
    for (const auto &p: s.playable) {
        adv.push_back(quality::parse(p.name, p.description, p.filename));
    }
    CHECK(quality::rankAuto(adv, "") == std::vector<size_t>({0, 1, 2, 3}));
    // the item's subtitle files go with every stream: a Turkish file, the automatic English transcript
    CHECK_EQ(s.playable[0].subtitles.size(), (size_t) 2);
    CHECK(s.playable[0].subtitles[0].lang == "tur"
          && s.playable[0].subtitles[0].url == "https://archive.org/download/Sita_Sings_the_Blues/subs/Sita_tr.srt");
    CHECK(s.playable[0].subtitles[1].lang == "eng" && s.playable[0].subtitles[1].label == "English (automatic)");
    for (const auto &p: s.playable) {
        quality::Advertised a = quality::parse(p.name, p.description, p.filename);
        CHECK(quality::ps4Fit(a) == quality::Fit::Good);
    }

    CHECK_EQ(archive::licenceName("http://creativecommons.org/publicdomain/mark/1.0/"),
             std::string("Public Domain Mark 1.0"));
    CHECK_EQ(archive::licenceName("http://creativecommons.org/licenses/publicdomain/"), std::string("Public Domain"));
    CHECK_EQ(archive::licenceName("https://creativecommons.org/licenses/by-nc-sa/4.0/"), std::string("CC BY-NC-SA 4.0"));
    CHECK(archive::licenceName("https://example.com/terms").empty());
}

TEST(episode_queries) {
    struct Case {
        const char *text;
        const char *title;
        int season;
        int episode;
    };
    const Case cases[] = {
            {"dark s01e03", "dark", 1, 3},
            {"Breaking Bad S2 E10", "Breaking Bad", 2, 10},
            {"the office 3x07", "the office", 3, 7},
            {"Dark season 2 episode 4", "Dark", 2, 4},
            {"Kurtlar Vadisi sezon 3 b\xC3\xB6l\xC3\xBCm 12", "Kurtlar Vadisi", 3, 12},
            {"Kurtlar Vadisi 2. Sezon 5. B\xC3\xB6l\xC3\xBCm", "Kurtlar Vadisi", 2, 5},
            {"Dark S02", "Dark", 2, 0},
            {"dark sezon 2", "dark", 2, 0},
            {"Ocean's 11", "Ocean's 11", 0, 0},
            {"sex education", "sex education", 0, 0},
            {"s01e01", "s01e01", 0, 0},   // nothing before it: the whole text
            {"  Taxi 2 ", "Taxi 2", 0, 0},
    };
    for (const auto &c: cases) {
        epquery::Query q = epquery::parse(c.text);
        CHECK_EQ(q.title, std::string(c.title));
        CHECK_EQ(q.season, c.season);
        CHECK_EQ(q.episode, c.episode);
    }
}

// a list against the values it should hold, without a temporary vector (GCC 15 at -O2 reports a false
// -Wfree-nonheap-object for vector<string> temporaries destroyed inside the CHECK conditions of this file)
static bool sameList(const std::vector<std::string> &v, std::initializer_list<const char *> want) {
    if (v.size() != want.size()) {
        return false;
    }
    size_t i = 0;
    for (const char *w: want) {
        if (v[i++] != w) {
            return false;
        }
    }
    return true;
}

TEST(quality_turkish_subtitles_are_not_a_dub) {
    quality::Advertised sub = quality::parse("1080p TR Altyaz\xC4\xB1l\xC4\xB1", "", "");
    CHECK(sameList(sub.subtitleLanguages, {"tur"}) && sub.languages.empty() && !sub.dubbed);
    quality::Advertised sub2 = quality::parse("1080p", "T\xC3\xBCrk\xC3\xA7" "e ALTYAZILI \xF0\x9F\x87\xB9\xF0\x9F\x87\xB7", "");
    CHECK(sameList(sub2.subtitleLanguages, {"tur"}) && sub2.languages.empty());
    quality::Advertised dub = quality::parse("1080p TR Dublaj", "", "");
    CHECK(dub.dubbed && sameList(dub.languages, {"tur"}) && dub.subtitleLanguages.empty());
    quality::Advertised both = quality::parse("TR Dublaj + Altyaz\xC4\xB1", "", "");
    CHECK(both.dubbed && sameList(both.languages, {"tur"})
          && sameList(both.subtitleLanguages, {"tur"}));
    quality::Advertised en = quality::parse("720p", "Movie.2020.720p.WEB.ESub", "");
    CHECK(sameList(en.subtitleLanguages, {"eng"}));
    quality::Advertised trsubs = quality::parse("1080p", "English audio, Turkish subs", "");
    CHECK(sameList(trsubs.subtitleLanguages, {"tur"}) && sameList(trsubs.languages, {"eng"}));

    // the full order: chooseAuto's choice first; the subtitle language ranks below the audio language
    std::vector<quality::Advertised> list = {quality::parse("1080p", "", ""), sub, dub,
                                             quality::parse("4K HDR", "", "")};
    std::vector<size_t> plain = quality::rankAuto(list, "");
    CHECK(plain.size() == 4 && plain[0] == quality::chooseAuto(list, "") && plain[3] == 3);
    std::vector<size_t> subs = quality::rankAuto(list, "", "tur");
    CHECK(subs[0] == 1);   // original audio + Turkish subtitles
    std::vector<size_t> audio = quality::rankAuto(list, "tur", "tur");
    CHECK(audio[0] == 2 && audio[1] == 1);   // Turkish audio: the dub, then the subtitled one
    // subtitle files listed with a stream count too
    std::vector<quality::Advertised> two = {quality::parse("1080p", "", ""), quality::parse("1080p", "", "")};
    std::vector<std::vector<std::string>> attached = {{}, {"tr"}};
    CHECK(quality::rankAuto(two, "", "tur", &attached)[0] == 1);
    CHECK(quality::rankAuto(two, "", "", &attached)[0] == 0);
}

namespace {
    sources::StreamOption option(const std::string &url, const std::string &addon, const std::string &name,
                                 const std::string &binge = "") {
        sources::StreamOption o;
        o.url = url;
        o.addon = addon;
        o.addonId = "org." + addon;
        o.name = name;
        o.bingeGroup = binge;
        return o;
    }
}

namespace {
    streamchoice::Context contextFor(const char *audio) {
        streamchoice::Context c;
        c.audioLanguage = audio;
        return c;
    }
}

TEST(stream_choice_merges_remembers_and_falls_back) {
    std::vector<sources::StreamOption> all;
    streamchoice::merge(all, {option("http://a/1", "a", "720p"), option("http://a/2", "a", "1080p")});
    streamchoice::merge(all, {option("http://a/2", "b", "dup"), option("http://b/1", "b", "1080p TR Dublaj", "b-dub")});
    CHECK_EQ(all.size(), (size_t) 3);   // the same address once
    CHECK(all[2].addon == "b");

    std::vector<size_t> order = streamchoice::order(all, contextFor("tur"));
    CHECK(order.size() == 3 && order[0] == 2 && order[1] == 1 && order[2] == 0);
    CHECK_EQ(streamchoice::choose(all, order, nullptr, nullptr), (size_t) 2);

    // the stream that played last for this title wins (same add-on and texts; its address may have changed)
    streamchoice::Remembered last = streamchoice::remember(all[0], true, 100);
    std::vector<sources::StreamOption> again = all;
    again[0].url = "http://a/1?token=new";
    CHECK_EQ(streamchoice::choose(again, order, &last, nullptr), (size_t) 0);
    CHECK(streamchoice::hasRemembered(again, &last));
    streamchoice::Remembered otherAddon = last;
    otherAddon.addon = "org.c";
    CHECK(!streamchoice::hasRemembered(again, &otherAddon));
    CHECK_EQ(streamchoice::choose(again, order, &otherAddon, nullptr), (size_t) 2);

    // the next episode: the series' add-on and binge group
    std::vector<sources::StreamOption> ep = {option("http://a/9", "a", "1080p", "a-1080"),
                                             option("http://b/9", "b", "1080p TR Dublaj", "b-dub"),
                                             option("http://a/8", "a", "720p", "a-720")};
    std::vector<size_t> epOrder = streamchoice::order(ep, contextFor(""));
    streamchoice::Remembered series;
    series.addon = "org.a";
    series.bingeGroup = "a-720";
    series.key = "x";
    CHECK_EQ(streamchoice::choose(ep, epOrder, nullptr, &series), (size_t) 2);
    series.bingeGroup = "gone";
    CHECK_EQ(streamchoice::choose(ep, epOrder, nullptr, &series), epOrder[0]);

    // fallbacks: the automatic order without the streams tried
    std::set<size_t> tried = {order[0]};
    CHECK_EQ(streamchoice::nextFallback(order, tried, all.size()), order[1]);
    tried.insert(order[1]);
    tried.insert(order[2]);
    CHECK_EQ(streamchoice::nextFallback(order, tried, all.size()), all.size());

    // starting: everything answered, the remembered stream arrived, or the grace period after the first stream
    CHECK(streamchoice::readyToStart(true, 0, false, 0));
    CHECK(streamchoice::readyToStart(false, 1, true, 0));
    CHECK(!streamchoice::readyToStart(false, 2, false, 1.0));
    CHECK(streamchoice::readyToStart(false, 2, false, streamchoice::START_GRACE));
    CHECK(!streamchoice::readyToStart(false, 0, false, 30));
}

// 1.0.0: an add-on that lists its 4K streams first (Torrentio's answer for John Wick 3 on 2026-12-12: 482 streams,
// 83 of 4K first, then 205 of 1080p, 101 of 720p, one of 480p, 92 that name no resolution) keeps every resolution,
// not the first 60 (all 4K); the console's choice is then a 1080p stream, marked, and the best 4K stays offered
TEST(stream_choice_keeps_every_resolution_and_marks_the_recommended) {
    std::vector<sources::StreamOption> answer;
    auto add = [&answer](int n, const std::string &what) {
        for (int i = 0; i < n; i++) {
            answer.push_back(option("http://t/" + std::to_string(answer.size()), "torrentio", what + " #" + std::to_string(i)));
        }
    };
    add(83, "2160p HEVC 10bit HDR");
    add(205, "1080p x264");
    add(101, "720p x264");
    add(1, "480p");
    add(92, "Movie");
    const std::vector<size_t> kept = streamchoice::keepBalanced(answer, 60);
    CHECK_EQ(kept.size(), (size_t) 60);
    int uhd = 0, fhd = 0, hd = 0, sd = 0, unknown = 0;
    for (size_t k = 0; k < kept.size(); k++) {
        CHECK(k == 0 || kept[k] > kept[k - 1]);   // the add-on's order
        const int h = quality::parse(answer[kept[k]].name, "", "").height;
        (h >= 2160 ? uhd : h == 1080 ? fhd : h == 720 ? hd : h > 0 ? sd : unknown)++;
    }
    // rounds of 3 / 2 / 2 / 1 / 1: the one 480p stream in the first, then 8 a round; the last round's room goes to 1080p
    CHECK_EQ(fhd, 24);
    CHECK_EQ(uhd, 14);
    CHECK_EQ(hd, 14);
    CHECK_EQ(sd, 1);
    CHECK_EQ(unknown, 7);
    CHECK(kept[0] == 0 && kept[13] == 13 && kept[14] == 83);   // the first of each resolution, in the add-on's order

    // fewer than the cap: all of them, as they came
    std::vector<sources::StreamOption> few(answer.begin(), answer.begin() + 10);
    CHECK_EQ(streamchoice::keepBalanced(few, 60).size(), (size_t) 10);
    // only 4K: the first 60 of them
    std::vector<sources::StreamOption> only(answer.begin(), answer.begin() + 83);
    const std::vector<size_t> onlyKept = streamchoice::keepBalanced(only, 60);
    CHECK(onlyKept.size() == 60 && onlyKept.back() == 59);

    // merge: two add-ons together stay at MAX_OPTIONS, with 1080p among them
    std::vector<sources::StreamOption> all;
    streamchoice::merge(all, std::vector<sources::StreamOption>(answer.begin(), answer.begin() + 60));
    streamchoice::merge(all, std::vector<sources::StreamOption>(answer.begin() + 83, answer.begin() + 143));
    CHECK_EQ(all.size(), streamchoice::MAX_OPTIONS);
    bool has1080 = false;
    for (const auto &o: all) has1080 |= o.name.find("1080p") == 0;
    CHECK(has1080);

    // the marks: the console's choice (1080p H.264) recommended, the first 4K of the order as the best 4K option
    std::vector<sources::StreamOption> list;
    for (size_t i: kept) list.push_back(answer[i]);
    const std::vector<size_t> order = streamchoice::order(list, contextFor(""));
    const std::vector<sourceinfo::Badge> marks = sourceinfo::badges(list, order);
    CHECK(marks.size() == order.size() && marks[0] == sourceinfo::Badge::Recommended);
    CHECK(list[order[0]].name.find("1080p") == 0);
    int best4k = 0, recommended = 0;
    for (size_t r = 0; r < marks.size(); r++) {
        recommended += marks[r] == sourceinfo::Badge::Recommended;
        if (marks[r] == sourceinfo::Badge::Best4K) {
            best4k++;
            CHECK(list[order[r]].name.find("2160p") == 0);
        }
    }
    CHECK(recommended == 1 && best4k == 1);
    // only 4K: nothing recommended (none is expected to play well here), the best 4K still marked; one stream: no mark
    std::vector<sources::StreamOption> fourK(answer.begin(), answer.begin() + 5);
    const std::vector<size_t> o4 = streamchoice::order(fourK, contextFor(""));
    const std::vector<sourceinfo::Badge> m4 = sourceinfo::badges(fourK, o4);
    CHECK(m4[0] == sourceinfo::Badge::Best4K && m4[1] == sourceinfo::Badge::None);
    std::vector<sources::StreamOption> one(answer.begin() + 83, answer.begin() + 84);
    CHECK(sourceinfo::badges(one, streamchoice::order(one, contextFor("")))[0] == sourceinfo::Badge::None);
    // nothing said about the picture: no recommendation
    std::vector<sources::StreamOption> plain(answer.end() - 3, answer.end());
    const std::vector<sourceinfo::Badge> mp = sourceinfo::badges(plain, streamchoice::order(plain, contextFor("")));
    CHECK(mp[0] == sourceinfo::Badge::None);
}

TEST(stream_prefs_store) {
    StreamPrefs prefs("/nonexistent-dir-for-tests");
    sources::StreamOption a = option("http://a/1", "a", "1080p", "a-1080");
    sources::StreamOption b = option("http://b/1", "b", "720p", "b-720");
    prefs.remember("tt1", "", streamchoice::remember(a, true, 10));
    CHECK(prefs.item("tt1") && prefs.item("tt1")->manual && prefs.item("tt1")->addon == "org.a");
    // a stream that merely played does not replace the hand-picked one of the same title
    prefs.remember("tt1", "", streamchoice::remember(b, false, 20));
    CHECK(prefs.item("tt1")->addon == "org.a" && prefs.item("tt1")->at == 20);
    // a new hand pick does
    prefs.remember("tt1", "", streamchoice::remember(b, true, 30));
    CHECK(prefs.item("tt1")->addon == "org.b");
    // an episode remembers its series too
    prefs.remember("tt2:1:1", "tt2", streamchoice::remember(a, false, 40));
    CHECK(prefs.series("tt2") && prefs.series("tt2")->bingeGroup == "a-1080" && !prefs.series(""));
    // never an address
    std::string text = prefs.serialize();
    CHECK(text.find("http") == std::string::npos);
    StreamPrefs back("/nonexistent-dir-for-tests");
    CHECK(back.deserialize(text) && back.size() == prefs.size() && back.item("tt2:1:1")->key == prefs.item("tt2:1:1")->key);
    CHECK(!back.deserialize("{\"version\":2}") && !back.deserialize("garbage"));
    // NG27: a torrent's info-hash is kept (never its magnet address or trackers); anything else in its place is not
    sources::StreamOption t = option("magnet:?xt=urn:btih:cccccccccccccccccccccccccccccccccccccccc&so=1", "t", "1080p", "");
    t.torrent.infoHash = "cccccccccccccccccccccccccccccccccccccccc";
    t.torrent.fileIdx = 1;
    t.torrent.trackers = {"udp://tracker.example.org:80"};
    StreamPrefs tp("/nonexistent-dir-for-tests");
    tp.remember("tt3:1:1", "tt3", streamchoice::remember(t, false, 50));
    std::string tt = tp.serialize();
    CHECK(tt.find("magnet") == std::string::npos && tt.find("tracker") == std::string::npos);
    StreamPrefs tb("/nonexistent-dir-for-tests");
    CHECK(tb.deserialize(tt) && tb.series("tt3") && tb.series("tt3")->torrent == t.torrent.infoHash);
    std::string forged = tt;
    for (size_t at; (at = forged.find("cccccccccccccccccccccccccccccccccccccccc")) != std::string::npos;) {
        forged.replace(at, 40, "../../etc/passwd/xxxxxxxxxxxxxxxxxxxxxxx");
    }
    CHECK(tb.deserialize(forged) && tb.series("tt3") && tb.series("tt3")->torrent.empty());
    // bounded: the oldest go first
    for (int i = 0; i < (int) StreamPrefs::MAX_ENTRIES + 50; i++) {
        prefs.remember("m" + std::to_string(i), "", streamchoice::remember(a, false, 1000 + i));
    }
    CHECK(prefs.size() == StreamPrefs::MAX_ENTRIES && prefs.item("m0") == nullptr && prefs.item("tt1") == nullptr);
    prefs.forget("m449");
    CHECK(prefs.item("m449") == nullptr);
}

TEST(stremio_search_catalogs_and_binge_groups) {
    // Cinemeta-like: "top" lists and takes a search; "search" catalogs need one
    const char *manifest = R"({"id":"m","name":"Meta","resources":["catalog","meta","stream"],"types":["movie","series"],
        "catalogs":[
          {"type":"movie","id":"top","name":"Popular","extra":[{"name":"search"},{"name":"skip"}]},
          {"type":"series","id":"top","name":"Popular","extra":[{"name":"genre"}]},
          {"type":"movie","id":"search","name":"Search","extra":[{"name":"search","isRequired":true}]},
          {"type":"series","id":"search","name":"Search","extraRequired":["search"],"extraSupported":["search"]},
          {"type":"movie","id":"year","name":"By year","extra":[{"name":"year","isRequired":true},{"name":"search"}]}]})";
    stremio::Manifest m;
    CHECK(stremio::parseManifest(manifest, m));
    CHECK_EQ(m.catalogs.size(), (size_t) 2);         // the ones that list by themselves
    CHECK_EQ(m.searchCatalogs.size(), (size_t) 3);   // movie/top, movie/search, series/search (not the year one)
    CHECK(m.searchCatalogs[0].id == "top" && m.searchCatalogs[1].id == "search" && m.searchCatalogs[2].type == "series");
    CHECK_EQ(stremio::searchUrl("https://a.example/x", m.searchCatalogs[1], "\xC3\xA7ocuk & dog"),
             std::string("https://a.example/x/catalog/movie/search/search=%C3%A7ocuk%20%26%20dog.json"));

    stremio::Streams s;
    CHECK(stremio::parseStreams(R"({"streams":[{"url":"https://h/1.mp4","name":"1080p",
        "behaviorHints":{"bingeGroup":"addon-1080p-web"}}]})", s));
    CHECK(s.playable.size() == 1 && s.playable[0].bingeGroup == "addon-1080p-web");
}
