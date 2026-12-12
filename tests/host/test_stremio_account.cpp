// NG27-FIX1: the Stremio account protocol (iptv/stremio_api.h) and the Stremio source's own data (app/stremio_hub.h):
// request bodies and answers in the shapes stremio-core uses, the phone-link flow, library items updated as
// stremio-core's player does, add-ons of the account and of the console together, the account's Continue Watching
// on the console.

#include <string>
#include <vector>

#include "check.h"
#include "../../src/app/stremio_hub.h"
#include "../../src/core/json.h"
#include "../../src/iptv/stremio_api.h"
#include "../../src/iptv/catalog.h"
#include "../../src/storage/library_store.h"
#include "../../src/ui/qr_code.h"

namespace {
    json::Value parsed(const std::string &text) {
        json::Value v;
        json::parse(text, v);
        return v;
    }

    const char *CINEMETA_MANIFEST = R"({"id":"com.linvo.cinemeta","version":"3.0.14","name":"Cinemeta",
        "resources":["catalog","meta","addon_catalog"],"types":["movie","series"],"idPrefixes":["tt"],
        "catalogs":[{"type":"movie","id":"top","name":"Popular","extra":[{"name":"genre"},{"name":"search"},{"name":"skip"}]},
                    {"type":"series","id":"top","name":"Popular","extra":[{"name":"search"},{"name":"skip"}]},
                    {"type":"movie","id":"year","name":"New","extra":[{"name":"genre","isRequired":true,"options":["2026"]}]}]})";

    const char *SUBS_MANIFEST = R"({"id":"org.stremio.opensubtitlesv3","version":"1.0.0","name":"OpenSubtitles v3",
        "resources":["subtitles"],"types":["movie","series"],"idPrefixes":["tt"],"catalogs":[]})";

    const char *STREAMS_MANIFEST = R"({"id":"org.example.streams","version":"1.0.0","name":"Streams",
        "resources":[{"name":"stream","types":["movie","series"],"idPrefixes":["tt"]}],"types":["movie","series"],"catalogs":[]})";

    const char *YOUTUBE_MANIFEST = R"({"id":"com.linvo.stremiochannels","version":"1.30.7","name":"YouTube",
        "resources":["catalog","meta"],"types":["channel"],"idPrefixes":["yt_id:"],
        "catalogs":[{"type":"channel","id":"top"}]})";

    stremio_api::Descriptor descriptor(const std::string &url, const char *manifest, bool official = false) {
        stremio_api::Descriptor d;
        d.transportUrl = url;
        d.manifestJson = manifest;
        d.official = official;
        d.name = parsed(manifest)["name"].asString();
        return d;
    }
}

TEST(stremio_api_urls_and_bodies) {
    stremio_api::Endpoints e;
    CHECK_EQ(stremio_api::methodUrl(e, "login"), std::string("https://api.strem.io/api/login"));
    CHECK_EQ(stremio_api::linkCreateUrl(e), std::string("https://link.stremio.com/api/v2/create?type=Create"));
    CHECK_EQ(stremio_api::linkReadUrl(e, "89WL"), std::string("https://link.stremio.com/api/v2/read?type=Read&code=89WL"));
    e.api = "http://127.0.0.1:18790/";   // a test server (a trailing slash is ignored)
    CHECK_EQ(stremio_api::methodUrl(e, "datastoreGet"), std::string("http://127.0.0.1:18790/api/datastoreGet"));

    json::Value login = parsed(stremio_api::loginBody("a@b.c", "p\"w"));
    CHECK_EQ(login["type"].asString(), std::string("Login"));
    CHECK_EQ(login["email"].asString(), std::string("a@b.c"));
    CHECK_EQ(login["password"].asString(), std::string("p\"w"));   // escaped, not cut
    CHECK(login["facebook"].isBool() && !login["facebook"].asBool(true));
    json::Value get = parsed(stremio_api::collectionGetBody("KEY"));
    CHECK_EQ(get["type"].asString(), std::string("AddonCollectionGet"));
    CHECK_EQ(get["authKey"].asString(), std::string("KEY"));
    CHECK(get["update"].asBool(false));
    json::Value ds = parsed(stremio_api::datastoreGetBody("KEY", {}, true));
    CHECK_EQ(ds["collection"].asString(), std::string("libraryItem"));
    CHECK(ds["ids"].isArray() && ds["ids"].size() == 0 && ds["all"].asBool(false));
    CHECK(!ds.has("type"));   // stremio-core's DatastoreRequest has no type tag
    CHECK_EQ(parsed(stremio_api::keyBody("Logout", "KEY"))["type"].asString(), std::string("Logout"));
}

