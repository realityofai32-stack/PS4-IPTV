#include "report_store.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include "../core/hash.h"
#include "../downloads/part_file.h"
#include "../platform/fs.h"
#include "validation_report.h"

#ifndef _WIN32
#include <dirent.h>
#include <unistd.h>
#endif

namespace reportstore {

    namespace {

        // what the console's copy and a drive's copy are compared on (NG18-FIX3: both read in parts)
        constexpr uint64_t SPACE_MARGIN = 1u << 20;

        std::string errorText(int e) { return "errno " + std::to_string(e) + ": " + strerror(e); }

        std::string megabytes(uint64_t bytes) {
            char b[32];
            snprintf(b, sizeof(b), "%.1f MB", (double) bytes / (1024.0 * 1024.0));
            return b;
        }

        bool startsWith(const std::string &s, const std::string &p) { return s.compare(0, p.size(), p) == 0; }

        bool endsWith(const std::string &s, const std::string &p) {
            return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
        }

        std::string slashed(const std::string &dir) { return dir.empty() || dir.back() == '/' ? dir : dir + "/"; }

        bool taken(const std::string &name, const std::string &reportsDir, const std::vector<std::string> &roots) {
            if (fs::exists(slashed(reportsDir) + name) || fs::exists(slashed(reportsDir) + name + ".partial")) return true;
            for (const std::string &r: roots) {
                if (fs::exists(slashed(r) + name) || fs::exists(slashed(r) + name + ".partial")) return true;
            }
            return false;
        }

        // the name for attempt k from the first one ("...-024939.zip" -> "...-024939-2.zip")
        std::string numbered(const std::string &first, int k) {
            if (k <= 1) return first;
            return first.substr(0, first.size() - 4) + "-" + std::to_string(k) + ".zip";
        }

        bool reportName(const std::string &n) {
            return startsWith(n, "V7-") && endsWith(n, ".zip") && n.find("-run") != std::string::npos;
        }
    }

    Identity identify(const std::string &root) {
        Identity id;
        struct stat st{};
        if (stat(root.c_str(), &st) != 0) {
            id.error = errno;
            return id;
        }
        if (!S_ISDIR(st.st_mode)) {
            id.error = ENOTDIR;
            return id;
        }
        id.device = (uint64_t) st.st_dev;
        id.inode = (uint64_t) st.st_ino;
        for (const fs::Entry &e: fs::listDir(root)) {
            if (e.name != "." && e.name != "..") {
                id.present = true;
                break;
            }
        }
        if (!id.present) id.error = ENOENT;   // an empty mount point: no drive in it
        return id;
    }

    std::string fileName(const std::string &build, const std::string &kind, unsigned run, const std::string &session,
                         const std::string &hhmmss, int k) {
        char r[16];
        snprintf(r, sizeof(r), "%06u", run);
        return numbered("V7-" + build + "-" + kind + "-run" + r + (session.empty() ? "" : "-" + session) + "-" + hhmmss
                        + ".zip", k);
    }

    const char *usbName(Usb u) {
        switch (u) {
            case Usb::NotTried: return "not tried";
            case Usb::NoDrive: return "no USB drive";
            case Usb::Copying: return "copying";
            case Usb::Synced: return "on the USB drive, synced";
            case Usb::Failed: return "USB copy failed";
        }
        return "?";
    }

    Result saveLocal(const std::string &reportsDir, const std::vector<std::string> &roots, const std::string &build,
                     const std::string &kind, unsigned run, const std::string &session, const std::string &hhmmss,
                     const std::string &data, const durable::Faults *faults) {
        Result r;
        r.bytes = data.size();
        r.sha256 = hash::sha256Hex(data);
        std::string err;
        if (!fs::ensureDir(reportsDir, &err)) {
            r.localError = "the reports folder: " + err;
            return r;
        }
        const std::string first = fileName(build, kind, run, session, hhmmss);
        for (int k = 1; k < 1000; k++) {
            const std::string name = numbered(first, k);
            if (taken(name, reportsDir, roots)) continue;
            const durable::Outcome o = durable::createNew(slashed(reportsDir) + name, data, nullptr, faults);
            if (o.ok) {
                r.local = true;
                r.name = name;
                r.localPath = slashed(reportsDir) + name;
                return r;
            }
            if (o.step != "create" && o.step != "exists") {   // a real failure, not a name someone else had
                r.localError = o.text();
                return r;
            }
        }
        r.localError = "no free name";
        return r;
    }

