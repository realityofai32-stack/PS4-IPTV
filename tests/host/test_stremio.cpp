// Stremio add-ons (iptv/stremio.h): add-on addresses, manifests (catalogs that list by themselves, resources,
// configuration), catalog pages, metas (details, episodes), streams (only direct http(s) addresses; torrents, YouTube,
// external links and streams needing other headers are skipped), runtimes and years; the "stremio" source type.

#include <cstdlib>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/iptv/stremio.h"
#include "../../src/iptv/stream_quality.h"
#include "../../src/iptv/xtream.h"
#include "../../src/platform/fs.h"
#include "../../src/storage/profile_store.h"

TEST(stremio_addresses_and_manifest) {
    std::string err;
    CHECK_EQ(stremio::manifestUrl("https://addon.example.com/manifest.json", err),
             std::string("https://addon.example.com/manifest.json"));
    CHECK_EQ(stremio::manifestUrl("stremio://addon.example.com/cfg123/manifest.json", err),
             std::string("https://addon.example.com/cfg123/manifest.json"));
    CHECK_EQ(stremio::manifestUrl("  https://addon.example.com/path/  ", err),
             std::string("https://addon.example.com/path/manifest.json"));
    CHECK_EQ(stremio::manifestUrl("http://192.168.1.5:7000", err), std::string("http://192.168.1.5:7000/manifest.json"));
    // NG27 (by design, was ".../configure/manifest.json"): an add-on's configuration page address gives the manifest
    // beside it, as the Stremio SDK serves them; settings in the path stay
    CHECK_EQ(stremio::manifestUrl("https://addon.example.com/configure#x", err),
             std::string("https://addon.example.com/manifest.json"));
    CHECK_EQ(stremio::manifestUrl("https://addon.example.com/providers=yts|sort=size/Configure/", err),
             std::string("https://addon.example.com/providers=yts|sort=size/manifest.json"));
    CHECK_EQ(stremio::manifestUrl("https://configure.example.com", err),
             std::string("https://configure.example.com/manifest.json"));
    CHECK_EQ(stremio::manifestUrl("https://addon.example.com/myconfigure", err),
             std::string("https://addon.example.com/myconfigure/manifest.json"));
    CHECK(stremio::manifestUrl("addon.example.com", err).empty() && !err.empty());
    CHECK(stremio::manifestUrl("ftp://addon.example.com/manifest.json", err).empty());
    CHECK(stremio::manifestUrl("https:///manifest.json", err).empty());
    CHECK_EQ(stremio::baseOf("https://addon.example.com/cfg/manifest.json"), std::string("https://addon.example.com/cfg"));

    stremio::Manifest m;
    CHECK(stremio::parseManifest(
            "{\"id\":\"org.example.addon\",\"version\":\"1.2.0\",\"name\":\"Example\","
            "\"resources\":[\"catalog\",{\"name\":\"meta\",\"types\":[\"movie\",\"series\"]},{\"name\":\"stream\","
            "\"types\":[\"movie\"],\"idPrefixes\":[\"tt\"]}],\"types\":[\"movie\",\"series\"],"
            "\"catalogs\":[{\"type\":\"movie\",\"id\":\"top\",\"name\":\"Top\",\"extra\":[{\"name\":\"skip\"},"
            "{\"name\":\"genre\",\"options\":[\"Drama\"]}]},"
            "{\"type\":\"movie\",\"id\":\"search\",\"name\":\"Search\",\"extra\":[{\"name\":\"search\",\"isRequired\":true}]},"
            "{\"type\":\"series\",\"id\":\"shows\",\"extraSupported\":[\"skip\"]},"
            "{\"type\":\"series\",\"id\":\"old\",\"extraRequired\":[\"genre\"]},"
            "{\"type\":\"tv\",\"id\":\"channels\",\"name\":\"TV\"}]}", m));
    CHECK(m.id == "org.example.addon" && m.name == "Example" && m.version == "1.2.0" && m.meta && m.stream);
    CHECK(!m.configurationRequired);
    CHECK_EQ(m.catalogs.size(), (size_t) 2);   // top, shows (search / required genre / tv left out)
    if (m.catalogs.size() == 2) {
        CHECK(m.catalogs[0].id == "top" && m.catalogs[0].pages && m.catalogs[0].type == "movie");
        CHECK(m.catalogs[1].id == "shows" && m.catalogs[1].pages && m.catalogs[1].name == "shows");
        CHECK_EQ(stremio::catalogUrl("https://a.example.com", m.catalogs[0], 0),
                 std::string("https://a.example.com/catalog/movie/top.json"));
        CHECK_EQ(stremio::catalogUrl("https://a.example.com", m.catalogs[0], 100),
                 std::string("https://a.example.com/catalog/movie/top/skip=100.json"));
        CHECK_EQ(stremio::categoryId(m.catalogs[1]), std::string("series/shows"));
    }
    CHECK_EQ(stremio::streamUrl("https://a.example.com", "series", "tt0944947:1:2"),
             std::string("https://a.example.com/stream/series/tt0944947%3A1%3A2.json"));
    CHECK_EQ(stremio::metaUrl("https://a.example.com", "movie", "tt0111161"),
             std::string("https://a.example.com/meta/movie/tt0111161.json"));
    stremio::Manifest c;
    CHECK(stremio::parseManifest("{\"id\":\"x\",\"resources\":[\"stream\"],\"catalogs\":[],"
                                 "\"behaviorHints\":{\"configurable\":true,\"configurationRequired\":true}}", c));
    CHECK(c.configurationRequired && c.catalogs.empty() && c.stream && !c.meta);
    CHECK(!stremio::parseManifest("<html>not an add-on</html>", c));
    CHECK(!stremio::parseManifest("{\"name\":\"no id\",\"resources\":[]}", c));

    iptv::SourceType t;
    CHECK(iptv::sourceTypeFromKey("stremio", t) && t == iptv::SourceType::Stremio);
    iptv::Profile p;
    p.type = iptv::SourceType::Stremio;
    CHECK(p.isAddon() && p.isNewerType() && p.hasVod() && !p.hasLive() && !p.supportsDownloads());
}

