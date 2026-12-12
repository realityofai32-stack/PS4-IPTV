// NG21: audio processing plans (player/audio_fx.h), audio description tracks, the debrid cache marks, the console fit
// calibrated on the console's measured decoding, and the add-on status clips (app/stream_choice.h).
// The chains themselves are run through FFmpeg 5.0 on the PC by tests/v7-ng21/check_audio.sh.

#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/app/source_info.h"
#include "../../src/app/stream_choice.h"
#include "../../src/i18n/i18n.h"
#include "../../src/iptv/stream_facts.h"
#include "../../src/iptv/stream_quality.h"
#include "../../src/platform/fs.h"
#include "../../src/player/audio_fx.h"
#include "../../src/player/tracks.h"
#include "../../src/storage/settings_store.h"

namespace {
    std::string tempDir(const char *name) {
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        std::string dir = fs::join(base ? base : ".", name);
        fs::ensureDir(dir);
        for (const auto &e: fs::listDir(dir)) {
            fs::removeFile(fs::join(dir, e.name));
        }
        return dir;
    }

    bool contains(const std::string &s, const char *part) {
        return s.find(part) != std::string::npos;
    }
}

TEST(ng21_audio_plan_keeps_the_stereo_path_untouched) {
    audiofx::Options off;
    for (int ch: {0, 1, 2}) {
        audiofx::Plan p = audiofx::plan(ch, off);
        CHECK(p.af.empty() && p.graph.empty() && !p.active() && !p.downmix);   // NG20-FIX2's path: no filter
    }
    // the console test's meter alone measures and changes nothing
    audiofx::Plan m = audiofx::plan(2, off, true);
    CHECK(!m.active() && contains(m.af, "@v7meter:lavfi=[asetnsamples=n=2048:p=0,astats=") && !contains(m.af, "alimiter"));
}

TEST(ng21_audio_plan_surround_is_mpvs_downmix_plus_limiter) {
    audiofx::Options off;
    for (int ch: {3, 6, 8}) {
        audiofx::Plan p = audiofx::plan(ch, off);
        CHECK(p.downmix && p.active() && !p.dialogue && !p.night);
        // libswresample's own default matrix (no clev / slev written: a rounded value would differ from mpv)
        // NG22: regrouped into 1024-sample frames first (the samples themselves unchanged)
        CHECK_EQ(p.graph, std::string("asetnsamples=n=2048:p=0,aresample=ocl=stereo:osf=fltp:rematrix_maxval=1000,"
                                      "alimiter=limit=0.977:attack=5:release=100:level=0"));
        CHECK_EQ(p.af, "@" + std::string(audiofx::label()) + ":lavfi=[" + p.graph + "]");
    }
    audiofx::Options both;
    both.dialogue = both.night = true;
    audiofx::Plan s = audiofx::plan(6, both);
    CHECK(contains(s.graph, "clev=1.189207:slev=0.5") && contains(s.graph, "acompressor=")
          && !contains(s.graph, "stereotools"));
    // the limiter is always last, the compressor before it
    CHECK(s.graph.rfind("alimiter") > s.graph.find("acompressor"));
    CHECK(s.graph.find("level=0") != std::string::npos);   // no automatic make-up gain in the limiter
    // the meter: one stage before the limiter, one after it, in two labelled filters
    audiofx::Plan m = audiofx::plan(6, audiofx::Options(), true);
    CHECK(contains(m.af, "@v7premeter:lavfi=[asetnsamples=n=2048:p=0,aresample=") && contains(m.af, "],@v7meter:lavfi=[alimiter="));
    CHECK(m.active());
}

TEST(ng21_audio_plan_stereo_options) {
    audiofx::Options d;
    d.dialogue = true;
    audiofx::Plan p = audiofx::plan(2, d);
    CHECK(p.active() && !p.downmix && contains(p.graph, "stereotools=mlev=1:slev=0.6,equalizer=f=2000"));
    CHECK(contains(p.graph, "alimiter") && !contains(p.graph, "acompressor"));
    audiofx::Options n;
    n.night = true;
    audiofx::Plan q = audiofx::plan(1, n);
    CHECK(q.active() && q.night && !q.dialogue && contains(q.graph, "aresample=ocl=stereo")
          && contains(q.graph, "acompressor=") && !contains(q.graph, "stereotools"));
}

