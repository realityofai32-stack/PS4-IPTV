#include "diagnostics_export.h"

#include <algorithm>

#include "../core/hash.h"
#include "../media/local_media.h"
#include "../platform/fs.h"
#include "../platform/clock.h"
#include "../platform/diag_retention.h"
#include "../platform/log.h"
#include "../platform/termination.h"
#include "../network/jobs.h"

namespace report {

    namespace {

        constexpr size_t LOG_LIMIT = 1536 * 1024, PREVIOUS_LIMIT = 384 * 1024, DECODER_LIMIT = 768 * 1024;
        constexpr size_t RESULTS_LIMIT = 400 * 1024;
        constexpr int DECODER_LOGS = 3, TRACES = 4;

        std::string tailOf(const std::string &path, size_t limit) {
            std::string text;
            fs::readFile(path, text, 64 * 1024 * 1024);
            return tail(text, limit);
        }

        // the newest files of this build in a folder (their run numbers count up)
        std::vector<std::string> newest(const std::string &dir, const std::string &prefix, const std::string &mine,
                                        int count) {
            std::vector<std::string> names;
            for (const fs::Entry &e: fs::listDir(dir)) {
                if (!e.dir && e.name.compare(0, prefix.size(), prefix) == 0 && e.name.find(mine) != std::string::npos) {
                    names.push_back(e.name);
                }
            }
            std::sort(names.rbegin(), names.rend());
            if ((int) names.size() > count) names.resize((size_t) count);
            return names;
        }
    }

    std::vector<File> buildFiles(const std::string &dataDir, const std::string &build,
                                 const std::vector<std::string> &hosts) {
        // i18n-exempt-begin: file names
        std::vector<File> files;
        auto text = [&](const std::string &name, const std::string &path, size_t limit) {
            if (fs::exists(path)) files.push_back({name, maskForReport(tailOf(path, limit), hosts)});
        };
        text("results.txt", dataDir + "V7-" + build + "-results.txt", RESULTS_LIMIT);
        text("journal.txt", dataDir + "console-" + build + "-journal.txt", 64 * 1024);
        diag::flush();   // every line so far is in the file
        const std::string logs = dataDir + "logs/";
        text("logs/log.txt", logs + "log.txt", LOG_LIMIT);
        text("logs/log.prev.txt", logs + "log.prev.txt", PREVIOUS_LIMIT);
        text("logs/log.hwdec-crash.txt", logs + "log.hwdec-crash.txt", PREVIOUS_LIMIT);
        for (const std::string &n: newest(dataDir + "hwdec/", "V7-HWDIAG-", "-" + build + "-run", DECODER_LOGS)) {
            text("decoder/" + n, dataDir + "hwdec/" + n, DECODER_LIMIT);
        }
        for (const std::string &n: newest(logs, "V7-Player-", "-" + build + "-lifecycle-run", TRACES)) {
            std::string data;
            if (fs::readFile(logs + n, data, 256 * 1024)) files.push_back({"traces/" + n, data});
        }
        // NG17-FIX3: the build before's last evidence, kept across the update (platform/diag_retention.h)
        const std::string previous = logs + diagkeep::PREVIOUS_DIR;
        for (const fs::Entry &e: fs::listDir(previous)) {
            if (e.dir) continue;
            if (e.name.size() > 4 && e.name.compare(e.name.size() - 4, 4, ".bin") == 0) {
                std::string data;
                if (fs::readFile(previous + e.name, data, 256 * 1024)) files.push_back({"previous/" + e.name, data});
            } else {
                text("previous/" + e.name, previous + e.name, PREVIOUS_LIMIT);
            }
        }
        // i18n-exempt-end
        return files;
    }

    std::string reportsDir(const std::string &dataDir) {
        return dataDir + "reports/";   // i18n-exempt: a folder name
    }

    std::vector<std::string> usbRoots() {
        std::vector<std::string> roots;
        for (const auto &root: localmedia::detectRoots()) {
            if (root.usb) roots.push_back(root.path);
        }
        return roots;
    }

    std::string timeStamp() {
        const int64_t t = clockx::unixNow() + (int64_t) clockx::utcOffsetMinutes() * 60;
        const int64_t d = ((t % 86400) + 86400) % 86400;
        char b[8];
        snprintf(b, sizeof(b), "%02d%02d%02d", (int) (d / 3600), (int) (d / 60 % 60), (int) (d % 60));
        return b;
    }

