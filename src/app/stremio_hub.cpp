#include "stremio_hub.h"

#include <algorithm>
#include <map>

#include "../core/json.h"
#include "../storage/library_store.h"

namespace hub {

    namespace {
        bool mediaType(const std::string &t) { return t == "movie" || t == "series"; }

        const char *originName(Origin o) { return o == Origin::Account ? "account" : "console"; }
    }

    std::string addonKey(const std::string &url) {
        uint64_t h = 1469598103934665603ULL;
        for (unsigned char c: url) {
            h ^= c;
            h *= 1099511628211ULL;
        }
        static const char *hex = "0123456789abcdef";
        std::string out(16, '0');
        for (int i = 15; i >= 0; i--) {
            out[(size_t) i] = hex[h & 15];
            h >>= 4;
        }
        return out;
    }

    void readFacts(Addon &a) {
        a.localOnly = stremio_api::localOnly(a.url);
        a.id.clear();
        a.version.clear();
        a.catalogs = a.meta = a.streams = a.subtitles = a.other = a.configurationRequired = false;
        stremio::Manifest m;
        if (a.manifestJson.empty() || !stremio::parseManifest(a.manifestJson, m)) {
            return;
        }
        a.id = m.id;
        a.version = m.version;
        if (!m.name.empty()) {
            a.name = m.name;
        }
        a.configurationRequired = m.configurationRequired;
        // what it offers for films and series (a resource without its own types uses the manifest's)
        auto offers = [&m](const char *resource) {
            for (const auto &r: m.resources) {
                if (r.name != resource) {
                    continue;
                }
                const std::vector<std::string> &types = r.types.empty() ? m.types : r.types;
                for (const auto &t: types) {
                    if (mediaType(t)) {
                        return true;
                    }
                }
                return false;   // stremio-core: the first entry of that name decides
            }
            return false;
        };
        a.catalogs = !m.catalogs.empty() || !m.searchCatalogs.empty();
        a.meta = offers("meta");
        a.streams = offers("stream");
        a.subtitles = offers("subtitles");
        a.other = !a.catalogs && !a.meta && !a.streams && !a.subtitles;
    }

    std::string unusableReason(const Addon &a) {
        if (a.localOnly) {
            return "stremio.addon_local_only";
        }
        if (a.configurationRequired) {
            return "stremio.addon_needs_configuration";
        }
        if (!a.manifestJson.empty() && a.other) {
            return "stremio.addon_other_content";
        }
        return "";
    }

    bool active(const Addon &a) {
        return a.enabled && unusableReason(a).empty();
    }

    void HubData::mergeAccount(const std::vector<stremio_api::Descriptor> &account, int *added, int *removed) {
        std::map<std::string, bool> enabledBefore;
        std::set<std::string> before;
        for (const auto &a: addons) {
            if (a.origin == Origin::Account) {
                enabledBefore[a.url] = a.enabled;
                before.insert(a.url);
            }
        }
        std::vector<Addon> next;
        std::set<std::string> urls;
        for (const auto &d: account) {
            if (!urls.insert(d.transportUrl).second || next.size() >= MAX_ADDONS) {
                continue;
            }
            Addon a;
            a.url = d.transportUrl;
            a.origin = Origin::Account;
            a.official = d.official;
            a.protectedAddon = d.protectedAddon;
            a.manifestJson = d.manifestJson;
            a.name = d.name;
            auto e = enabledBefore.find(a.url);
            if (e != enabledBefore.end()) {
                a.enabled = e->second;
            } else {
                // added on this console before, now in the account too: its on/off choice stays
                for (const auto &c: addons) {
                    if (c.origin == Origin::Console && c.url == a.url) {
                        a.enabled = c.enabled;
                    }
                }
            }
            readFacts(a);
            next.push_back(std::move(a));
        }
        int gone = 0;
        for (const auto &u: before) {
            gone += urls.count(u) == 0 ? 1 : 0;
        }
        int fresh = 0;
        for (const auto &a: next) {
            fresh += before.count(a.url) == 0 ? 1 : 0;
        }
        for (const auto &a: addons) {
            if (a.origin == Origin::Console && urls.count(a.url) == 0 && next.size() < MAX_ADDONS) {
                urls.insert(a.url);
                next.push_back(a);
            }
        }
        addons = std::move(next);
        if (added != nullptr) {
            *added = fresh;
        }
        if (removed != nullptr) {
            *removed = gone;
        }
    }

    void HubData::dropAccount() {
        addons.erase(std::remove_if(addons.begin(), addons.end(), [](const Addon &a) {
            return a.origin == Origin::Account;
        }), addons.end());
        library.clear();
        pending.clear();
        syncedAt = 0;
    }

    bool HubData::addConsole(const std::string &url, const std::string &manifestJson) {
        for (auto &a: addons) {
            if (a.url == url) {
                if (!manifestJson.empty()) {
                    a.manifestJson = manifestJson;
                    readFacts(a);
                }
                return false;
            }
        }
        if (addons.size() >= MAX_ADDONS) {
            return false;
        }
        Addon a;
        a.url = url;
        a.origin = Origin::Console;
        a.manifestJson = manifestJson;
        a.official = url == stremio_api::CINEMETA_URL || url == stremio_api::OPENSUBTITLES_URL;
        readFacts(a);
        addons.push_back(std::move(a));
        return true;
    }