TEST(stremio_api_answers) {
    json::Value r;
    stremio_api::ApiError err;
    CHECK(stremio_api::envelope(R"({"result":{"authKey":"K1","user":{"_id":"u","email":"me@x.y"}}})", r, err)
          == stremio_api::Envelope::Ok);
    std::string key, email;
    CHECK(stremio_api::parseAuth(r, key, email));
    CHECK_EQ(key, std::string("K1"));
    CHECK_EQ(email, std::string("me@x.y"));
    CHECK(stremio_api::envelope(R"({"error":{"code":1,"message":"Session does not exist"}})", r, err)
          == stremio_api::Envelope::Error);
    CHECK_EQ(err.code, (int64_t) 1);
    CHECK(stremio_api::sessionGone(err));
    CHECK(stremio_api::envelope(R"({"error":{"code":101,"message":"Invalid or expired token"}})", r, err)
          == stremio_api::Envelope::Error);
    CHECK_EQ(err.code, stremio_api::LINK_NOT_YET);
    CHECK(!stremio_api::sessionGone(err));
    CHECK(stremio_api::envelope("<html>gateway</html>", r, err) == stremio_api::Envelope::Unreadable);
    CHECK(stremio_api::envelope(R"({"other":1})", r, err) == stremio_api::Envelope::Unreadable);

    // the phone link, as link.stremio.com answers (2026-12-10)
    CHECK(stremio_api::envelope(R"({"result":{"success":true,"code":"89WL","link":"https://link.stremio.com/89WL",
        "qrcode":"https://link.stremio.com/qr?data=https%3A%2F%2Flink.stremio.com%2F89WL"}})", r, err)
          == stremio_api::Envelope::Ok);
    stremio_api::LinkCode code;
    CHECK(stremio_api::parseLinkCreate(r, code));
    CHECK_EQ(code.code, std::string("89WL"));
    CHECK_EQ(code.link, std::string("https://link.stremio.com/89WL"));
    stremio_api::LinkCode bad;
    CHECK(!stremio_api::parseLinkCreate(parsed(R"({"code":"X","link":"http://plain/X"})"), bad));   // https only
    CHECK(stremio_api::parseLinkRead(parsed(R"({"authKey":"K2"})"), key) && key == "K2");
    CHECK(!stremio_api::parseLinkRead(parsed(R"({})"), key));

    // the account's add-ons
    std::string body = std::string(R"({"result":{"addons":[{"transportUrl":"https://v3-cinemeta.strem.io/manifest.json","manifest":)")
                       + CINEMETA_MANIFEST + R"(,"flags":{"official":true,"protected":true}},{"manifest":{"id":"x"}},)"
                       + R"({"transportUrl":"http://127.0.0.1:11470/local-addon/manifest.json","manifest":{"id":"org.stremio.local","name":"Local Files"}}],"lastModified":"2026-01-01T00:00:00.000Z"}})";
    CHECK(stremio_api::envelope(body, r, err) == stremio_api::Envelope::Ok);
    std::vector<stremio_api::Descriptor> list;
    CHECK(stremio_api::parseCollection(r, list));
    CHECK_EQ(list.size(), (size_t) 2);   // the one without an address is left out
    CHECK(list[0].official && list[0].protectedAddon && list[0].id == "com.linvo.cinemeta");
    CHECK(stremio_api::localOnly(list[1].transportUrl));
    CHECK(!stremio_api::localOnly(list[0].transportUrl));
    CHECK(stremio_api::localOnly("https://localhost:12470/x/manifest.json"));
    CHECK(!stremio_api::localOnly("http://127.0.0.1:18790/addon/manifest.json"));   // another local server: asked
    CHECK(!stremio_api::localOnly("http://127.0.0.1:114700/manifest.json"));
}

TEST(stremio_api_time_format) {
    CHECK_EQ(stremio_api::isoTime(0), std::string("1970-01-01T00:00:00Z"));
    CHECK_EQ(stremio_api::isoTime(1577836800000LL), std::string("2020-01-01T00:00:00Z"));   // stremio-core's fixture
    CHECK_EQ(stremio_api::isoTime(1765344226123LL), std::string("2025-12-10T05:23:46.123Z"));
    CHECK_EQ(stremio_api::parseIsoTime("2020-01-01T00:00:00Z"), 1577836800000LL);
    CHECK_EQ(stremio_api::parseIsoTime("2025-12-10T05:23:46.123456789Z"), 1765344226123LL);
    CHECK_EQ(stremio_api::parseIsoTime("2025-12-10T08:23:46.123+03:00"), 1765344226123LL);
    CHECK_EQ(stremio_api::parseIsoTime("2024-02-29T12:00:00Z"), 1709208000000LL);   // a leap day
    CHECK_EQ(stremio_api::parseIsoTime("yesterday"), (int64_t) 0);
    for (int64_t t: {1LL, 999LL, 86399999LL, 1709208000001LL, 4102444800000LL}) {
        CHECK_EQ(stremio_api::parseIsoTime(stremio_api::isoTime(t)), t);
    }
}

TEST(stremio_api_library_items) {
    // an item another client wrote, with a field V7 does not know: kept when written back
    const char *item = R"([{"_id":"tt0111161","name":"The Shawshank Redemption","type":"movie",
        "poster":"https://images.metahub.space/poster/medium/tt0111161/img","posterShape":"poster","removed":false,
        "temp":false,"_ctime":"2025-01-02T03:04:05Z","_mtime":"2025-06-01T00:00:00.000Z",
        "state":{"lastWatched":"2025-06-01T00:00:00Z","timeWatched":600000,"timeOffset":1200000,"overallTimeWatched":600000,
                 "timesWatched":0,"flaggedWatched":0,"duration":8520000,"video_id":"tt0111161","watched":null,"noNotif":false,
                 "future":"kept"},
        "behaviorHints":{"defaultVideoId":null,"featuredVideoId":null,"hasScheduledVideos":false},"x-other":{"a":1}},
        {"_id":"","type":"movie"}, 7])";
    std::vector<stremio_api::LibraryItem> list;
    CHECK(stremio_api::parseLibrary(parsed(item), list));
    CHECK_EQ(list.size(), (size_t) 1);   // an item without an id and a non-object are left out (VecSkipError)
    const stremio_api::LibraryItem &it = list[0];
    CHECK_EQ(it.state.timeOffset, (int64_t) 1200000);
    CHECK_EQ(it.state.duration, (int64_t) 8520000);
    CHECK_EQ(it.state.videoId, std::string("tt0111161"));
    CHECK_EQ(it.ctimeMs, stremio_api::parseIsoTime("2025-01-02T03:04:05Z"));
    CHECK(stremio_api::inLibrary(it));
    CHECK(stremio_api::inContinueWatching(it));
    json::Value back = stremio_api::toJson(it);
    CHECK_EQ(back["x-other"]["a"].asInt(), (int64_t) 1);
    CHECK_EQ(back["state"]["future"].asString(), std::string("kept"));
    CHECK_EQ(back["state"]["video_id"].asString(), std::string("tt0111161"));   // snake case, as stremio-core
    CHECK_EQ(back["_mtime"].asString(), std::string("2025-06-01T00:00:00Z"));
    std::vector<stremio_api::LibraryItem> again;
    CHECK(stremio_api::parseLibrary(parsed("[" + json::write(back, false) + "]"), again) && again.size() == 1);
    CHECK(stremio_api::sameExceptMtime(again[0], it));

    json::Value put = parsed(stremio_api::datastorePutBody("KEY", list));
    CHECK_EQ(put["collection"].asString(), std::string("libraryItem"));
    CHECK(put["changes"].isArray() && put["changes"].size() == 1);
}

