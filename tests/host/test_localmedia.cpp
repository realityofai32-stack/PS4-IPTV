// Local Media: path validation (no traversal outside the roots), the playable formats derived from FFmpeg's demuxers,
// folder listing (folders first, natural order, hidden / unsupported / symbolic links left out), and local files
// never entering the progress store.

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#ifndef _WIN32
#include <unistd.h>
#endif

#include "check.h"
#include "../../src/app/vod_progress.h"
#include "../../src/media/local_media.h"
#include "../../src/platform/fs.h"
#include "../../src/platform/redact.h"

using localmedia::Entry;
using localmedia::Formats;
using localmedia::Root;

namespace {
    Formats sampleFormats() {
        // a subset of FFmpeg 5.0's demuxer table: name, extensions
        Formats f;
        f.addDemuxer("matroska,webm", "mkv,mk3d,mka,mks,webm");
        f.addDemuxer("mov,mp4,m4a,3gp,3g2,mj2", "mov,mp4,m4a,3gp,3g2,mj2,psp,m4b,ism,ismv,isma,f4v");
        f.addDemuxer("avi", "avi");
        f.addDemuxer("mpegts", "");
        f.addDemuxer("mpeg", "");
        f.addDemuxer("mp3", "mp2,mp3,m2a,mpa");
        f.addDemuxer("flac", "flac");
        f.addDemuxer("ogg", "ogg");
        // not playable on their own
        f.addDemuxer("srt", "srt");
        f.addDemuxer("ass", "ass,ssa");
        f.addDemuxer("tty", "ans,art,asc,diz,ice,nfo,txt,vt");
        f.addDemuxer("image2", "bmp,dpx,jpeg,jpg,png,tga,tif,tiff");
        f.addDemuxer("png_pipe", "png");
        f.addDemuxer("hls", "m3u8");
        f.addDemuxer("concat", "ffconcat");
        return f;
    }

    // absolute: Local Media only accepts absolute paths
    std::string tempDir(const char *name) {
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        std::string dir = fs::join(base ? base : ".", name);
#ifndef _WIN32
        if (!dir.empty() && dir[0] != '/') {
            char cwd[4096];
            if (getcwd(cwd, sizeof(cwd)) != nullptr) {
                dir = std::string(cwd) + "/" + dir;
            }
        }
#endif
        return dir;
    }
}

TEST(localmedia_paths_stay_inside_their_roots) {
    std::string out;
    CHECK(localmedia::normalize("/data//Movies/./Action/", out) && out == "/data/Movies/Action");
    CHECK(localmedia::normalize("/", out) && out == "/");
    CHECK(!localmedia::normalize("/data/../etc", out));
    CHECK(!localmedia::normalize("/data/Movies/..", out));
    CHECK(!localmedia::normalize("data/Movies", out));
    CHECK(!localmedia::normalize("", out));
    Root data = {"/data/", false, 0};
    Root usb = {"/mnt/usb0/", true, 1};
    CHECK(localmedia::within(data, "/data"));
    CHECK(localmedia::within(data, "/data/Movies/a.mkv"));
    CHECK(!localmedia::within(data, "/database/a.mkv"));        // a prefix is not a parent
    CHECK(!localmedia::within(data, "/data/../system/x"));
    CHECK(!localmedia::within(data, "/mnt/usb0/a.mkv"));
    CHECK(!localmedia::within(usb, "/mnt/usb1/a.mkv"));
    CHECK(localmedia::within(usb, "/mnt/usb0/Films/b.mp4"));
    std::vector<Root> roots = localmedia::candidateRoots();
    CHECK_EQ(roots.size(), (size_t) 17);
    CHECK(roots[0].path == "/data/" && !roots[0].usb);
    CHECK(roots[1].path == "/usb0/" && roots[1].usb && roots[1].number == 1);
    CHECK(roots[9].path == "/mnt/usb0/" && roots[9].usb && roots[9].number == 1);
    CHECK(localmedia::rootOf(roots, "/usb3/x/y.mkv") == &roots[4]);
    CHECK(localmedia::rootOf(roots, "/mnt/usb3/x/y.mkv") == &roots[12]);
    CHECK(localmedia::rootOf(roots, "/usb30/x.mkv") == nullptr);   // a prefix is not a parent
    CHECK(localmedia::rootOf(roots, "/usb/x.mkv") == nullptr);
    CHECK(localmedia::rootOf(roots, "/system/common/lib") == nullptr);
    CHECK(localmedia::safeName("Movie (2020).mkv"));
    CHECK(!localmedia::safeName(".."));
    CHECK(!localmedia::safeName("."));
    CHECK(!localmedia::safeName("a/b"));
    CHECK(!localmedia::safeName(""));
}

TEST(localmedia_formats_come_from_the_demuxers) {
    Formats f = sampleFormats();
    for (const char *e: {"mkv", "MKV", "webm", "mp4", "mov", "avi", "ts", "m2ts", "mts", "mpg", "vob", "mp3", "flac",
                         "ogg", "opus", "m4a"}) {
        CHECK(f.supported(e));
    }
    for (const char *e: {"srt", "ass", "txt", "nfo", "jpg", "png", "m3u8", "ffconcat", "exe", ""}) {
        CHECK(!f.supported(e));
    }
    // a probed format is offered only when its demuxer is in the build
    Formats noTs;
    noTs.addDemuxer("matroska,webm", "mkv");
    CHECK(!noTs.supported("ts"));
    CHECK_EQ(localmedia::extensionOf("Show.S01E02.MKV"), std::string("mkv"));
    CHECK_EQ(localmedia::extensionOf(".hidden"), std::string(""));
    CHECK_EQ(localmedia::extensionOf("noext"), std::string(""));
}