TEST(stremio_catalogs_metas_streams) {
    std::vector<iptv::Movie> movies;
    int n = 0;
    CHECK(stremio::parseMovies("{\"metas\":[{\"id\":\"tt0111161\",\"type\":\"movie\",\"name\":\"The Film\","
                               "\"poster\":\"https://img.example.com/p.jpg\",\"imdbRating\":\"9.3\",\"releaseInfo\":\"1994\"},"
                               "{\"id\":\"tt2\",\"type\":\"series\",\"name\":\"Not a movie\"},{\"name\":\"no id\"},"
                               "{\"id\":\"tt3\",\"name\":\"Typeless\",\"year\":2001,\"imdbRating\":7}]}", "movie/top", movies, n));
    CHECK_EQ(n, 4);
    CHECK_EQ(movies.size(), (size_t) 2);
    if (movies.size() == 2) {
        CHECK(movies[0].streamId == "tt0111161" && movies[0].title == "The Film" && movies[0].year == 1994
              && movies[0].rating > 9.2f && movies[0].icon == "https://img.example.com/p.jpg"
              && movies[0].categoryId == "movie/top");
        CHECK(movies[1].year == 2001 && movies[1].rating == 7.0f);
    }
    CHECK(!stremio::parseMovies("{\"error\":\"nope\"}", "c", movies, n));
    std::vector<iptv::Series> series;
    CHECK(stremio::parseSeries("{\"metas\":[{\"id\":\"tt0944947\",\"type\":\"series\",\"name\":\"Show\","
                               "\"releaseInfo\":\"2011–2019\",\"description\":\"Kings.\"}]}", "series/shows", series, n));
    CHECK(series.size() == 1 && series[0].year == 2011 && series[0].plot == "Kings.");

    iptv::MovieInfo mi;
    CHECK(stremio::parseMovieMeta("{\"meta\":{\"id\":\"tt0111161\",\"type\":\"movie\",\"name\":\"The Film\","
                                  "\"description\":\"Hope.\",\"genres\":[\"Drama\",\"Crime\"],\"director\":[\"D\"],"
                                  "\"cast\":[\"A\",\"B\"],\"released\":\"1994-09-23T00:00:00.000Z\",\"runtime\":\"142 min\","
                                  "\"background\":\"https://img.example.com/b.jpg\",\"imdbRating\":\"9.3\"}}", mi));
    CHECK(mi.plot == "Hope." && mi.genre == "Drama, Crime" && mi.director == "D" && mi.cast == "A, B"
          && mi.releaseDate == "1994-09-23" && mi.durationSeconds == 8520 && !mi.backdrop.empty());
    CHECK(!stremio::parseMovieMeta("{\"meta\":null}", mi));

    iptv::SeriesInfo si;
    CHECK(stremio::parseSeriesMeta(
            "{\"meta\":{\"id\":\"tt0944947\",\"type\":\"series\",\"name\":\"Show\",\"videos\":["
            "{\"id\":\"tt0944947:1:2\",\"title\":\"Two\",\"season\":1,\"episode\":2,\"thumbnail\":\"https://img.example.com/2.jpg\"},"
            "{\"id\":\"tt0944947:1:1\",\"title\":\"One\",\"season\":1,\"episode\":1,\"overview\":\"Begins.\"},"
            "{\"id\":\"tt0944947:0:1\",\"title\":\"Special\",\"season\":0,\"episode\":1},"
            "{\"id\":\"kitsu:1:5\",\"title\":\"No season\",\"episode\":5},{\"title\":\"no id\"}]}}", si));
    CHECK_EQ(si.seasons.size(), (size_t) 2);   // 0 (specials) and 1 (incl. the video without a season)
    if (si.seasons.size() == 2) {
        CHECK(si.seasons[0].number == 0 && si.seasons[0].episodes.size() == 1);
        const iptv::Season &s1 = si.seasons[1];
        CHECK(s1.number == 1 && s1.episodes.size() == 3);
        if (s1.episodes.size() == 3) {
            CHECK(s1.episodes[0].id == "tt0944947:1:1" && s1.episodes[0].plot == "Begins.");
            CHECK(s1.episodes[1].number == 2 && !s1.episodes[1].image.empty() && s1.episodes[2].number == 5);
        }
    }
    CHECK(si.seriesId == "tt0944947" && si.series.name == "Show");

    stremio::Streams s;
    CHECK(stremio::parseStreams(
            "{\"streams\":[{\"infoHash\":\"0123456789abcdef0123456789abcdef01234567\",\"fileIdx\":0,\"name\":\"Torrent\"},"
            "{\"ytId\":\"dQw4w9WgXcQ\"},{\"externalUrl\":\"https://watch.example.com/x\"},"
            "{\"url\":\"https://cdn.example.com/a.m3u8\",\"name\":\"Needs referer\",\"behaviorHints\":{\"proxyHeaders\":"
            "{\"request\":{\"Referer\":\"https://site.example.com\"}}}},"
            "{\"url\":\"https://cdn.example.com/b.mp4\",\"name\":\"Direct\",\"behaviorHints\":{\"notWebReady\":true,"
            "\"proxyHeaders\":{\"request\":{\"User-Agent\":\"ExamplePlayer/1.0\"}}}},"
            "{\"url\":\"http://cdn.example.com/c.mkv\",\"title\":\"Plain\",\"behaviorHints\":{\"countryWhitelist\":[\"usa\"]}},"
            "{\"url\":\"magnet:?xt=urn:btih:abc\"}]}", s));
    // NG27: the torrent plays (the app's engine); YouTube, an external page and a magnet link without a valid hash
    // do not
    CHECK_EQ(s.playable.size(), (size_t) 4);
    CHECK_EQ(s.skipped, 3);
    CHECK(s.skippedYouTube == 1 && s.skippedExternal == 1 && s.skippedOther == 1 && s.skippedHeaders == 0);
    if (s.playable.size() == 4) {
        CHECK(s.playable[0].isTorrent() && s.playable[0].torrent.fileIdx == 0
              && s.playable[0].torrent.infoHash == "0123456789abcdef0123456789abcdef01234567"
              && s.playable[0].url == "magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef01234567&so=0");
        // the header it asks for goes with it (the player sends it)
        CHECK(s.playable[1].url == "https://cdn.example.com/a.m3u8" && s.playable[1].headers.size() == 1
              && s.playable[1].headers[0].first == "Referer" && !s.playable[1].isTorrent());
        CHECK(s.playable[2].url == "https://cdn.example.com/b.mp4" && s.playable[2].userAgent == "ExamplePlayer/1.0"
              && s.playable[2].headers.empty());
        CHECK(s.playable[3].url == "http://cdn.example.com/c.mkv" && s.playable[3].userAgent.empty()
              && s.playable[3].label == "Plain");
        // NG27: notWebReady plays here (a native player); a country list is kept as a hint (never hidden)
        CHECK(!s.playable[2].countryLimited && s.playable[3].countryLimited);
    }

    // torrents in every form add-ons send them
    CHECK(stremio::parseStreams(
            "{\"streams\":["
            // Torrentio-like: hash, file, trackers and DHT in sources, the file name
            "{\"name\":\"Torrentio\\n1080p\",\"title\":\"Film.2008.1080p.BluRay\\n\xF0\x9F\x91\xA4 154\",\"infoHash\":"
            "\"C9E15763F722F23E98A29DECDFAE341B98D53056\",\"fileIdx\":2,\"sources\":[\"tracker:udp://tracker.example.org:1337/announce\","
            "\"dht:c9e15763f722f23e98a29decdfae341b98d53056\",\"tracker:wss://no.example.org\"],"
            "\"behaviorHints\":{\"bingeGroup\":\"torrentio|1080p\",\"filename\":\"Film.2008.1080p.BluRay.mkv\"}},"
            // a magnet link as the address, base32 hash, its own trackers
            "{\"url\":\"magnet:?xt=urn:btih:ZHQVOY7XELZD5GFCTXWN7LRUDOMNKMCW&dn=Film&tr=udp%3A%2F%2Ft2.example.org%3A80\"},"
            // a direct address AND a hash: the direct address plays (a debrid add-on's answer)
            "{\"url\":\"https://debrid.example.com/x.mkv\",\"infoHash\":\"c9e15763f722f23e98a29decdfae341b98d53056\"},"
            // a torrent asking for a request header: headers do not apply to peers, it still plays
            "{\"infoHash\":\"1111111111111111111111111111111111111111\",\"behaviorHints\":{\"proxyHeaders\":"
            "{\"request\":{\"Cookie\":\"a=b\"}}}},"
            // not playable here
            "{\"nzbUrl\":\"https://indexer.example.com/x.nzb\"},{\"rarUrls\":[{\"url\":\"https://a.example.com/x.rar\"}]},"
            "{\"infoHash\":\"not-a-hash\"},{\"url\":\"rtsp://camera.example.com/live\"},"
            "{\"url\":\"https://cdn.example.com/y.mkv\",\"behaviorHints\":{\"proxyHeaders\":{\"request\":"
            "{\"Host\":\"evil.example.com\"}}}},"
            // a negative / absurd file index: chosen by the engine instead
            "{\"infoHash\":\"2222222222222222222222222222222222222222\",\"fileIdx\":-3},"
            "{\"infoHash\":\"3333333333333333333333333333333333333333\",\"fileIdx\":\"7\"}]}", s));
    CHECK_EQ(s.playable.size(), (size_t) 6);
    CHECK(s.skipped == 5 && s.skippedOther == 4 && s.skippedHeaders == 1);
    if (s.playable.size() == 6) {
        const stremio::Stream &t = s.playable[0];
        CHECK(t.isTorrent() && t.torrent.infoHash == "c9e15763f722f23e98a29decdfae341b98d53056" && t.torrent.fileIdx == 2);
        CHECK(t.torrent.trackers == std::vector<std::string>({"udp://tracker.example.org:1337/announce"}));
        CHECK(t.torrent.filename == "Film.2008.1080p.BluRay.mkv" && t.bingeGroup == "torrentio|1080p");
        CHECK(t.url == "magnet:?xt=urn:btih:c9e15763f722f23e98a29decdfae341b98d53056&so=2");
        const stremio::Stream &m = s.playable[1];
        CHECK(m.isTorrent() && m.torrent.infoHash == "c9e15763f722f23e98a29decdfae341b98d53056" && m.torrent.fileIdx == -1);
        CHECK(m.torrent.trackers == std::vector<std::string>({"udp://t2.example.org:80"}));
        CHECK(m.url == "magnet:?xt=urn:btih:c9e15763f722f23e98a29decdfae341b98d53056");
        CHECK(!s.playable[2].isTorrent() && s.playable[2].url == "https://debrid.example.com/x.mkv");
        CHECK(s.playable[3].isTorrent() && s.playable[3].headers.empty());
        CHECK(s.playable[4].isTorrent() && s.playable[4].torrent.fileIdx == -1);
        CHECK(s.playable[5].isTorrent() && s.playable[5].torrent.fileIdx == -1);   // a string is not an index
        quality::Advertised a = quality::parse(t.name, t.description, t.filename);
        CHECK_EQ(a.seeders, 154);
    }
    CHECK(stremio::parseStreams("{\"streams\":[]}", s) && s.playable.empty());
    CHECK(!stremio::parseStreams("not json", s));

    CHECK_EQ(stremio::runtimeSeconds("142 min"), 8520);
    CHECK_EQ(stremio::runtimeSeconds("1h 30min"), 5400);
    CHECK_EQ(stremio::runtimeSeconds("2h"), 7200);
    CHECK_EQ(stremio::runtimeSeconds("45m"), 2700);
    CHECK_EQ(stremio::runtimeSeconds("N/A"), 0);
    CHECK_EQ(stremio::yearOf("2011–2019"), 2011);
    CHECK_EQ(stremio::yearOf("1994"), 1994);
    CHECK_EQ(stremio::yearOf("20190"), 0);
    CHECK_EQ(stremio::yearOf(""), 0);
}

