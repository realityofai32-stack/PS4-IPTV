// 1.0.0 release audit: reads the data folder writer_v050.cpp made with v0.5.0's store code, using this tree's store
// code (as V7 Player 1.0.0 does at its first start after installing over v0.5.0), checks that every value is kept,
// saves it with this build, reads it again and checks once more. Prints each failed check; exit code = failures.
#include <cstdio>
#include <string>
#include <vector>

#include "downloads/download_manager.h"
#include "platform/fs.h"
#include "player/subtitle_style.h"
#include "storage/library_store.h"
#include "storage/profile_store.h"
#include "storage/settings_store.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { failures++; fprintf(stderr, "FAILED %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static void checkAll(const std::string &dir, const char *pass) {
    std::string w;
    ProfileStore ps(dir);
    CHECK(ps.load(&w));
    CHECK(ps.profiles().size() == 5);
    CHECK(ps.activeId() == "p4");
    const iptv::Profile *x = ps.find("p1"), *m = ps.find("p2"), *s = ps.find("p3"), *j = ps.find("p4"), *a = ps.find("p5");
    CHECK(x && x->type == iptv::SourceType::Xtream && x->server == "http://xtream.example.com:8080"
          && x->username == "exampleuser" && x->password == "examplepass" && x->name == "Home TV");
    CHECK(m && m->isPlaylist() && m->userAgent == "ExampleAgent/1.0" && m->playlistChannels == 3
          && m->playlistUrl.find("type=m3u_plus") != std::string::npos);
    CHECK(s && s->isStalker() && s->mac == "00:1A:79:00:00:01" && s->server == "http://portal.example.com/c/");
    CHECK(j && j->isMediaServer() && j->server == "http://192.168.1.10:8096" && j->username == "viewer"
          && j->password == "viewerpass");
    CHECK(a && a->isAddon() && a->playlistUrl == "https://addon.example.com/manifest.json");

    SettingsStore ss(dir);
    CHECK(ss.load(&w));
    const Settings &st = ss.get();
    CHECK(st.streamFormat == StreamFormat::Hls);
    // NG15 made playback stability fixed (Balanced): the choice was removed, older files are not taken over on purpose
    // (settings_store.cpp "playbackStability of older files is not taken over")
    CHECK(st.stability == StabilityPreset::Balanced);
    CHECK(!st.retryOnStall && !st.resumeVod && !st.autoPlayNextEpisode);
    CHECK(st.nextCardSeconds == 30);
    CHECK(st.showTechnicalInfo && !st.loadImages && !st.smoothScrolling);
    CHECK(st.audioLanguage == "tur" && st.subtitleLanguage == "eng");
    CHECK(st.subtitleMode == tracks::SubtitleMode::Always);
    CHECK(st.subtitleStyle[substyle::Size] == 3);       // v0.5.0 "large"
    CHECK(st.subtitleStyle[substyle::Position] == 2);   // v0.5.0 "raised"
    CHECK(st.subtitleStyle[substyle::Shadow] == 1);
    CHECK(st.videoAspect == display::Aspect::R4x3 && st.videoCrop == display::Crop::Fill && st.zoomPercent == 110);
    CHECK(!st.retryDownloads && !st.resumeDownloadsOnStart);
    CHECK(st.language == "tr" && st.accentColor == "green" && st.keyboardLayout == "tr");
    CHECK(st.playlistOrder == (std::vector<std::string>{"Family.m3u", "Sports.m3u"}));
    CHECK(st.hiddenPlaylists.size() == 1 && st.hiddenPlaylists.count("Sports.m3u") == 1);
    CHECK(ss.sortMode("p1", iptv::ContentType::Movie) == iptv::SortMode::TitleZA);

    LibraryStore lib(dir);
    CHECK(lib.load(&w));
    lib.setProfile("p1");
    CHECK(lib.isFavorite(iptv::ContentType::Live, "101") && lib.isFavorite(iptv::ContentType::Movie, "501")
          && lib.isFavorite(iptv::ContentType::Series, "601"));
    const HistoryEntry *mv = lib.progressOf(iptv::ContentType::Movie, "501");
    CHECK(mv && mv->position == 1200 && mv->duration == 6000 && progress::continueEligible(*mv));
    const HistoryEntry *ep = lib.seriesContinueEntry("601");
    CHECK(ep && ep->id == "7002" && ep->upNext && ep->season == 1 && ep->episode == 2);
    CHECK(lib.continueWatching(10).size() == 2);
    lib.setProfile("p4");
    CHECK(lib.isFavorite(iptv::ContentType::Movie, "a1b2c3d4e5f6"));

    dl::ManagerConfig cfg;
    cfg.root = dir + "downloads/";
    cfg.clock = [] { return 0.0; };
    cfg.wallClock = [] { return (int64_t) 1800000000; };
    cfg.freeSpace = [](const std::string &) { return (int64_t) -1; };
    dl::DownloadManager downloads(cfg);
    w.clear();
    CHECK(downloads.load(false, &w));
    std::vector<dl::Item> items = downloads.items();
    CHECK(items.size() == 2);
    bool movie = false, episode = false;
    for (const dl::Item &i: items) {
        movie |= i.contentId == "501" && i.state == dl::State::Completed && i.fileName == "movie_501.mkv";
        episode |= i.contentId == "7003" && i.state == dl::State::Paused && i.seriesId == "601" && i.episode == 3;
    }
    CHECK(movie && episode);

    CHECK(!fs::exists(dir + "profiles.json.damaged") && !fs::exists(dir + "settings.json.damaged")
          && !fs::exists(dir + "library.json.damaged"));
    if (std::string(pass) == "first") {   // saved by this build, then checked again by the caller
        CHECK(ps.save());
        CHECK(ss.save());
        CHECK(lib.save());
    }
    printf("%s read: %d failure(s) so far\n", pass, failures);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: reader_current <data dir/>\n");
        return 2;
    }
    checkAll(argv[1], "first");
    checkAll(argv[1], "after this build saved");
    printf("v0.5.0 -> current: %s (%d failure(s))\n", failures ? "FAILED" : "everything kept", failures);
    return failures;
}