    bool HubData::remove(const std::string &url) {
        auto it = std::find_if(addons.begin(), addons.end(), [&url](const Addon &a) {
            return a.url == url && a.origin == Origin::Console;
        });
        if (it == addons.end()) {
            return false;
        }
        addons.erase(it);
        return true;
    }

    bool HubData::setEnabled(const std::string &url, bool enabled) {
        for (auto &a: addons) {
            if (a.url == url) {
                a.enabled = enabled;
                return true;
            }
        }
        return false;
    }

    bool HubData::setManifest(const std::string &url, const std::string &manifestJson) {
        for (auto &a: addons) {
            if (a.url == url) {
                a.manifestJson = manifestJson;
                readFacts(a);
                return true;
            }
        }
        return false;
    }

    const Addon *HubData::find(const std::string &url) const {
        for (const auto &a: addons) {
            if (a.url == url) {
                return &a;
            }
        }
        return nullptr;
    }

    void HubData::refreshFacts() {
        for (auto &a: addons) {
            readFacts(a);
        }
    }

    std::vector<const Addon *> HubData::activeAddons(size_t limit) const {
        std::vector<const Addon *> out;
        for (const auto &a: addons) {
            if (out.size() < limit && active(a)) {
                out.push_back(&a);
            }
        }
        return out;
    }

    void HubData::mergeLibrary(std::vector<stremio_api::LibraryItem> pulled) {
        std::map<std::string, stremio_api::LibraryItem> local;
        for (auto &i: library) {
            if (pending.count(i.id) > 0) {
                local[i.id] = i;
            }
        }
        std::vector<stremio_api::LibraryItem> next;
        std::set<std::string> ids;
        for (auto &p: pulled) {
            if (!ids.insert(p.id).second) {
                continue;
            }
            auto l = local.find(p.id);
            if (l != local.end() && l->second.mtimeMs / 1000 > p.mtimeMs / 1000) {
                next.push_back(l->second);   // changed here after the account's copy: still to be sent
            } else {
                pending.erase(p.id);         // the account's copy is as new or newer (stremio-core: equal -> pulled)
                next.push_back(std::move(p));
            }
        }
        for (auto &l: local) {
            if (ids.count(l.first) == 0) {
                next.push_back(l.second);    // new here, not in the account yet
            }
        }
        if (next.size() > MAX_LIBRARY) {
            std::sort(next.begin(), next.end(), [](const stremio_api::LibraryItem &a, const stremio_api::LibraryItem &b) {
                return a.mtimeMs > b.mtimeMs;
            });
            next.resize(MAX_LIBRARY);
        }
        library = std::move(next);
    }

    const stremio_api::LibraryItem *HubData::item(const std::string &id) const {
        for (const auto &i: library) {
            if (i.id == id) {
                return &i;
            }
        }
        return nullptr;
    }

    void HubData::putItem(const stremio_api::LibraryItem &item) {
        pending.insert(item.id);
        for (auto &i: library) {
            if (i.id == item.id) {
                i = item;
                return;
            }
        }
        library.push_back(item);
    }

    void HubData::markPushed(const std::vector<std::string> &ids) {
        for (const auto &id: ids) {
            pending.erase(id);
        }
    }

    std::vector<stremio_api::LibraryItem> HubData::pendingItems() const {
        std::vector<stremio_api::LibraryItem> out;
        for (const auto &i: library) {
            if (pending.count(i.id) > 0) {
                out.push_back(i);
            }
        }
        return out;
    }

    std::vector<const stremio_api::LibraryItem *> HubData::libraryTitles(const std::string &type) const {
        std::vector<const stremio_api::LibraryItem *> out;
        for (const auto &i: library) {
            if (i.type == type && stremio_api::inLibrary(i)) {
                out.push_back(&i);
            }
        }
        std::stable_sort(out.begin(), out.end(), [](const stremio_api::LibraryItem *a, const stremio_api::LibraryItem *b) {
            return a->mtimeMs > b->mtimeMs;
        });
        return out;
    }

    std::string HubData::serialize() const {
        json::Value root = json::Value::makeObject();
        root.set("version", json::Value::makeInt(1));
        root.set("syncedAt", json::Value::makeInt(syncedAt));
        json::Value list = json::Value::makeArray();
        for (const auto &a: addons) {
            json::Value o = json::Value::makeObject();
            o.set("url", json::Value::makeString(a.url));
            o.set("origin", json::Value::makeString(originName(a.origin)));
            o.set("enabled", json::Value::makeBool(a.enabled));
            o.set("official", json::Value::makeBool(a.official));
            o.set("protected", json::Value::makeBool(a.protectedAddon));
            o.set("name", json::Value::makeString(a.name));
            json::Value m;
            if (!a.manifestJson.empty() && json::parse(a.manifestJson, m) && m.isObject()) {
                o.set("manifest", m);
            }
            list.push(o);
        }
        root.set("addons", list);
        json::Value lib = json::Value::makeArray();
        for (const auto &i: library) {
            lib.push(stremio_api::toJson(i));
        }
        root.set("library", lib);
        json::Value pend = json::Value::makeArray();
        for (const auto &id: pending) {
            pend.push(json::Value::makeString(id));
        }
        root.set("pending", pend);
        return json::write(root, false);
    }

