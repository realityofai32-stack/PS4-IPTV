// NG15: only the installed build's diagnostic files stay in V7's data (platform/diag_retention.h); nothing else of
// the data folder is touched.

#include <cstdlib>
#include <string>

#include "check.h"
#include "../../src/platform/diag_retention.h"
#include "../../src/platform/fs.h"

namespace {
    std::string retentionDir() {
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        std::string dir = fs::join(base ? base : ".", "diag-retention");
        CHECK(std::system(("rm -rf '" + dir + "'").c_str()) == 0);
        fs::ensureDir(dir + "/logs");
        fs::ensureDir(dir + "/hwdec");
        return dir + "/";
    }

    void put(const std::string &path) { CHECK(fs::writeFileReplace(path, "x")); }
}

TEST(diag_retention_keeps_only_this_builds_files) {
    const std::string d = retentionDir();
    // an older build's (and the pre-NG15 names, without a build), and the user's data
    for (const char *n: {"logs/log.txt", "logs/log.prev.txt", "logs/log.hwdec-crash.txt",
                         "logs/V7-Player-HW3-lifecycle-run000035.bin", "logs/V7-Player-NG14FIX3-x-lifecycle-run000001.bin",
                         "hwdec/V7-HWDIAG-V7PLAYER-HW3-run000035.log", "console-NG14FIX3-x-journal.txt",
                         "V7-NG14FIX3-x-results.txt", "V7-NG14FIX3-x-Validation-Report.zip", "settings.json",
                         "library.json", "hwdec/depth.txt", "hwdec_session.txt"}) {
        put(d + n);
    }
    for (int run = 1; run <= 15; run++) {
        char name[96];
        snprintf(name, sizeof(name), "hwdec/V7-HWDIAG-V7PLAYER-NG15-a-run%06d.log", run);
        put(d + name);
    }
    const diagkeep::Result first = diagkeep::keepOnly(d, "NG15-a", 12);
    CHECK(first.buildChanged && first.failed == 0);
    // NG17-FIX3: the build before's last evidence is kept (logs, newest traces and decoder log), its report too
    CHECK(first.archived == 3 + 2 + 1 + 1);
    CHECK(first.removed == 2 + 3);   // its journal and results (unknown build before), this build's 3 oldest decoder logs
    for (const char *moved: {"logs/previous-build/log.txt", "logs/previous-build/log.prev.txt",
                             "logs/previous-build/log.hwdec-crash.txt", "logs/previous-build/V7-Player-HW3-lifecycle-run000035.bin",
                             "logs/previous-build/V7-Player-NG14FIX3-x-lifecycle-run000001.bin",
                             "logs/previous-build/V7-HWDIAG-V7PLAYER-HW3-run000035.log",
                             "reports/V7-NG14FIX3-x-Validation-Report.zip"}) {
        CHECK(fs::exists(d + moved));
    }
    for (const char *gone: {"logs/log.txt", "logs/log.prev.txt", "logs/V7-Player-HW3-lifecycle-run000035.bin",
                            "hwdec/V7-HWDIAG-V7PLAYER-HW3-run000035.log", "V7-NG14FIX3-x-Validation-Report.zip",
                            "console-NG14FIX3-x-journal.txt", "hwdec/V7-HWDIAG-V7PLAYER-NG15-a-run000003.log"}) {
        CHECK(!fs::exists(d + gone));
    }
    for (const char *kept: {"settings.json", "library.json", "hwdec/depth.txt", "hwdec_session.txt",
                            "hwdec/V7-HWDIAG-V7PLAYER-NG15-a-run000004.log",
                            "hwdec/V7-HWDIAG-V7PLAYER-NG15-a-run000015.log"}) {
        CHECK(fs::exists(d + kept));
    }
    // the same build again: its log and results stay
    put(d + "logs/log.txt");
    put(d + "V7-NG15-a-results.txt");
    put(d + "console-NG15-a-journal.txt");
    put(d + "V7-NG15-a-Validation-Report.zip");
    const diagkeep::Result again = diagkeep::keepOnly(d, "NG15-a", 12);
    CHECK(!again.buildChanged && again.removed == 0);
    CHECK(fs::exists(d + "logs/log.txt") && fs::exists(d + "V7-NG15-a-results.txt")
          && fs::exists(d + "V7-NG15-a-Validation-Report.zip"));
    // an update: the next build starts clean
    const diagkeep::Result update = diagkeep::keepOnly(d, "NG15-b", 12);
    CHECK(update.buildChanged && !fs::exists(d + "logs/log.txt") && !fs::exists(d + "V7-NG15-a-results.txt")
          && fs::exists(d + "settings.json"));
    // the update keeps NG15-a's evidence (and only NG15-a's: the older archive is replaced) and its report
    CHECK(fs::exists(d + "logs/previous-build/log.txt") && fs::exists(d + "logs/previous-build/V7-NG15-a-results.txt")
          && fs::exists(d + "logs/previous-build/console-NG15-a-journal.txt")
          && fs::exists(d + "logs/previous-build/V7-HWDIAG-V7PLAYER-NG15-a-run000015.log")
          && !fs::exists(d + "logs/previous-build/V7-Player-HW3-lifecycle-run000035.bin")
          && fs::exists(d + "reports/V7-NG15-a-Validation-Report.zip") && fs::exists(d + "reports/V7-NG14FIX3-x-Validation-Report.zip"));
    std::string was;
    CHECK(fs::readFile(d + "logs/previous-build/BUILD.txt", was, 100) && was == "NG15-a\n");
}
