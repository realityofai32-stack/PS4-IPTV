// NG28-FIX1: the film pull clock (src/player/enhance/pull_clock.h), drops told apart after a wait for the processing
// (enhance::Control), and the Home source selector's model (src/app/source_switch.h).

#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "../../src/player/enhance/pipeline.h"
#include "../../src/player/enhance/pull_clock.h"

using enhance::PullClock;

namespace {
    constexpr double P = 1001.0 / 60000.0;   // one picture at 59.94 a second

    // mpv asks for picture k (pts k * P) at base + k * P + jitter; every one is ready
    void steady(PullClock &c, int from, int count, double base, double jitter = 0) {
        for (int k = from; k < from + count; k++) {
            const double pts = k * P;
            c.onTime(pts, base + pts + ((k % 3) - 1) * jitter);
            c.pulled(pts);
        }
    }
}

TEST(pull_clock_gives_no_deadline_before_it_has_seen_enough_pictures) {
    PullClock c;
    CHECK(std::isnan(c.deadline(1.0)));
    steady(c, 0, PullClock::WARM - 1, 100);
    CHECK(!c.known());
    CHECK(std::isnan(c.deadline(1.0)));
    steady(c, PullClock::WARM - 1, 1, 100);
    CHECK(c.known());
    CHECK(std::isfinite(c.deadline(1.0)));
}

TEST(pull_clock_deadline_is_the_earliest_ask_plus_one_and_a_half_periods) {
    PullClock c;
    steady(c, 0, 60, 100, 0.002);   // asked within +-2 ms of a steady distance
    CHECK(std::fabs(c.outputPeriod() - P) < 1e-6);
    const double pts = 61 * P;
    const double due = c.deadline(pts);
    // the earliest of the asks was 2 ms early
    CHECK(std::fabs(due - (100 + pts - 0.002 + 1.5 * P)) < 1e-6);
    CHECK(std::fabs(c.allowance() - 1.5 * P) < 1e-9);
}

TEST(pull_clock_allowance_never_falls_under_its_minimum) {
    PullClock c;
    for (int k = 0; k < 20; k++) {   // 240 pictures a second: 4.2 ms apart
        c.onTime(k / 240.0, 5 + k / 240.0);
        c.pulled(k / 240.0);
    }
    CHECK(std::fabs(c.allowance() - PullClock::MIN_ALLOWANCE) < 1e-9);
}

TEST(pull_clock_starts_again_after_a_pause) {
    PullClock c;
    steady(c, 0, 30, 100);
    CHECK(c.known());
    // a pause of 3 s: the next picture is asked for 3 s later than the steady distance says
    c.onTime(30 * P, 103 + 30 * P);
    c.pulled(30 * P);
    CHECK(!c.known());   // waits as before until the clock is known again
    steady(c, 31, PullClock::WARM, 103);
    CHECK(c.known());
    const double due = c.deadline(40 * P);
    CHECK(std::fabs(due - (103 + 40 * P + 1.5 * P)) < 1e-6);
}

TEST(pull_clock_keeps_its_deadline_when_no_picture_is_on_time) {
    // overload: every picture comes late, so no new on-time sample arrives; the deadline must stay (not grow
    // without limit, not disappear)
    PullClock c;
    steady(c, 0, 20, 50);
    const double before = c.deadline(100 * P);
    for (int k = 20; k < 300; k++) {
        c.pulled(k * P);   // shown (replaced at its time), never on time
    }
    CHECK(c.known());
    CHECK(std::fabs(c.deadline(100 * P) - before) < 1e-9);
}

TEST(pull_clock_ignores_gaps_and_bad_times_for_the_period) {
    PullClock c;
    steady(c, 0, 20, 10);
    c.pulled(20 * P + 5);   // a jump of seconds (a cut in the timestamps): not a period
    c.pulled(NAN);
    c.onTime(NAN, 11);
    c.onTime(1, NAN);
    CHECK(std::fabs(c.outputPeriod() - P) < 1e-6);
    c.reset();
    CHECK(!c.known());
    CHECK(c.outputPeriod() == 0);
}

TEST(pull_clock_window_forgets_old_early_asks) {
    PullClock c;
    // early asks (5 ms) for a while, then a steady distance for longer than the window
    for (int k = 0; k < 20; k++) {
        c.onTime(k * P, 200 + k * P - 0.005);
    }
    steady(c, 20, (int) (PullClock::WINDOW / P) + 30, 200);
    const double due = c.deadline(500 * P);
    CHECK(std::fabs(due - (200 + 500 * P + 1.5 * P)) < 1e-6);
}

TEST(control_tells_drops_after_a_wait_apart) {
    auto &control = enhance::Control::get();
    control.newVideo();
    const auto session = control.beginSession(enhance::Idle::None, 4);
    control.addDropped(3, 10.0);          // no wait yet
    control.noteWait(20.0);
    control.addDropped(2, 20.6);          // within DROP_AFTER_WAIT
    control.addDropped(4, 21.5);          // later than that
    control.addDropped(1);                // no time given: never attributed
    const enhance::Stats s = control.stats();
    CHECK_EQ(s.drops, 10ULL);
    CHECK_EQ(s.dropsAfterWait, 2ULL);
    control.endSession(session);
    control.newVideo();                   // a new file forgets the wait
    const auto next = control.beginSession(enhance::Idle::None, 4);
    control.addDropped(5, 20.7);
    CHECK_EQ(control.stats().drops, 5ULL);
    CHECK_EQ(control.stats().dropsAfterWait, 0ULL);
    control.endSession(next);
}