    void copyToUsb(Result &r, const std::vector<std::string> &roots, const durable::Faults *faults) {
        r.usbPath.clear();
        r.usbReason.clear();
        r.readBackSame = false;
        auto failed = [&r](const std::string &reason, const std::string &detail) {
            r.usb = Usb::Failed;
            r.usbReason = reason;
            r.usbDetail = detail;
        };
        if (!r.local) {
            failed("no console copy", "the report was not saved on the console");
            return;
        }
        // the console's copy, read in parts (NG18-FIX3: was read whole with a 64 MB limit -> every larger report failed
        // here, before any drive was touched)
        std::string sha;
        uint64_t bytes = 0;
        int e = 0;
        if (!durable::hashFile(r.localPath, sha, bytes, e)) {
            failed("console copy: " + errorText(e), "the console's copy " + r.localPath + " could not be read (" + errorText(e)
                   + ") at byte " + std::to_string(bytes) + " of " + std::to_string(r.bytes));
            return;
        }
        if (r.sha256.empty()) {   // a report found on the console (after a restart): this read gives its SHA-256
            r.sha256 = sha;
            r.bytes = (size_t) bytes;
        }
        if (bytes != (uint64_t) r.bytes || sha != r.sha256) {
            failed("console copy changed", "the console's copy " + r.localPath + " is " + std::to_string(bytes)
                   + " bytes, SHA-256 " + sha + "; it was saved as " + std::to_string(r.bytes) + " bytes, " + r.sha256);
            return;
        }
        std::string tried, reason;
        auto note = [&](const std::string &root, const std::string &why, const std::string &detail) {
            tried += (tried.empty() ? "" : "; ") + fs::shownPath(root) + ": " + detail;
            if (reason.empty()) reason = why;
        };
        for (const std::string &rootIn: roots) {
            const std::string root = slashed(rootIn);
            const Identity before = identify(root);
            if (!before.present) continue;
            const int64_t freeBefore = dl::freeSpace(root);
            const std::string space = freeBefore >= 0 ? megabytes((uint64_t) freeBefore) + " free before" : "free space unknown";
            int k = 1;
            for (; k < 1000; k++) {
                const std::string name = numbered(r.name, k), path = root + name;
                if (fs::exists(path + ".partial")) continue;   // never touched: not ours
                if (!fs::exists(path)) break;
                std::string there;
                uint64_t thereBytes = 0;
                int thereError = 0;
                if (k == 1 && fs::fileSize(path) == (int64_t) r.bytes && durable::hashFile(path, there, thereBytes, thereError)
                    && there == r.sha256 && identify(root).same(before)) {
                    r.usb = Usb::Synced;
                    r.usbPath = path;
                    r.readBackSame = true;
                    r.usbDetail = "already on this drive (identical bytes)";
                    return;
                }
            }
            if (k >= 1000) {
                note(root, "no free name", "no free name");
                continue;
            }
            if (freeBefore >= 0 && (uint64_t) freeBefore < (uint64_t) r.bytes + SPACE_MARGIN) {
                note(root, "drive full", "not enough space: " + megabytes((uint64_t) freeBefore) + " free, "
                     + megabytes((uint64_t) r.bytes) + " needed");
                continue;
            }
            const std::string path = root + numbered(r.name, k);
            durable::Source source;
            if (!durable::fileSource(r.localPath, source, e)) {
                failed("console copy: " + errorText(e), "the console's copy could not be opened (" + errorText(e) + ")");
                return;
            }
            const durable::Outcome o = durable::createNew(path, source, [&] { return identify(root).same(before); }, faults);
            if (!o.ok) {
                note(root, o.step + ": " + (o.error ? errorText(o.error) : std::string("failed")),
                     o.text() + " (" + space + ")");
                continue;   // the next drive, if there is one
            }
            const Identity after = identify(root);
            std::string back;
            uint64_t backBytes = 0;
            int backError = 0;
            const bool read = durable::hashFile(path, back, backBytes, backError);
            if (!after.same(before)) {
                // the file is new and stays; the drive is not trusted with it
                note(root, "drive changed", "the drive changed or went during the copy (" + o.text() + ")");
                continue;
            }
            if (!read || backBytes != (uint64_t) r.bytes || back != r.sha256) {
                note(root, read ? "read-back differs" : "read-back: " + errorText(backError),
                     read ? "the read-back differs: " + std::to_string(backBytes) + " bytes, SHA-256 " + back
                          : "the read-back failed (" + errorText(backError) + ") at byte " + std::to_string(backBytes) + " of "
                            + std::to_string(r.bytes));
                continue;
            }
            r.usb = Usb::Synced;
            r.usbPath = path;
            r.readBackSame = true;
            r.usbDetail = o.text() + "; same drive before and after; read back equal (the console may serve it from its cache); "
                          + space;
            return;
        }
        if (tried.empty()) {
            r.usb = Usb::NoDrive;
            r.usbDetail = "no USB drive (every USB folder is missing or empty)";
            return;
        }
        failed(reason, tried);
    }