TEST(localmedia_folder_order_and_filtering) {
    std::vector<Entry> raw = {{"Episode 10.mkv", "/d/Episode 10.mkv", false, 10}, {"episode 2.mkv", "/d/episode 2.mkv", false, 2},
                              {"notes.txt", "/d/notes.txt", false, 1}, {"Season 2", "/d/Season 2", true, -1},
                              {"season 10", "/d/season 10", true, -1}, {".DS_Store", "/d/.DS_Store", false, 1},
                              {".hidden", "/d/.hidden", true, -1}, {"Film.mp4", "/d/Film.mp4", false, 5},
                              {"cover.jpg", "/d/cover.jpg", false, 3}, {"movie.srt", "/d/movie.srt", false, 1}};
    std::vector<Entry> out = localmedia::prepare(raw, sampleFormats());
    std::vector<std::string> names;
    for (const auto &e: out) {
        names.push_back(e.name);
    }
    CHECK((names == std::vector<std::string>{"Season 2", "season 10", "episode 2.mkv", "Episode 10.mkv", "Film.mp4"}));
    CHECK(localmedia::naturalLess("a2", "a10"));
    CHECK(!localmedia::naturalLess("a10", "a2"));
    CHECK(localmedia::naturalLess("a02", "a3"));
    CHECK(localmedia::naturalLess("Alpha", "beta"));
}

TEST(localmedia_listing_a_real_folder) {
    std::string base = tempDir("localmedia");
    fs::ensureDir(base);
    fs::ensureDir(fs::join(base, "Series"));
    fs::writeFileAtomic(fs::join(base, "b.mkv"), "x");
    fs::writeFileAtomic(fs::join(base, "a.mp4"), "xy");
    fs::writeFileAtomic(fs::join(base, "readme.txt"), "x");
    fs::writeFileAtomic(fs::join(base, ".secret.mkv"), "x");
#ifndef _WIN32
    std::string link = fs::join(base, "escape");
    unlink(link.c_str());
    CHECK(symlink("/", link.c_str()) == 0);   // a link out of the root is never offered
    std::string linkFile = fs::join(base, "linked.mkv");
    unlink(linkFile.c_str());
    CHECK(symlink(fs::join(base, "b.mkv").c_str(), linkFile.c_str()) == 0);
#endif

    Root root = {base + "/", false, 0};
    CHECK(localmedia::available(root));
    localmedia::Listing l = localmedia::list(root, base, sampleFormats());
    CHECK(l.ok);
    std::vector<std::string> names;
    for (const auto &e: l.entries) {
        names.push_back(e.name);
    }
    CHECK((names == std::vector<std::string>{"Series", "a.mp4", "b.mkv"}));
    CHECK(l.entries.size() == 3 && l.entries[0].directory && l.entries[1].size == 2);
    std::string normalBase;
    CHECK(localmedia::normalize(base, normalBase));
    CHECK(l.entries[1].path == normalBase + "/a.mp4");
    // outside the root, or climbing out of it: refused without reading anything
    CHECK(!localmedia::list(root, "/", sampleFormats()).ok);
    CHECK(!localmedia::list(root, base + "/../", sampleFormats()).ok);
    CHECK(!localmedia::list(root, base + "/Series/../..", sampleFormats()).ok);
    CHECK(localmedia::list(root, base + "/Series", sampleFormats()).ok);
    CHECK(!localmedia::list(root, base + "/missing", sampleFormats()).ok);
    CHECK(!localmedia::available({"/definitely/not/here/", true, 1}));
}

TEST(localmedia_files_never_enter_progress_or_history) {
    std::string dir = tempDir("localmedia_progress");
    fs::ensureDir(dir);
    LibraryStore store(dir);
    store.setProfile("p1");
    VodProgress tracker(store);
    screens::VodItem it;
    it.type = iptv::ContentType::Movie;
    it.id = "local:/data/Movies/a.mkv";
    it.localPath = "/data/Movies/a.mkv";
    it.localMedia = true;
    CHECK_EQ(tracker.begin(it, true, 0), 0.0);
    tracker.observe(120, 3600, true, 1);
    tracker.observe(300, 3600, true, 200);
    CHECK(tracker.due(1000) == VodProgress::Due::None);
    CHECK(!tracker.record(1000, 300));
    CHECK(!tracker.record(1001, -1, true));
    CHECK(store.progressOf(iptv::ContentType::Movie, it.id) == nullptr);
    CHECK(store.continueWatching(20).empty());
    // the same file as a provider movie is remembered as before
    screens::VodItem movie = it;
    movie.localMedia = false;
    movie.id = "123";
    tracker.begin(movie, true, 0);
    tracker.observe(400, 3600, true, 1);
    CHECK(tracker.record(10, 400));
    CHECK(store.progressOf(iptv::ContentType::Movie, "123") != nullptr);
}

#ifndef _WIN32
#include <sys/stat.h>
#include <sys/types.h>

namespace {
    // a fresh directory tree under the test temp dir
    std::string tree(const char *name) {
        std::string d = tempDir(name);
        std::string cmd = "rm -rf '" + d + "'";
        if (std::system(cmd.c_str()) != 0) {
            std::printf("  could not clean %s\n", d.c_str());
        }
        fs::ensureDir(d);
        return d;
    }

