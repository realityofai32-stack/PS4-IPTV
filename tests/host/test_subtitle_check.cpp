// NG25: the subtitle check after a film stopped (src/player/subtitle_check.h): when it runs, what it keeps, and the
// record read back by the next playback.

#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

#include "check.h"
#include "mkv_test_writer.h"
#include "../../src/platform/fs.h"
#include "../../src/player/subtitle_check.h"
#include "../../src/player/subtitle_files.h"

using namespace mkvtest;

namespace {

    // a new folder below PS4IPTV_TEST_TMP (scripts/test-host.sh), else the current one
    std::string tempDir() {
        static int n = 0;
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        const std::string dir = fs::join(base && *base ? base : ".", "subcheck-" + std::to_string(++n));
        for (const auto &e: fs::listDir(dir)) {
            fs::removeFile(fs::join(dir, e.name));   // a run before this one
        }
        fs::ensureDir(dir);
        return dir;
    }

    mkvscan::Limits limits() {
        mkvscan::Limits l;
        l.headBytes = 64 * 1024;
        l.windowBytes = 1024 * 1024;
        l.windows = 4;
        l.sampleBytes = 8u * 1024 * 1024;
        l.collectBytes = 4u * 1024 * 1024;
        l.maxReads = 64;
        return l;
    }

    void removeAll(const std::string &dir) {
        for (const auto &e: fs::listDir(dir)) {
            fs::removeFile(fs::join(dir, e.name));
        }
    }
}

TEST(subcheck_runs_only_for_a_shown_matroska_track_without_text) {
    subcheck::Watch quiet{3, "tur", "subrip", 75, 0};
    subcheck::Watch talking{3, "tur", "subrip", 300, 40};
    subcheck::Watch brief{3, "tur", "subrip", 20, 0};
    CHECK(subcheck::worthChecking({quiet}, "mkv"));
    CHECK(subcheck::worthChecking({quiet}, "matroska,webm"));
    CHECK(subcheck::worthChecking({talking, {4, "eng", "subrip", 61, 0}}, "mkv"));
    CHECK(!subcheck::worthChecking({talking}, "mkv"));
    CHECK(!subcheck::worthChecking({brief}, "mkv"));
    CHECK(!subcheck::worthChecking({quiet}, "mp4"));
    CHECK(!subcheck::worthChecking({quiet}, "hls"));
    CHECK(!subcheck::worthChecking({}, "mkv"));
}

TEST(subcheck_keeps_the_rescued_text_and_its_verdicts) {
    const std::string dir = tempDir();
    CHECK(!dir.empty());
    Film f;
    f.layout = Layout::AtEnd;
    const Made m = make(f);
    Memory src(m.bytes);
    const std::string k = subcheck::key("profile-1|movie|80105");
    CHECK_EQ(k.size(), (size_t) 16);
    CHECK(subcheck::due(dir, k, 1000));
    bool stopped = true;
    const subcheck::Record r = subcheck::check(src, limits(), nullptr, dir, k, 1000, stopped);
    CHECK(!stopped);
    CHECK(r.matroska && r.error.empty());
    CHECK_EQ(r.tracks.size(), (size_t) 2);
    CHECK(!subcheck::due(dir, k, 1000 + 365 * 86400));   // a scan that ran is never repeated
    subcheck::Record back;
    CHECK(subcheck::load(dir, k, back));
    CHECK_EQ(back.tracks.size(), (size_t) 2);
    if (back.tracks.size() == 2) {
        const subcheck::TrackRecord *tur = subcheck::find(back, 3);
        CHECK(tur != nullptr);
        if (tur) {
            CHECK_EQ(tur->where, std::string("AT THE END"));
            CHECK(subcheck::broken(tur->where));
            CHECK_EQ(tur->file, k + "-3.srt");
            CHECK_EQ(tur->lines, (size_t) m.turLines);
            CHECK_EQ(tur->lang, std::string("tur"));
            std::string text;
            CHECK(fs::readFile(fs::join(dir, tur->file), text, 1 << 20));
            CHECK(text.find(turText(0)) != std::string::npos);
        }
    }
    // the log line in the record names no address and holds no text
    CHECK(back.summary.find("Satır") == std::string::npos);
    removeAll(dir);
}

TEST(subcheck_verdicts_that_hide_a_track) {
    CHECK(!subcheck::broken("IN PLACE"));
    CHECK(!subcheck::broken("NOT FOUND"));
    CHECK(!subcheck::broken("NOT MET"));
    CHECK(!subcheck::broken("UNREADABLE"));
    CHECK(!subcheck::broken(""));
    for (const char *w: {"AT THE START", "AT THE END", "AWAY FROM ITS TIME", "EMPTY", "UNDECLARED"}) {
        CHECK(subcheck::broken(w));
    }
}