    bool isCaptures(const std::string &name) { return name.find("-Captures-run") != std::string::npos; }

    bool appendIndex(const std::string &reportsDir, const Result &r, const std::string &event) {
        FILE *f = fopen((slashed(reportsDir) + "INDEX.txt").c_str(), "ab");
        if (f == nullptr) return false;
        const std::string line = r.name + " " + std::to_string(r.bytes) + " " + r.sha256 + " " + event + "\n";
        bool ok = fwrite(line.data(), 1, line.size(), f) == line.size() && fflush(f) == 0;
#ifndef _WIN32
        ok = ok && fsync(fileno(f)) == 0;
#endif
        return fclose(f) == 0 && ok;
    }

    std::vector<std::string> listLocal(const std::string &reportsDir) {
        std::vector<fs::Entry> found;
        for (const fs::Entry &e: fs::listDir(reportsDir)) {
            if (!e.dir && reportName(e.name)) found.push_back(e);
        }
        std::sort(found.begin(), found.end(), [](const fs::Entry &a, const fs::Entry &b) {
            return a.mtime != b.mtime ? a.mtime > b.mtime : a.name > b.name;
        });
        std::vector<std::string> names;
        for (const auto &e: found) names.push_back(e.name);
        return names;
    }

    int pruneLocal(const std::string &reportsDir, size_t keep, int64_t maxBytes, size_t keepCaptures,
                   int64_t captureBytes) {
        const std::vector<std::string> names = listLocal(reportsDir);
        int removed = 0;
        size_t seen[2] = {0, 0};
        int64_t total[2] = {0, 0};
        for (const std::string &name: names) {
            const int c = isCaptures(name) ? 1 : 0;
            const size_t limit = c ? keepCaptures : keep;
            const int64_t budget = c ? captureBytes : maxBytes;
            const std::string path = slashed(reportsDir) + name;
            const int64_t size = std::max<int64_t>(0, fs::fileSize(path));
            if (seen[c] > 0 && (seen[c] >= limit || total[c] + size > budget)) {
                if (fs::removeFile(path)) removed++;
                continue;
            }
            seen[c]++;
            total[c] += size;
        }
        return removed;
    }

