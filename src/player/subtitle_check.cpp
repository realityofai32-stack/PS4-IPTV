// NG25: see subtitle_check.h.

#include "subtitle_check.h"

#include <algorithm>
#include <cstdio>
#include <map>

#include "../core/json.h"
#include "../platform/fs.h"

namespace subcheck {

    namespace {

        bool isHex(const std::string &s) {
            if (s.size() != 16) {
                return false;
            }
            for (char c: s) {
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                    return false;
                }
            }
            return true;
        }

        // "<key>.json" or "<key>-<n>.srt|ass": the key, else ""
        std::string keyOf(const std::string &name) {
            if (name.size() < 17 || !isHex(name.substr(0, 16))) {
                return "";
            }
            const std::string rest = name.substr(16);
            if (rest == ".json" || rest == ".json.tmp") {
                return name.substr(0, 16);
            }
            if (rest.size() < 3 || rest[0] != '-') {
                return "";
            }
            size_t i = 1;
            while (i < rest.size() && rest[i] >= '0' && rest[i] <= '9') {
                i++;
            }
            const std::string ext = rest.substr(i);
            if (i == 1 || (ext != ".srt" && ext != ".ass" && ext != ".srt.tmp" && ext != ".ass.tmp")) {
                return "";
            }
            return name.substr(0, 16);
        }

