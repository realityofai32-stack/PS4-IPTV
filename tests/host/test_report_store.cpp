// NG17-FIX3: the report export never touches anything but its own new file (app/report_store.h). A fake USB drive
// holds validation media, a package and earlier reports; exports are repeated, the drive vanishes, writes and syncs
// fail. These are host checks of the file logic: they do not show what the console's USB stack does.

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

#include "check.h"
#include "../../src/app/report_store.h"
#include "../../src/core/hash.h"
#include "../../src/platform/durable_file.h"
#include "../../src/platform/fs.h"

namespace {
    std::string tmpDir(const char *name) {
        const char *base = std::getenv("PS4IPTV_TEST_TMP");
        std::string dir = fs::join(base ? base : ".", name);
        CHECK(std::system(("rm -rf '" + dir + "'").c_str()) == 0);
        fs::ensureDir(dir);
        return dir + "/";
    }

    // every file under dir (one level of folders is enough here) -> its SHA-256
    std::map<std::string, std::string> snapshot(const std::string &dir) {
        std::map<std::string, std::string> out;
        for (const fs::Entry &e: fs::listDir(dir)) {
            if (e.dir) {
                for (const auto &kv: snapshot(dir + e.name + "/")) out[e.name + "/" + kv.first] = kv.second;
                continue;
            }
            std::string data;
            fs::readFile(dir + e.name, data, 64u << 20);
            out[e.name] = hash::sha256Hex(data);
        }
        return out;
    }

    // the stick as the console left it: media with checksums, a package, reports of earlier builds
    std::string fakeDrive(const std::string &root) {
        fs::ensureDir(root + "validation-media-ng7");
        CHECK(fs::writeFileReplace(root + "validation-media-ng7/clip01.mp4", std::string(300000, 'm')));
        CHECK(fs::writeFileReplace(root + "validation-media-ng7/SHA256SUMS.txt", "abc  clip01.mp4\n"));
        CHECK(fs::writeFileReplace(root + "V7-ng17fix2_V7-PLAYER-NG17FIX2-89931ed633cf.pkg", std::string(100000, 'p')));
        CHECK(fs::writeFileReplace(root + "V7-NG17FIX2-89931ed633cf-Validation-Report.zip", "old report"));
        CHECK(fs::writeFileReplace(root + "V7-NG17FIX2-89931ed633cf-Diagnostics.zip", "old diagnostics"));
        return root;
    }

    std::string report(int n) { return "PK report " + std::to_string(n) + std::string(5000 + n, 'r'); }
}

TEST(report_store_old_export_replaced_same_name_reproduced) {
    // what NG17-FIX2 did (fs::writeFileReplace to one fixed name): each export replaced the report before it
    const std::string d = tmpDir("report-old");
    const std::string name = d + "V7-NG17FIX2-89931ed633cf-Validation-Report.zip";
    CHECK(fs::writeFileReplace(name, "first export"));
    CHECK(fs::writeFileReplace(name, "second export"));
    std::string now;
    CHECK(fs::readFile(name, now, 1000) && now == "second export");   // the first one is gone: the incident's loss
}