TEST(stremio_stream_subtitles_and_hints) {
    stremio::Streams s;
    std::string many;
    for (int i = 0; i < 40; i++) {
        many += std::string(i ? "," : "") + R"({"id":")" + std::to_string(i) + R"(","url":"https://subs.example.com/)"
                + std::to_string(i) + R"(.srt","lang":"eng"})";
    }
    std::string body = R"({"streams":[{"name":"1080p","url":"https://cdn.example.com/a.mkv",
        "behaviorHints":{"filename":"Movie.2019.1080p.WEB-DL.mkv","videoSize":2147483648,"videoHash":"8e245d9679d31e12"},
        "subtitles":[{"id":"1","url":"https://subs.example.com/tr.srt","lang":"tur","label":"Turkish [CC]"},
                     {"id":"2","url":"http://127.0.0.1:11470/6366e0a6d44d49c8fa09c04669375c024e42bf7e/3","lang":"eng"},
                     {"id":"3","url":"magnet:?xt=urn:btih:abc","lang":"fra"},
                     {"id":"4","lang":"deu"}]},
        {"name":"720p","url":"https://cdn.example.com/b.mp4","subtitles":[)" + many + R"(]}]})";
    CHECK(stremio::parseStreams(body, s));
    CHECK_EQ(s.playable.size(), (size_t) 2);
    if (s.playable.size() == 2) {
        const stremio::Stream &a = s.playable[0];
        CHECK_EQ(a.filename, std::string("Movie.2019.1080p.WEB-DL.mkv"));
        CHECK_EQ(a.videoSize, (int64_t) 2147483648ll);
        CHECK_EQ(a.videoHash, std::string("8e245d9679d31e12"));
        // http(s) only: the local streaming-server address is http and kept; a magnet link and a missing url are not
        CHECK_EQ(a.subtitles.size(), (size_t) 2);
        CHECK_EQ(a.subtitles[0].lang, std::string("tur"));
        CHECK_EQ(a.subtitles[0].label, std::string("Turkish [CC]"));
        CHECK_EQ(s.playable[1].subtitles.size(), stremio::MAX_STREAM_SUBTITLES);
        CHECK(s.playable[1].filename.empty() && s.playable[1].videoSize == 0);
    }
}