// ---------------------------------------------------------------------------------------------------- source selector
#include "../../src/app/source_switch.h"

namespace {
    iptv::Profile profile(const std::string &id, iptv::SourceType type, const std::string &name,
                          const std::string &role = "", const std::string &key = "") {
        iptv::Profile p;
        p.id = id;
        p.type = type;
        p.name = name;
        p.addonRole = role;
        p.password = key;
        return p;
    }
}

TEST(source_switch_lists_sources_but_never_single_or_helper_addons) {
    using T = iptv::SourceType;
    std::vector<iptv::Profile> saved = {
        profile("x", T::Xtream, "Ev"),
        profile("subs", T::Stremio, "OpenSubtitles", iptv::ADDON_ROLE_SUBTITLES),
        profile("m", T::M3u, "Spor Listesi"),
        profile("s", T::Stremio, "Stremio", iptv::ADDON_ROLE_COLLECTION, "session-key"),
        profile("lone", T::Stremio, "Old add-on"),                       // a single add-on saved by an old build
        profile("str", T::Stremio, "Streams", iptv::ADDON_ROLE_STREAMS),
        profile("k", T::Stalker, "Portal"),
        profile("j", T::Jellyfin, "Medya Sunucum"),
    };
    const auto list = sourceswitch::entries(saved, "s");
    CHECK_EQ(list.size(), (size_t) 5);
    const char *ids[] = {"x", "m", "s", "k", "j"};
    for (size_t i = 0; i < list.size(); i++) {
        CHECK_EQ(list[i].id, std::string(ids[i]));
    }
    CHECK(list[2].active && list[2].stremio && list[2].signedIn);
    CHECK(!list[0].active && !list[0].stremio);
    CHECK_EQ(sourceswitch::activeIndex(list), 2);
    CHECK(!sourceswitch::listed(saved[1]));
    CHECK(!sourceswitch::listed(saved[4]));
    CHECK(!sourceswitch::listed(saved[5]));
}

TEST(source_switch_active_index_without_an_active_source_is_the_first) {
    std::vector<iptv::Profile> saved = {profile("a", iptv::SourceType::Xtream, "A"), profile("b", iptv::SourceType::M3u, "B")};
    CHECK_EQ(sourceswitch::activeIndex(sourceswitch::entries(saved, "")), 0);
    CHECK_EQ(sourceswitch::activeIndex(sourceswitch::entries(saved, "gone")), 0);
    CHECK(sourceswitch::entries({}, "a").empty());
}

TEST(source_switch_choose_stays_switches_or_finds_the_source_gone) {
    std::vector<iptv::Profile> saved = {profile("a", iptv::SourceType::Xtream, "A"), profile("b", iptv::SourceType::M3u, "B")};
    const auto list = sourceswitch::entries(saved, "a");
    CHECK(sourceswitch::choose(list, "a", "a") == sourceswitch::Action::Stay);
    CHECK(sourceswitch::choose(list, "a", "b") == sourceswitch::Action::Switch);
    CHECK(sourceswitch::choose(list, "a", "deleted") == sourceswitch::Action::Gone);
}

TEST(source_switch_initials) {
    CHECK_EQ(sourceswitch::initials("Ev"), std::string("E"));
    CHECK_EQ(sourceswitch::initials("Açık Filmler"), std::string("AF"));
    CHECK_EQ(sourceswitch::initials("my-iptv 2"), std::string("MI"));
    CHECK_EQ(sourceswitch::initials("  şehir  ışık  tv "), std::string("\xC5\x9EI"));   // ŞI
    CHECK_EQ(sourceswitch::initials("ğece çizgi"), std::string("\xC4\x9E\xC3\x87"));   // ĞÇ
    CHECK_EQ(sourceswitch::initials("4K Filmler"), std::string("4F"));
    CHECK_EQ(sourceswitch::initials("Медиа сервер"), std::string("\xD0\x9C\xD0\xA1"));   // МС
    CHECK_EQ(sourceswitch::initials("★ ★"), std::string("?"));
    CHECK_EQ(sourceswitch::initials(""), std::string("?"));
}

TEST(source_switch_short_name_cuts_whole_characters) {
    CHECK_EQ(sourceswitch::shortName("Ev", 14), std::string("Ev"));
    CHECK_EQ(sourceswitch::shortName("Çok uzun bir kaynak adı", 10), std::string("Çok uzun\xE2\x80\xA6"));
    CHECK_EQ(sourceswitch::shortName("abcdefghij", 10), std::string("abcdefghij"));
    CHECK_EQ(sourceswitch::shortName("abcdefghijk", 10), std::string("abcdefghi\xE2\x80\xA6"));
    CHECK_EQ(sourceswitch::shortName("ğğğğğğ", 4), std::string("ğğğ\xE2\x80\xA6"));
    CHECK_EQ(sourceswitch::shortName("abc", 0), std::string(""));
}