TEST(report_store_repeated_exports_keep_every_file) {
    const std::string d = tmpDir("report-repeat");
    const std::string usb = fakeDrive(d + "usb0/"), local = d + "data/reports/";
    const auto before = snapshot(usb);
    std::vector<std::string> names;
    for (int i = 0; i < 6; i++) {
        // the same second each time: the names must still differ
        reportstore::Result r = reportstore::saveLocal(local, {usb}, "NG17FIX3-x", "Validation-Report", 3, "S0003-024907",
                                                       "024939", report(i));
        CHECK(r.local);
        reportstore::copyToUsb(r, {usb});
        CHECK(r.usb == reportstore::Usb::Synced);
        CHECK(r.readBackSame);
        names.push_back(r.name);
        std::string there;
        CHECK(fs::readFile(r.usbPath, there, 1u << 20) && there == report(i));
    }
    CHECK(names[0] == "V7-NG17FIX3-x-Validation-Report-run000003-S0003-024907-024939.zip");
    CHECK(names[1] == "V7-NG17FIX3-x-Validation-Report-run000003-S0003-024907-024939-2.zip");
    for (size_t i = 0; i < names.size(); i++) {
        for (size_t j = i + 1; j < names.size(); j++) CHECK(names[i] != names[j]);
    }
    const auto after = snapshot(usb);
    for (const auto &kv: before) {   // media, package and the earlier reports: byte-identical
        CHECK(after.count(kv.first) == 1 && after.at(kv.first) == kv.second);
    }
    CHECK(after.size() == before.size() + names.size());
    for (const auto &kv: after) CHECK(kv.first.find(".partial") == std::string::npos);
    CHECK(reportstore::listLocal(local).size() == names.size());
}

TEST(report_store_no_drive_and_empty_mount_point) {
    const std::string d = tmpDir("report-nodrive");
    fs::ensureDir(d + "usb0");   // an empty mount point: no drive in it
    reportstore::Result r = reportstore::saveLocal(d + "reports/", {d + "usb0/", d + "usb1/"}, "B", "Diagnostics", 1, "",
                                                   "010203", report(1));
    CHECK(r.local);
    reportstore::copyToUsb(r, {d + "usb0/", d + "usb1/"});
    CHECK(r.usb == reportstore::Usb::NoDrive);
    CHECK(fs::listDir(d + "usb0").empty());   // nothing was written into the empty mount point
    std::string kept;
    CHECK(fs::readFile(r.localPath, kept, 1u << 20) && kept == report(1));   // the console keeps it for a retry
}

TEST(report_store_drive_removed_during_copy) {
    const std::string d = tmpDir("report-removed");
    const std::string usb = fakeDrive(d + "usb0/");
    const auto before = snapshot(usb);
    reportstore::Result r = reportstore::saveLocal(d + "reports/", {usb}, "B", "Validation-Report", 2, "S1", "020000",
                                                   report(2));
    CHECK(r.local);
    // the drive is pulled after the data were written and synced, before the rename: another drive appears at the
    // same mount point (a new folder = another device/inode)
    durable::Faults pulled;
    pulled.beforeRename = [&] {
        CHECK(std::rename((d + "usb0").c_str(), (d + "usb0-gone").c_str()) == 0);
        fs::ensureDir(d + "usb0");
        CHECK(fs::writeFileReplace(d + "usb0/other.txt", "another drive"));
    };
    reportstore::copyToUsb(r, {usb}, &pulled);
    CHECK(r.usb == reportstore::Usb::Failed);
    CHECK(r.usbDetail.find("check") != std::string::npos);
    // the pulled drive: everything as before; the only addition is the copy's own "<name>.partial" (a drive that is
    // gone cannot have it removed); no report under the report's name
    const auto gone = snapshot(d + "usb0-gone/");
    CHECK(gone.size() == before.size() + 1 && gone.count(r.name + ".partial") == 1 && gone.count(r.name) == 0);
    for (const auto &kv: before) CHECK(gone.at(kv.first) == kv.second);
    // the console's copy stays; a retry with the drive back keeps that .partial and writes the next name
    CHECK(std::system(("rm -rf '" + d + "usb0' && mv '" + d + "usb0-gone' '" + d + "usb0'").c_str()) == 0);
    reportstore::copyToUsb(r, {usb});
    CHECK(r.usb == reportstore::Usb::Synced);
    CHECK(r.usbPath == usb + r.name.substr(0, r.name.size() - 4) + "-2.zip");
    CHECK(fs::exists(usb + r.name + ".partial"));
}