    bool HubData::deserialize(const std::string &text, std::string *error) {
        json::Value root;
        if (!json::parse(text, root, error) || !root.isObject()) {
            return false;
        }
        if (root["version"].asInt(0) != 1) {
            if (error != nullptr) {
                *error = "unknown version";
            }
            return false;
        }
        HubData d;
        d.syncedAt = root["syncedAt"].asInt(0);
        std::set<std::string> urls;
        for (const auto &o: root["addons"].items()) {
            Addon a;
            a.url = o["url"].asString();
            if (a.url.empty() || !urls.insert(a.url).second || d.addons.size() >= MAX_ADDONS) {
                continue;
            }
            a.origin = o["origin"].asString() == "account" ? Origin::Account : Origin::Console;
            a.enabled = o["enabled"].asBool(true);
            a.official = o["official"].asBool(false);
            a.protectedAddon = o["protected"].asBool(false);
            a.name = o["name"].asString();
            if (o["manifest"].isObject()) {
                a.manifestJson = json::write(o["manifest"], false);
            }
            readFacts(a);
            d.addons.push_back(std::move(a));
        }
        stremio_api::parseLibrary(root["library"], d.library);
        for (const auto &p: root["pending"].items()) {
            if (d.item(p.asString()) != nullptr) {
                d.pending.insert(p.asString());
            }
        }
        *this = std::move(d);
        return true;
    }

    std::string resumeVideo(const stremio_api::LibraryItem &item) {
        if (item.type == "movie") {
            return item.id;
        }
        return item.state.videoId;
    }

    int importProgress(const std::vector<stremio_api::LibraryItem> &library, LibraryStore &store) {
        if (store.profileId() != iptv::ADDON_LIBRARY_ID) {
            return 0;
        }
        std::vector<const stremio_api::LibraryItem *> candidates;
        for (const auto &i: library) {
            if ((i.type == "movie" || i.type == "series") && stremio_api::inContinueWatching(i)
                && i.state.lastWatchedMs > 0 && !resumeVideo(i).empty()) {
                candidates.push_back(&i);
            }
        }
        std::stable_sort(candidates.begin(), candidates.end(),
                         [](const stremio_api::LibraryItem *a, const stremio_api::LibraryItem *b) {
            return a->state.lastWatchedMs < b->state.lastWatchedMs;
        });
        int taken = 0;
        for (const auto *i: candidates) {
            bool movie = i->type == "movie";
            iptv::ContentType type = movie ? iptv::ContentType::Movie : iptv::ContentType::Series;
            std::string video = resumeVideo(*i);
            int64_t watchedAt = i->state.lastWatchedMs / 1000;
            // the console's own record of this title is as new: it stays (it was sent to the account from here)
            const HistoryEntry *mine = store.progressOf(type, video);
            if (mine != nullptr && mine->watchedAt >= watchedAt) {
                continue;
            }
            if (!movie) {
                const HistoryEntry *current = store.seriesContinueEntry(i->id);
                if (current != nullptr && current->watchedAt >= watchedAt) {
                    continue;   // a newer episode of the series was watched here
                }
            }
            HistoryEntry e;
            e.type = type;
            e.id = video;
            e.icon = i->poster;
            e.watchedAt = watchedAt;
            e.position = (double) i->state.timeOffset / 1000.0;
            e.duration = (double) i->state.duration / 1000.0;
            if (movie) {
                e.name = i->name;
            } else {
                e.seriesId = i->id;
                e.seriesName = i->name;
                std::string sid;
                int s = 0, ep = 0;
                if (video.rfind(i->id + ":", 0) == 0 && stremio_api::episodeOf(video, sid, s, ep) && sid == i->id) {
                    e.season = s;
                    e.episode = ep;
                }
            }
            if (!movie && i->state.timeOffset <= 1000) {
                // stremio-core moved the series on to this episode (time offset 1): the next episode waits
                e.position = 0;
                store.markUpNext(e);
            } else {
                store.updateProgress(e);
            }
            taken++;
        }
        return taken;
    }

    void libraryMovies(const HubData &d, const std::string &categoryId, std::vector<iptv::Movie> &out) {
        for (const auto *i: d.libraryTitles("movie")) {
            iptv::Movie m;
            m.streamId = i->id;
            m.name = i->name;
            m.title = i->name;
            m.categoryId = categoryId;
            m.icon = i->poster;
            out.push_back(std::move(m));
        }
    }

    void librarySeries(const HubData &d, const std::string &categoryId, std::vector<iptv::Series> &out) {
        for (const auto *i: d.libraryTitles("series")) {
            iptv::Series s;
            s.seriesId = i->id;
            s.name = i->name;
            s.title = i->name;
            s.categoryId = categoryId;
            s.cover = i->poster;
            out.push_back(std::move(s));
        }
    }
}