TEST(stremio_api_player_rules) {
    const int64_t T0 = 1765000000000LL;
    // a film not in the library: stremio-core's player item (removed and temp: watched only)
    stremio_api::LibraryItem m = stremio_api::newItem("tt1", "movie", "Film", "", T0);
    CHECK(m.removed && m.temp);
    CHECK(!stremio_api::inContinueWatching(m));   // not started
    stremio_api::timeChanged(m, "tt1", 10000, 6000000, T0 + 10000);
    CHECK_EQ(m.state.videoId, std::string("tt1"));
    CHECK_EQ(m.state.timeOffset, (int64_t) 10000);
    CHECK_EQ(m.state.timeWatched, (int64_t) 0);   // the first update of a video sets it, counts nothing
    stremio_api::timeChanged(m, "tt1", 70000, 6000000, T0 + 70000);
    CHECK_EQ(m.state.timeWatched, (int64_t) 60000);
    CHECK_EQ(m.state.overallTimeWatched, (int64_t) 60000);
    CHECK(stremio_api::inContinueWatching(m));
    // a seek forward is not watched time
    stremio_api::seeked(m, "tt1", 4000000, 6000000, T0 + 80000);
    CHECK_EQ(m.state.timeOffset, (int64_t) 4000000);
    CHECK_EQ(m.state.timeWatched, (int64_t) 60000);
    // a backwards time update keeps the offset (stremio-core: only a later time moves it)
    stremio_api::timeChanged(m, "tt1", 3990000, 6000000, T0 + 90000);
    CHECK_EQ(m.state.timeOffset, (int64_t) 4000000);
    // watched past 70 % of the duration in real watching time
    stremio_api::LibraryItem w = stremio_api::newItem("tt2", "movie", "Film 2", "", T0);
    stremio_api::timeChanged(w, "tt2", 0, 1000000, T0);
    stremio_api::timeChanged(w, "tt2", 710000, 1000000, T0 + 710000);
    CHECK_EQ(w.state.flaggedWatched, (int64_t) 1);
    CHECK_EQ(w.state.timesWatched, (int64_t) 1);
    CHECK(w.removed && w.temp);   // still only watched, not added to the library
    // unload past 90 %: the offset goes back to 0 (a film leaves Continue Watching)
    stremio_api::timeChanged(w, "tt2", 950000, 1000000, T0 + 950000);
    stremio_api::unload(w, "");
    CHECK_EQ(w.state.timeOffset, (int64_t) 0);
    CHECK(!stremio_api::inContinueWatching(w));
    // a series moves on to the next episode (offset 1 = "start the next one")
    stremio_api::LibraryItem s = stremio_api::newItem("tt9", "series", "Show", "", T0);
    stremio_api::timeChanged(s, "tt9:1:1", 0, 3000000, T0);
    stremio_api::timeChanged(s, "tt9:1:1", 2900000, 3000000, T0 + 2900000);
    stremio_api::unload(s, "tt9:1:2");
    CHECK_EQ(s.state.videoId, std::string("tt9:1:2"));
    CHECK_EQ(s.state.timeOffset, (int64_t) 1);
    CHECK_EQ(s.state.timeWatched, (int64_t) 0);
    // stremio-core's advance_to_video adds the episode's watched time to the overall time again (verbatim rule)
    CHECK_EQ(s.state.overallTimeWatched, (int64_t) 5800000);
    CHECK(stremio_api::inContinueWatching(s));
    // another episode: watched time starts again
    stremio_api::timeChanged(s, "tt9:1:2", 60000, 3000000, T0 + 3000000);
    CHECK_EQ(s.state.flaggedWatched, (int64_t) 0);
    // library add / remove
    stremio_api::addToLibrary(s);
    CHECK(stremio_api::inLibrary(s) && !s.temp);
    stremio_api::removeFromLibrary(s);
    CHECK(!stremio_api::inLibrary(s) && !s.temp && s.removed);
    // episode ids
    std::string sid;
    int se = 0, ep = 0;
    CHECK(stremio_api::episodeOf("tt0944947:1:2", sid, se, ep) && sid == "tt0944947" && se == 1 && ep == 2);
    CHECK(!stremio_api::episodeOf("tt0944947", sid, se, ep));
    CHECK(!stremio_api::episodeOf("tt1:a:2", sid, se, ep));
}