TEST(report_store_interrupted_write_and_failed_syncs) {
    const std::string d = tmpDir("report-faults");
    const std::string usb = fakeDrive(d + "usb0/");
    const auto before = snapshot(usb);
    reportstore::Result r = reportstore::saveLocal(d + "reports/", {usb}, "B", "Validation-Report", 4, "S2", "030000",
                                                   report(3));
    CHECK(r.local);
    durable::Faults cut;
    cut.failWriteAfter = 1000;   // the drive stops taking data part way
    reportstore::copyToUsb(r, {usb}, &cut);
    CHECK(r.usb == reportstore::Usb::Failed && r.usbDetail.find("write") != std::string::npos);
    CHECK(snapshot(usb) == before);
    durable::Faults sync;
    sync.failFileSync = true;    // every byte written, the device does not confirm them
    reportstore::copyToUsb(r, {usb}, &sync);
    CHECK(r.usb == reportstore::Usb::Failed && r.usbDetail.find("sync") != std::string::npos);
    CHECK(snapshot(usb) == before);
    durable::Faults folder;
    folder.failDirSync = true;   // the file is under its name, its folder entry is not confirmed: not "synced"
    reportstore::copyToUsb(r, {usb}, &folder);
    CHECK(r.usb == reportstore::Usb::Failed);
    for (const auto &kv: before) CHECK(snapshot(usb).at(kv.first) == kv.second);
    // the local write fails too: nothing is claimed
    durable::Faults local;
    local.failWriteAfter = 0;
    reportstore::Result l = reportstore::saveLocal(d + "reports/", {usb}, "B", "Validation-Report", 4, "S2", "030001",
                                                   report(4), &local);
    CHECK(!l.local && !l.localError.empty());
}

TEST(report_store_never_writes_over_an_existing_name) {
    const std::string d = tmpDir("report-collide");
    const std::string usb = fakeDrive(d + "usb0/");
    reportstore::Result r = reportstore::saveLocal(d + "reports/", {}, "B", "Diagnostics", 5, "", "040000", report(5));
    CHECK(r.local);
    // someone else's file already has the name on the drive (different bytes), and a stray .partial of the next name
    CHECK(fs::writeFileReplace(usb + r.name, "not ours"));
    CHECK(fs::writeFileReplace(usb + r.name.substr(0, r.name.size() - 4) + "-2.zip.partial", "not ours either"));
    reportstore::copyToUsb(r, {usb});
    CHECK(r.usb == reportstore::Usb::Synced);
    CHECK(r.usbPath == usb + r.name.substr(0, r.name.size() - 4) + "-3.zip");
    std::string theirs;
    CHECK(fs::readFile(usb + r.name, theirs, 100) && theirs == "not ours");
    CHECK(fs::readFile(usb + r.name.substr(0, r.name.size() - 4) + "-2.zip.partial", theirs, 100) && theirs == "not ours either");
    // the identical file already there counts as done, nothing is written again
    durable::Faults none;
    none.failWriteAfter = 0;                       // any write would fail: none happens
    reportstore::Result same = r;
    same.name = r.usbPath.substr(usb.size());
    reportstore::copyToUsb(same, {usb}, &none);
    CHECK(same.usb == reportstore::Usb::Synced && same.usbDetail.find("already") != std::string::npos);
}

TEST(report_store_durable_create_new_only) {
    const std::string d = tmpDir("report-durable");
    CHECK(fs::writeFileReplace(d + "keep.bin", "precious"));
    const durable::Outcome o = durable::createNew(d + "keep.bin", "new");
    CHECK(!o.ok && o.step == "exists");
    std::string v;
    CHECK(fs::readFile(d + "keep.bin", v, 100) && v == "precious");
    CHECK(!fs::exists(d + "keep.bin.partial"));
    CHECK(fs::writeFileReplace(d + "a.zip.partial", "someone's"));
    const durable::Outcome p = durable::createNew(d + "a.zip", "mine");
    CHECK(!p.ok && p.step == "create");   // a .partial it did not make is left alone
    CHECK(fs::readFile(d + "a.zip.partial", v, 100) && v == "someone's");
    const durable::Outcome q = durable::createNew(d + "b.zip", "mine");
    CHECK(q.ok && q.folderSynced);
}