    bool exportTest(const std::string &reportsDir, const std::vector<std::string> &roots, const std::string &build,
                    unsigned run, const std::string &hhmmss, const TestHooks &hooks) {
        auto note = [&](const std::string &line) { if (hooks.note) hooks.note(line); };
        auto now = [&] { return hooks.now ? hooks.now() : 0.0; };
        auto format = [](const char *f, auto... a) {
            char b[512];
            snprintf(b, sizeof(b), f, a...);
            return std::string(b);
        };
        std::string drives;
        for (const std::string &root: roots) {
            if (!identify(root).present) continue;
            const int64_t free = dl::freeSpace(root);
            drives += (drives.empty() ? "" : ", ") + fs::shownPath(root) + " ("
                      + (free >= 0 ? megabytes((uint64_t) free) + " free" : std::string("free space unknown")) + ")";
        }
        note("USB drives: " + (drives.empty() ? std::string("none") : drives));
        const struct {
            const char *label;
            size_t bytes;
        } parts[] = {{"small", hooks.smallBytes}, {"large", hooks.largeBytes}};
        uint32_t seed = 0x9e3779b9u ^ run;
        std::string shortText, kept;
        int passed = 0;
        for (const auto &part: parts) {
            if (hooks.canceled && hooks.canceled()) break;
            std::vector<report::File> files(2);   // not an initializer list: that would copy the test data once more
            files[0] = {"EXPORT-TEST.txt", format("V7 USB export test (%s), build %s, run %u, %zu bytes of test data\n",
                                                  part.label, build.c_str(), run, part.bytes)};
            files[1].name = "data.bin";
            files[1].data.assign(part.bytes, '\0');
            for (size_t i = 0; i + 4 <= part.bytes; i += 4) {   // xorshift32: neither compressible nor constant
                seed ^= seed << 13;
                seed ^= seed >> 17;
                seed ^= seed << 5;
                memcpy(&files[1].data[i], &seed, 4);
            }
            std::string data = report::zip(files);
            files.clear();
            const double t0 = now();
            Result r = saveLocal(reportsDir, roots, build, "ExportTest", run, part.label, hhmmss, data);
            std::string().swap(data);
            const double t1 = now();
            if (hooks.state) hooks.state(r);
            if (!r.local) {
                note(format("%s: NOT saved on the console: %s", part.label, r.localError.c_str()));
                shortText += (shortText.empty() ? "" : "; ") + std::string(part.label) + ": not saved on the console";
                break;
            }
            r.usb = Usb::Copying;
            if (hooks.state) hooks.state(r);
            copyToUsb(r, roots);
            const double t2 = now();
            const double mb = (double) r.bytes / 1048576.0;
            note(format("%s: %.1f MB, SHA-256 %s; console copy %.1f s; USB: %s in %.1f s", part.label, mb, r.sha256.c_str(),
                        t1 - t0, usbName(r.usb), t2 - t1)
                 + (r.usb == Usb::Synced && t2 > t1 ? format(" (%.1f MB/s)", mb / (t2 - t1)) : std::string())
                 + (r.usbPath.empty() ? "" : " " + fs::shownPath(r.usbPath)) + (r.usbDetail.empty() ? "" : " - " + r.usbDetail));
            shortText += (shortText.empty() ? "" : "; ") + format("%s %.1f MB: ", part.label, mb)
                         + (r.usb == Usb::Synced ? format("synced in %.1f s", t2 - t1)
                                                 : (r.usbReason.empty() ? std::string(usbName(r.usb)) : r.usbReason));
            const bool large = std::string(part.label) == "large";
            if (r.usb == Usb::Synced) passed++;
            if (!large && r.usb == Usb::Synced) kept = fs::shownPath(r.usbPath);
            if (large) {
                // test data: removed again once verified (only the file this test made; "already there" is not ours)
                if (r.usb == Usb::Synced && r.usbDetail.find("already on") == std::string::npos && fs::removeFile(r.usbPath)) {
                    note("large: verified, removed again from the drive");
                }
                fs::removeFile(r.localPath);
            }
            if (hooks.state) hooks.state(r);
            if (r.usb != Usb::Synced) break;   // the large one is not tried after a failed small one
        }
        note(std::string(passed == 2 ? "result: PASSED: " : "result: FAILED: ") + shortText
             + (kept.empty() ? "" : "; the small test file stays on the drive: " + kept));
        return passed == 2;
    }
}