TEST(stremio_hub_addons) {
    hub::HubData d;
    CHECK(d.addConsole("https://addon.example/manifest.json", STREAMS_MANIFEST));
    CHECK(!d.addConsole("https://addon.example/manifest.json", STREAMS_MANIFEST));   // once
    CHECK(d.addons[0].streams && !d.addons[0].catalogs && !d.addons[0].subtitles);
    // the account: Cinemeta (catalogs + details, NO streams: valid), subtitles, YouTube (channels only), Local Files
    std::vector<stremio_api::Descriptor> account = {
        descriptor(stremio_api::CINEMETA_URL, CINEMETA_MANIFEST, true),
        descriptor("https://opensubtitles-v3.strem.io/manifest.json", SUBS_MANIFEST, true),
        descriptor("https://v3-channels.strem.io/manifest.json", YOUTUBE_MANIFEST, true),
        descriptor("http://127.0.0.1:11470/local-addon/manifest.json", R"({"id":"org.stremio.local","version":"1.10.0","name":"Local Files","resources":[{"name":"stream","types":["movie","series"],"idPrefixes":["tt"]}],"types":["movie","series"],"catalogs":[]})", true),
        descriptor("https://addon.example/manifest.json", STREAMS_MANIFEST),
    };
    int added = 0, removed = 0;
    d.mergeAccount(account, &added, &removed);
    CHECK_EQ(added, 5);
    CHECK_EQ(d.addons.size(), (size_t) 5);   // the console's add-on is the account's now (same address, once)
    CHECK(d.addons[4].origin == hub::Origin::Account);
    const hub::Addon &cinemeta = d.addons[0];
    CHECK(cinemeta.catalogs && cinemeta.meta && !cinemeta.streams);
    CHECK(hub::active(cinemeta));   // NG27 refused it ("offers no streams"): the defect of the console test
    CHECK(hub::active(d.addons[1]) && d.addons[1].subtitles);
    CHECK_EQ(hub::unusableReason(d.addons[2]), std::string("stremio.addon_other_content"));
    CHECK_EQ(hub::unusableReason(d.addons[3]), std::string("stremio.addon_local_only"));
    CHECK_EQ(d.activeAddons(12).size(), (size_t) 3);
    // switched off on the console: kept off through the next sync
    CHECK(d.setEnabled(stremio_api::CINEMETA_URL, false));
    CHECK(d.addConsole("https://console-only.example/manifest.json", STREAMS_MANIFEST));
    d.mergeAccount(account, &added, &removed);
    CHECK_EQ(added, 0);
    CHECK(!d.find(stremio_api::CINEMETA_URL)->enabled);
    CHECK(d.find("https://console-only.example/manifest.json") != nullptr);
    CHECK(d.addons.back().url == "https://console-only.example/manifest.json");   // the console's after the account's
    // an add-on removed in the account goes; the console's stays
    account.erase(account.begin() + 1);
    d.mergeAccount(account, &added, &removed);
    CHECK_EQ(removed, 1);
    CHECK(d.find("https://opensubtitles-v3.strem.io/manifest.json") == nullptr);
    CHECK(!d.remove(stremio_api::CINEMETA_URL));   // an account add-on is not removed here
    CHECK(d.remove("https://console-only.example/manifest.json"));
    // signing out keeps only the console's
    d.addConsole("https://console-only.example/manifest.json", STREAMS_MANIFEST);
    d.dropAccount();
    CHECK_EQ(d.addons.size(), (size_t) 1);
    // the file
    d.mergeAccount(account);
    std::string text = d.serialize();
    hub::HubData e;
    CHECK(e.deserialize(text));
    CHECK_EQ(e.addons.size(), d.addons.size());
    CHECK(e.find(stremio_api::CINEMETA_URL)->catalogs);
    CHECK_EQ(e.find(stremio_api::CINEMETA_URL)->enabled, d.find(stremio_api::CINEMETA_URL)->enabled);
    CHECK(e.find(stremio_api::CINEMETA_URL)->enabled);   // signed out and in again: a fresh start
    CHECK(!e.deserialize("{\"version\":9}"));
}