    std::string describe(const reportstore::Result &r) {
        // i18n-exempt-begin: log text
        if (!r.local) return "not saved on the console: " + r.localError;
        return diag::format("%s, %zu bytes, SHA-256 %s; console copy %s (synced); USB: %s%s%s", r.name.c_str(), r.bytes,
                            r.sha256.c_str(), r.localPath.c_str(), reportstore::usbName(r.usb),
                            r.usbPath.empty() ? "" : (" " + r.usbPath).c_str(),
                            r.usbDetail.empty() ? "" : (" - " + r.usbDetail).c_str());
        // i18n-exempt-end
    }

    namespace {
        constexpr size_t KEEP_LOCAL = 40;   // the console keeps the newest 40 reports (about 30-60 MB)
        // NG18-FIX3: and at most 1 GB of them. 256 MB with the frames inside each report removed the session's earlier
        // reports on the console (2026-12-06: two of three 134 MB reports went); frames now have their own budget.
        constexpr int64_t KEEP_LOCAL_BYTES = 1024ll << 20;
        constexpr size_t KEEP_CAPTURES = 6;   // frame-capture ZIPs: the newest 6 sessions'
        constexpr int64_t KEEP_CAPTURE_BYTES = 1024ll << 20;   // within 1 GB (one Quick session's: about 132 MB)
        constexpr size_t CAPTURE_FILE_LIMIT = 256u << 20;   // one capture file (the largest so far: 31 MB)

        // the INDEX line of a USB copy's outcome (the console's copy has its own "saved" line)
        void indexUsb(const std::string &dir, const reportstore::Result &r) {
            if (r.local && r.usb != reportstore::Usb::NotTried && r.usb != reportstore::Usb::Copying) {
                reportstore::appendIndex(dir, r, r.usb == reportstore::Usb::Synced ? "usb-synced"
                                                 : r.usb == reportstore::Usb::NoDrive ? "usb-no-drive" : "usb-failed");
            }
        }


        void copyPart(const std::shared_ptr<ExportState> &st, reportstore::Result r, const CancelToken &cancel) {
            if (cancel.canceled()) {   // V7 is closing: the console's copy is kept, no copy is started
                r.usb = reportstore::Usb::NotTried;
                r.usbDetail = "V7 closed before the USB copy";   // i18n-exempt: log text
            } else {
                {
                    std::lock_guard<std::mutex> g(st->mutex);
                    st->result = r;
                    st->result.usb = reportstore::Usb::Copying;
                }
                st->phase = (int) Phase::Copying;
                reportstore::copyToUsb(r, usbRoots());
                indexUsb(r.localPath.substr(0, r.localPath.find_last_of('/') + 1), r);
            }
            LOG_I("report", "%s: %s", st->kind.c_str(), describe(r).c_str());
            std::lock_guard<std::mutex> g(st->mutex);
            st->result = r;
        }

        std::shared_ptr<ExportState> submit(JobSystem &jobs, const std::shared_ptr<ExportState> &st,
                                            std::function<void(const CancelToken &)> work,
                                            std::function<void(const reportstore::Result &)> done) {
            jobs.submit(JobPriority::High, "report-export", [st, work](const CancelToken &c) {   // i18n-exempt: a job name
                work(c);
                st->phase = (int) Phase::Done;
            }, [st, done]() {
                if (done) done(st->get());
            });
            return st;
        }
    }

    namespace {
        // the ZIP kept on the console (durable, INDEX line, pruning), then its USB copy
        void saveAndCopy(const std::shared_ptr<ExportState> &st, const std::string &dataDir, const std::string &build,
                         const std::string &kind, unsigned run, const std::string &session, const std::string &time,
                         std::string data, const CancelToken &cancel) {
            reportstore::Result r = reportstore::saveLocal(reportsDir(dataDir), usbRoots(), build, kind, run, session,
                                                           time, data);
            std::string().swap(data);   // the USB copy reads the console's file in parts
            if (!r.local) {
                LOG_E("report", "%s: %s", kind.c_str(), describe(r).c_str());
                std::lock_guard<std::mutex> g(st->mutex);
                st->result = r;
                return;
            }
            if (!reportstore::appendIndex(reportsDir(dataDir), r, "saved")) {
                LOG_W("report", "%s: INDEX.txt line not written (the report itself is saved)", r.name.c_str());
            }
            const int pruned = reportstore::pruneLocal(reportsDir(dataDir), KEEP_LOCAL, KEEP_LOCAL_BYTES, KEEP_CAPTURES,
                                                       KEEP_CAPTURE_BYTES);
            if (pruned > 0) {
                LOG_I("report", "the console keeps the newest %zu reports (1 GB) and %zu capture sets (1 GB): %d older went",
                      KEEP_LOCAL, KEEP_CAPTURES, pruned);
            }
            {
                std::lock_guard<std::mutex> g(st->mutex);
                st->result = r;
            }
            st->phase = (int) Phase::Local;
            copyPart(st, r, cancel);
        }
    }