    void touch(const std::string &path, const std::string &content = "x") {
        CHECK(fs::writeFileAtomic(path, content));
    }

    std::vector<std::string> names(const localmedia::Listing &l) {
        std::vector<std::string> out;
        for (const auto &e: l.entries) {
            out.push_back(e.name);
        }
        return out;
    }

    bool hasName(const localmedia::Listing &l, const std::string &n) {
        for (const auto &e: l.entries) {
            if (e.name == n) {
                return true;
            }
        }
        return false;
    }
}

TEST(localmedia_root_detection_with_mocked_storage) {
    std::string base = tree("lm-roots");
    // nothing mounted: no roots
    CHECK(localmedia::detectRoots(base).empty());
    fs::ensureDir(base + "/data");
    fs::ensureDir(base + "/mnt");
    // drives hold at least one entry; an empty folder is a mount point without a drive (v0.4.1)
    for (const char *d: {"/mnt/usb0", "/mnt/usb3", "/mnt/usb7", "/mnt/usb5"}) {
        fs::ensureDir(base + d);
        touch(base + d + "/movie.mkv");
    }
    fs::ensureDir(base + "/mnt/usb1");        // empty mount point: no drive
    chmod((base + "/mnt/usb5").c_str(), 0);   // mounted but not accessible to the app
    touch(base + "/mnt/usb6");                // a file, not a drive
    std::vector<localmedia::Root> roots = localmedia::detectRoots(base);
    std::vector<int> usb;
    bool data = false;
    for (const auto &r: roots) {
        if (r.usb) {
            usb.push_back(r.number);
        } else {
            data = r.path == base + "/data/";
        }
    }
    bool root = geteuid() == 0;   // root can open a 000 directory
    CHECK(data);
    CHECK((usb == (root ? std::vector<int>{1, 4, 6, 8} : std::vector<int>{1, 4, 8})));
    CHECK(roots.front().usb == false);   // internal storage first, then USB 1..8 in order
    chmod((base + "/mnt/usb5").c_str(), 0755);
    // a drive unplugged between two looks: gone at the next detection
    CHECK(std::system(("rm -rf '" + base + "/mnt/usb3'").c_str()) == 0);
    CHECK_EQ(localmedia::detectRoots(base).size(), (size_t) 4);
    // the console's own candidates: /data/, the sandbox's /usb0..7/, then the outside view /mnt/usb0..7/
    auto real = localmedia::candidateRoots();
    CHECK_EQ(real.size(), (size_t) 17);
    CHECK(real[0].path == "/data/" && real[1].path == "/usb0/" && real[1].number == 1);
    CHECK(real[8].path == "/usb7/" && real[8].number == 8 && real[16].path == "/mnt/usb7/" && real[16].number == 8);
}

// optical discs: probed apart from the USB drives (whose candidates stay as they were), an empty mount point is no
// disc, the app's view wins, a protected Blu-ray movie is recognised before anything else is read
TEST(localmedia_optical_disc) {
    std::string base = tree("lm-disc");
    CHECK_EQ(localmedia::discsFrom(localmedia::probeDiscs(base)).size(), (size_t) 0);   // no mount point at all
    fs::ensureDir(base + "/disc");
    fs::ensureDir(base + "/mnt/disc");
    std::vector<localmedia::Probe> empty = localmedia::probeDiscs(base);
    CHECK(empty.size() == 2 && empty[0].access == localmedia::Access::Empty && empty[1].access == localmedia::Access::Empty);
    CHECK(localmedia::discsFrom(empty).empty());   // an empty folder: no disc in the drive
    fs::ensureDir(base + "/mnt/disc/VIDEOS");
    touch(base + "/mnt/disc/VIDEOS/holiday.mkv");
    std::vector<localmedia::Root> outside = localmedia::discsFrom(localmedia::probeDiscs(base));
    CHECK(outside.size() == 1 && outside[0].disc && outside[0].outside && !outside[0].usb);
    fs::ensureDir(base + "/disc/BDMV/STREAM");
    touch(base + "/disc/BDMV/STREAM/00000.m2ts");
    std::vector<localmedia::Root> discs = localmedia::discsFrom(localmedia::probeDiscs(base));
    CHECK(discs.size() == 1 && discs[0].path == base + "/disc/" && !discs[0].outside);   // the app's view first
    CHECK(!discs.empty() && !localmedia::protectedBluray(discs[0]));   // an unprotected authored disc
    if (!discs.empty()) {
        localmedia::Listing l = localmedia::list(discs[0], base + "/disc/BDMV/STREAM", sampleFormats());
        CHECK(l.ok && l.entries.size() == 1);   // its streams play like any MPEG-TS file
        fs::ensureDir(base + "/disc/AACS");
        CHECK(localmedia::protectedBluray(discs[0]));
    }
    std::string summary = localmedia::probeSummary(localmedia::probeDiscs(base));
    CHECK(summary.find("disc ok") != std::string::npos && summary.find("mnt/disc ok") != std::string::npos);
    // the USB candidates are untouched by the disc probe
    CHECK_EQ(localmedia::candidateRoots().size(), (size_t) 17);
}