TEST(ng21_audio_delay_choices) {
    const std::vector<int> &c = audiofx::delayChoices();
    CHECK(c.front() == -500 && c.back() == 500 && c.size() == 41);
    CHECK_EQ(audiofx::clampDelay(0), 0);
    CHECK_EQ(audiofx::clampDelay(80), 75);
    CHECK_EQ(audiofx::clampDelay(-1000), -500);
    CHECK_EQ(audiofx::clampDelay(12), 0);
}

TEST(ng21_audio_settings_roundtrip) {
    std::string dir = tempDir("ng21-audio");
    SettingsStore s(dir);
    CHECK(s.load());
    CHECK(!s.get().dialogueEnhancement && !s.get().nightMode && s.get().audioDelayMs == 0);   // defaults: as before
    s.get().dialogueEnhancement = true;
    s.get().nightMode = true;
    s.get().audioDelayMs = 130;   // not a choice: stored as the nearest one
    CHECK(s.save());
    SettingsStore t(dir);
    CHECK(t.load());
    CHECK(t.get().dialogueEnhancement && t.get().nightMode && t.get().audioDelayMs == 125);
    SettingsStore u(dir);
    CHECK(u.deserialize("{\"version\":2,\"audioDelayMs\":\"x\",\"nightMode\":7}", nullptr));
    CHECK(u.get().audioDelayMs == 0 && !u.get().dialogueEnhancement);
}

TEST(ng21_audio_description_is_never_chosen_automatically) {
    using tracks::Kind;
    using tracks::Track;
    auto audio = [](int id, const char *lang, const char *title, bool def) {
        Track t;
        t.id = id;
        t.kind = Kind::Audio;
        t.lang = lang;
        t.title = title;
        t.isDefault = def;
        return t;
    };
    // the description track first and marked default (it happens): the film's own track plays
    std::vector<Track> list = {audio(1, "eng", "English Audio Description", true), audio(2, "eng", "English", false),
                               audio(3, "tur", "Sesli Betimleme", false), audio(4, "tur", "T\xC3\xBCrk\xC3\xA7" "e", false)};
    CHECK_EQ(tracks::chooseAudio(list, ""), 2);
    CHECK_EQ(tracks::chooseAudio(list, "tr"), 4);
    CHECK(tracks::isDescription(list[0]) && tracks::isDescription(list[2]) && !tracks::isDescription(list[1]));
    CHECK(tracks::isDescription(audio(5, "eng", "English [AD]", false)));
    CHECK(tracks::isDescription(audio(6, "qad", "", false)));
    CHECK(!tracks::isDescription(audio(7, "eng", "ADVENTURE CUT", false)));
    CHECK(!tracks::isDescription(audio(8, "eng", "Dolby Digital 5.1", false)));
    // only description tracks: still something plays
    std::vector<Track> only = {audio(9, "eng", "Descriptive Video", false)};
    CHECK_EQ(tracks::chooseAudio(only, "eng"), 9);
    CHECK(contains(tracks::label(list[0], 1), "English"));
}

