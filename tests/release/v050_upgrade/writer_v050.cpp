// 1.0.0 release audit: writes a data folder with V7 Player v0.5.0's own store code (built from `git archive 615f598
// src` by run.sh), every value away from its default, so reader_current.cpp can check that 1.0.0 keeps all of it.
// Example values only.
#include <cstdio>
#include <string>

#include "downloads/download_model.h"
#include "platform/fs.h"
#include "storage/library_store.h"
#include "storage/profile_store.h"
#include "storage/settings_store.h"

static int fail(const char *what) {
    fprintf(stderr, "v0.5.0 writer: %s\n", what);
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 2) return fail("usage: writer_v050 <data dir/>");
    const std::string dir = argv[1];
    using iptv::Profile;
    using iptv::SourceType;
    ProfileStore ps(dir);
    Profile x;
    x.id = "p1"; x.type = SourceType::Xtream; x.name = "Home TV"; x.server = "http://xtream.example.com:8080";
    x.username = "exampleuser"; x.password = "examplepass"; x.lastStatus = "Connected";
    ps.upsert(x, 1000);
    Profile m;
    m.id = "p2"; m.type = SourceType::M3u; m.name = "Playlist";
    m.playlistUrl = "http://list.example.com/get.php?username=exampleuser&password=examplepass&type=m3u_plus";
    m.userAgent = "ExampleAgent/1.0"; m.playlistChannels = 3;
    ps.upsert(m, 1001);
    Profile s;
    s.id = "p3"; s.type = SourceType::Stalker; s.name = "Portal"; s.server = "http://portal.example.com/c/";
    s.mac = "00:1A:79:00:00:01";
    ps.upsert(s, 1002);
    Profile j;
    j.id = "p4"; j.type = SourceType::Jellyfin; j.name = "Jellyfin"; j.server = "http://192.168.1.10:8096";
    j.username = "viewer"; j.password = "viewerpass";
    ps.upsert(j, 1003);
    Profile a;
    a.id = "p5"; a.type = SourceType::Stremio; a.name = "Add-on";
    a.playlistUrl = "https://addon.example.com/manifest.json";
    ps.upsert(a, 1004);
    ps.setActive("p4");
    if (!ps.save()) return fail("profiles not saved");

    SettingsStore ss(dir);
    Settings &st = ss.get();
    st.streamFormat = StreamFormat::Hls;
    st.stability = StabilityPreset::MaxStability;
    st.retryOnStall = false;
    st.resumeVod = false;
    st.autoPlayNextEpisode = false;
    st.nextCardSeconds = 30;
    st.showTechnicalInfo = true;
    st.loadImages = false;
    st.smoothScrolling = false;
    st.audioLanguage = "tur";
    st.subtitleMode = tracks::SubtitleMode::Always;
    st.subtitleLanguage = "eng";
    st.subtitleSize = 2;
    st.subtitlePosition = 1;
    st.subtitleShadow = true;
    st.videoAspect = display::Aspect::R4x3;
    st.videoCrop = display::Crop::Fill;
    st.zoomPercent = 110;
    st.retryDownloads = false;
    st.resumeDownloadsOnStart = false;
    st.language = "tr";
    st.accentColor = "green";
    st.keyboardLayout = "tr";
    st.playlistOrder = {"Family.m3u", "Sports.m3u"};
    st.hiddenPlaylists = {"Sports.m3u"};
    ss.setSortMode("p1", iptv::ContentType::Movie, iptv::SortMode::TitleZA);
    if (!ss.save()) return fail("settings not saved");

    LibraryStore lib(dir);
    lib.setProfile("p1");
    lib.toggleFavorite(iptv::ContentType::Live, "101");
    lib.toggleFavorite(iptv::ContentType::Movie, "501");
    lib.toggleFavorite(iptv::ContentType::Series, "601");
    HistoryEntry mv;
    mv.type = iptv::ContentType::Movie; mv.id = "501"; mv.name = "A Film"; mv.watchedAt = 2000; mv.position = 1200;
    mv.duration = 6000; mv.extension = "mkv";
    lib.addHistory(mv);
    lib.updateProgress(mv);   // v0.5.0 keeps resume points apart from "watched recently"
    HistoryEntry ep;
    ep.type = iptv::ContentType::Series; ep.id = "7002"; ep.name = "Episode 2"; ep.watchedAt = 2100;
    ep.seriesId = "601"; ep.seriesName = "A Series"; ep.season = 1; ep.episode = 2; ep.extension = "mp4";
    lib.markUpNext(ep);
    HistoryEntry lv;
    lv.type = iptv::ContentType::Live; lv.id = "101"; lv.name = "Channel 1"; lv.watchedAt = 2200;
    lib.addHistory(lv);
    lib.setProfile("p4");
    lib.toggleFavorite(iptv::ContentType::Movie, "a1b2c3d4e5f6");
    if (!lib.save()) return fail("library not saved");

    dl::Item d;
    d.key = dl::makeKey("p1", dl::Kind::Movie, "501");
    d.kind = dl::Kind::Movie; d.profileId = "p1"; d.profileName = "Home TV";
    d.profileTag = dl::profileTag(x.server, x.username); d.contentId = "501"; d.title = "A Film"; d.year = 2001;
    d.extension = "mkv"; d.fileName = "movie_501.mkv"; d.state = dl::State::Completed; d.expectedBytes = 4;
    d.downloadedBytes = 4; d.durableBytes = 4; d.createdAt = 3000; d.completedAt = 3100; d.order = 1;
    dl::Item e = d;
    e.key = dl::makeKey("p1", dl::Kind::Episode, "7003");
    e.kind = dl::Kind::Episode; e.contentId = "7003"; e.seriesId = "601"; e.seriesName = "A Series"; e.season = 1;
    e.episode = 3; e.title = "Episode 3"; e.extension = "mp4"; e.fileName = "episode_7003.mp4";
    e.state = dl::State::Paused; e.expectedBytes = 100; e.downloadedBytes = 4; e.durableBytes = 4; e.completedAt = 0;
    e.order = 2;
    fs::ensureDir(dir + "downloads");
    fs::ensureDir(dir + "downloads/metadata");
    fs::ensureDir(dir + "downloads/movies");
    fs::ensureDir(dir + "downloads/temp");
    // the files themselves, where v0.5.0 keeps them (download_manager.cpp completedPath / partPath)
    if (!fs::writeFileAtomic(dir + "downloads/movies/movie_501.mkv", "film") ||
        !fs::writeFileAtomic(dir + "downloads/temp/episode_7003.mp4.part", "part"))
        return fail("download files not written");
    if (!fs::writeFileAtomic(dir + "downloads/metadata/downloads.json", dl::serializeManifest({d, e})))
        return fail("download manifest not saved");
    puts("v0.5.0 data written");
    return 0;
}