TEST(localmedia_names_cases_and_folders) {
    std::string base = tree("lm-names");
    Root root = {base + "/", false, 0};
    std::string longName(240, 'L');
    longName += ".mkv";   // 244 bytes: within the 255-byte limit
    for (const std::string &n: {std::string("Film With Spaces (2024).MP4"), std::string("\xC3\x87ocuk Filmi \xC4\xB0yi.mkv"),
                                std::string("\xE6\x98\xA0\xE7\x94\xBB.Ts"), std::string("concert.M2TS"),
                                std::string("clip.webm"), std::string("song.FLAC"), std::string("audio.mp3"),
                                std::string("old.AVI"), std::string("home.mov"), std::string("radio.ogg"), longName,
                                std::string("noext"), std::string("readme.TXT"), std::string("poster.JPG"),
                                std::string("movie.srt"), std::string("movie.ass"), std::string("list.m3u8"),
                                std::string(".hidden.mkv")}) {
        touch(base + "/" + n);
    }
    fs::ensureDir(base + "/Empty Folder");
    fs::ensureDir(base + "/\xC3\x96zel Klas\xC3\xB6r");
    fs::ensureDir(base + "/.config");
    localmedia::Listing l = localmedia::list(root, base, sampleFormats());
    CHECK(l.ok && !l.truncated);
    std::vector<std::string> n = names(l);
    CHECK(n.size() == 2 + 11);
    CHECK(n[0] == "Empty Folder" && n[1] == "\xC3\x96zel Klas\xC3\xB6r");   // folders first
    for (const char *want: {"Film With Spaces (2024).MP4", "concert.M2TS", "clip.webm", "song.FLAC", "audio.mp3",
                            "old.AVI", "home.mov", "radio.ogg"}) {
        CHECK(hasName(l, want));
    }
    CHECK(hasName(l, "\xC3\x87ocuk Filmi \xC4\xB0yi.mkv") && hasName(l, "\xE6\x98\xA0\xE7\x94\xBB.Ts") && hasName(l, longName));
    for (const char *not_: {"noext", "readme.TXT", "poster.JPG", "movie.srt", "movie.ass", "list.m3u8", ".hidden.mkv",
                            ".config"}) {
        CHECK(!hasName(l, not_));
    }
    CHECK(l.skipped == 8);
    // an empty folder lists fine (the screen shows "No playable files here")
    localmedia::Listing e = localmedia::list(root, base + "/Empty Folder", sampleFormats());
    CHECK(e.ok && e.entries.empty());
    // paths with spaces / Unicode reach the player as local files
    for (const auto &entry: l.entries) {
        CHECK(localmedia::within(root, entry.path));
        CHECK(entry.path.find(base) == 0);
    }
}

TEST(localmedia_large_folders) {
    std::string base = tree("lm-large");
    Root root = {base + "/", false, 0};
    // thousands of pictures / subtitles never hide the videos (only shown entries count)
    for (int i = 0; i < 6000; i++) {
        touch(base + "/img" + std::to_string(i) + ".jpg");
    }
    for (int i = 0; i < 3; i++) {
        touch(base + "/video" + std::to_string(i) + ".mkv");
    }
    localmedia::Listing l = localmedia::list(root, base, sampleFormats());
    CHECK(l.ok && l.entries.size() == 3 && !l.truncated && l.skipped == 6000);
    // more playable files than one folder shows: capped and flagged
    std::string big = tree("lm-large2");
    for (size_t i = 0; i < localmedia::MAX_ENTRIES + 20; i++) {
        touch(big + "/ep" + std::to_string(i) + ".mp4");
    }
    localmedia::Listing b = localmedia::list({big + "/", false, 0}, big, sampleFormats());
    CHECK(b.ok && b.entries.size() == localmedia::MAX_ENTRIES && b.truncated);
    for (size_t i = 1; i < b.entries.size(); i++) {
        CHECK(!localmedia::naturalLess(b.entries[i].name, b.entries[i - 1].name));
    }
}

TEST(localmedia_huge_folder_scan_is_bounded) {
    // a USB folder holding tens of thousands of pictures: the listing ends after MAX_SCANNED entries (flagged), and
    // entries that cannot be shown are skipped without a stat call per file (d_type)
    std::string base = tree("lm-huge");
    for (size_t i = 0; i < localmedia::MAX_SCANNED + 2000; i++) {
        FILE *f = std::fopen((base + "/p" + std::to_string(i) + ".jpg").c_str(), "w");
        if (f) {
            std::fclose(f);
        }
    }
    touch(base + "/film.mkv");
    fs::ensureDir(base + "/Season 1");
    auto t0 = std::chrono::steady_clock::now();
    localmedia::Listing l = localmedia::list({base + "/", false, 0}, base, sampleFormats());
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("     %zu-entry folder listed in %.1f ms (%zu shown, truncated %d)\n", localmedia::MAX_SCANNED + 2002, ms,
                l.entries.size(), (int) l.truncated);
    CHECK(l.ok && l.truncated);
    CHECK(l.entries.size() <= 2);
    CHECK(ms < 2000);
    CHECK(l.skipped <= (int) localmedia::MAX_SCANNED);
}