    std::string ftpFolder(const std::string &dataDir) {
        // the app's /data is the console's /user/data (GoldHEN FTP shows both; /user/data is the one that always works)
        const std::string dir = reportsDir(dataDir);
        return dir.compare(0, 6, "/data/") == 0 ? "/user" + dir : dir;   // i18n-exempt: a path
    }

    std::shared_ptr<ExportState> start(JobSystem &jobs, const std::string &dataDir, const std::string &build,
                                       const std::string &kind, const std::string &session, std::vector<File> files,
                                       bool withLogs, std::vector<std::string> hosts,
                                       std::function<void(const reportstore::Result &)> done) {
        auto st = std::make_shared<ExportState>();
        st->kind = kind;
        const unsigned run = exitflow::runNumber();
        const std::string time = timeStamp();
        auto shared = std::make_shared<std::vector<File>>(std::move(files));
        return submit(jobs, st, [=](const CancelToken &cancel) {
            if (withLogs) {
                for (File &f: buildFiles(dataDir, build, hosts)) shared->push_back(std::move(f));
            }
            std::string data = zip(*shared);
            shared->clear();
            saveAndCopy(st, dataDir, build, kind, run, session, time, std::move(data), cancel);
        }, std::move(done));
    }

    std::shared_ptr<ExportState> startCaptures(JobSystem &jobs, const std::string &dataDir, const std::string &build,
                                               const std::string &session, const std::string &captureDir,
                                               std::function<void(const reportstore::Result &)> done) {
        auto st = std::make_shared<ExportState>();
        st->kind = "Captures";   // i18n-exempt: a file name part
        const unsigned run = exitflow::runNumber();
        const std::string time = timeStamp();
        return submit(jobs, st, [=](const CancelToken &cancel) {
            // i18n-exempt-begin: file names and log text
            std::vector<File> files;
            const std::string mine = session + "-";
            for (const fs::Entry &e: fs::listDir(captureDir)) {
                if (e.dir || session.empty() || e.name.compare(0, mine.size(), mine) != 0) continue;
                std::string data, error;
                if (fs::readFile(captureDir + e.name, data, CAPTURE_FILE_LIMIT, &error)) {
                    files.push_back({"capture/" + e.name, std::move(data)});
                } else {
                    LOG_E("report", "Captures: %s not read: %s", e.name.c_str(), error.c_str());
                    files.push_back({"capture/" + e.name + ".NOT-READ.txt", error + "\n"});
                }
            }
            if (files.empty()) {
                LOG_I("report", "Captures: session %s has no frame captures", session.c_str());
                return;
            }
            std::sort(files.begin(), files.end(), [](const File &a, const File &b) { return a.name < b.name; });
            std::string data = zip(files);
            files.clear();
            saveAndCopy(st, dataDir, build, "Captures", run, session, time, std::move(data), cancel);
            // i18n-exempt-end
        }, std::move(done));
    }

    std::shared_ptr<ExportState> startTest(JobSystem &jobs, const std::string &dataDir, const std::string &build,
                                           std::function<void(const reportstore::Result &)> done) {
        auto st = std::make_shared<ExportState>();
        st->kind = "ExportTest";   // i18n-exempt: a file name part
        const unsigned run = exitflow::runNumber();
        const std::string time = timeStamp();
        return submit(jobs, st, [=](const CancelToken &cancel) {
            reportstore::TestHooks hooks;
            hooks.now = [] { return clockx::monotonic(); };
            hooks.note = [&st](const std::string &line) {
                LOG_I("report", "export test: %s", line.c_str());   // i18n-exempt: log text
                std::lock_guard<std::mutex> g(st->mutex);
                st->notes.push_back(line);
            };
            hooks.state = [&st](const reportstore::Result &r) {
                std::lock_guard<std::mutex> g(st->mutex);
                st->result = r;
                if (r.usb == reportstore::Usb::Copying) st->phase = (int) Phase::Copying;
            };
            hooks.canceled = [&cancel] { return cancel.canceled(); };
            reportstore::exportTest(reportsDir(dataDir), usbRoots(), build, run, time, hooks);
        }, std::move(done));
    }

    std::shared_ptr<ExportState> retryCopy(JobSystem &jobs, const reportstore::Result &saved,
                                           std::function<void(const reportstore::Result &)> done) {
        auto st = std::make_shared<ExportState>();
        st->kind = "retry";   // i18n-exempt: log text
        {
            std::lock_guard<std::mutex> g(st->mutex);
            st->result = saved;
        }
        st->phase = (int) Phase::Local;
        return submit(jobs, st, [st, saved](const CancelToken &cancel) { copyPart(st, saved, cancel); }, std::move(done));
    }
}