TEST(subcheck_failed_and_stopped_checks) {
    const std::string dir = tempDir();
    Film f;
    const Made m = make(f);
    {
        // stopped (a stream opened): nothing written, still due
        Memory src(m.bytes);
        bool stopped = false;
        int asked = 0;
        subcheck::check(src, limits(), [&] { return ++asked > 1; }, dir, "00000000000000aa", 5000, stopped);
        CHECK(stopped);
        CHECK(subcheck::due(dir, "00000000000000aa", 5000));
        CHECK(fs::listDir(dir).empty());
    }
    {
        // refused by the server: kept, tried again after a day
        Memory src(m.bytes);
        src.failAfter = 0;
        bool stopped = true;
        const subcheck::Record r = subcheck::check(src, limits(), nullptr, dir, "00000000000000bb", 5000, stopped);
        CHECK(!stopped);
        CHECK_EQ(r.error, std::string("HTTP 403"));
        CHECK(!subcheck::due(dir, "00000000000000bb", 5000 + 3600));
        CHECK(subcheck::due(dir, "00000000000000bb", 5000 + subcheck::RETRY_FAILED_SECONDS));
    }
    removeAll(dir);
}

TEST(subcheck_record_files_are_bounded_and_checked) {
    const std::string dir = tempDir();
    // three records with a rescued file each, one stray file without a record, and a file of someone else's
    for (int i = 0; i < 3; i++) {
        char k[17];
        snprintf(k, sizeof(k), "%016x", i + 1);
        subcheck::Record r;
        r.checkedAt = i;
        subcheck::TrackRecord t;
        t.number = 3;
        t.where = "AT THE END";
        t.file = std::string(k) + "-3.srt";
        r.tracks.push_back(t);
        fs::writeFileReplace(fs::join(dir, std::string(k) + ".json"), subcheck::toJson(r));
        fs::writeFileReplace(fs::join(dir, t.file), "1\n00:00:01,000 --> 00:00:02,000\nx\n");
    }
    fs::writeFileReplace(fs::join(dir, "00000000000000ff-4.srt"), "stray");
    fs::writeFileReplace(fs::join(dir, "notes.txt"), "kept");
    subcheck::trim(dir, 2);   // the oldest record goes (same second here: the lower name)
    CHECK(!fs::exists(fs::join(dir, "0000000000000001.json")));
    CHECK(!fs::exists(fs::join(dir, "0000000000000001-3.srt")));
    CHECK(fs::exists(fs::join(dir, "0000000000000002.json")));
    CHECK(fs::exists(fs::join(dir, "0000000000000003-3.srt")));
    CHECK(!fs::exists(fs::join(dir, "00000000000000ff-4.srt")));
    CHECK(fs::exists(fs::join(dir, "notes.txt")));
    // a record naming a file this module never makes: the name is dropped
    subcheck::Record r;
    subcheck::TrackRecord t;
    t.number = 3;
    t.file = "../../settings.json";
    r.tracks.push_back(t);
    subcheck::Record back;
    CHECK(subcheck::fromJson(subcheck::toJson(r), back));
    CHECK(back.tracks.size() == 1 && back.tracks[0].file.empty());
    CHECK(!subcheck::fromJson("{\"version\": 2}", back));
    CHECK(!subcheck::fromJson("not json", back));
    removeAll(dir);
}

TEST(subcheck_usb_subtitle_files_are_listed_newest_first) {
    const std::string a = tempDir() + "/";
    const std::string b = tempDir() + "/";
    fs::ensureDir(a + "Subtitles");
    fs::ensureDir(a + "Movies");
    fs::writeFileReplace(a + "Film.2019.tr.srt", "1\n00:00:01,000 --> 00:00:02,000\nx\n");
    fs::writeFileReplace(a + "Subtitles/Film.en.forced.ass", "[Script Info]\n");
    fs::writeFileReplace(a + "Movies/elsewhere.srt", "not listed: another folder");
    fs::writeFileReplace(a + "._Film.2019.tr.srt", "macOS leftovers");
    fs::writeFileReplace(a + "Film.mkv", "a film");
    fs::writeFileReplace(a + "pics.idx", "# VobSub index file, v7");
    fs::writeFileReplace(a + "pics.sub", "binary pictures");
    fs::writeFileReplace(b + "Other.srt", "1\n00:00:01,000 --> 00:00:02,000\ny\n");
    const auto found = subfiles::onDrives({a, b}, {1, 3}, 10);
    std::set<std::string> names;
    for (const auto &f: found) {
        names.insert(f.name);
    }
    CHECK_EQ(found.size(), (size_t) 4);
    CHECK(names.count("Film.2019.tr.srt") && names.count("Film.en.forced.ass") && names.count("pics.idx")
          && names.count("Other.srt"));
    for (size_t i = 1; i < found.size(); i++) {
        CHECK(found[i - 1].mtime >= found[i].mtime);
    }
    for (const auto &f: found) {
        if (f.name == "Film.2019.tr.srt") {
            CHECK_EQ(f.lang, std::string("tur"));
            CHECK_EQ(f.drive, 1);
            CHECK_EQ(f.path, a + "Film.2019.tr.srt");
        }
        if (f.name == "Film.en.forced.ass") CHECK_EQ(f.lang, std::string("eng"));
        if (f.name == "Other.srt") {
            CHECK_EQ(f.drive, 3);
            CHECK(f.lang.empty());
        }
    }
    CHECK_EQ(subfiles::onDrives({a, b}, {1, 3}, 2).size(), (size_t) 2);
    CHECK(subfiles::onDrives({"/nonexistent-v7-drive/"}, {1}, 10).empty());
    CHECK_EQ(subfiles::languageOfName("Movie.Turkish.srt"), std::string("tur"));
    CHECK(subfiles::languageOfName("tr.srt").empty());   // the name itself is not a tag
    CHECK(subfiles::languageOfName("Movie.1080p.srt").empty());
}