TEST(stremio_hub_library_sync) {
    const int64_t T0 = 1765000000000LL;
    hub::HubData d;
    stremio_api::LibraryItem a = stremio_api::newItem("tt1", "movie", "A", "", T0);
    stremio_api::addToLibrary(a);
    stremio_api::LibraryItem b = stremio_api::newItem("tt2", "series", "B", "", T0);
    stremio_api::addToLibrary(b);
    d.mergeLibrary({a, b});
    CHECK(d.pending.empty());
    CHECK_EQ(d.libraryTitles("movie").size(), (size_t) 1);
    // changed here (newer): stays pending through a pull of the older account copy
    stremio_api::LibraryItem a2 = a;
    stremio_api::timeChanged(a2, "tt1", 50000, 600000, T0 + 120000);
    a2.mtimeMs = T0 + 120000;
    d.putItem(a2);
    stremio_api::LibraryItem fresh = stremio_api::newItem("tt3", "movie", "C", "", T0 + 130000);
    d.putItem(fresh);
    d.mergeLibrary({a, b});
    CHECK_EQ(d.item("tt1")->state.timeOffset, (int64_t) 50000);
    CHECK(d.pending.count("tt1") == 1 && d.pending.count("tt3") == 1);
    CHECK(d.item("tt3") != nullptr);   // new here, not in the account yet
    CHECK_EQ(d.pendingItems().size(), (size_t) 2);
    // the account has a newer copy (changed on the phone): it wins
    stremio_api::LibraryItem phone = a;
    phone.mtimeMs = T0 + 600000;
    phone.state.timeOffset = 90000;
    d.mergeLibrary({phone, b});
    CHECK_EQ(d.item("tt1")->state.timeOffset, (int64_t) 90000);
    CHECK(d.pending.count("tt1") == 0);
    d.markPushed({"tt3"});
    CHECK(d.pending.empty());
    // the library as catalog titles
    std::vector<iptv::Movie> movies;
    hub::libraryMovies(d, "lib", movies);
    CHECK_EQ(movies.size(), (size_t) 1);   // tt3 was only watched (removed/temp), not in the library
    CHECK(movies[0].streamId == "tt1" && movies[0].categoryId == "lib");
    std::vector<iptv::Series> series;
    hub::librarySeries(d, "lib", series);
    CHECK(series.size() == 1 && series[0].seriesId == "tt2");
}

