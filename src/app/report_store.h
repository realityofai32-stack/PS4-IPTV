// NG17-FIX3: where diagnostic reports go, and how. Pure file logic (no app, no threads): host-tested with fake USB
// folders (tests/host/test_report_store.cpp).
//
// Rules (after the 2026-12-05 incidents, build/v7-ng17fix2-export-incident/INCIDENT.md):
//  - every report gets its own name: V7-<build>-<kind>-run<NNNNNN>-<session>-<HHMMSS>[-k].zip. Nothing is ever
//    written over an earlier report, the validation media, a package or any other file;
//  - the console keeps every report first (<data>/reports/, durable), so a lost USB copy can be sent again;
//  - a USB copy counts only when the drive was the same drive before and after, every write and sync succeeded and
//    the bytes read back; it is reported as "synced to the drive", never as a physical verification (the console's
//    cache can serve the read-back);
//  - nothing is removed on a USB drive except the copy's own unfinished .partial (and the export test's own large
//    file once it verified, app/diagnostics_export.h).
// NG18-FIX3 (2026-12-06 console incident: three 134 MB reports, every USB copy and retry "could not be read back"):
//  - the USB copy is streamed from the console's copy in 1 MB parts and checked by a streamed SHA-256: no size limit,
//    never the whole report in memory (it was read whole with a 64 MB limit, so every report over 64 MB failed before
//    the drive was touched);
//  - frame captures go in their own ZIP (kind "Captures"), pruned on their own budget, so they can neither make the
//    report too large nor push earlier reports out of the console's folder;
//  - <reportsDir>INDEX.txt lists every saved report with its size and SHA-256 (the PC's FTP fetch checks against it).

#ifndef PS4IPTV_APP_REPORT_STORE_H
#define PS4IPTV_APP_REPORT_STORE_H

#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "../platform/durable_file.h"

namespace reportstore {

    // what a USB root looks like now (stat of the root, whether it lists an entry)
    struct Identity {
        bool present = false;      // a directory that lists at least one entry (an empty mount point = no drive)
        uint64_t device = 0, inode = 0;
        int error = 0;
        bool same(const Identity &o) const { return present && o.present && device == o.device && inode == o.inode; }
    };
    Identity identify(const std::string &root);

    // "V7-<build>-<kind>-run000012-<session>-024939.zip", with "-2", "-3"... for k > 1
    std::string fileName(const std::string &build, const std::string &kind, unsigned run, const std::string &session,
                         const std::string &hhmmss, int k = 1);

    enum class Usb { NotTried, NoDrive, Copying, Synced, Failed };
    const char *usbName(Usb u);

    struct Result {
        bool local = false;          // the console's copy is written and synced
        std::string localPath, name, localError;
        size_t bytes = 0;
        std::string sha256;
        Usb usb = Usb::NotTried;
        std::string usbPath;         // the drive's copy (Synced)
        std::string usbDetail;       // why not (NoDrive / Failed), or what was done (Synced)
        std::string usbReason;       // NG18-FIX3: the failure in a few words for the screen ("write: errno 28 ...")
        bool readBackSame = false;   // the read-back after the sync equals (may come from the console's cache)
    };

    // The console's copy: <reportsDir><name>, a new file (never replacing one); k counts up past names in use in
    // reportsDir or on any of `roots`.
    Result saveLocal(const std::string &reportsDir, const std::vector<std::string> &roots, const std::string &build,
                     const std::string &kind, unsigned run, const std::string &session, const std::string &hhmmss,
                     const std::string &data, const durable::Faults *faults = nullptr);

    // The USB copy of a saved report (r.local), to the first root that is a drive now. NG18-FIX3: an empty r.sha256
    // (a report found on the console after a restart) takes the one read from the console's copy here. An identical file already
    // there under the name counts as done; a different one keeps it and uses the next free name.
    void copyToUsb(Result &r, const std::vector<std::string> &roots, const durable::Faults *faults = nullptr);

    // the console's reports: names made by fileName() for this kind, newest first (names of one build sort by run)
    std::vector<std::string> listLocal(const std::string &reportsDir);

    // NG18-FIX3: a frame-capture ZIP ("-Captures-run" in its name)
    bool isCaptures(const std::string &name);

    // keeps the newest `keep` reports in reportsDir, and of those only as many as fit in `maxBytes` (the newest one is
    // always kept; only fileName()-shaped files; nothing else there is touched); returns how many went.
    // NG18-FIX3: frame-capture ZIPs have their own budget (keepCaptures, captureBytes) and never count in the reports'.
    int pruneLocal(const std::string &reportsDir, size_t keep, int64_t maxBytes = INT64_MAX,
                   size_t keepCaptures = SIZE_MAX, int64_t captureBytes = INT64_MAX);

    // NG18-FIX3: the standalone USB export test (Validation: L2; no playback). A small and a large stored ZIP of test
    // data are each saved on the console and copied to the first USB drive exactly as a report is (saveLocal +
    // copyToUsb), with sizes, SHA-256, timings, free space and any failure's step, errno and byte offset in the notes.
    // The large one is not tried after a failed small one. The small one stays on the drive (a PC can check it: unzip
    // -t, its SHA-256 in the notes); the large one, once synced, is removed again from the drive (only the file this
    // test created) and always from the console. The last note is "result: PASSED: ..." or "result: FAILED: ...".
    struct TestHooks {
        std::function<double()> now;                       // seconds (the console's monotonic clock)
        std::function<void(const std::string &)> note;     // one line (log and screen)
        std::function<void(const Result &)> state;         // the result now (usb == Copying while copying)
        std::function<bool()> canceled;                    // V7 is closing
        size_t smallBytes = 256u << 10;
        size_t largeBytes = 136u << 20;                    // above a Quick report with its captures (134.6 MB)
    };
    bool exportTest(const std::string &reportsDir, const std::vector<std::string> &roots, const std::string &build,
                    unsigned run, const std::string &hhmmss, const TestHooks &hooks);

    // NG18-FIX3: one line "<name> <bytes> <SHA-256> <event>" added to <reportsDir>INDEX.txt (synced to the device)
    bool appendIndex(const std::string &reportsDir, const Result &r, const std::string &event);
}

#endif // PS4IPTV_APP_REPORT_STORE_H
