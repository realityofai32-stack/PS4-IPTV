// NG15: the one diagnostics file, made only when the user asks for it (Settings > Diagnostics > Export diagnostics, or
// the Validation's report): a ZIP (app/validation_report.h) with this build's validation results and this build's logs.
// Nothing of an earlier build is in it (platform/diag_retention.h removed those files at the start). Written to V7's
// data and to a USB drive, read back and compared there.

#ifndef PS4IPTV_APP_DIAGNOSTICS_EXPORT_H
#define PS4IPTV_APP_DIAGNOSTICS_EXPORT_H

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "report_store.h"

#include "validation_report.h"

class JobSystem;

namespace report {

    // dataDir with a trailing slash. The current build's:
    //   results.txt, journal.txt      the Validation's results file and journal, when it ran
    //   logs/log.txt, log.prev.txt    the app's log (flushed first) and the previous run's, log.hwdec-crash.txt
    //   decoder/...                   the newest hardware decoder logs (V7-HWDIAG-...-<build>-run...)
    //   traces/...                    the newest lifecycle traces (tests/v7-ng6/read_crash.py)
    // Every text goes through maskForReport(hosts). Each file is cut to its last part where it is long.
    std::vector<File> buildFiles(const std::string &dataDir, const std::string &build,
                                 const std::vector<std::string> &hosts);

    // NG17-FIX3: an export runs on a worker (JobSystem): the ZIP, the console's durable copy (<data>/reports/), then
    // the USB copy (app/report_store.h). The screen reads the state while it runs; nothing waits for it on the main
    // thread. A closing app joins the worker (JobSystem::stop): a copy that started ends, one not started does not.
    enum class Phase { Making, Local, Copying, Done };

    struct ExportState {
        std::atomic<int> phase{(int) Phase::Making};
        mutable std::mutex mutex;
        reportstore::Result result;    // under mutex; final when phase == Done
        std::vector<std::string> notes;   // NG18-FIX3: the export test's lines (under mutex)
        std::string kind;
        reportstore::Result get() const { std::lock_guard<std::mutex> g(mutex); return result; }
        std::vector<std::string> getNotes() const { std::lock_guard<std::mutex> g(mutex); return notes; }
        Phase now() const { return (Phase) phase.load(); }
    };

    // the console's reports folder: <dataDir>reports/
    std::string reportsDir(const std::string &dataDir);

    // the USB roots to try now (the app's view of each drive first)
    std::vector<std::string> usbRoots();

    // kind: "Validation-Report", "Diagnostics"; session: the validation session's id ("" for Diagnostics).
    // files: made on the main thread; withLogs adds buildFiles() on the worker. done runs on the main thread.
    std::shared_ptr<ExportState> start(JobSystem &jobs, const std::string &dataDir, const std::string &build,
                                       const std::string &kind, const std::string &session, std::vector<File> files,
                                       bool withLogs, std::vector<std::string> hosts,
                                       std::function<void(const reportstore::Result &)> done = nullptr);

    // NG18-FIX3: a validation session's frame captures (<captureDir><session>-*.y4m/.txt) as their own ZIP, kind
    // "Captures", read on the worker (no size limit per file). Nothing to send: done gets a result without local.
    std::shared_ptr<ExportState> startCaptures(JobSystem &jobs, const std::string &dataDir, const std::string &build,
                                               const std::string &session, const std::string &captureDir,
                                               std::function<void(const reportstore::Result &)> done = nullptr);

    // NG18-FIX3: the standalone USB export test (no playback): a small (about 256 KB) and a large (136 MB, above the
    // size of a full validation report with captures) ZIP, each made, kept on the console and copied to the USB drive
    // exactly as a report is (saveLocal + copyToUsb), with timings, free space and any failure's step and errno in
    // the notes and the log. The small one stays on the drive (a PC can check it: unzip -t); the large one, once
    // verified, is removed again from the drive and the console (only that file, created by this test). result =
    // the large one's.
    std::shared_ptr<ExportState> startTest(JobSystem &jobs, const std::string &dataDir, const std::string &build,
                                           std::function<void(const reportstore::Result &)> done = nullptr);

    // where a report kept on the console is found over FTP (GoldHEN FTP, port 2121): "/user/data/PS4IPTV/reports/"
    std::string ftpFolder(const std::string &dataDir);

    // the USB copy of a report the console already keeps (the same file and name; nothing is made again)
    std::shared_ptr<ExportState> retryCopy(JobSystem &jobs, const reportstore::Result &saved,
                                           std::function<void(const reportstore::Result &)> done = nullptr);

    // "024939": the console's local time now (file names, session ids)
    std::string timeStamp();

    // one line for the log
    std::string describe(const reportstore::Result &r);
}

#endif // PS4IPTV_APP_DIAGNOSTICS_EXPORT_H
