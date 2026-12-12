#include "stremio_api.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "../core/url.h"

namespace stremio_api {

    namespace {
        std::string trimSlash(std::string s) {
            while (!s.empty() && s.back() == '/') {
                s.pop_back();
            }
            return s;
        }

        json::Value str(const std::string &s) { return json::Value::makeString(s); }

        // a state number as stremio-core stores it (u64 / u32): a non-negative integer
        int64_t number(const json::Value &v) {
            if (!v.isNumber() && !v.isString()) {
                return 0;
            }
            int64_t n = v.asInt(0);
            return n < 0 ? 0 : n;
        }

        // days since 1970-01-01 of a civil date (H. Hinnant's algorithm; no time zone involved)
        int64_t daysFromCivil(int64_t y, int64_t m, int64_t d) {
            y -= m <= 2 ? 1 : 0;
            const int64_t era = (y >= 0 ? y : y - 399) / 400;
            const int64_t yoe = y - era * 400;
            const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
            const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            return era * 146097 + doe - 719468;
        }

        void civilFromDays(int64_t z, int64_t &y, int64_t &m, int64_t &d) {
            z += 719468;
            const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
            const int64_t doe = z - era * 146097;
            const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            y = yoe + era * 400;
            const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
            const int64_t mp = (5 * doy + 2) / 153;
            d = doy - (153 * mp + 2) / 5 + 1;
            m = mp + (mp < 10 ? 3 : -9);
            y += m <= 2 ? 1 : 0;
        }

        json::Value timeOrNull(int64_t ms) {
            return ms > 0 ? str(isoTime(ms)) : json::Value();
        }

        // stremio-core LibraryItem::advance_to_video
        void advanceTo(LibraryItem &item, const std::string &videoId) {
            LibraryState &s = item.state;
            s.videoId = videoId;
            s.overallTimeWatched += s.timeWatched;
            s.timeWatched = 0;
            s.flaggedWatched = 0;
            s.timeOffset = 1;
        }

        const double WATCHED_THRESHOLD = 0.7;   // stremio-core WATCHED_THRESHOLD_COEF
        const double CREDITS_THRESHOLD = 0.9;   // CREDITS_THRESHOLD_COEF
    }

    std::string methodUrl(const Endpoints &e, const std::string &method) {
        return trimSlash(e.api) + "/api/" + method;
    }

    std::string linkCreateUrl(const Endpoints &e) {
        return trimSlash(e.link) + "/api/v2/create?type=Create";
    }

    std::string linkReadUrl(const Endpoints &e, const std::string &code) {
        return trimSlash(e.link) + "/api/v2/read?type=Read&code=" + url::encode(code);
    }

    std::string loginBody(const std::string &email, const std::string &password) {
        json::Value v = json::Value::makeObject();
        v.set("type", str("Login"));
        v.set("email", str(email));
        v.set("password", str(password));
        v.set("facebook", json::Value::makeBool(false));
        return json::write(v, false);
    }

    std::string keyBody(const std::string &type, const std::string &authKey) {
        json::Value v = json::Value::makeObject();
        v.set("type", str(type));
        v.set("authKey", str(authKey));
        return json::write(v, false);
    }

    std::string collectionGetBody(const std::string &authKey) {
        json::Value v = json::Value::makeObject();
        v.set("type", str("AddonCollectionGet"));
        v.set("authKey", str(authKey));
        v.set("update", json::Value::makeBool(true));
        return json::write(v, false);
    }

    std::string datastoreGetBody(const std::string &authKey, const std::vector<std::string> &ids, bool all) {
        json::Value v = json::Value::makeObject();
        v.set("authKey", str(authKey));
        v.set("collection", str("libraryItem"));
        json::Value list = json::Value::makeArray();
        for (const auto &id: ids) {
            list.push(str(id));
        }
        v.set("ids", list);
        v.set("all", json::Value::makeBool(all));
        return json::write(v, false);
    }

    std::string datastorePutBody(const std::string &authKey, const std::vector<LibraryItem> &changes) {
        json::Value v = json::Value::makeObject();
        v.set("authKey", str(authKey));
        v.set("collection", str("libraryItem"));
        json::Value list = json::Value::makeArray();
        for (const auto &item: changes) {
            list.push(toJson(item));
        }
        v.set("changes", list);
        return json::write(v, false);
    }