        std::string jsonPath(const std::string &dir, const std::string &key) { return fs::join(dir, key + ".json"); }
    }

    bool worthChecking(const std::vector<Watch> &watched, const std::string &fileFormat) {
        std::string f = fileFormat;
        for (auto &c: f) {
            c = (char) (c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        }
        if (f.find("mkv") == std::string::npos && f.find("matroska") == std::string::npos
            && f.find("webm") == std::string::npos) {
            return false;   // the scan reads Matroska only
        }
        if (f.find("hls") != std::string::npos) {
            return false;
        }
        for (const auto &w: watched) {
            if (w.srcId > 0 && w.shownSeconds >= MIN_SHOWN_SECONDS && w.textSeconds <= 0) {
                return true;
            }
        }
        return false;
    }

    std::string key(const std::string &identity) {
        uint64_t h = 1469598103934665603ull;   // FNV-1a 64
        for (unsigned char c: identity) {
            h ^= c;
            h *= 1099511628211ull;
        }
        char buf[17];
        std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long) h);
        return buf;
    }

    std::string toJson(const Record &r) {
        json::Value o = json::Value::makeObject();
        o.set("version", json::Value::makeInt(1));
        o.set("checked_at", json::Value::makeInt(r.checkedAt));
        o.set("matroska", json::Value::makeBool(r.matroska));
        o.set("error", json::Value::makeString(r.error));
        o.set("truncated", json::Value::makeBool(r.truncated));
        o.set("summary", json::Value::makeString(r.summary));
        json::Value list = json::Value::makeArray();
        for (const auto &t: r.tracks) {
            json::Value v = json::Value::makeObject();
            v.set("number", json::Value::makeInt(t.number));
            v.set("lang", json::Value::makeString(t.lang));
            v.set("name", json::Value::makeString(t.name));
            v.set("codec", json::Value::makeString(t.codec));
            v.set("where", json::Value::makeString(t.where));
            v.set("file", json::Value::makeString(t.file));
            v.set("lines", json::Value::makeInt((int64_t) t.lines));
            list.push(std::move(v));
        }
        o.set("tracks", std::move(list));
        return json::write(o, true);
    }

    bool fromJson(const std::string &text, Record &out) {
        json::Value v;
        if (!json::parse(text, v) || !v.isObject() || v["version"].asInt(0) != 1) {
            return false;
        }
        Record r;
        r.checkedAt = v["checked_at"].asInt(0);
        r.matroska = v["matroska"].asBool(false);
        r.error = v["error"].asString();
        r.truncated = v["truncated"].asBool(false);
        r.summary = v["summary"].asString();
        for (const auto &t: v["tracks"].items()) {
            TrackRecord tr;
            tr.number = (int) t["number"].asInt(0);
            tr.lang = t["lang"].asString();
            tr.name = t["name"].asString();
            tr.codec = t["codec"].asString();
            tr.where = t["where"].asString();
            tr.file = t["file"].asString();
            tr.lines = (size_t) std::max<int64_t>(0, t["lines"].asInt(0));
            // a file name this module made, nothing else (the record is read back from the data folder)
            if (!tr.file.empty() && keyOf(tr.file).empty()) {
                tr.file.clear();
            }
            if (tr.number > 0) {
                r.tracks.push_back(std::move(tr));
            }
        }
        out = std::move(r);
        return true;
    }

    bool broken(const std::string &where) {
        using mkvscan::Where;
        for (Where w: {Where::AtStart, Where::AtEnd, Where::Elsewhere, Where::Empty, Where::Undeclared}) {
            if (where == mkvscan::whereName(w)) {
                return true;
            }
        }
        return false;
    }

    const TrackRecord *find(const Record &r, int number) {
        for (const auto &t: r.tracks) {
            if (t.number == number) {
                return &t;
            }
        }
        return nullptr;
    }

    Record check(mkvscan::Source &source, const mkvscan::Limits &limits, const std::function<bool()> &canceled,
                 const std::string &dir, const std::string &key, int64_t now, bool &stopped) {
        const mkvscan::Result res = mkvscan::scan(source, limits, canceled);
        Record r;
        r.checkedAt = now;
        r.matroska = res.matroska;
        r.error = res.error;
        r.truncated = res.truncated;
        r.summary = res.summary();
        stopped = res.error == "stopped" || (canceled && canceled());
        if (stopped) {
            return r;
        }
        for (const auto &t: res.tracks) {
            TrackRecord tr;
            tr.number = t.number;
            tr.lang = t.lang;
            tr.name = t.name;
            tr.codec = t.codec;
            tr.where = mkvscan::whereName(t.where);
            if (t.complete) {
                std::string ext;
                const std::string text = mkvscan::subtitleFile(t, ext);
                if (!text.empty()) {
                    const std::string name = key + "-" + std::to_string(t.number) + "." + ext;
                    if (fs::writeFileReplace(fs::join(dir, name), text)) {
                        tr.file = name;
                        tr.lines = t.lines.size();
                    }
                }
            }
            r.tracks.push_back(std::move(tr));
        }
        fs::writeFileReplace(jsonPath(dir, key), toJson(r));
        return r;
    }

    bool load(const std::string &dir, const std::string &key, Record &out) {
        std::string text;
        if (!fs::readFile(jsonPath(dir, key), text, 256 * 1024)) {
            return false;
        }
        return fromJson(text, out);
    }

    bool due(const std::string &dir, const std::string &key, int64_t now) {
        Record r;
        if (!load(dir, key, r)) {
            return true;
        }
        return !r.error.empty() && now - r.checkedAt >= RETRY_FAILED_SECONDS;
    }

    void trim(const std::string &dir, size_t maxRecords) {
        std::map<std::string, int64_t> records;   // key -> its JSON file's time
        std::map<std::string, std::vector<std::string>> files;
        for (const auto &e: fs::listDir(dir)) {
            const std::string k = e.dir ? std::string() : keyOf(e.name);
            if (k.empty()) {
                continue;
            }
            files[k].push_back(e.name);
            if (e.name == k + ".json") {
                records[k] = e.mtime;
            }
        }
        // files without a record (a check interrupted before it was written) go first
        std::vector<std::pair<int64_t, std::string>> order;
        for (const auto &f: files) {
            auto it = records.find(f.first);
            order.push_back({it == records.end() ? INT64_MIN : it->second, f.first});
        }
        std::sort(order.begin(), order.end());
        size_t kept = records.size();
        for (const auto &o: order) {
            const bool orphan = o.first == INT64_MIN;
            if (!orphan && kept <= maxRecords) {
                continue;
            }
            for (const auto &name: files[o.second]) {
                fs::removeFile(fs::join(dir, name));
            }
            if (!orphan) {
                kept--;
            }
        }
    }
}
