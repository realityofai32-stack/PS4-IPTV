// NG15: V7's diagnostic files belong to one build. At every start, before the log is opened, the files of any other
// build are removed from V7's data, and of this build only the newest few runs are kept. Nothing is copied anywhere by
// itself: the user exports one ZIP when asked (app/validation_report.h).
//
//   <data>/logs/        log.txt, log.prev.txt, log.hwdec-crash.txt (whose build logs/BUILD.txt names),
//                       V7-Player-<build>-lifecycle-runNNNNNN.bin (older ones: V7-Player-HW3-...)
//   <data>/hwdec/       V7-HWDIAG-V7PLAYER-<build>-runNNNNNN.log (older ones: V7-HWDIAG-V7PLAYER-HW3-...)
//   <data>/             console-<build>-journal.txt, V7-<build>-results.txt, V7-<build>-*.zip
//
// NG17-FIX3: an update no longer erases the build before's evidence. Its log.txt / log.prev.txt /
// log.hwdec-crash.txt, its newest lifecycle traces and decoder logs, its journal and results move to
// <data>/logs/previous-build/ (replacing the archive of the build before that), and its report ZIPs move to
// <data>/reports/. The diagnostics ZIP takes the archive as previous/...
//
// Settings, the library, crash guards (markers, startup.txt) and the console's decoder depth record are not touched.

#ifndef PS4IPTV_PLATFORM_DIAG_RETENTION_H
#define PS4IPTV_PLATFORM_DIAG_RETENTION_H

#include <string>

namespace diagkeep {

    constexpr int NEWEST_RUNS = 12;   // of this build: decoder logs and lifecycle traces each
    constexpr int PREVIOUS_RUNS = 4;  // the build before's newest lifecycle traces, kept in the archive
    constexpr const char *PREVIOUS_DIR = "previous-build/";   // under <data>/logs/

    struct Result {
        bool buildChanged = false;   // the files before belonged to another build (or to none that was recorded)
        int removed = 0;
        long long bytes = 0;
        int failed = 0;
        int archived = 0;            // files of the build before moved to logs/previous-build/ or reports/
    };

    // dataDir with a trailing slash
    Result keepOnly(const std::string &dataDir, const std::string &build, int newestRuns = NEWEST_RUNS);
}

#endif // PS4IPTV_PLATFORM_DIAG_RETENTION_H