TEST(ng21_debrid_cache_marks) {
    using quality::parse;
    // Torrentio / AIOStreams' default formatter
    CHECK_EQ(parse("[RD+] Torrentio\n1080p", "", "").cache, 1);
    CHECK_EQ(parse("[RD download] Torrentio\n1080p", "", "").cache, -1);
    CHECK_EQ(parse("[TB+] Torrentio\n4k", "", "").cache, 1);
    // Comet: [RD⚡] / [RD⬇]
    CHECK_EQ(parse("[RD\xE2\x9A\xA1] Comet 1080P", "", "").cache, 1);
    CHECK_EQ(parse("[RD\xE2\xAC\x87] Comet 1080P", "", "").cache, -1);
    // ⏳ (MediaFusion, AIOStreams' gdrive) and "Not Ready" (prism), "Instant" (torbox)
    CHECK_EQ(parse("[RD\xE2\x8F\xB3] 1080p", "", "").cache, -1);
    CHECK_EQ(parse("AIO", "\xE2\x9D\x8C Not Ready", "").cache, -1);
    CHECK_EQ(parse("AIOStreams (Instant RD)", "", "").cache, 1);
    // nothing said, and a "+" that is not a mark
    CHECK_EQ(parse("Addon\n1080p", "Movie.1080p.WEB-DL", "").cache, 0);
    CHECK_EQ(parse("DD+ 5.1 [x+]", "", "").cache, 0);   // one letter is no service code
    CHECK_EQ(parse("[DDP5.1+]", "", "").cache, 0);
    // a description saying "download" is no mark (only the name's "[XX download]")
    CHECK_EQ(parse("Addon", "Direct download link", "").cache, 0);
}

TEST(ng21_not_cached_ranks_below_every_cached_stream) {
    std::vector<quality::Advertised> list = {quality::parse("[RD download] T\n1080p", "Movie.1080p.BluRay.x264", ""),
                                             quality::parse("[RD+] T\n720p", "Movie.720p.WEB.x264", ""),
                                             quality::parse("[RD+] T\n480p", "Movie.480p.x264", "")};
    quality::RankOptions o;
    std::vector<size_t> order = quality::rank(list, o);
    CHECK(order[0] == 1 && order[1] == 2 && order[2] == 0);
    // all not cached: their own order stays
    std::vector<quality::Advertised> none = {quality::parse("[RD download] T\n720p", "", ""),
                                             quality::parse("[RD download] T\n1080p", "", "")};
    CHECK_EQ(quality::rank(none, o)[0], (size_t) 1);
}

TEST(ng21_console_fit_follows_measured_decoding) {
    using quality::Fit;
    auto fit = [](const char *name) { return quality::ps4Fit(quality::parse(name, "", "")); };
    CHECK(fit("1080p x264") == Fit::Good);                       // hardware
    CHECK(fit("1080p HEVC") == Fit::Demanding);                  // 62 / 24 = 2.6
    CHECK(fit("1080p HEVC 10bit HDR10") == Fit::Demanding);      // 56 / 24 = 2.3; colours on the GPU since NG20
    CHECK(fit("1080p HDR") == Fit::Demanding);                   // HDR without a codec: HEVC 10-bit
    CHECK(fit("1080p HLG") == Fit::Demanding);
    CHECK(fit("720p x265 10bit") == Fit::Demanding);
    CHECK(fit("1080p HEVC 10bit 50fps") == Fit::Uncertain);      // 56 / 50 = 1.1
    CHECK(fit("1080p HEVC 60fps") == Fit::Uncertain);            // 62 / 60 = 1.0
    CHECK(fit("1440p HEVC 10bit") == Fit::Uncertain);            // 56 / 42.7 = 1.3
    CHECK(fit("1440p HEVC 10bit 60fps") == Fit::Unlikely);
    CHECK(fit("2160p x264") == Fit::Unlikely);
    CHECK(fit("4K HEVC HDR") == Fit::Unlikely);
    CHECK(fit("1080p H264 Hi10P") == Fit::Demanding);            // software High 10 (play-high10)
    CHECK(fit("1080p AV1") == Fit::Unsupported);
    // Dolby Vision: alone (profile 5) the colours are wrong; with an HDR10 base it plays as HDR10
    CHECK(fit("1080p DV HEVC") == Fit::Unlikely);
    CHECK(fit("1080p DV HDR10 HEVC") == Fit::Demanding);
    CHECK(fit("1080p") == Fit::Good && fit("") == Fit::Good);
    CHECK(quality::softwareHeadroom(quality::parse("1080p x264", "", "")) == 0);
    // HLS variants: HDR / Main 10 up to 1080p30 now play; above 30 a second and Dolby Vision do not
    streamfacts::HlsVariant v;
    v.width = 1920;
    v.height = 1080;
    v.codecs = "hvc1.2.4.l123.b0,mp4a.40.2";
    v.range = "PQ";
    v.fps = 23.976;
    CHECK_EQ(streamfacts::variantFit(v), 1);
    v.fps = 50;
    CHECK_EQ(streamfacts::variantFit(v), 0);
    v.fps = 25;
    v.range = "HLG";
    CHECK_EQ(streamfacts::variantFit(v), 1);
    v.codecs = "dvh1.05.06";
    v.range = "PQ";
    CHECK_EQ(streamfacts::variantFit(v), 0);
    v.codecs = "avc1.640028";
    v.range = "SDR";
    v.fps = 50;
    CHECK_EQ(streamfacts::variantFit(v), 2);
}

