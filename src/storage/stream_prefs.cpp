#include <algorithm>
#include <vector>

#include "stream_prefs.h"
#include "../core/json.h"
#include "../platform/fs.h"
#include "../platform/log.h"

namespace {
    const char *FILE_NAME = "stream_choices.json";
    const size_t MAX_FILE = 512 * 1024;
    const size_t MAX_FIELD = 200;   // ids, keys and binge groups longer than this are not kept
}

void StreamPrefs::load() {
    entries.clear();
    changed = false;
    std::string text;
    if (!fs::readFile(fs::join(dir, FILE_NAME), text, MAX_FILE)) {
        return;   // none yet
    }
    if (!deserialize(text)) {
        LOG_W("prefs", "stream choices unreadable: starting empty");
        entries.clear();
    }
}

bool StreamPrefs::save(std::string *error) {
    if (!changed) {
        return true;
    }
    bool ok = fs::writeFileAtomic(fs::join(dir, FILE_NAME), serialize(), error);
    if (ok) {
        changed = false;
    }
    return ok;
}

const streamchoice::Remembered *StreamPrefs::item(const std::string &itemId) const {
    auto it = entries.find("i:" + itemId);
    return it == entries.end() ? nullptr : &it->second;
}

const streamchoice::Remembered *StreamPrefs::series(const std::string &seriesId) const {
    if (seriesId.empty()) {
        return nullptr;
    }
    auto it = entries.find("s:" + seriesId);
    return it == entries.end() ? nullptr : &it->second;
}

void StreamPrefs::remember(const std::string &itemId, const std::string &seriesId, const streamchoice::Remembered &r) {
    if (itemId.empty() || itemId.size() > MAX_FIELD || r.addon.size() > MAX_FIELD || r.key.size() > MAX_FIELD
        || r.bingeGroup.size() > MAX_FIELD || r.torrent.size() > 64 || seriesId.size() > MAX_FIELD) {
        return;
    }
    streamchoice::Remembered &e = entries["i:" + itemId];
    // a stream that merely played does not replace a hand-picked one of the same title with another add-on's
    if (!(e.manual && !r.manual && !e.key.empty() && e.key != r.key)) {
        e = r;
    } else {
        e.at = r.at;
    }
    if (!seriesId.empty()) {
        entries["s:" + seriesId] = r;
    }
    changed = true;
    trim();
}

void StreamPrefs::forget(const std::string &itemId) {
    changed |= entries.erase("i:" + itemId) > 0;
}

void StreamPrefs::trim() {
    while (entries.size() > MAX_ENTRIES) {
        auto oldest = entries.begin();
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            if (it->second.at < oldest->second.at) {
                oldest = it;
            }
        }
        entries.erase(oldest);
    }
}

std::string StreamPrefs::serialize() const {
    json::Value root = json::Value::makeObject();
    root.set("version", json::Value::makeInt(1));
    json::Value list = json::Value::makeObject();
    for (const auto &e: entries) {
        json::Value v = json::Value::makeObject();
        v.set("addon", json::Value::makeString(e.second.addon));
        v.set("key", json::Value::makeString(e.second.key));
        if (!e.second.bingeGroup.empty()) {
            v.set("bingeGroup", json::Value::makeString(e.second.bingeGroup));
        }
        if (!e.second.torrent.empty()) {
            v.set("torrent", json::Value::makeString(e.second.torrent));
        }
        if (e.second.manual) {
            v.set("manual", json::Value::makeBool(true));
        }
        v.set("at", json::Value::makeInt(e.second.at));
        list.set(e.first, v);
    }
    root.set("streams", list);
    return json::write(root, false);
}

bool StreamPrefs::deserialize(const std::string &text) {
    json::Value root;
    if (!json::parse(text, root) || !root.isObject() || root["version"].asInt(0) != 1 || !root["streams"].isObject()) {
        return false;
    }
    entries.clear();
    for (const auto &m: root["streams"].members()) {
        const json::Value &v = m.second;
        if ((m.first.compare(0, 2, "i:") != 0 && m.first.compare(0, 2, "s:") != 0) || m.first.size() > MAX_FIELD + 2
            || !v.isObject()) {
            continue;
        }
        streamchoice::Remembered r;
        r.addon = v["addon"].asString();
        r.key = v["key"].asString();
        r.bingeGroup = v["bingeGroup"].asString();
        r.torrent = v["torrent"].asString();
        if (r.torrent.size() != 40 && r.torrent.size() != 64) {
            r.torrent.clear();   // NG27: only an info-hash (v1 or v2) is kept
        }
        for (char c: r.torrent) {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                r.torrent.clear();
                break;
            }
        }
        r.manual = v["manual"].asBool(false);
        r.at = v["at"].asInt(0);
        if (r.key.empty() || r.key.size() > MAX_FIELD || r.addon.size() > MAX_FIELD || r.bingeGroup.size() > MAX_FIELD) {
            continue;
        }
        entries[m.first] = r;
    }
    trim();
    changed = false;
    return true;
}
