// NG25: the two editions (src/app/edition.h): what each runs of the saved settings, and that the settings themselves
// are never rewritten by an edition.

#include <cstdlib>
#include <ctime>
#include <string>
#include <random>

#include "check.h"
#include "../../src/app/edition.h"
#include "../../src/platform/fs.h"
#include "../../src/storage/settings_store.h"

TEST(edition_lite_runs_the_premium_features_off) {
    using edition::Kind;
    const edition::Effective lite = edition::effective(Kind::Lite, 1, 2, true, true);
    CHECK_EQ(lite.picture, 0);
    CHECK_EQ(lite.smooth, 0);
    CHECK(!lite.dialogue);
    CHECK(!lite.night);
    const edition::Effective premium = edition::effective(Kind::Premium, 1, 2, true, true);
    CHECK_EQ(premium.picture, 1);
    CHECK_EQ(premium.smooth, 2);
    CHECK(premium.dialogue && premium.night);
    const edition::Effective off = edition::effective(Kind::Premium, 0, 0, false, false);
    CHECK(off.picture == 0 && off.smooth == 0 && !off.dialogue && !off.night);
    for (auto f: {edition::Feature::MotionSmoothing, edition::Feature::PictureRestoration,
                  edition::Feature::DialogueEnhancement, edition::Feature::NightMode}) {
        CHECK(!edition::allows(Kind::Lite, f));
        CHECK(edition::allows(Kind::Premium, f));
    }
    CHECK_EQ(std::string(edition::name(Kind::Lite)), std::string("Lite"));
    CHECK_EQ(std::string(edition::name(Kind::Premium)), std::string("Premium"));
    // the host build is Premium (every feature tested); the console build's value comes from CMake
    CHECK(edition::CURRENT == Kind::Premium);
}

// a viewer moves between the editions (both keep their data in /data/PS4IPTV/): Lite saving its own changes keeps
// the choices made in Premium, so Premium finds them again
TEST(edition_settings_survive_a_lite_run) {
    const char *base = std::getenv("PS4IPTV_TEST_TMP");
    std::string dir = fs::join(base ? base : ".", "edition-" + std::to_string((long long) std::time(nullptr)) + "-"
                                                  + std::to_string((unsigned long long) std::random_device{}()));
    CHECK(!fs::exists(dir));
    fs::ensureDir(dir);
    dir += "/";
    {
        SettingsStore premium(dir);
        std::string w;
        premium.load(&w);
        premium.get().pictureRestoration = 1;
        premium.get().motionSmoothing = 2;
        premium.get().dialogueEnhancement = true;
        premium.get().nightMode = true;
        premium.get().language = "en";
        CHECK(premium.save());
    }
    {
        SettingsStore lite(dir);
        std::string w;
        CHECK(lite.load(&w));
        const Settings &s = lite.get();
        const edition::Effective run = edition::effective(edition::Kind::Lite, s.pictureRestoration, s.motionSmoothing,
                                                          s.dialogueEnhancement, s.nightMode);
        CHECK(run.picture == 0 && run.smooth == 0 && !run.dialogue && !run.night);
        lite.get().language = "tr";   // a change Lite makes
        CHECK(lite.save());
    }
    SettingsStore again(dir);
    std::string w;
    CHECK(again.load(&w));
    CHECK_EQ(again.get().pictureRestoration, 1);
    CHECK_EQ(again.get().motionSmoothing, 2);
    CHECK(again.get().dialogueEnhancement && again.get().nightMode);
    CHECK_EQ(again.get().language, std::string("tr"));
}