// USB detection and diagnostics (v0.4.1). A sandboxed app sees USB drives at /usbN (/mnt/usbN is the view from
// outside the sandbox, the only one v0.4.0 probed); a mount point without a drive is an empty folder. Every path is
// classified, so the log tells "nothing mounted / not visible" from "mounted but not readable" (denied).
TEST(localmedia_usb_probe_sandbox_paths_and_diagnostics) {
    std::string base = tree("lm-probe");
    bool root = geteuid() == 0;   // root opens a 000 directory: "denied" cannot be produced then
    // nothing at all: every path missing, / and /mnt unreadable (absent)
    std::vector<localmedia::Probe> p = localmedia::probeRoots(base);
    CHECK_EQ(p.size(), (size_t) 17);
    for (const auto &x: p) {
        CHECK(x.access == localmedia::Access::Missing);
    }
    CHECK(localmedia::usbHint(p) == localmedia::UsbHint::NoDrive);
    CHECK(!localmedia::mountPoints(base, "/mnt").ok);
    CHECK(localmedia::mountSummary(localmedia::mountPoints(base, "/mnt")).find("/mnt not readable") == 0);

    // the console's sandbox as the app sees it: /data and the /usbN mount points, all empty (no drive plugged in)
    fs::ensureDir(base + "/data");
    for (int i = 0; i < 8; i++) {
        fs::ensureDir(base + "/usb" + std::to_string(i));
    }
    p = localmedia::probeRoots(base);
    CHECK(p[0].access == localmedia::Access::Available && !p[0].root.usb);   // /data may be empty: still a root
    CHECK(p[1].access == localmedia::Access::Empty && p[1].root.path == base + "/usb0/");
    CHECK(localmedia::usbHint(p) == localmedia::UsbHint::NoDrive);
    CHECK_EQ(localmedia::rootsFrom(p).size(), (size_t) 1);
    CHECK_EQ(localmedia::probeSummary(p).substr(0, 37), std::string("data ok, usb0 empty, usb1 empty, usb2"));
    CHECK(localmedia::probeSummary(p).find("mnt/usb7 missing") != std::string::npos);
    CHECK(localmedia::probeSummary(p).find("missing (") == std::string::npos);   // ENOENT stays quiet

    // a drive is plugged in: /usb1 lists entries -> "USB storage 2" at the sandbox path
    touch(base + "/usb1/film.mkv");
    p = localmedia::probeRoots(base);
    std::vector<localmedia::Root> roots = localmedia::rootsFrom(p);
    CHECK_EQ(roots.size(), (size_t) 2);
    CHECK(roots[1].usb && roots[1].number == 2 && roots[1].path == base + "/usb1/" && !roots[1].outside);
    CHECK(localmedia::usbHint(p) == localmedia::UsbHint::None);
    // the same drive also visible from outside the sandbox: still one root, the sandbox path
    fs::ensureDir(base + "/mnt/usb1");
    touch(base + "/mnt/usb1/film.mkv");
    roots = localmedia::detectRoots(base);
    CHECK_EQ(roots.size(), (size_t) 2);
    CHECK(roots[1].path == base + "/usb1/");
    // the views are never mixed, so no drive can be listed twice - not even if the outside view numbered the same
    // drive differently (/usb1 = /mnt/usb0 here) or showed more drives: the sandbox view holds a drive, so it alone
    // is used
    fs::ensureDir(base + "/mnt/usb0");
    touch(base + "/mnt/usb0/film.mkv");
    fs::ensureDir(base + "/mnt/usb5");
    touch(base + "/mnt/usb5/b.mkv");
    roots = localmedia::detectRoots(base);
    CHECK_EQ(roots.size(), (size_t) 2);
    CHECK(roots[1].path == base + "/usb1/" && roots[1].number == 2);
    for (size_t i = 0; i < roots.size(); i++) {
        for (size_t j = i + 1; j < roots.size(); j++) {
            CHECK(roots[i].number != roots[j].number || !roots[i].usb);   // every drive number at most once
        }
    }
    // only the outside view holds drives (an escaped process; the sandbox mount points are empty): that view is used,
    // its drives listed by number
    CHECK(std::system(("rm -f '" + base + "/usb1/film.mkv'").c_str()) == 0);
    roots = localmedia::detectRoots(base);
    CHECK_EQ(roots.size(), (size_t) 4);
    CHECK(roots[1].number == 1 && roots[1].path == base + "/mnt/usb0/" && roots[1].outside);
    CHECK(roots[2].number == 2 && roots[2].path == base + "/mnt/usb1/");
    CHECK(roots[3].number == 6 && roots[3].path == base + "/mnt/usb5/");
    // a drive that is unplugged: its mount point is empty again, gone at the next look
    CHECK(std::system(("rm -rf '" + base + "/mnt/usb1' '" + base + "/mnt/usb0' '" + base + "/mnt/usb5'").c_str())
          == 0);
    CHECK_EQ(localmedia::detectRoots(base).size(), (size_t) 1);
    CHECK(localmedia::usbHint(localmedia::probeRoots(base)) == localmedia::UsbHint::NoDrive);
    // a drive whose root holds only hidden entries (".Trashes", "System Volume Information"...) is a drive: listed
    fs::ensureDir(base + "/usb6/.Trashes");
    roots = localmedia::detectRoots(base);
    CHECK_EQ(roots.size(), (size_t) 2);
    CHECK(roots[1].number == 7 && roots[1].path == base + "/usb6/");
    CHECK(std::system(("rm -rf '" + base + "/usb6/.Trashes'").c_str()) == 0);
    CHECK_EQ(localmedia::detectRoots(base).size(), (size_t) 1);

    // no sandbox mount points, a drive the app may not read, and a file where a mount point should be
    for (int i = 0; i < 8; i++) {
        CHECK(std::system(("rm -rf '" + base + "/usb" + std::to_string(i) + "'").c_str()) == 0);
    }
    fs::ensureDir(base + "/mnt/sandbox");
    fs::ensureDir(base + "/mnt/usb1");
    touch(base + "/mnt/usb1/x.mkv");
    chmod((base + "/mnt/usb1").c_str(), 0);
    touch(base + "/mnt/usb2");
    p = localmedia::probeRoots(base);
    if (!root) {
        CHECK(p[10].access == localmedia::Access::Denied && p[10].error == EACCES);
        CHECK(localmedia::usbHint(p) == localmedia::UsbHint::Denied);
        CHECK(localmedia::probeSummary(p).find("mnt/usb1 denied (13)") != std::string::npos);
        CHECK(!localmedia::available(p[10].root));
    }
    CHECK(p[11].access == localmedia::Access::NotDirectory);
    CHECK(localmedia::probeSummary(p).find("mnt/usb2 not-a-folder") != std::string::npos);
    // ... but when the sandbox mount points are visible, an unreadable outside path is not "denied": no drive
    fs::ensureDir(base + "/usb0");
    CHECK(localmedia::usbHint(localmedia::probeRoots(base)) == localmedia::UsbHint::NoDrive);

    // folder names for the log: printable mount point names only, sorted; others counted, never printed
    touch(base + "/mnt/we ird$name");
    touch(base + "/mnt/" + std::string(30, 'a'));
    localmedia::MountList m = localmedia::mountPoints(base, "/mnt");
    CHECK(m.ok);
    CHECK((m.names == std::vector<std::string>{"sandbox", "usb1", "usb2"}));
    CHECK_EQ(m.hidden, 2);
    CHECK_EQ(localmedia::mountSummary(m), std::string("/mnt: sandbox usb1 usb2 +2 other"));
    localmedia::MountList top = localmedia::mountPoints(base, "/");
    CHECK(top.ok && localmedia::mountSummary(top) == "/: data mnt usb0");
    chmod((base + "/mnt/usb1").c_str(), 0755);

    // probing never creates anything
    CHECK(!fs::exists(base + "/mnt/usb0") && !fs::exists(base + "/usb5"));
    // a folder that cannot be opened reports why (the log line carries errno, never the path)
    localmedia::Root d = {base + "/data/", false, 0};
    localmedia::Listing gone = localmedia::list(d, base + "/data/nothing-here", sampleFormats());
    CHECK(!gone.ok && gone.error == ENOENT);
    CHECK(localmedia::list(d, base + "/mnt", sampleFormats()).error == EINVAL);   // outside the root: refused
    // the sandbox root is a root like the others: browsing never leaves it
    fs::ensureDir(base + "/usb3/Movies");
    touch(base + "/usb3/Movies/b.mkv");
    localmedia::Root usb = localmedia::detectRoots(base).back();
    CHECK(usb.path == base + "/usb3/" && usb.number == 4);
    CHECK(localmedia::list(usb, base + "/usb3/Movies", sampleFormats()).ok);
    CHECK(!localmedia::list(usb, base + "/usb3/../data", sampleFormats()).ok);
    CHECK(!localmedia::list(usb, base + "/usb30", sampleFormats()).ok);
    // symbolic links on a /usbN drive: never listed, never followed - also not as a folder on the way when list() is
    // asked for such a path directly (ELOOP), whatever the link points to (inside the drive, /data, the root)
    fs::ensureDir(base + "/data/Private");
    touch(base + "/data/Private/secret.mkv");
    CHECK(symlink((base + "/data").c_str(), (base + "/usb3/ToData").c_str()) == 0);
    CHECK(symlink((base + "/usb3/Movies").c_str(), (base + "/usb3/Inside").c_str()) == 0);
    CHECK(symlink("/", (base + "/usb3/Root").c_str()) == 0);
    CHECK(symlink((base + "/data/Private/secret.mkv").c_str(), (base + "/usb3/secret.mkv").c_str()) == 0);
    localmedia::Listing driveRoot = localmedia::list(usb, base + "/usb3", sampleFormats());
    CHECK(driveRoot.ok);
    CHECK((names(driveRoot) == std::vector<std::string>{"Movies"}));
    for (const char *through: {"/usb3/ToData", "/usb3/ToData/Private", "/usb3/Inside", "/usb3/Root", "/usb3/Root/etc"}) {
        localmedia::Listing l = localmedia::list(usb, base + through, sampleFormats());
        CHECK(!l.ok && l.entries.empty() && l.error == ELOOP);
    }
    // a file where a folder is expected: refused before anything is opened
    localmedia::Listing notDir = localmedia::list(usb, base + "/usb3/Movies/b.mkv", sampleFormats());
    CHECK(!notDir.ok && notDir.error == ENOTDIR);
    // the root itself may be a link (a system mount point in the sandbox): it is a fixed path, so it still opens
    CHECK(symlink((base + "/usb3").c_str(), (base + "/usb7").c_str()) == 0);
    localmedia::Root linkedRoot = {base + "/usb7/", true, 8, false};
    CHECK(localmedia::list(linkedRoot, base + "/usb7", sampleFormats()).ok);
    CHECK(localmedia::list(linkedRoot, base + "/usb7/Movies", sampleFormats()).ok);
    CHECK(!localmedia::list(linkedRoot, base + "/usb7/ToData", sampleFormats()).ok);
}