TEST(stremio_hub_import_progress) {
    const int64_t T0 = 1765000000000LL;
    LibraryStore store("/nonexistent-v7-test-dir");
    store.setProfile("p1");
    std::vector<stremio_api::LibraryItem> lib;
    stremio_api::LibraryItem m = stremio_api::newItem("tt1", "movie", "Film", "https://img/p.jpg", T0);
    stremio_api::timeChanged(m, "tt1", 0, 6000000, T0);
    stremio_api::timeChanged(m, "tt1", 1800000, 6000000, T0 + 1800000);
    lib.push_back(m);
    CHECK_EQ(hub::importProgress(lib, store), 0);   // only into the Stremio source's own store
    store.setProfile(iptv::ADDON_LIBRARY_ID);
    stremio_api::LibraryItem s = stremio_api::newItem("tt9", "series", "Show", "", T0);
    stremio_api::timeChanged(s, "tt9:2:3", 0, 3000000, T0 + 100);
    stremio_api::timeChanged(s, "tt9:2:3", 600000, 3000000, T0 + 2000000);
    lib.push_back(s);
    stremio_api::LibraryItem next = stremio_api::newItem("tt7", "series", "Next", "", T0);
    stremio_api::timeChanged(next, "tt7:1:1", 2900000, 3000000, T0 + 50);
    stremio_api::unload(next, "tt7:1:2");   // the phone finished episode 1: episode 2 waits
    lib.push_back(next);
    stremio_api::LibraryItem old = stremio_api::newItem("tt5", "movie", "Done", "", T0);   // never started
    lib.push_back(old);
    CHECK_EQ(hub::importProgress(lib, store), 3);
    const HistoryEntry *pm = store.progressOf(iptv::ContentType::Movie, "tt1");
    CHECK(pm != nullptr && pm->position == 1800.0 && pm->duration == 6000.0 && pm->icon == "https://img/p.jpg");
    const HistoryEntry *pe = store.progressOf(iptv::ContentType::Series, "tt9:2:3");
    CHECK(pe != nullptr && pe->seriesId == "tt9" && pe->season == 2 && pe->episode == 3 && pe->position == 600.0);
    const HistoryEntry *up = store.progressOf(iptv::ContentType::Series, "tt7:1:2");
    CHECK(up != nullptr && up->upNext && up->position == 0);
    CHECK(store.progressOf(iptv::ContentType::Movie, "tt5") == nullptr);
    auto row = store.continueWatching(10);
    CHECK_EQ(row.size(), (size_t) 3);
    CHECK(row[0]->id == "tt9:2:3");   // the most recently watched first
    // the console watched on since: its own record stays
    HistoryEntry mine = *pm;
    mine.position = 2400;
    mine.watchedAt = (T0 + 9000000) / 1000;
    store.updateProgress(mine);
    CHECK_EQ(hub::importProgress(lib, store), 0);
    CHECK_EQ(store.progressOf(iptv::ContentType::Movie, "tt1")->position, 2400.0);
}