TEST(report_store_prune_touches_only_reports) {
    const std::string d = tmpDir("report-prune");
    CHECK(fs::writeFileReplace(d + "V7-NG17FIX2-89931ed633cf-Validation-Report.zip", "an older build's report"));
    CHECK(fs::writeFileReplace(d + "notes.txt", "x"));
    for (int i = 0; i < 5; i++) {
        char hhmmss[8];
        snprintf(hhmmss, sizeof(hhmmss), "0500%02d", i);
        CHECK(reportstore::saveLocal(d, {}, "B", "Diagnostics", 7, "", hhmmss, report(i)).local);
    }
    CHECK(reportstore::pruneLocal(d, 3) == 2);
    CHECK(reportstore::listLocal(d).size() == 3);
    CHECK(fs::exists(d + "V7-NG17FIX2-89931ed633cf-Validation-Report.zip") && fs::exists(d + "notes.txt"));
    // a byte budget: only the newest fits; the newest is kept even when it alone is over the budget
    const int64_t one = fs::fileSize(d + reportstore::listLocal(d).front());
    CHECK(reportstore::pruneLocal(d, 40, one + one / 2) == 2);
    CHECK(reportstore::listLocal(d).size() == 1);
    CHECK(reportstore::pruneLocal(d, 40, 1) == 0 && reportstore::listLocal(d).size() == 1);
}

// NG18-FIX3: the 2026-12-06 console incident. Three validation reports of 134 MB (six frame captures inside) were saved
// on the console, and every USB copy and every retry said "the console's copy could not be read back": copyToUsb read
// the console's copy whole with a 64 MB limit, so it failed before the drive was touched (no .partial on the stick).
TEST(report_store_incident_report_over_64mb_reproduced_and_copied) {
    const std::string d = tmpDir("report-large");
    const std::string usb = fakeDrive(d + "usb0/");
    const auto before = snapshot(usb);
    std::string big(134591628, '\0');   // the incident's report size
    uint32_t x = 12345;
    for (size_t i = 0; i < big.size(); i += 4096) {
        x = x * 1664525u + 1013904223u;
        big[i] = (char) (x >> 24);
    }
    reportstore::Result r = reportstore::saveLocal(d + "reports/", {usb}, "NG18FIX2-17e9c0375deb", "Validation-Report", 2,
                                                   "S0001-003054", "022838", big);
    CHECK(r.local && r.bytes == big.size());
    std::string whole;
    CHECK(!fs::readFile(r.localPath, whole, 64u << 20));   // the old read: refused above 64 MB (the incident)
    reportstore::copyToUsb(r, {usb});
    CHECK(r.usb == reportstore::Usb::Synced);
    CHECK(r.readBackSame);
    std::string sha;
    uint64_t bytes = 0;
    int error = 0;
    CHECK(durable::hashFile(r.usbPath, sha, bytes, error) && bytes == big.size() && sha == hash::sha256Hex(big));
    const auto after = snapshot(usb);   // (snapshot reads up to 64 MB: the report itself is checked above)
    for (const auto &kv: before) CHECK(after.count(kv.first) == 1 && after.at(kv.first) == kv.second);
    for (const fs::Entry &e: fs::listDir(usb)) CHECK(e.name.find(".partial") == std::string::npos);
    // a second copy of the same report: the identical file there counts, nothing new is written
    reportstore::copyToUsb(r, {usb});
    CHECK(r.usb == reportstore::Usb::Synced && r.usbDetail.find("already on this drive") != std::string::npos);
}