    Envelope envelope(const std::string &body, json::Value &result, ApiError &error) {
        json::Value root;
        if (!json::parse(body, root) || !root.isObject()) {
            return Envelope::Unreadable;
        }
        const json::Value &err = root["error"];
        if (err.isObject()) {
            error.code = err["code"].asInt(0);
            error.message = err["message"].asString();
            return Envelope::Error;
        }
        if (err.isString()) {   // an older answer shape: {"error": "text"}
            error.code = 0;
            error.message = err.asString();
            return Envelope::Error;
        }
        if (!root.has("result")) {
            return Envelope::Unreadable;
        }
        result = root["result"];
        return Envelope::Ok;
    }

    bool sessionGone(const ApiError &e) {
        // api.strem.io: 1 "Session does not exist" (signed out elsewhere, the key expired)
        return e.code == 1;
    }

    bool parseAuth(const json::Value &result, std::string &authKey, std::string &email) {
        authKey = result["authKey"].asString();
        email = result["user"]["email"].asString();
        return !authKey.empty();
    }

    bool parseUser(const json::Value &result, std::string &email) {
        if (!result.isObject() || !result.has("_id")) {
            return false;
        }
        email = result["email"].asString();
        return true;
    }

    bool parseCollection(const json::Value &result, std::vector<Descriptor> &out) {
        const json::Value &addons = result["addons"];
        if (!addons.isArray()) {
            return false;
        }
        for (const auto &a: addons.items()) {
            Descriptor d;
            d.transportUrl = a["transportUrl"].asString();
            const json::Value &m = a["manifest"];
            if (d.transportUrl.empty() || !m.isObject()) {
                continue;
            }
            d.manifestJson = json::write(m, false);
            d.id = m["id"].asString();
            d.name = m["name"].asString();
            d.official = a["flags"]["official"].asBool(false);
            d.protectedAddon = a["flags"]["protected"].asBool(false);
            out.push_back(std::move(d));
        }
        return true;
    }