// mpv writes "Playing: <path>" and external subtitle names to its log: for a local file the path, its folder and its
// name never reach log.txt (the diagnostics checklist asks testers to send it)
TEST(localmedia_paths_never_reach_the_log) {
    const std::string path = "/usb0/Family Holiday/Kids Birthday 2024.mkv";
    CHECK_EQ(redact::maskLocalPath("Playing: " + path, path), std::string("Playing: [local file]"));
    CHECK_EQ(redact::maskLocalPath("Opening /usb0/Family Holiday/Kids Birthday 2024.en.srt", path),
             std::string("Opening [local folder]/[local name].en.srt"));
    CHECK_EQ(redact::maskLocalPath("     Subs  --sid=1 'Kids Birthday 2024.en.srt' (subrip) (external)", path),
             std::string("     Subs  --sid=1 '[local name].en.srt' (subrip) (external)"));
    // the storage root alone is not a private name; short names are not masked everywhere
    CHECK_EQ(redact::maskLocalPath("Opening /usb0/x.srt", "/usb0/x.mkv"), std::string("Opening /usb0/x.srt"));
    CHECK_EQ(redact::maskLocalPath("Playing: /usb0/x.mkv", "/usb0/x.mkv"), std::string("Playing: [local file]"));
    // names that look like the placeholders cannot corrupt them
    CHECK_EQ(redact::maskLocalPath("Playing: /data/local/file.mkv", "/data/local/file.mkv"),
             std::string("Playing: [local file]"));
    CHECK_EQ(redact::maskLocalPath("x /data/local/folder.ass", "/data/local/folder.mkv"),
             std::string("x [local folder]/[local name].ass"));
    // streams and empty paths: unchanged (URLs have their own redaction)
    CHECK_EQ(redact::maskLocalPath("Playing: http://example.com/a.ts", "http://example.com/a.ts"),
             std::string("Playing: http://example.com/a.ts"));
    CHECK_EQ(redact::maskLocalPath("Playing: /usb0/a.mkv", ""), std::string("Playing: /usb0/a.mkv"));
}