TEST(report_store_failure_diagnostics_name_step_errno_and_offset) {
    const std::string d = tmpDir("report-diag");
    const std::string usb = fakeDrive(d + "usb0/");
    const std::string data(3u << 20, 'z');
    reportstore::Result r = reportstore::saveLocal(d + "reports/", {usb}, "B", "Validation-Report", 4, "S1", "030000", data);
    CHECK(r.local);
    durable::Faults w;
    w.failWriteAfter = 1u << 20;   // the drive fails 1 MB in
    reportstore::copyToUsb(r, {usb}, &w);
    CHECK(r.usb == reportstore::Usb::Failed);
    CHECK(r.usbReason.find("write: errno 5") == 0);
    CHECK(r.usbDetail.find("failed at write (errno 5") != std::string::npos);
    CHECK(r.usbDetail.find("at byte 1048576 of 3145728") != std::string::npos);
    CHECK(r.usbDetail.find("free before") != std::string::npos);
    durable::Faults rd;
    rd.failReadAfter = 2u << 20;   // the console's copy fails to read 2 MB in
    reportstore::copyToUsb(r, {usb}, &rd);
    CHECK(r.usb == reportstore::Usb::Failed && r.usbReason.find("read source") == 0);
    CHECK(r.usbDetail.find("at byte 2097152 of 3145728") != std::string::npos);
    for (const fs::Entry &e: fs::listDir(usb)) CHECK(e.name.find(".partial") == std::string::npos);   // its own: removed
    // the console's copy changed or went: said so, the drive untouched
    const auto before = snapshot(usb);
    CHECK(fs::writeFileReplace(r.localPath, data + "x"));
    reportstore::copyToUsb(r, {usb});
    CHECK(r.usb == reportstore::Usb::Failed && r.usbReason == "console copy changed");
    CHECK(fs::removeFile(r.localPath));
    reportstore::copyToUsb(r, {usb});
    CHECK(r.usb == reportstore::Usb::Failed && r.usbReason.find("console copy: errno 2") == 0);
    CHECK(snapshot(usb) == before);
    // the retry after a good copy works
    reportstore::Result r2 = reportstore::saveLocal(d + "reports/", {usb}, "B", "Validation-Report", 4, "S1", "030001", data);
    reportstore::copyToUsb(r2, {usb});
    CHECK(r2.usb == reportstore::Usb::Synced && r2.usbDetail.find("free before") != std::string::npos);
}

TEST(report_store_captures_have_their_own_budget) {
    const std::string d = tmpDir("report-captures");
    for (int i = 0; i < 4; i++) {
        char t[8];
        snprintf(t, sizeof(t), "0600%02d", i);
        CHECK(reportstore::saveLocal(d, {}, "B", "Validation-Report", 9, "S1", t, report(i)).local);
        CHECK(reportstore::saveLocal(d, {}, "B", "Captures", 9, "S1", t, std::string(200000, 'c')).local);
    }
    CHECK(reportstore::isCaptures("V7-B-Captures-run000009-S1-060000.zip"));
    CHECK(!reportstore::isCaptures("V7-B-Validation-Report-run000009-S1-060000.zip"));
    // the captures' own budget (2 sets, 300 kB) takes captures only; the reports' budget never counts them
    const int64_t oneReport = fs::fileSize(d + reportstore::listLocal(d).back());
    CHECK(reportstore::pruneLocal(d, 40, 4 * oneReport + 100, 2, 300000) == 3);
    int reports = 0, captures = 0;
    for (const std::string &n: reportstore::listLocal(d)) (reportstore::isCaptures(n) ? captures : reports)++;
    CHECK(reports == 4 && captures == 1);   // 2 asked, but 2 x 200 kB > 300 kB: the newest only
}