// the sign-in QR code drawn on the console: a valid code of the link (version 3: 29 bytes are more than version 2 holds
// at error correction M, 26), every module
// whole pixels on white with its quiet zone; a text too long for any QR code is refused, never thrown out
TEST(stremio_qr_code) {
    qr::Matrix m = qr::encode("https://link.stremio.com/89WL");
    CHECK(m.valid());
    CHECK_EQ(m.size, 29);   // version 3: 29 x 29 modules
    // the three finder patterns: dark corners, a light ring inside
    CHECK(m.at(0, 0) && m.at(6, 0) && m.at(0, 6) && m.at(6, 6) && !m.at(1, 1) && m.at(3, 3));
    CHECK(m.at(m.size - 1, 0) && m.at(0, m.size - 1) && !m.at(7, 7));
    int module = 0;
    std::vector<uint8_t> px = qr::rgba(m, 512, &module);
    CHECK_EQ(px.size(), (size_t) 512 * 512 * 4);
    CHECK_EQ(module, 512 / (29 + 8));   // 13 px
    int offset = (512 - 29 * module) / 2;
    auto dark = [&](int x, int y) { return px[((size_t) y * 512 + (size_t) x) * 4] == 0; };
    CHECK(!dark(0, 0) && !dark(offset - 1, offset));                  // the quiet zone is white
    CHECK(dark(offset, offset) && dark(offset + module - 1, offset + module - 1));
    CHECK(!dark(offset + module, offset + module));                   // module (1, 1): light
    CHECK_EQ(px[3], 255);                                             // opaque
    CHECK(qr::rgba(m, 20).empty());                                   // too small to draw
    CHECK(!qr::encode(std::string(4000, 'x')).valid());              // too long: no code
}

// the account's library as a category that shares titles with the add-on categories, first in the list
TEST(stremio_library_category) {
    iptv::ItemCatalog<iptv::Movie> c;
    std::vector<iptv::Movie> items;
    for (int i = 0; i < 4; i++) {
        iptv::Movie m;
        m.streamId = "tt" + std::to_string(i);
        m.name = "Film " + std::to_string(i);
        m.categoryId = "addon/top";
        items.push_back(m);
    }
    iptv::Movie only;
    only.streamId = "tt9";
    only.name = "Film 9";
    only.categoryId = "lib";
    items.push_back(only);
    c.assign({{"addon/top", "Top", ""}, {"lib", "Library", ""}}, items);
    c.shareCategory({"lib", "Library", ""}, {"tt2", "tt9", "tt-unknown"});
    CHECK_EQ(c.categories().size(), (size_t) 2);
    CHECK_EQ(c.categories()[0].id, std::string("lib"));
    std::vector<int> lib = c.inCategory("lib");
    CHECK(lib.size() == 2 && c.items()[(size_t) lib[0]].streamId == "tt2" && c.items()[(size_t) lib[1]].streamId == "tt9");
    CHECK_EQ(c.inCategory("addon/top").size(), (size_t) 4);   // tt2 stays in its add-on's category
    c.shareCategory({"none", "None", ""}, {"tt-unknown"});
    CHECK_EQ(c.categories().size(), (size_t) 2);              // no title: no category
}