TEST(stremio_subtitle_addons) {
    // Stremio's OpenSubtitles v3 manifest (fetched 2026-11-27): subtitles only, movie / series, "tt" ids
    stremio::Manifest os;
    CHECK(stremio::parseManifest(R"({"id":"org.stremio.opensubtitlesv3","version":"1.0.0","name":"OpenSubtitles v3",
        "catalogs":[],"resources":["subtitles"],"types":["movie","series"],"idPrefixes":["tt"]})", os));
    CHECK(os.subtitles && !os.stream && !os.meta && stremio::subtitlesOnly(os));
    CHECK(stremio::answers(os, "subtitles", "movie", "tt0056923"));
    CHECK(stremio::answers(os, "subtitles", "series", "tt0944947:1:2"));
    CHECK(!stremio::answers(os, "subtitles", "movie", "kitsu:123"));
    CHECK(!stremio::answers(os, "subtitles", "tv", "tt0056923"));
    CHECK(!stremio::answers(os, "stream", "movie", "tt0056923"));
    // a resource object's own lists win over the manifest's
    stremio::Manifest mixed;
    CHECK(stremio::parseManifest(R"({"id":"x","types":["movie","series"],"catalogs":[{"type":"movie","id":"top"}],
        "resources":["catalog",{"name":"subtitles","types":["series"],"idPrefixes":["kitsu:"]},"stream"]})", mixed));
    CHECK(mixed.subtitles && mixed.stream && !stremio::subtitlesOnly(mixed));
    CHECK(stremio::answers(mixed, "subtitles", "series", "kitsu:42:1"));
    CHECK(!stremio::answers(mixed, "subtitles", "movie", "kitsu:42"));
    CHECK(stremio::answers(mixed, "stream", "movie", "anything"));   // no prefixes anywhere: any id

    stremio::VideoInfo none;
    CHECK_EQ(stremio::subtitlesUrl("https://os.example.com", "movie", "tt0056923", none),
             std::string("https://os.example.com/subtitles/movie/tt0056923.json"));
    stremio::VideoInfo v{"Charade 1963.1080p.mkv", 2147483648ll, "8e245d9679d31e12"};
    CHECK_EQ(stremio::subtitlesUrl("https://os.example.com", "series", "tt0944947:1:2", v),
             std::string("https://os.example.com/subtitles/series/tt0944947%3A1%3A2/filename=Charade%201963.1080p.mkv"
                         "&videoSize=2147483648&videoHash=8e245d9679d31e12.json"));

    std::vector<stremio::Subtitle> subs;
    CHECK(stremio::parseSubtitles(R"({"subtitles":[
        {"id":"1","url":"https://subs.example.com/a","SubEncoding":"CP1254","lang":"tur","m":"i","movieReleaseName":"Charade.1963.720p.BluRay.x264-CiNEFiLE","fpsMilli":23976},
        {"id":"2","url":"https://subs.example.com/b","lang":"tur","movieReleaseName":"Charade.1963.DVDRip.DivX-NAMRON"},
        {"id":"3","url":"https://subs.example.com/c","lang":"eng","label":"English [CC]","m":"h"},
        {"id":"4","url":"ftp://subs.example.com/d","lang":"tur"},
        {"id":"5","lang":"tur"},
        {"id":"6","url":"https://subs.example.com/e","lang":"fre"},
        {"id":"7","url":"https://subs.example.com/f","lang":"tur","movieReleaseName":"Charade.1963.1080p.BluRay.x264-AMIABLE"}]})", subs));
    CHECK_EQ(subs.size(), (size_t) 5);   // ftp and url-less entries dropped
    if (subs.size() == 5) {
        CHECK_EQ(subs[0].release, std::string("Charade.1963.720p.BluRay.x264-CiNEFiLE"));
        CHECK_EQ(subs[0].fpsMilli, 23976);
        CHECK(!subs[0].hashMatch && subs[2].hashMatch);
        CHECK_EQ(subs[2].label, std::string("English [CC]"));
    }
    std::vector<stremio::Subtitle> bad;
    std::string why;
    CHECK(!stremio::parseSubtitles("{\"error\":1}", bad, &why) && why == "an error report");
    // NG28: no list is no subtitles for the title (the console logged these as "unreadable answer")
    std::vector<stremio::Subtitle> empty_ = subs;
    CHECK(stremio::parseSubtitles("{}", empty_) && empty_.empty());
    empty_ = subs;
    CHECK(stremio::parseSubtitles("{\"subtitles\":null,\"cacheMaxAge\":3600}", empty_) && empty_.empty());
    CHECK(stremio::parseSubtitles("\xEF\xBB\xBF{\"subtitles\":[]}", empty_) && empty_.empty());   // a byte order mark
    // what an unreadable answer was, for the log
    CHECK(!stremio::parseSubtitles("", bad, &why) && why == "an empty answer");
    CHECK(!stremio::parseSubtitles("  <!DOCTYPE html><html>Attention Required</html>", bad, &why)
          && why == "an HTML page, not JSON");
    CHECK(!stremio::parseSubtitles("Too many requests", bad, &why) && why == "not JSON");
    CHECK(!stremio::parseSubtitles("[1,2]", bad, &why) && why == "JSON that is not an object");
    CHECK(!stremio::parseSubtitles("{\"subtitles\":{}}", bad, &why) && why == "a subtitles entry that is not a list");
    // Turkish first; among them the release sharing most with the playing file (1080p, bluray, x264); 2 per language;
    // French was not asked for
    auto best = stremio::rankSubtitles(subs, {"tur", "eng"}, "Charade.1963.1080p.BluRay.x264-OTHER.mkv", 2, 8);
    CHECK_EQ(best.size(), (size_t) 3);
    if (best.size() == 3) {
        CHECK_EQ(best[0].id, std::string("7"));
        CHECK_EQ(best[1].id, std::string("1"));
        CHECK_EQ(best[2].id, std::string("3"));
    }
    CHECK_EQ(stremio::rankSubtitles(subs, {"tur"}, "", 5, 1).size(), (size_t) 1);
    CHECK(stremio::rankSubtitles(subs, {}, "x", 2, 8).empty());
}

