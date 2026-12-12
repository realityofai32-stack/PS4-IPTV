// NG25: the Matroska subtitle scan (src/media/mkv_subscan.h) on films made here, in each layout V7 met or can meet:
// text in place, before the film, after it, under undeclared track numbers, missing; SimpleBlock / BlockGroup, Cues
// with and without the subtitle tracks, ASS, header stripping; and the scan's bounds (reads, cancel).

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "mkv_test_writer.h"
#include "../../src/media/mkv_subscan.h"

using namespace mkvtest;

namespace {

    mkvscan::Limits small() {
        mkvscan::Limits l;
        l.headBytes = 64 * 1024;
        l.cuesBytes = 1024 * 1024;
        l.windowBytes = 1024 * 1024;   // a 5 s cluster is 400 KB: about 12 s of film a place
        l.windows = 4;
        l.sampleBytes = 8u * 1024 * 1024;
        l.collectBytes = 4u * 1024 * 1024;
        l.maxReads = 64;
        return l;
    }

    mkvscan::Result scanFilm(const Film &f, Made &m, const mkvscan::Limits &l = small()) {
        m = make(f);
        Memory src(m.bytes);
        return mkvscan::scan(src, l, nullptr);
    }
}

TEST(mkvscan_in_place_text_is_found_where_its_time_is) {
    for (int groups = 0; groups < 2; groups++) {
        for (int cues = 0; cues < 2; cues++) {
            Film f;
            f.groups = groups != 0;
            f.subCues = cues != 0;
            Made m;
            const mkvscan::Result r = scanFilm(f, m);
            CHECK(r.matroska && r.error.empty());
            CHECK_EQ(r.tracks.size(), (size_t) 2);
            if (r.tracks.size() != 2) continue;
            CHECK_EQ(r.tracks[0].number, 3);
            CHECK_EQ(r.tracks[0].order, 0);
            CHECK_EQ(r.tracks[0].lang, std::string("tur"));
            CHECK_EQ(r.tracks[0].name, std::string("Türkçe"));
            CHECK(r.tracks[0].where == mkvscan::Where::InPlace);
            CHECK(r.tracks[1].where == mkvscan::Where::InPlace);
            CHECK(r.tracks[0].met > 0 && r.tracks[1].met > 0);
            CHECK(!r.tracks[0].complete && r.tracks[0].lines.empty());   // nothing to rescue
            CHECK_EQ(r.tracks[0].cueEntries, (uint64_t) (cues ? m.turLines : 0));
            CHECK(r.undeclared.empty());
            CHECK(r.bytesRead < m.bytes.size() / 2);   // bounded: a few windows, not the film
        }
    }
}

TEST(mkvscan_text_before_the_film_is_collected_whole) {
    for (int groups = 0; groups < 2; groups++) {
        for (int cues = 0; cues < 2; cues++) {
            Film f;
            f.layout = Layout::AtStart;
            f.groups = groups != 0;
            f.subCues = cues != 0;
            Made m;
            const mkvscan::Result r = scanFilm(f, m);
            CHECK_EQ(r.tracks.size(), (size_t) 2);
            if (r.tracks.size() != 2) continue;
            for (int k = 0; k < 2; k++) {
                const mkvscan::Track &t = r.tracks[(size_t) k];
                CHECK(t.where == mkvscan::Where::AtStart);
                CHECK(t.complete);
                CHECK_EQ(t.lines.size(), (size_t) (k == 0 ? m.turLines : m.engLines));
            }
            const mkvscan::Track &t = r.tracks[0];
            if (t.lines.size() < 2) continue;
            CHECK_EQ(t.lines[0].text, turText(0));
            CHECK(t.lines[0].start > 6.99 && t.lines[0].start < 7.01);
            CHECK(t.lines.back().text == turText(m.turLines - 1));
            CHECK(groups ? t.lines[0].end > 9.49 && t.lines[0].end < 9.51 : t.lines[0].end < 0);
            std::string ext;
            const std::string srt = mkvscan::subtitleFile(t, ext);
            CHECK_EQ(ext, std::string("srt"));
            CHECK(srt.rfind("1\n00:00:07,000 --> 00:00:0", 0) == 0);
            CHECK(srt.find(turText(1)) != std::string::npos);
            // without a duration: the reading time (1 + chars / 17, 1.5 - 7 s), never past the next line
            CHECK(srt.find(groups ? "00:00:07,000 --> 00:00:09,500" : "00:00:07,000 --> 00:00:08,") != std::string::npos);
            // no text in the log line
            CHECK(r.summary().find("Satır") == std::string::npos);
            CHECK(r.summary().find("AT THE START") != std::string::npos);
        }
    }
}

TEST(mkvscan_text_after_the_film_is_collected_whole) {
    Film f;
    f.layout = Layout::AtEnd;
    Made m;
    const mkvscan::Result r = scanFilm(f, m);
    CHECK_EQ(r.tracks.size(), (size_t) 2);
    if (r.tracks.size() != 2) return;
    CHECK(r.tracks[0].where == mkvscan::Where::AtEnd);
    CHECK(r.tracks[1].where == mkvscan::Where::AtEnd);
    CHECK(r.tracks[0].complete && r.tracks[1].complete);
    CHECK_EQ(r.tracks[0].lines.size(), (size_t) m.turLines);
    CHECK_EQ(r.tracks[1].lines.size(), (size_t) m.engLines);
    // a longer film: the text's run is longer than one window; still whole (read back from the end)
    Film g = f;
    g.seconds = 3000;
    g.videoBytes = 8000;
    Made n;
    const mkvscan::Result s = scanFilm(g, n);
    CHECK(s.tracks.size() == 2 && s.tracks[0].where == mkvscan::Where::AtEnd && s.tracks[0].complete);
    if (!s.tracks.empty()) CHECK_EQ(s.tracks[0].lines.size(), (size_t) n.turLines);
}