    bool localOnly(const std::string &transportUrl) {
        std::string u = url::lower(transportUrl);
        for (const char *scheme: {"http://", "https://"}) {
            for (const char *host: {"127.0.0.1", "localhost"}) {
                for (const char *port: {":11470/", ":12470/"}) {
                    if (u.rfind(std::string(scheme) + host + port, 0) == 0) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    bool parseLinkCreate(const json::Value &result, LinkCode &out, const std::string &service) {
        out.code = result["code"].asString();
        out.link = result["link"].asString();
        bool trusted = out.link.rfind("https://", 0) == 0 || (!service.empty() && out.link.rfind(service + "/", 0) == 0);
        return !out.code.empty() && trusted;
    }

    bool parseLinkRead(const json::Value &result, std::string &authKey) {
        authKey = result["authKey"].asString();
        return !authKey.empty();
    }

    bool parseLibrary(const json::Value &result, std::vector<LibraryItem> &out) {
        if (!result.isArray()) {
            return false;
        }
        for (const auto &v: result.items()) {
            if (!v.isObject()) {
                continue;   // stremio-core's VecSkipError: an unreadable item is left out
            }
            LibraryItem it;
            it.id = v["_id"].asString();
            it.type = v["type"].asString();
            if (it.id.empty() || it.type.empty()) {
                continue;
            }
            it.raw = v;
            it.name = v["name"].asString();
            it.poster = v["poster"].isString() ? v["poster"].asString() : "";
            it.removed = v["removed"].asBool(false);
            it.temp = v["temp"].asBool(false);
            it.ctimeMs = v["_ctime"].isString() ? parseIsoTime(v["_ctime"].asString()) : 0;
            it.mtimeMs = v["_mtime"].isString() ? parseIsoTime(v["_mtime"].asString())
                                                : v["_mtime"].isNumber() ? v["_mtime"].asInt(0) : 0;
            const json::Value &s = v["state"];
            it.state.lastWatchedMs = s["lastWatched"].isString() ? parseIsoTime(s["lastWatched"].asString()) : 0;
            it.state.timeWatched = number(s["timeWatched"]);
            it.state.timeOffset = number(s["timeOffset"]);
            it.state.overallTimeWatched = number(s["overallTimeWatched"]);
            it.state.timesWatched = number(s["timesWatched"]);
            it.state.flaggedWatched = number(s["flaggedWatched"]);
            it.state.duration = number(s["duration"]);
            it.state.videoId = s["video_id"].isString() ? s["video_id"].asString() : "";
            out.push_back(std::move(it));
        }
        return true;
    }

    json::Value toJson(const LibraryItem &item) {
        json::Value v = item.raw.isObject() ? item.raw : json::Value::makeObject();
        v.set("_id", str(item.id));
        v.set("name", str(item.name));
        v.set("type", str(item.type));
        v.set("poster", str(item.poster));   // stremio-core reads "" as none
        if (!v["posterShape"].isString()) {
            v.set("posterShape", str("poster"));
        }
        v.set("removed", json::Value::makeBool(item.removed));
        v.set("temp", json::Value::makeBool(item.temp));
        v.set("_ctime", timeOrNull(item.ctimeMs));
        v.set("_mtime", str(isoTime(item.mtimeMs)));
        json::Value s = v["state"].isObject() ? v["state"] : json::Value::makeObject();
        s.set("lastWatched", timeOrNull(item.state.lastWatchedMs));
        s.set("timeWatched", json::Value::makeInt(item.state.timeWatched));
        s.set("timeOffset", json::Value::makeInt(item.state.timeOffset));
        s.set("overallTimeWatched", json::Value::makeInt(item.state.overallTimeWatched));
        s.set("timesWatched", json::Value::makeInt(item.state.timesWatched));
        s.set("flaggedWatched", json::Value::makeInt(item.state.flaggedWatched));
        s.set("duration", json::Value::makeInt(item.state.duration));
        s.set("video_id", item.state.videoId.empty() ? json::Value() : str(item.state.videoId));
        if (!s["noNotif"].isBool()) {
            s.set("noNotif", json::Value::makeBool(false));
        }
        v.set("state", s);
        if (!v["behaviorHints"].isObject()) {
            json::Value h = json::Value::makeObject();
            h.set("defaultVideoId", json::Value());
            h.set("featuredVideoId", json::Value());
            h.set("hasScheduledVideos", json::Value::makeBool(false));
            v.set("behaviorHints", h);
        }
        return v;
    }

    std::string isoTime(int64_t unixMs) {
        int64_t secs = unixMs / 1000;
        int64_t ms = unixMs % 1000;
        if (ms < 0) {
            ms += 1000;
            secs -= 1;
        }
        int64_t days = secs / 86400;
        int64_t rem = secs % 86400;
        if (rem < 0) {
            rem += 86400;
            days -= 1;
        }
        int64_t y, m, d;
        civilFromDays(days, y, m, d);
        char buf[160];
        if (ms != 0) {
            std::snprintf(buf, sizeof buf, "%04lld-%02lld-%02lldT%02lld:%02lld:%02lld.%03lldZ", (long long) y,
                          (long long) m, (long long) d, (long long) (rem / 3600), (long long) (rem / 60 % 60),
                          (long long) (rem % 60), (long long) ms);
        } else {
            std::snprintf(buf, sizeof buf, "%04lld-%02lld-%02lldT%02lld:%02lld:%02lldZ", (long long) y, (long long) m,
                          (long long) d, (long long) (rem / 3600), (long long) (rem / 60 % 60), (long long) (rem % 60));
        }
        return buf;
    }

    int64_t parseIsoTime(const std::string &t) {
        // YYYY-MM-DDTHH:MM:SS[.fraction](Z|+HH:MM|-HH:MM)
        if (t.size() < 19 || t[4] != '-' || t[7] != '-' || (t[10] != 'T' && t[10] != ' ') || t[13] != ':'
            || t[16] != ':') {
            return 0;
        }
        auto num = [&t](size_t at, size_t len, int64_t &out) {
            out = 0;
            for (size_t i = at; i < at + len; i++) {
                if (t[i] < '0' || t[i] > '9') {
                    return false;
                }
                out = out * 10 + (t[i] - '0');
            }
            return true;
        };
        int64_t y, mo, d, h, mi, s;
        if (!num(0, 4, y) || !num(5, 2, mo) || !num(8, 2, d) || !num(11, 2, h) || !num(14, 2, mi) || !num(17, 2, s)
            || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60) {
            return 0;
        }
        size_t i = 19;
        int64_t ms = 0;
        if (i < t.size() && t[i] == '.') {
            i++;
            int digits = 0;
            while (i < t.size() && t[i] >= '0' && t[i] <= '9') {
                if (digits < 3) {
                    ms = ms * 10 + (t[i] - '0');
                }
                digits++;
                i++;
            }
            for (; digits < 3; digits++) {
                ms *= 10;
            }
        }
        int64_t offset = 0;
        if (i < t.size() && (t[i] == '+' || t[i] == '-') && i + 6 <= t.size() && t[i + 3] == ':') {
            int64_t oh, om;
            if (!num(i + 1, 2, oh) || !num(i + 4, 2, om)) {
                return 0;
            }
            offset = (t[i] == '+' ? 1 : -1) * (oh * 3600 + om * 60);
        }
        int64_t secs = daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s - offset;
        return secs * 1000 + ms;
    }

    LibraryItem newItem(const std::string &id, const std::string &type, const std::string &name,
                        const std::string &poster, int64_t nowMs) {
        LibraryItem it;
        it.id = id;
        it.type = type;
        it.name = name;
        it.poster = poster;
        it.removed = true;
        it.temp = true;
        it.ctimeMs = nowMs;
        it.mtimeMs = nowMs;
        it.state.lastWatchedMs = nowMs;
        return it;
    }

    void timeChanged(LibraryItem &item, const std::string &videoId, int64_t timeMs, int64_t durationMs, int64_t nowMs) {
        LibraryState &s = item.state;
        timeMs = std::max<int64_t>(0, timeMs);
        durationMs = std::max<int64_t>(0, durationMs);
        s.lastWatchedMs = nowMs;
        if (s.videoId != videoId) {
            s.videoId = videoId;
            s.overallTimeWatched += s.timeWatched;
            s.timeWatched = 0;
            s.flaggedWatched = 0;
        } else {
            int64_t delta = std::max<int64_t>(0, timeMs - s.timeOffset);
            s.timeWatched += delta;
            s.overallTimeWatched += delta;
        }
        if (timeMs > s.timeOffset) {
            s.timeOffset = timeMs;
            s.duration = durationMs;
        }
        if (s.flaggedWatched == 0 && s.duration > 0 && (double) s.timeWatched > (double) s.duration * WATCHED_THRESHOLD) {
            s.flaggedWatched = 1;
            s.timesWatched += 1;
        }
        if (item.temp && s.timesWatched == 0) {
            item.removed = true;
        }
        if (item.removed) {
            item.temp = true;
        }
    }

    void seeked(LibraryItem &item, const std::string &videoId, int64_t timeMs, int64_t durationMs, int64_t nowMs) {
        LibraryState &s = item.state;
        s.lastWatchedMs = nowMs;
        if (s.videoId != videoId) {
            // a seek in another video than the one recorded (the player's first time update had not come yet)
            s.videoId = videoId;
            s.overallTimeWatched += s.timeWatched;
            s.timeWatched = 0;
            s.flaggedWatched = 0;
        }
        s.timeOffset = std::max<int64_t>(0, timeMs);
        s.duration = std::max<int64_t>(0, durationMs);
    }

    void unload(LibraryItem &item, const std::string &nextVideoId) {
        LibraryState &s = item.state;
        if (s.duration > 0 && (double) s.timeOffset > (double) s.duration * CREDITS_THRESHOLD) {
            s.timeOffset = 0;
            if (!nextVideoId.empty()) {
                advanceTo(item, nextVideoId);
            }
        }
    }

    void addToLibrary(LibraryItem &item) {
        item.removed = false;
        item.temp = false;
    }

    void removeFromLibrary(LibraryItem &item) {
        item.removed = true;
        item.temp = false;
    }

    bool inContinueWatching(const LibraryItem &item) {
        return item.type != "other" && (!item.removed || item.temp) && item.state.timeOffset > 0;
    }

    bool inLibrary(const LibraryItem &item) {
        return !item.removed && (item.type == "movie" || item.type == "series");
    }

    bool sameExceptMtime(const LibraryItem &a, const LibraryItem &b) {
        const LibraryState &x = a.state;
        const LibraryState &y = b.state;
        return a.id == b.id && a.name == b.name && a.type == b.type && a.poster == b.poster && a.removed == b.removed
               && a.temp == b.temp && a.ctimeMs == b.ctimeMs && x.lastWatchedMs == y.lastWatchedMs
               && x.timeWatched == y.timeWatched && x.timeOffset == y.timeOffset
               && x.overallTimeWatched == y.overallTimeWatched && x.timesWatched == y.timesWatched
               && x.flaggedWatched == y.flaggedWatched && x.duration == y.duration && x.videoId == y.videoId;
    }

    bool episodeOf(const std::string &videoId, std::string &seriesId, int &season, int &episode) {
        size_t b = videoId.rfind(':');
        if (b == std::string::npos || b == 0) {
            return false;
        }
        size_t a = videoId.rfind(':', b - 1);
        if (a == std::string::npos || a == 0) {
            return false;
        }
        std::string s = videoId.substr(a + 1, b - a - 1);
        std::string e = videoId.substr(b + 1);
        auto digits = [](const std::string &x) {
            return !x.empty() && x.size() <= 5 && std::all_of(x.begin(), x.end(), [](char c) { return c >= '0' && c <= '9'; });
        };
        if (!digits(s) || !digits(e)) {
            return false;
        }
        seriesId = videoId.substr(0, a);
        season = std::atoi(s.c_str());
        episode = std::atoi(e.c_str());
        return true;
    }
}
