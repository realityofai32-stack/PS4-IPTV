#include "diag_retention.h"

#include <algorithm>
#include <cstdio>
#include <vector>

#include "fs.h"

namespace diagkeep {

    namespace {

        bool startsWith(const std::string &s, const char *p) { return s.compare(0, std::char_traits<char>::length(p), p) == 0; }

        bool endsWith(const std::string &s, const char *p) {
            const size_t n = std::char_traits<char>::length(p);
            return s.size() >= n && s.compare(s.size() - n, n, p) == 0;
        }

        void remove(const std::string &path, int64_t size, Result &r) {
            if (fs::removeFile(path)) {
                r.removed++;
                r.bytes += size;
            } else {
                r.failed++;
            }
        }

        // files of one kind in a folder: those of another build go; of this build only the newest `keep` (their names
        // count up, so the largest names are the newest)
        void sweep(const std::string &dir, bool (*kind)(const std::string &), const std::string &mine, int keep,
                   Result &r) {
            std::vector<fs::Entry> own;
            for (const fs::Entry &e: fs::listDir(dir)) {
                if (e.dir || !kind(e.name)) continue;
                if (e.name.find(mine) == std::string::npos) {
                    remove(dir + e.name, e.size, r);
                } else {
                    own.push_back(e);
                }
            }
            std::sort(own.begin(), own.end(), [](const fs::Entry &a, const fs::Entry &b) { return a.name > b.name; });
            for (size_t i = (size_t) std::max(0, keep); i < own.size(); i++) {
                remove(dir + own[i].name, own[i].size, r);
            }
        }

        bool isTrace(const std::string &n) { return startsWith(n, "V7-Player-") && n.find("-lifecycle-run") != std::string::npos && endsWith(n, ".bin"); }

        bool isDecoderLog(const std::string &n) { return startsWith(n, "V7-HWDIAG-") && n.find(".log") != std::string::npos; }

        bool isResult(const std::string &n) {
            return (startsWith(n, "console-") && (endsWith(n, "-journal.txt") || endsWith(n, "-journal.txt.bak")))
                   || (startsWith(n, "V7-") && (endsWith(n, "-results.txt") || endsWith(n, ".zip")));
        }
    }

    namespace {
        bool moveTo(const std::string &from, const std::string &to) {
            return std::rename(from.c_str(), to.c_str()) == 0;
        }

        // NG17-FIX3: the build before keeps its last evidence (how its last runs ended) across the update
        void archivePrevious(const std::string &dataDir, const std::string &before, const std::string &build, Result &r) {
            const std::string logs = dataDir + "logs/", keep = logs + PREVIOUS_DIR;
            fs::ensureDir(keep);
            for (const fs::Entry &e: fs::listDir(keep)) {   // the archive of the build before that one
                if (!e.dir) remove(keep + e.name, e.size, r);
            }
            for (const char *name: {"log.txt", "log.prev.txt", "log.hwdec-crash.txt"}) {
                if (fs::exists(logs + name) && moveTo(logs + name, keep + name)) r.archived++;
            }
            auto newest = [&](const std::string &dir, bool (*kind)(const std::string &), const std::string &mine, int n) {
                std::vector<std::string> names;
                for (const fs::Entry &e: fs::listDir(dir)) {
                    if (!e.dir && kind(e.name) && (mine.empty() || e.name.find(mine) != std::string::npos)
                        && e.name.find("-" + build + "-") == std::string::npos) names.push_back(e.name);
                }
                std::sort(names.rbegin(), names.rend());
                for (size_t i = 0; i < names.size() && (int) i < n; i++) {
                    if (moveTo(dir + names[i], keep + names[i])) r.archived++;
                }
            };
            newest(logs, isTrace, before.empty() ? "" : "-" + before + "-lifecycle-run", PREVIOUS_RUNS);
            newest(dataDir + "hwdec/", isDecoderLog, before.empty() ? "" : "-" + before + "-run", 2);
            for (const fs::Entry &e: fs::listDir(dataDir)) {
                if (e.dir || e.name.find("-" + build + "-") != std::string::npos) continue;
                if (endsWith(e.name, ".zip") && startsWith(e.name, "V7-")) {   // an earlier build's report: kept
                    fs::ensureDir(dataDir + "reports/");
                    if (!fs::exists(dataDir + "reports/" + e.name) && moveTo(dataDir + e.name, dataDir + "reports/" + e.name)) {
                        r.archived++;
                    }
                } else if (!before.empty() && e.name.find(before) != std::string::npos && isResult(e.name)) {
                    if (moveTo(dataDir + e.name, keep + e.name)) r.archived++;
                }
            }
            fs::writeFileReplace(keep + "BUILD.txt", (before.empty() ? std::string("unknown") : before) + "\n");
        }
    }

    Result keepOnly(const std::string &dataDir, const std::string &build, int newestRuns) {
        Result r;
        if (build.empty()) {
            return r;
        }
        const std::string logs = dataDir + "logs/", marker = logs + "BUILD.txt";
        std::string before;
        fs::readFile(marker, before, 256);
        while (!before.empty() && (before.back() == '\n' || before.back() == '\r')) before.pop_back();
        r.buildChanged = before != build;
        if (r.buildChanged) {
            archivePrevious(dataDir, before, build, r);
            for (const char *name: {"log.txt", "log.prev.txt", "log.hwdec-crash.txt"}) {
                const std::string path = logs + name;
                for (const fs::Entry &e: fs::listDir(logs)) {
                    if (!e.dir && e.name == name) remove(path, e.size, r);
                }
            }
        }
        sweep(logs, isTrace, "-" + build + "-lifecycle-run", newestRuns, r);
        sweep(dataDir + "hwdec/", isDecoderLog, "-" + build + "-run", newestRuns, r);
        // results of this build stay (one journal, one results file, the report); the others go
        sweep(dataDir, isResult, build, 1 << 20, r);
        if (r.buildChanged) {
            fs::ensureDir(logs);
            fs::writeFileReplace(marker, build + "\n");
        }
        return r;
    }
}