TEST(mkvscan_missing_and_undeclared_text_are_told_apart) {
    Film f;
    f.layout = Layout::Empty;
    f.subCues = false;
    Made m = make(f);
    mkvscan::Result r;
    // no subtitle Cues and too little of the film read to call it empty (no extra places): "not found"
    {
        Memory src(m.bytes);
        mkvscan::Limits l = small();
        l.sampleBytes = 0;
        r = mkvscan::scan(src, l, nullptr);
        CHECK(r.filmSecondsRead < 150);
        CHECK(r.tracks.size() == 2 && r.tracks[0].where == mkvscan::Where::NotFound);
        CHECK(r.summary().find("NOT FOUND") != std::string::npos);
    }
    // more places (a sample budget of a third of this 46 MB film), until a quarter of the film was read: empty
    {
        Memory src(m.bytes);
        mkvscan::Limits l = small();
        l.sampleBytes = 16u * 1024 * 1024;
        r = mkvscan::scan(src, l, nullptr);
        CHECK(r.filmSecondsRead >= 150);
        CHECK(r.tracks.size() == 2 && r.tracks[0].where == mkvscan::Where::Empty);
        CHECK(r.summary().find("EMPTY") != std::string::npos);
    }
    // the Cues index the Turkish track and list none of the English one: the English one is empty at once
    {
        Film h;
        h.noEnglish = true;
        Made k;
        const mkvscan::Result q = scanFilm(h, k);
        CHECK(q.cuesIndexSubtitles);
        CHECK(q.tracks.size() == 2 && q.tracks[0].where == mkvscan::Where::InPlace
              && q.tracks[1].where == mkvscan::Where::Empty);
        CHECK(q.filmSecondsRead < 150);
    }

    Film g;
    g.layout = Layout::Undeclared;
    Made n;
    r = scanFilm(g, n);
    CHECK(r.tracks.size() == 2 && r.tracks[0].where == mkvscan::Where::Undeclared);
    CHECK(r.undeclared.count(7) == 1 && r.undeclared.count(8) == 1);
    CHECK(r.summary().find("undeclared track numbers: 7 x") != std::string::npos);
    std::string ext;
    CHECK(mkvscan::subtitleFile(r.tracks[0], ext).empty());
}

TEST(mkvscan_ass_and_header_stripping_are_written_as_files) {
    Film f;
    f.layout = Layout::AtStart;
    f.ass = true;
    Made m;
    mkvscan::Result r = scanFilm(f, m);
    CHECK(r.tracks.size() == 2 && r.tracks[0].complete);
    if (r.tracks.empty()) return;
    std::string ext;
    const std::string ass = mkvscan::subtitleFile(r.tracks[0], ext);
    CHECK_EQ(ext, std::string("ass"));
    CHECK(ass.find("[V4+ Styles]") != std::string::npos);
    CHECK(ass.find("Dialogue: 0,0:00:07.00,0:00:09.50,Default,,0,0,0,," + turText(0) + "\n") != std::string::npos);

    Film g;
    g.layout = Layout::AtStart;
    g.stripped = true;
    Made n;
    r = scanFilm(g, n);
    CHECK(r.tracks.size() == 2 && r.tracks[0].complete);
    if (!r.tracks.empty() && !r.tracks[0].lines.empty()) {
        CHECK_EQ(r.tracks[0].lines[0].text, turText(0));   // "Sa" given back
    }
}

TEST(mkvscan_stays_within_its_reads_and_stops_when_asked) {
    Film f;
    f.layout = Layout::AtStart;
    Made m = make(f);
    {
        Memory src(m.bytes);
        mkvscan::Limits l = small();
        l.maxReads = 3;
        const mkvscan::Result r = mkvscan::scan(src, l, nullptr);
        CHECK(src.reads <= 3);
        CHECK(r.truncated);
        for (const auto &t: r.tracks) CHECK(!t.complete || !t.lines.empty());
    }
    {
        Memory src(m.bytes);
        int asked = 0;
        const mkvscan::Result r = mkvscan::scan(src, small(), [&] { return ++asked > 2; });
        CHECK(src.reads <= 2);
        CHECK_EQ(r.error, std::string("stopped"));
        for (const auto &t: r.tracks) CHECK(!t.complete);
    }
    {
        Memory src(m.bytes);
        src.failAfter = 1;
        const mkvscan::Result r = mkvscan::scan(src, small(), nullptr);
        CHECK_EQ(r.error, std::string("HTTP 403"));
        for (const auto &t: r.tracks) CHECK(!t.complete);
    }
    {
        const std::string junk = "<html>not a film</html>";
        Memory src(junk);
        const mkvscan::Result r = mkvscan::scan(src, small(), nullptr);
        CHECK(!r.matroska && !r.error.empty() && r.tracks.empty());
    }
}

TEST(mkvscan_reading_time_matches_the_players) {
    CHECK(mkvscan::readingSeconds("") == 1.5);
    CHECK(mkvscan::readingSeconds(std::string(170, 'a')) == 7.0);
    const double t = mkvscan::readingSeconds(std::string(34, 'a'));
    CHECK(t > 2.99 && t < 3.01);
    CHECK(mkvscan::readingSeconds("ğğğ") == mkvscan::readingSeconds("aaa"));   // characters, not bytes
}