TEST(report_store_index_and_streamed_hash) {
    const std::string d = tmpDir("report-index");
    reportstore::Result r = reportstore::saveLocal(d, {}, "B", "Diagnostics", 1, "", "070000", report(7));
    CHECK(r.local);
    CHECK(reportstore::appendIndex(d, r, "saved"));
    CHECK(reportstore::appendIndex(d, r, "usb-failed"));
    std::string index;
    CHECK(fs::readFile(d + "INDEX.txt", index, 1000));
    CHECK(index == r.name + " " + std::to_string(r.bytes) + " " + r.sha256 + " saved\n" + r.name + " "
                   + std::to_string(r.bytes) + " " + r.sha256 + " usb-failed\n");
    std::string sha;
    uint64_t bytes = 0;
    int error = 0;
    CHECK(durable::hashFile(r.localPath, sha, bytes, error) && sha == r.sha256 && bytes == r.bytes);
    CHECK(!durable::hashFile(d + "missing.zip", sha, bytes, error) && error == ENOENT);
    CHECK(reportstore::listLocal(d).size() == 1);   // INDEX.txt is not a report
    // the incremental hash in uneven parts = the whole one
    std::string text;
    for (int i = 0; i < 1000; i++) text += (char) (i * 31 + 7);
    hash::Sha256 h;
    for (size_t at = 0, n = 1; at < text.size(); at += n, n = n * 2 + 1) h.update(text.data() + at, std::min(n, text.size() - at));
    CHECK(h.hex() == hash::sha256Hex(text));
}

// NG18-FIX3: the standalone USB export test (Validation L2) with a large file above the incident's report size: the
// small file stays on the drive, the large one is removed again once verified; nothing else on the drive changes.
TEST(report_store_export_test_small_and_large) {
    const std::string d = tmpDir("report-selftest");
    const std::string usb = fakeDrive(d + "usb0/"), local = d + "data/reports/";
    const auto before = snapshot(usb);
    std::vector<std::string> notes;
    reportstore::TestHooks hooks;
    hooks.note = [&](const std::string &l) { notes.push_back(l); };
    hooks.largeBytes = 136u << 20;
    CHECK(reportstore::exportTest(local, {usb}, "NG18FIX3-x", 5, "080000", hooks));
    CHECK(!notes.empty() && notes.back().find("result: PASSED: small 0.3 MB: synced") == 0);
    CHECK(notes.back().find("large 136.0 MB: synced") != std::string::npos);
    const auto after = snapshot(usb);
    for (const auto &kv: before) CHECK(after.count(kv.first) == 1 && after.at(kv.first) == kv.second);
    CHECK(after.size() == before.size() + 1);   // the small test file only
    const std::string small = "V7-NG18FIX3-x-ExportTest-run000005-small-080000.zip";
    CHECK(after.count(small) == 1);
    CHECK(reportstore::listLocal(local) == std::vector<std::string>{small});   // the large one is gone from the console
    // a drive that fails: the small one fails with its step and errno, the large one is not tried
    notes.clear();
    fs::ensureDir(d + "usb1");
    CHECK(fs::writeFileReplace(d + "usb1/x", "x"));
    CHECK(std::system(("chmod 555 '" + d + "usb1'").c_str()) == 0);
    const bool asRoot = fs::writeFileReplace(d + "usb1/probe", "p");   // root ignores the mode: nothing to check then
    if (!asRoot) {
        CHECK(!reportstore::exportTest(local, {d + "usb1/"}, "NG18FIX3-x", 6, "080100", hooks));
        CHECK(notes.back().find("result: FAILED: small 0.3 MB: create: errno 13") == 0);
        CHECK(notes.back().find("large") == std::string::npos);
    }
    CHECK(std::system(("chmod 755 '" + d + "usb1'").c_str()) == 0);
}

TEST(report_store_copy_of_a_report_found_after_restart) {
    // the screen knows only the name and size of a report kept on the console; the copy reads its SHA-256
    const std::string d = tmpDir("report-found");
    const std::string usb = fakeDrive(d + "usb0/");
    const reportstore::Result saved = reportstore::saveLocal(d + "reports/", {usb}, "B", "Validation-Report", 3, "S2",
                                                             "100000", report(3));
    reportstore::Result r;
    r.name = saved.name;
    r.localPath = saved.localPath;
    r.local = true;
    r.bytes = (size_t) fs::fileSize(saved.localPath);
    reportstore::copyToUsb(r, {usb});
    CHECK(r.usb == reportstore::Usb::Synced && r.sha256 == saved.sha256);
}