TEST(stremio_subtitles_addon_role_is_kept) {
    const char *base = std::getenv("PS4IPTV_TEST_TMP");
    std::string dir = std::string(base ? base : ".") + "/stremio-role/";
    CHECK(std::system(("rm -rf '" + dir + "'").c_str()) == 0);
    fs::ensureDir(dir);
    std::string sub, cat;
    {
        ProfileStore store(dir);
        iptv::Profile a;
        a.type = iptv::SourceType::Stremio;
        a.name = "OpenSubtitles v3";
        a.playlistUrl = "https://opensubtitles-v3.example.com/manifest.json";
        a.addonRole = "subtitles";
        sub = store.upsert(a, 100);
        iptv::Profile b = a;
        b.name = "Catalog";
        b.playlistUrl = "https://catalog.example.com/manifest.json";
        b.addonRole = "";
        cat = store.upsert(b, 100);
        CHECK(store.save());
    }
    ProfileStore again(dir);
    CHECK(again.load());
    CHECK(again.find(sub) && again.find(sub)->isSubtitlesAddon());
    CHECK(again.find(cat) && !again.find(cat)->isSubtitlesAddon());
    again.setAddonRole(cat, "subtitles");
    CHECK(again.find(cat)->isSubtitlesAddon());
    // an Xtream profile never takes a role
    iptv::Profile x;
    x.type = iptv::SourceType::Xtream;
    x.server = "http://example.com:8080";
    x.username = "exampleuser";
    x.password = "examplepass";
    std::string xid = again.upsert(x, 100);
    again.setAddonRole(xid, "subtitles");
    CHECK(!again.find(xid)->isSubtitlesAddon() && again.find(xid)->addonRole.empty());
}