TEST(localmedia_symlinks_permissions_and_special_files) {
    std::string base = tree("lm-links");
    std::string outside = tree("lm-outside");
    touch(outside + "/secret.mkv");
    Root root = {base + "/", false, 0};
    fs::ensureDir(base + "/Movies");
    touch(base + "/Movies/a.mkv");
    // links inside the root, out of it, to a file outside, and dangling: none is followed or listed
    CHECK(symlink((base + "/Movies").c_str(), (base + "/LinkToMovies").c_str()) == 0);
    CHECK(symlink((base + "/Movies/a.mkv").c_str(), (base + "/link.mkv").c_str()) == 0);
    CHECK(symlink(outside.c_str(), (base + "/Escape").c_str()) == 0);
    CHECK(symlink((outside + "/secret.mkv").c_str(), (base + "/secret.mkv").c_str()) == 0);
    CHECK(symlink((base + "/missing").c_str(), (base + "/broken.mkv").c_str()) == 0);
    CHECK(symlink("/", (base + "/root").c_str()) == 0);
    mkfifo((base + "/pipe.mkv").c_str(), 0644);   // a FIFO named like a video: never opened
    fs::ensureDir(base + "/Locked");
    touch(base + "/Locked/inside.mkv");
    touch(base + "/unreadable.mkv");
    chmod((base + "/unreadable.mkv").c_str(), 0);
    chmod((base + "/Locked").c_str(), 0);
    localmedia::Listing l = localmedia::list(root, base, sampleFormats());
    CHECK(l.ok);
    std::vector<std::string> n = names(l);
    CHECK((n == std::vector<std::string>{"Locked", "Movies", "unreadable.mkv"}));
    // a listed name can never be a way out: every entry is a real directory / file inside the root
    for (const auto &e: l.entries) {
        CHECK(localmedia::within(root, e.path));
    }
    // a folder the app cannot read: refused (the screen says it cannot be opened), nothing leaks
    localmedia::Listing locked = localmedia::list(root, base + "/Locked", sampleFormats());
    if (geteuid() != 0) {
        CHECK(!locked.ok && locked.entries.empty());
    }
    // the link names themselves cannot be opened as folders (the screen only opens listed folders, and list()
    // refuses anything outside the root even when asked directly)
    CHECK(!localmedia::list(root, outside, sampleFormats()).ok);
    CHECK(!localmedia::list(root, base + "/Escape/..", sampleFormats()).ok);
    CHECK(!localmedia::list(root, base + "/../lm-outside", sampleFormats()).ok);
    chmod((base + "/Locked").c_str(), 0755);
    chmod((base + "/unreadable.mkv").c_str(), 0644);
}

TEST(localmedia_traversal_attempts_never_escape) {
    std::string base = tree("lm-escape");
    Root root = {base + "/", false, 0};
    fs::ensureDir(base + "/a");
    for (const std::string &p: {std::string("/etc"), std::string("/"), base + "/..", base + "/../", base + "/a/../..",
                                base + "/./../", base + "/a/./../../etc", base + "/%2e%2e", base + "/a/..%2f..",
                                base + "\\..\\..", std::string("..") , std::string("a/b"), std::string(""),
                                base + std::string("/a\0/../..", 9), base + "x", base + "/../" + base.substr(1)}) {
        localmedia::Listing l = localmedia::list(root, p, sampleFormats());
        bool inside = localmedia::within(root, p);
        if (l.ok) {
            CHECK(inside);   // anything that lists is inside the root
        }
        if (!inside) {
            CHECK(!l.ok && l.entries.empty());
        }
    }
    // percent-encoded dots are ordinary characters (no decoding): a folder literally named "%2e%2e" is inside
    CHECK(localmedia::within(root, base + "/%2e%2e"));
    CHECK(!localmedia::within(root, base + "/a/../../etc"));
    // the console's roots: /data never reaches /system, /mnt/usb0 never another drive
    Root data = {"/data/", false, 0};
    for (const char *p: {"/data/../system", "/data/./../../", "/data2", "/dat", "/mnt/usb0/../usb1", "//etc"}) {
        CHECK(!localmedia::within(data, p));
    }
    CHECK(localmedia::within(data, "//data//PS4IPTV/./media"));
}