TEST(ng21_status_clips) {
    streamfacts::Check c;
    c.state = streamfacts::Check::State::Available;
    c.size = 450 * 1024;   // Torrentio's downloading clip is a few hundred kB
    CHECK(streamchoice::statusClipSize(c));
    c.size = 700LL * 1024 * 1024;
    CHECK(!streamchoice::statusClipSize(c));
    c.size = 0;
    CHECK(!streamchoice::statusClipSize(c));   // size not known
    c.size = 1000;
    c.hls = true;
    CHECK(!streamchoice::statusClipSize(c));   // a playlist's size says nothing
    // by length: a film of 2 h that lasts 30 s; an unknown runtime only below 45 s
    CHECK(streamchoice::statusClipLength(30, 7200));
    CHECK(streamchoice::statusClipLength(80, 1500));
    CHECK(!streamchoice::statusClipLength(80, 0));
    CHECK(streamchoice::statusClipLength(20, 0));
    CHECK(!streamchoice::statusClipLength(0, 7200));      // not known yet
    CHECK(!streamchoice::statusClipLength(300, 7200));
    CHECK(!streamchoice::statusClipLength(60, 300));      // a 5-minute title may be a minute long
}

TEST(ng21_status_clip_and_not_cached_in_the_order_and_the_list) {
    i18n::setLanguage(i18n::Language::English);
    std::vector<sources::StreamOption> options(3);
    options[0].url = "http://a/1";
    options[0].name = "[RD+] T\n1080p";
    options[0].description = "Movie.1080p.BluRay.x264";
    options[1].url = "http://a/2";
    options[1].name = "[RD+] T\n720p";
    options[1].description = "Movie.720p.WEB.x264";
    options[2].url = "http://a/3";
    options[2].name = "[RD download] T\n1080p";
    std::map<std::string, streamfacts::Check> checks;
    streamfacts::Check clip;
    clip.state = streamfacts::Check::State::Available;
    clip.size = 300 * 1024;   // the first one turned out to be a status clip
    checks[options[0].url] = clip;
    streamchoice::Context ctx;
    ctx.checks = &checks;
    std::vector<size_t> order = streamchoice::order(options, ctx);
    CHECK(order[0] == 1 && order[1] == 2 && order[2] == 0);
    sourceinfo::Info a = sourceinfo::describe(options[0], ctx, nullptr, false);
    CHECK(a.problem && contains(a.status, "status clip"));
    sourceinfo::Info b = sourceinfo::describe(options[1], ctx, nullptr, false);
    CHECK(!b.problem && contains(b.status, "Cached"));
    sourceinfo::Info c = sourceinfo::describe(options[2], ctx, nullptr, false);
    CHECK(c.problem && contains(c.status, "Not cached"));
    // Dolby Vision alone: not "too heavy", wrong colours
    sources::StreamOption dv;
    dv.url = "http://a/4";
    dv.name = "1080p DV";
    dv.description = "Movie.1080p.WEB-DL.DV.H.265";
    CHECK(contains(sourceinfo::describe(dv, ctx, nullptr, false).status, "Dolby Vision only"));
}