// NG28: a title without a poster from its add-on: Cinemeta's poster for an IMDb id (images.metahub.space), else none
TEST(stremio_poster_fallback) {
    CHECK_EQ(stremio::posterOf("https://img.example.com/p.jpg", "tt0111161"), std::string("https://img.example.com/p.jpg"));
    CHECK_EQ(stremio::posterOf("", "tt0111161"), std::string("https://images.metahub.space/poster/medium/tt0111161/img"));
    CHECK_EQ(stremio::posterOf("", "kitsu:1234"), std::string());
    CHECK_EQ(stremio::posterOf("", "tt"), std::string());
    CHECK_EQ(stremio::posterOf("", "tt12x4"), std::string());
    CHECK_EQ(stremio::posterOf("", "tt1234567890123"), std::string());   // longer than any IMDb id
    std::vector<iptv::Movie> got;
    int count = 0;
    CHECK(stremio::parseMovies(R"({"metas":[{"id":"tt0111161","type":"movie","name":"A"},)"
                               R"({"id":"tt0068646","type":"movie","name":"B","poster":"https://x.example/b.jpg"}]})",
                               "movie/top", got, count));
    CHECK(got.size() == 2 && got[0].icon == "https://images.metahub.space/poster/medium/tt0111161/img"
          && got[1].icon == "https://x.example/b.jpg");
}