TEST(localmedia_never_touches_the_iptv_library) {
    std::string dir = tree("lm-library");
    LibraryStore store(dir);
    store.setProfile("p1");
    VodProgress tracker(store);
    screens::VodItem it;
    it.type = iptv::ContentType::Movie;
    it.id = "local:/data/Movies/b.mkv";
    it.localPath = "/data/Movies/b.mkv";
    it.localMedia = true;
    it.title = "b";
    tracker.begin(it, true, 0);
    for (double t = 1; t < 400; t += 5) {
        tracker.observe(t, 3600, true, t);
        if (tracker.due(t) != VodProgress::Due::None) {
            tracker.record(t);
        }
    }
    tracker.record(500, 395);
    tracker.record(501, -1, true);
    CHECK(store.history().empty());
    CHECK(store.continueWatching(50).empty());
    CHECK(store.recentlyWatched(50).empty());
    CHECK(store.favorites(iptv::ContentType::Movie).empty());
    CHECK(store.progressOf(iptv::ContentType::Movie, it.id) == nullptr);
    CHECK(store.lastActivity(iptv::ContentType::Movie).empty());
    CHECK(store.save());
    std::string history;
    fs::readFile(fs::join(dir, "history.json"), history, 1 << 20);
    CHECK(history.find("local:") == std::string::npos && history.find("b.mkv") == std::string::npos);
}
#endif

TEST(localmedia_stream_links) {
    std::string url, err;
    CHECK(localmedia::isStreamLink("Film.strm") && localmedia::isStreamLink("FILM.STRM") && !localmedia::isStreamLink(".strm"));
    CHECK(!localmedia::isStreamLink("Film.strm.txt") && !localmedia::isStreamLink("Film.mkv"));
    CHECK(localmedia::parseStreamLink("https://cdn.example.com/film.mkv\n", url, err));
    CHECK_EQ(url, std::string("https://cdn.example.com/film.mkv"));
    // byte-order mark, Windows line ends, comments and blank lines before the address, spaces around it
    CHECK(localmedia::parseStreamLink("\xEF\xBB\xBF# my film\r\n\r\n   http://192.168.1.5:8096/a.mp4?x=1  \r\nignored", url, err));
    CHECK_EQ(url, std::string("http://192.168.1.5:8096/a.mp4?x=1"));
    // Kodi add-on addresses, other schemes, an address with spaces, nothing: refused with a reason
    CHECK(!localmedia::parseStreamLink("plugin://plugin.video.example/?id=1", url, err) && err == "not an http(s) address");
    CHECK(!localmedia::parseStreamLink("rtsp://cam.example.com/live", url, err) && url.empty());
    CHECK(!localmedia::parseStreamLink("https://a.example.com/my film.mkv", url, err));
    CHECK(!localmedia::parseStreamLink("# only a comment\n\n", url, err) && err == "empty");
    // old Mac line ends (a lone \r) separate lines; a control character inside an address refuses it (found by
    // fuzzing: "https://[S1\r1" used to pass with the \r inside)
    CHECK(localmedia::parseStreamLink("# film\rhttps://cdn.example.com/a.mkv\rignored", url, err));
    CHECK_EQ(url, std::string("https://cdn.example.com/a.mkv"));
    CHECK(localmedia::parseStreamLink("https://[S1\r1", url, err) && url == "https://[S1");
    CHECK(!localmedia::parseStreamLink("https://cdn.example.com/a\x01b.mkv", url, err));
    CHECK(!localmedia::parseStreamLink("https://cdn.example.com/a\x7f.mkv", url, err));
    CHECK(!localmedia::parseStreamLink("", url, err) && err == "empty");

    // listed with the media files; read from disk with a size cap
    std::string base = tempDir("localmedia-strm");
    fs::ensureDir(base);
    fs::writeFileAtomic(fs::join(base, "Film.strm"), "https://cdn.example.com/film.mkv\n");
    fs::writeFileAtomic(fs::join(base, "Big.strm"), std::string(localmedia::MAX_STREAM_LINK_BYTES + 1, '#'));
    fs::writeFileAtomic(fs::join(base, "notes.txt"), "x");
    std::vector<Entry> raw = {{"Film.strm", "", false, 34}, {"notes.txt", "", false, 1}, {"a.mkv", "", false, 1}};
    std::vector<Entry> shown = localmedia::prepare(raw, sampleFormats());
    CHECK(shown.size() == 2 && shown[0].name == "a.mkv" && shown[1].name == "Film.strm");
    CHECK(localmedia::readStreamLink(fs::join(base, "Film.strm"), url, err) && url == "https://cdn.example.com/film.mkv");
    CHECK(!localmedia::readStreamLink(fs::join(base, "Big.strm"), url, err) && err == "too large");
    CHECK(!localmedia::readStreamLink(fs::join(base, "missing.strm"), url, err) && err == "unreadable");
    Root root = {base + "/", false, 0};
    localmedia::Listing l = localmedia::list(root, base, sampleFormats());
    int links = 0;
    for (const auto &e: l.entries) {
        links += localmedia::isStreamLink(e.name);
    }
    CHECK(l.ok && links == 2);   // both .strm files listed (a broken one says so when played)
}
