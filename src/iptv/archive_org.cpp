#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <vector>

#include "archive_org.h"
#include "../core/json.h"
#include "../core/url.h"

namespace archive {

    namespace {

        struct CatalogDef {
            const char *id;
            const char *name;
            const char *query;    // archive.org search terms
            const char *sort;
            bool search;          // offers search
        };

        // licensed items only ("licenseurl:*"): the uploader declared the terms
        const CatalogDef CATALOGS[] = {
                {"ia-popular", "Popular classics", "collection:(feature_films) AND mediatype:(movies)", "downloads desc",
                 true},
                {"ia-new", "Recently added", "collection:(feature_films) AND mediatype:(movies)", "addeddate desc", false},
                {"ia-comedy", "Comedy", "collection:(Comedy_Films) AND mediatype:(movies)", "downloads desc", false},
                {"ia-scifi", "Science fiction & horror", "collection:(SciFi_Horror) AND mediatype:(movies)",
                 "downloads desc", false},
                {"ia-silent", "Silent films", "collection:(silent_films) AND mediatype:(movies)", "downloads desc", false},
        };

        std::string percentDecode(const std::string &s) {
            std::string out;
            for (size_t i = 0; i < s.size(); i++) {
                if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char) s[i + 1])
                    && isxdigit((unsigned char) s[i + 2])) {
                    out += (char) strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
                    i += 2;
                } else {
                    out += s[i];
                }
            }
            return out;
        }

        // an archive.org identifier: letters, digits, "-", "_", "." (1..100)
        bool validIdentifier(const std::string &id) {
            if (id.empty() || id.size() > 100) {
                return false;
            }
            for (char c: id) {
                if (!isalnum((unsigned char) c) && c != '-' && c != '_' && c != '.') {
                    return false;
                }
            }
            return true;
        }

        // search words for title:(...): letters, digits and spaces only (no query syntax from the user)
        std::string searchWords(const std::string &query) {
            std::string out;
            bool space = false;
            for (unsigned char c: query) {
                if (isalnum(c) || c >= 0x80) {
                    if (space && !out.empty()) {
                        out += ' ';
                    }
                    out += (char) c;
                    space = false;
                } else {
                    space = true;
                }
                if (out.size() >= 80) {
                    break;
                }
            }
            return out;
        }

        std::string searchUrl(const std::string &query, const char *sort, int page) {
            // licensed items with a file the console plays (H.264 / MPEG-4 derivatives; a few popular items have none)
            std::string u = "https://archive.org/advancedsearch.php?q="
                            + url::encode(query + " AND licenseurl:* AND format:(\"h.264\" OR \"h.264 IA\" OR "
                                                  "\"h.264 HD\" OR \"MPEG4\" OR \"512Kb MPEG4\")");
            for (const char *f: {"identifier", "title", "year", "date", "description", "licenseurl"}) {
                u += "&fl%5B%5D=" + std::string(f);
            }
            u += "&sort%5B%5D=" + url::encode(sort) + "&rows=" + std::to_string(PAGE) + "&page="
                 + std::to_string(page) + "&output=json";
            return u;
        }

        // archive.org fields are a string or a list of strings
        std::string first(const json::Value &v) {
            if (v.isArray()) {
                return v.size() > 0 ? v.at(0).asString() : "";
            }
            return v.isNumber() ? std::to_string(v.asInt(0)) : v.asString();
        }

        // descriptions are HTML: tags out, entities for the common characters, spaces collapsed, at most `max` bytes
        std::string plainText(const std::string &html, size_t max) {
            std::string out;
            bool tag = false;
            for (size_t i = 0; i < html.size(); i++) {
                char c = html[i];
                if (c == '<') {
                    tag = true;
                    std::string t = html.substr(i, 4);
                    if (t == "<br>" || t == "<br/" || t == "<p>" || t == "</p>") {
                        out += ' ';
                    }
                    continue;
                }
                if (tag) {
                    tag = c != '>';
                    continue;
                }
                if (c == '&') {
                    static const struct {
                        const char *entity;
                        const char *text;
                    } ENT[] = {{"&amp;", "&"}, {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"}, {"&lt;", "<"},
                               {"&gt;", ">"}, {"&nbsp;", " "}};
                    bool done = false;
                    for (const auto &e: ENT) {
                        size_t n = strlen(e.entity);
                        if (html.compare(i, n, e.entity) == 0) {
                            out += e.text;
                            i += n - 1;
                            done = true;
                            break;
                        }
                    }
                    if (done) {
                        continue;
                    }
                }
                out += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
            }
            std::string collapsed;
            for (char c: out) {
                if (c == ' ' && (collapsed.empty() || collapsed.back() == ' ')) {
                    continue;
                }
                collapsed += c;
            }
            while (!collapsed.empty() && collapsed.back() == ' ') {
                collapsed.pop_back();
            }
            if (collapsed.size() > max) {
                size_t cut = collapsed.rfind(' ', max);
                collapsed = collapsed.substr(0, cut == std::string::npos || cut < max / 2 ? max : cut);
                while (!collapsed.empty() && ((unsigned char) collapsed.back() & 0xC0) == 0x80) {
                    collapsed.pop_back();   // never half a UTF-8 character
                }
                if (!collapsed.empty() && (unsigned char) collapsed.back() >= 0xC0) {
                    collapsed.pop_back();
                }
                collapsed += "\xE2\x80\xA6";
            }
            return collapsed;
        }

        int yearOf(const std::string &s) {
            for (size_t i = 0; i + 4 <= s.size(); i++) {
                if (isdigit((unsigned char) s[i]) && isdigit((unsigned char) s[i + 1]) && isdigit((unsigned char) s[i + 2])
                    && isdigit((unsigned char) s[i + 3]) && (i + 4 == s.size() || !isdigit((unsigned char) s[i + 4]))
                    && (i == 0 || !isdigit((unsigned char) s[i - 1]))) {
                    int y = atoi(s.substr(i, 4).c_str());
                    if (y >= 1880 && y <= 2100) {
                        return y;
                    }
                }
            }
            return 0;
        }

        std::string posterOf(const std::string &identifier) {
            return "https://archive.org/services/img/" + identifier;
        }

        // a download address: every path part encoded, "/" kept
        std::string downloadUrl(const std::string &identifier, const std::string &name) {
            std::string path;
            size_t start = 0;
            while (start <= name.size()) {
                size_t slash = name.find('/', start);
                std::string part = name.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
                path += (path.empty() ? "" : "/") + url::encode(part);
                if (slash == std::string::npos) {
                    break;
                }
                start = slash + 1;
            }
            return "https://archive.org/download/" + identifier + "/" + path;
        }

        std::string lowerAscii(std::string s) {
            for (auto &c: s) {
                c = (char) tolower((unsigned char) c);
            }
            return s;
        }

        bool endsWith(const std::string &s, const char *suffix) {
            size_t n = strlen(suffix);
            return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
        }

        std::string sizeText(int64_t bytes) {
            char b[32];
            if (bytes >= 1000ll * 1000 * 1000) {
                snprintf(b, sizeof(b), "%.1f GB", (double) bytes / 1e9);
            } else {
                snprintf(b, sizeof(b), "%d MB", (int) (bytes / 1000000));
            }
            return b;
        }
    }

    bool isInternal(const std::string &u) {
        return u.compare(0, strlen(BASE), BASE) == 0;
    }

    std::string manifestJson() {
        json::Value m = json::Value::makeObject();
        m.set("id", json::Value::makeString("org.v7player.archive"));
        m.set("version", json::Value::makeString("1.0.0"));
        m.set("name", json::Value::makeString("Internet Archive"));
        m.set("description", json::Value::makeString("Public-domain and Creative Commons films from archive.org"));
        json::Value res = json::Value::makeArray();
        for (const char *r: {"catalog", "meta", "stream"}) {
            res.push(json::Value::makeString(r));
        }
        m.set("resources", res);
        json::Value types = json::Value::makeArray();
        types.push(json::Value::makeString("movie"));
        m.set("types", types);
        json::Value prefixes = json::Value::makeArray();
        prefixes.push(json::Value::makeString(ID_PREFIX));
        m.set("idPrefixes", prefixes);
        json::Value cats = json::Value::makeArray();
        for (const auto &c: CATALOGS) {
            json::Value cat = json::Value::makeObject();
            cat.set("type", json::Value::makeString("movie"));
            cat.set("id", json::Value::makeString(c.id));
            cat.set("name", json::Value::makeString(c.name));
            json::Value extra = json::Value::makeArray();
            json::Value skip = json::Value::makeObject();
            skip.set("name", json::Value::makeString("skip"));
            extra.push(skip);
            if (c.search) {
                json::Value search = json::Value::makeObject();
                search.set("name", json::Value::makeString("search"));
                extra.push(search);
            }
            cat.set("extra", extra);
            cats.push(cat);
        }
        m.set("catalogs", cats);
        return json::write(m, false);
    }

    Plan plan(const std::string &requestUrl) {
        Plan p;
        if (!isInternal(requestUrl)) {
            return p;
        }
        std::string path = requestUrl.substr(strlen(BASE));
        if (path == "/manifest.json") {
            p.kind = Plan::Kind::Manifest;
            return p;
        }
        if (!endsWith(path, ".json")) {
            return p;
        }
        path = path.substr(1, path.size() - 6);   // without "/" and ".json"
        std::vector<std::string> parts;
        size_t start = 0;
        while (true) {
            size_t slash = path.find('/', start);
            parts.push_back(percentDecode(path.substr(start, slash == std::string::npos ? std::string::npos
                                                                                       : slash - start)));
            if (slash == std::string::npos) {
                break;
            }
            start = slash + 1;
        }
        if (parts.size() < 3 || parts[1] != "movie") {
            return p;
        }
        if (parts[0] == "catalog") {
            const CatalogDef *def = nullptr;
            for (const auto &c: CATALOGS) {
                if (parts[2] == c.id) {
                    def = &c;
                }
            }
            if (def == nullptr) {
                return p;
            }
            int skip = 0;
            std::string search;
            if (parts.size() > 3) {
                // extra: "skip=50", "search=words", "search=words&skip=50"
                std::string extra = parts[3];
                size_t at = 0;
                while (at <= extra.size()) {
                    size_t amp = extra.find('&', at);
                    std::string kv = extra.substr(at, amp == std::string::npos ? std::string::npos : amp - at);
                    if (kv.compare(0, 5, "skip=") == 0) {
                        skip = std::max(0, atoi(kv.c_str() + 5));
                    } else if (kv.compare(0, 7, "search=") == 0) {
                        search = percentDecode(kv.substr(7));
                    }
                    if (amp == std::string::npos) {
                        break;
                    }
                    at = amp + 1;
                }
            }
            std::string q = def->query;
            if (!search.empty()) {
                if (!def->search) {
                    return p;
                }
                std::string words = searchWords(search);
                if (words.empty()) {
                    return p;
                }
                q = "(" + q + ") AND title:(" + words + ")";
            }
            p.kind = Plan::Kind::Catalog;
            p.url = searchUrl(q, search.empty() ? def->sort : "downloads desc", skip / PAGE + 1);
            return p;
        }
        std::string id = parts[2];
        if (id.compare(0, strlen(ID_PREFIX), ID_PREFIX) != 0 || !validIdentifier(id.substr(strlen(ID_PREFIX)))) {
            return p;
        }
        p.identifier = id.substr(strlen(ID_PREFIX));
        p.url = "https://archive.org/metadata/" + p.identifier;
        p.kind = parts[0] == "meta" ? Plan::Kind::Meta : parts[0] == "stream" ? Plan::Kind::Stream : Plan::Kind::None;
        return p;
    }

    std::string catalogJson(const std::string &body) {
        json::Value root;
        if (!json::parse(body, root) || !root["response"]["docs"].isArray()) {
            return "";
        }
        json::Value metas = json::Value::makeArray();
        for (const auto &d: root["response"]["docs"].items()) {
            std::string identifier = first(d["identifier"]);
            std::string title = plainText(first(d["title"]), 200);
            if (!validIdentifier(identifier) || title.empty()) {
                continue;
            }
            json::Value m = json::Value::makeObject();
            m.set("id", json::Value::makeString(ID_PREFIX + identifier));
            m.set("type", json::Value::makeString("movie"));
            m.set("name", json::Value::makeString(title));
            m.set("poster", json::Value::makeString(posterOf(identifier)));
            int year = yearOf(first(d["year"]));
            if (year == 0) {
                year = yearOf(first(d["date"]));
            }
            if (year > 0) {
                m.set("releaseInfo", json::Value::makeString(std::to_string(year)));
            }
            std::string description = plainText(first(d["description"]), 400);
            if (!description.empty()) {
                m.set("description", json::Value::makeString(description));
            }
            metas.push(m);
        }
        json::Value out = json::Value::makeObject();
        out.set("metas", metas);
        return json::write(out, false);
    }

    std::string licenceName(const std::string &u) {
        std::string l = lowerAscii(u);
        size_t at = l.find("creativecommons.org/");
        if (at == std::string::npos) {
            return "";
        }
        std::string path = l.substr(at + strlen("creativecommons.org/"));
        auto version = [&path]() {
            for (size_t i = 0; i < path.size(); i++) {
                if (isdigit((unsigned char) path[i])) {
                    size_t e = i;
                    while (e < path.size() && (isdigit((unsigned char) path[e]) || path[e] == '.')) {
                        e++;
                    }
                    return " " + path.substr(i, e - i);
                }
            }
            return std::string();
        };
        if (path.compare(0, 18, "publicdomain/mark/") == 0) {
            return "Public Domain Mark" + version();
        }
        if (path.compare(0, 18, "publicdomain/zero/") == 0) {
            return "CC0" + version();
        }
        if (path.compare(0, 21, "licenses/publicdomain") == 0) {
            return "Public Domain";
        }
        if (path.compare(0, 9, "licenses/") == 0) {
            size_t slash = path.find('/', 9);
            std::string kind = path.substr(9, slash == std::string::npos ? std::string::npos : slash - 9);
            for (auto &c: kind) {
                c = (char) toupper((unsigned char) c);
            }
            return kind.empty() ? "" : "CC " + kind + version();
        }
        return "";
    }

    std::string metaJson(const std::string &body, const std::string &identifier) {
        json::Value root;
        if (!json::parse(body, root) || !root["metadata"].isObject()) {
            return "";
        }
        const json::Value &md = root["metadata"];
        json::Value m = json::Value::makeObject();
        m.set("id", json::Value::makeString(ID_PREFIX + identifier));
        m.set("type", json::Value::makeString("movie"));
        m.set("name", json::Value::makeString(plainText(first(md["title"]), 200).empty() ? identifier
                                                                                         : plainText(first(md["title"]), 200)));
        m.set("poster", json::Value::makeString(posterOf(identifier)));
        int year = yearOf(first(md["year"]));
        if (year == 0) {
            year = yearOf(first(md["date"]));
        }
        if (year > 0) {
            m.set("releaseInfo", json::Value::makeString(std::to_string(year)));
        }
        std::string description = plainText(first(md["description"]), 1200);
        std::string licence = licenceName(first(md["licenseurl"]));
        std::string credit = "Internet Archive" + (licence.empty() ? std::string() : " \xC2\xB7 " + licence);
        m.set("description", json::Value::makeString(description.empty() ? credit : description + "  (" + credit + ")"));
        std::string runtime = first(md["runtime"]);
        if (!runtime.empty()) {
            // "1:32:05" / "01:32:05" / "92 min" / "92 minutes"
            int h = 0, mi = 0, s = 0;
            if (sscanf(runtime.c_str(), "%d:%d:%d", &h, &mi, &s) == 3) {
                runtime = std::to_string(h * 60 + mi) + " min";
            } else if (sscanf(runtime.c_str(), "%d:%d", &mi, &s) == 2) {
                runtime = std::to_string(mi) + " min";
            }
            m.set("runtime", json::Value::makeString(runtime));
        }
        json::Value genres = json::Value::makeArray();
        const json::Value &subject = md["subject"];
        std::vector<std::string> subjects;
        if (subject.isArray()) {
            for (const auto &x: subject.items()) {
                subjects.push_back(x.asString());
            }
        } else if (!subject.asString().empty()) {
            // "comedy; romance" in one string
            std::string all = subject.asString();
            size_t at = 0;
            while (at <= all.size()) {
                size_t semi = all.find(';', at);
                subjects.push_back(url::trim(all.substr(at, semi == std::string::npos ? std::string::npos : semi - at)));
                if (semi == std::string::npos) {
                    break;
                }
                at = semi + 1;
            }
        }
        for (const auto &x: subjects) {
            std::string g = plainText(x, 40);
            if (!g.empty() && genres.size() < 4) {
                genres.push(json::Value::makeString(g));
            }
        }
        if (genres.size() > 0) {
            m.set("genres", genres);
        }
        std::string creator = plainText(first(md["director"]).empty() ? first(md["creator"]) : first(md["director"]), 120);
        if (!creator.empty()) {
            json::Value d = json::Value::makeArray();
            d.push(json::Value::makeString(creator));
            m.set("director", d);
        }
        json::Value out = json::Value::makeObject();
        out.set("meta", m);
        return json::write(out, false);
    }

    std::string streamsJson(const std::string &body, const std::string &identifier) {
        json::Value root;
        if (!json::parse(body, root) || !root["files"].isArray()) {
            return "";
        }
        struct File {
            std::string name;
            int height = 0;
            int64_t size = 0;
            std::string format;
        };
        std::vector<File> videos;
        json::Value subtitles = json::Value::makeArray();
        for (const auto &f: root["files"].items()) {
            std::string name = f["name"].asString();
            std::string lower = lowerAscii(name);
            if (name.empty() || name.size() > 300) {
                continue;
            }
            if ((endsWith(lower, ".srt") || endsWith(lower, ".vtt")) && subtitles.size() < 8) {
                // ".asr.srt": archive.org's automatic English transcript; "_tr" / ".tur" / "turkish": Turkish
                bool asr = endsWith(lower, ".asr.srt") || endsWith(lower, ".asr.vtt");
                std::string base = lower.substr(0, lower.size() - 4);
                bool turkish = endsWith(base, "_tr") || endsWith(base, ".tr") || endsWith(base, "-tr")
                               || endsWith(base, ".tur") || endsWith(base, "_tur") || lower.find("turk") != std::string::npos;
                json::Value s = json::Value::makeObject();
                s.set("id", json::Value::makeString(name));
                s.set("url", json::Value::makeString(downloadUrl(identifier, name)));
                s.set("lang", json::Value::makeString(turkish ? "tur" : "eng"));
                if (asr) {
                    s.set("label", json::Value::makeString("English (automatic)"));
                }
                subtitles.push(s);
                continue;
            }
            std::string format = f["format"].asString();
            std::string lf = lowerAscii(format);
            bool container = endsWith(lower, ".mp4") || endsWith(lower, ".m4v") || endsWith(lower, ".mkv");
            bool codec = lf.find("h.264") != std::string::npos || lf.find("mpeg4") != std::string::npos
                         || lf.find("matroska") != std::string::npos;
            if (!container || !codec) {
                continue;   // Ogg Theora, MPEG-2 originals, image sequences, ...
            }
            File v;
            v.name = name;
            v.format = format;
            v.height = atoi(f["height"].asString().c_str());
            if (v.height == 0) {
                v.height = (int) f["height"].asInt(0);
            }
            v.size = atoll(f["size"].asString().c_str());
            if (v.size == 0) {
                v.size = f["size"].asInt(0);
            }
            if (v.height > 1080) {
                continue;   // 4K masters: not for this console
            }
            videos.push_back(v);
        }
        // the largest file per resolution, highest resolution first, at most 4
        std::sort(videos.begin(), videos.end(), [](const File &a, const File &b) {
            return a.height != b.height ? a.height > b.height : a.size > b.size;
        });
        json::Value streams = json::Value::makeArray();
        int lastHeight = -1;
        for (const auto &v: videos) {
            if (v.height == lastHeight || streams.size() >= 4) {
                continue;
            }
            lastHeight = v.height;
            json::Value s = json::Value::makeObject();
            s.set("url", json::Value::makeString(downloadUrl(identifier, v.name)));
            // a label the quality parser knows (it ranks the streams): the nearest common height
            std::string res = v.height >= 1000 ? "1080p" : v.height >= 700 ? "720p" : v.height >= 560 ? "576p"
                              : v.height >= 470 ? "480p" : v.height >= 340 ? "360p" : v.height >= 270 ? "288p"
                              : v.height > 0 ? "240p" : "SD";
            s.set("name", json::Value::makeString("Internet Archive " + res));
            std::string desc = "H.264 \xC2\xB7 MP4";
            if (v.size > 0) {
                desc += " \xC2\xB7 \xF0\x9F\x92\xBE " + sizeText(v.size);
            }
            s.set("description", json::Value::makeString(desc));
            json::Value hints = json::Value::makeObject();
            hints.set("filename", json::Value::makeString(v.name));
            if (v.size > 0) {
                hints.set("videoSize", json::Value::makeInt(v.size));
            }
            hints.set("bingeGroup", json::Value::makeString("archive-" + res));
            s.set("behaviorHints", hints);
            if (subtitles.size() > 0) {
                s.set("subtitles", subtitles);
            }
            streams.push(s);
        }
        json::Value out = json::Value::makeObject();
        out.set("streams", streams);
        return json::write(out, false);
    }
}
