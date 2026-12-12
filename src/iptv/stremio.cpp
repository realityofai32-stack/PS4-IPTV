#include <algorithm>
#include <cstdlib>
#include <map>

#include "stremio.h"
#include "archive_org.h"
#include "../core/json.h"
#include "../player/tracks.h"
#include "../core/url.h"
#include "../i18n/i18n.h"

namespace stremio {

    namespace {
        const char *const MANIFEST = "/manifest.json";

        std::string lower(std::string s) {
            for (char &c: s) {
                if (c >= 'A' && c <= 'Z') {
                    c = (char) (c - 'A' + 'a');
                }
            }
            return s;
        }

        bool startsWithNoCase(const std::string &s, const char *prefix) {
            size_t n = std::char_traits<char>::length(prefix);
            return s.size() >= n && lower(s.substr(0, n)) == prefix;
        }

        // a string, or the strings of an array, joined
        std::string text(const json::Value &v, size_t max = 6) {
            if (v.isString()) {
                return v.asString();
            }
            std::string out;
            size_t n = 0;
            for (const auto &i: v.items()) {
                std::string s = i.isString() ? i.asString() : i["name"].asString();
                if (s.empty()) {
                    continue;
                }
                out += (out.empty() ? "" : ", ") + s;
                if (++n >= max) {
                    break;
                }
            }
            return out;
        }

        float rating(const json::Value &v) {
            double r = v.isString() ? strtod(v.asString().c_str(), nullptr) : v.asDouble(0);
            return r > 0 && r <= 10 ? (float) r : 0;
        }

        int number(const json::Value &v) {
            int64_t n = v.isString() ? strtol(v.asString().c_str(), nullptr, 10) : v.asInt(0);
            return n > 0 && n < 100000 ? (int) n : 0;
        }

        const json::Value *metasOf(const std::string &body, json::Value &root) {
            if (!json::parse(body, root) || !root.isObject() || !root["metas"].isArray()) {
                return nullptr;
            }
            return &root["metas"];
        }

        // year: "year" when given, else from releaseInfo / released
        int yearOfMeta(const json::Value &m) {
            int y = number(m["year"]);
            if (y >= 1880 && y <= 2100) {
                return y;
            }
            y = yearOf(m["releaseInfo"].asString());
            return y != 0 ? y : yearOf(m["released"].asString());
        }
    }

    std::string manifestUrl(const std::string &input, std::string &error) {
        std::string s = url::trim(input);
        if (archive::isInternal(s)) {
            return archive::MANIFEST;   // the built-in Internet Archive add-on
        }
        if (startsWithNoCase(s, "stremio://")) {
            s = "https://" + s.substr(10);   // an "install" link
        }
        if (!startsWithNoCase(s, "http://") && !startsWithNoCase(s, "https://")) {
            error = i18n::tr("stremio.error_address");
            return "";
        }
        size_t hostStart = s.find("://") + 3;
        if (hostStart >= s.size() || s[hostStart] == '/' || s.find_first_of(" \t\r\n") != std::string::npos) {
            error = i18n::tr("stremio.error_address");
            return "";
        }
        size_t m = lower(s).find("/manifest.json");
        if (m != std::string::npos) {
            return s.substr(0, m) + MANIFEST;
        }
        size_t q = s.find_first_of("?#");
        if (q != std::string::npos) {
            s = s.substr(0, q);
        }
        while (!s.empty() && s.back() == '/') {
            s.pop_back();
        }
        // NG27: an add-on's configuration page ("<base>[/<settings>]/configure", the Stremio SDK's): its manifest is
        // beside it
        const std::string page = "/configure";
        if (s.size() > hostStart + page.size() && lower(s.substr(s.size() - page.size())) == page
            && s.find('/', hostStart) < s.size() - page.size() + 1) {
            s = s.substr(0, s.size() - page.size());
        }
        return s + MANIFEST;
    }

    std::string baseOf(const std::string &manifest) {
        size_t n = std::char_traits<char>::length(MANIFEST);
        if (manifest.size() > n && lower(manifest.substr(manifest.size() - n)) == MANIFEST) {
            return manifest.substr(0, manifest.size() - n);
        }
        return manifest;
    }

    bool parseManifest(const std::string &body, Manifest &out) {
        json::Value v;
        if (!json::parse(body, v) || !v.isObject() || v["id"].asString().empty()
            || (!v["resources"].isArray() && !v["catalogs"].isArray())) {
            return false;
        }
        out = Manifest();
        out.id = v["id"].asString();
        out.name = v["name"].asString(out.id);
        out.version = v["version"].asString();
        auto strings = [](const json::Value &list, std::vector<std::string> &into) {
            for (const auto &t: list.items()) {
                if (t.isString() && !t.asString().empty() && into.size() < 32) {
                    into.push_back(t.asString());
                }
            }
        };
        strings(v["types"], out.types);
        strings(v["idPrefixes"], out.idPrefixes);
        for (const auto &r: v["resources"].items()) {
            Resource res;
            res.name = r.isString() ? r.asString() : r["name"].asString();
            if (res.name.empty() || out.resources.size() >= 16) {
                continue;
            }
            if (!r.isString()) {
                strings(r["types"], res.types);
                strings(r["idPrefixes"], res.idPrefixes);
            }
            out.meta |= res.name == "meta";
            out.stream |= res.name == "stream";
            out.subtitles |= res.name == "subtitles";
            out.resources.push_back(std::move(res));
        }
        out.configurationRequired = v["behaviorHints"]["configurationRequired"].asBool(false);
        std::map<std::string, int> perType;
        for (const auto &c: v["catalogs"].items()) {
            Catalog cat;
            cat.type = c["type"].asString();
            cat.id = c["id"].asString();
            cat.name = c["name"].asString(cat.id);
            if ((cat.type != "movie" && cat.type != "series") || cat.id.empty()) {
                continue;
            }
            bool required = false;
            bool searchRequired = false;
            for (const auto &e: c["extraRequired"].items()) {
                if (e.asString() == "search") {
                    searchRequired = true;
                } else {
                    required = true;
                }
            }
            for (const auto &e: c["extra"].items()) {
                std::string extra = e["name"].asString();
                bool isRequired = e["isRequired"].asBool(false);
                cat.pages |= extra == "skip";
                cat.search |= extra == "search";
                if (isRequired) {
                    (extra == "search" ? searchRequired : required) = true;
                }
            }
            for (const auto &e: c["extraSupported"].items()) {
                cat.pages |= e.asString() == "skip";
                cat.search |= e.asString() == "search";
            }
            cat.search |= searchRequired;
            // a catalog that answers a search (Cinemeta's "search" catalogs need one; others take one optionally)
            if (cat.search && !required && out.searchCatalogs.size() < MAX_SEARCH_CATALOGS) {
                out.searchCatalogs.push_back(cat);
            }
            if (required || searchRequired || perType[cat.type] >= MAX_CATALOGS) {
                continue;   // a search / required value catalog lists nothing by itself
            }
            perType[cat.type]++;
            out.catalogs.push_back(cat);
        }
        return true;
    }

    bool answers(const Manifest &m, const std::string &resource, const std::string &type, const std::string &id) {
        for (const auto &r: m.resources) {
            if (r.name != resource) {
                continue;
            }
            const std::vector<std::string> &types = r.types.empty() ? m.types : r.types;
            const std::vector<std::string> &prefixes = r.idPrefixes.empty() ? m.idPrefixes : r.idPrefixes;
            bool typeOk = types.empty() || std::find(types.begin(), types.end(), type) != types.end();
            bool idOk = prefixes.empty();
            for (const auto &p: prefixes) {
                idOk |= id.compare(0, p.size(), p) == 0;
            }
            if (typeOk && idOk) {
                return true;
            }
        }
        return false;
    }

    bool subtitlesOnly(const Manifest &m) {
        return m.subtitles && !m.stream && m.catalogs.empty();
    }

    std::string subtitlesUrl(const std::string &base, const std::string &type, const std::string &id,
                             const VideoInfo &video) {
        std::string extra;
        auto add = [&extra](const char *key, const std::string &value) {
            if (!value.empty()) {
                extra += (extra.empty() ? "" : "&") + std::string(key) + "=" + url::encode(value);
            }
        };
        add("filename", video.filename);
        add("videoSize", video.size > 0 ? std::to_string(video.size) : std::string());
        add("videoHash", video.hash);
        return base + "/subtitles/" + url::encode(type) + "/" + url::encode(id) + (extra.empty() ? "" : "/" + extra)
               + ".json";
    }

    bool parseSubtitles(const std::string &body, std::vector<Subtitle> &out, std::string *why) {
        out.clear();
        json::Value root;
        auto fail = [why](const char *reason) {
            if (why) {
                *why = reason;
            }
            return false;
        };
        if (!json::parse(body, root)) {
            size_t at = body.find_first_not_of(" \t\r\n");
            if (at == std::string::npos) {
                return fail("an empty answer");
            }
            return fail(body[at] == '<' ? "an HTML page, not JSON" : "not JSON");
        }
        if (!root.isObject()) {
            return fail("JSON that is not an object");
        }
        if (!root["subtitles"].isArray()) {
            // NG28: {} or {"subtitles": null}: the add-on has nothing for this title (not a failure); an error report
            // ({"error": ...}) or another list is one
            if (root["subtitles"].isNull() && root["error"].isNull()) {
                return true;
            }
            return fail(root["error"].isNull() ? "a subtitles entry that is not a list" : "an error report");
        }
        for (const auto &v: root["subtitles"].items()) {
            if (out.size() >= MAX_SUBTITLES) {
                break;
            }
            Subtitle sub;
            sub.url = v["url"].asString();
            if (!startsWithNoCase(sub.url, "http://") && !startsWithNoCase(sub.url, "https://")) {
                continue;
            }
            sub.id = v["id"].asString();
            sub.lang = v["lang"].asString();
            std::string release = v["movieReleaseName"].asString(v["subtitleFileName"].asString());
            sub.label = v["label"].asString(release);
            sub.release = v["label"].asString().empty() ? release : v["label"].asString();
            int64_t fps = v["fpsMilli"].asInt(0);
            sub.fpsMilli = fps > 0 && fps < 1000000 ? (int) fps : 0;
            sub.hashMatch = v["m"].asString() == "h";
            out.push_back(std::move(sub));
        }
        return true;
    }

    namespace {
        // lower-case words of a release name: "Movie.2019.1080p.WEB-DL.x264-GRP" -> movie 2019 1080p web dl x264 grp
        std::vector<std::string> releaseTokens(const std::string &name) {
            std::vector<std::string> out;
            std::string cur;
            auto flush = [&out, &cur]() {
                if (cur.size() >= 2 && std::find(out.begin(), out.end(), cur) == out.end() && out.size() < 40) {
                    out.push_back(cur);
                }
                cur.clear();
            };
            for (char c: name) {
                bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
                if (alnum) {
                    cur += (char) ((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
                } else {
                    flush();
                }
            }
            flush();
            return out;
        }
    }

    std::vector<Subtitle> rankSubtitles(std::vector<Subtitle> list, const std::vector<std::string> &languages,
                                        const std::string &filename, size_t perLanguage, size_t total) {
        std::vector<std::string> fileTokens = releaseTokens(filename);
        struct Scored {
            Subtitle sub;
            size_t language;
            int shared;
            size_t order;
        };
        std::vector<Scored> scored;
        for (size_t i = 0; i < list.size(); i++) {
            std::string code = tracks::normalizeLanguage(list[i].lang);
            size_t lang = languages.size();
            for (size_t k = 0; k < languages.size(); k++) {
                if (!code.empty() && tracks::normalizeLanguage(languages[k]) == code) {
                    lang = k;
                    break;
                }
            }
            if (lang == languages.size()) {
                continue;   // a language nobody asked for: never downloaded automatically
            }
            int shared = 0;
            for (const auto &t: releaseTokens(list[i].release)) {
                shared += std::find(fileTokens.begin(), fileTokens.end(), t) != fileTokens.end();
            }
            scored.push_back({std::move(list[i]), lang, shared, i});
        }
        std::stable_sort(scored.begin(), scored.end(), [](const Scored &a, const Scored &b) {
            if (a.language != b.language) {
                return a.language < b.language;
            }
            if (a.sub.hashMatch != b.sub.hashMatch) {
                return a.sub.hashMatch;
            }
            if (a.shared != b.shared) {
                return a.shared > b.shared;
            }
            return a.order < b.order;
        });
        std::vector<Subtitle> out;
        std::map<size_t, size_t> perLang;
        for (auto &s: scored) {
            if (out.size() >= total) {
                break;
            }
            if (perLang[s.language]++ < perLanguage) {
                out.push_back(std::move(s.sub));
            }
        }
        return out;
    }

    std::string catalogUrl(const std::string &base, const Catalog &c, int skip) {
        return base + "/catalog/" + url::encode(c.type) + "/" + url::encode(c.id)
               + (skip > 0 ? "/skip=" + std::to_string(skip) : "") + ".json";
    }

    std::string searchUrl(const std::string &base, const Catalog &c, const std::string &query) {
        return base + "/catalog/" + url::encode(c.type) + "/" + url::encode(c.id) + "/search=" + url::encode(query)
               + ".json";
    }

    std::string metaUrl(const std::string &base, const std::string &type, const std::string &id) {
        return base + "/meta/" + url::encode(type) + "/" + url::encode(id) + ".json";
    }

    std::string streamUrl(const std::string &base, const std::string &type, const std::string &id) {
        return base + "/stream/" + url::encode(type) + "/" + url::encode(id) + ".json";
    }

    std::string categoryId(const Catalog &c) {
        return c.type + "/" + c.id;
    }

    std::string posterOf(const std::string &poster, const std::string &id) {
        if (!poster.empty() || id.size() < 3 || id.size() > 12 || id.compare(0, 2, "tt") != 0) {
            return poster;
        }
        for (size_t i = 2; i < id.size(); i++) {
            if (id[i] < '0' || id[i] > '9') {
                return poster;
            }
        }
        // NG28: an add-on that gives no poster for an IMDb title: the poster Stremio itself shows for it (Cinemeta's)
        return "https://images.metahub.space/poster/medium/" + id + "/img";
    }

    bool parseMovies(const std::string &body, const std::string &category, std::vector<iptv::Movie> &out, int &count) {
        json::Value root;
        const json::Value *metas = metasOf(body, root);
        if (metas == nullptr) {
            return false;
        }
        count = (int) metas->size();
        for (const auto &m: metas->items()) {
            iptv::Movie x;
            x.streamId = m["id"].asString();
            std::string type = m["type"].asString("movie");
            if (x.streamId.empty() || type != "movie") {
                continue;
            }
            x.name = m["name"].asString(x.streamId);
            x.title = x.name;
            x.categoryId = category;
            x.icon = posterOf(m["poster"].asString(), x.streamId);
            x.rating = rating(m["imdbRating"]);
            x.year = yearOfMeta(m);
            out.push_back(std::move(x));
        }
        return true;
    }

    bool parseSeries(const std::string &body, const std::string &category, std::vector<iptv::Series> &out, int &count) {
        json::Value root;
        const json::Value *metas = metasOf(body, root);
        if (metas == nullptr) {
            return false;
        }
        count = (int) metas->size();
        for (const auto &m: metas->items()) {
            iptv::Series x;
            x.seriesId = m["id"].asString();
            std::string type = m["type"].asString("series");
            if (x.seriesId.empty() || type != "series") {
                continue;
            }
            x.name = m["name"].asString(x.seriesId);
            x.title = x.name;
            x.categoryId = category;
            x.cover = posterOf(m["poster"].asString(), x.seriesId);
            x.plot = m["description"].asString();
            x.rating = rating(m["imdbRating"]);
            x.year = yearOfMeta(m);
            out.push_back(std::move(x));
        }
        return true;
    }

    bool parseMovieMeta(const std::string &body, iptv::MovieInfo &out) {
        json::Value root;
        if (!json::parse(body, root) || !root["meta"].isObject() || root["meta"]["id"].asString().empty()) {
            return false;
        }
        const json::Value &m = root["meta"];
        out.streamId = m["id"].asString();
        out.plot = m["description"].asString();
        out.genre = text(m["genres"], 4);
        out.director = text(m["director"], 2);
        out.cast = text(m["cast"], 6);
        std::string released = m["released"].asString();
        out.releaseDate = released.size() >= 10 ? released.substr(0, 10) : m["releaseInfo"].asString();
        out.coverBig = posterOf(m["poster"].asString(), out.streamId);
        out.backdrop = m["background"].asString();
        out.rating = rating(m["imdbRating"]);
        out.durationSeconds = runtimeSeconds(m["runtime"].asString());
        return true;
    }

    bool parseSeriesMeta(const std::string &body, iptv::SeriesInfo &out) {
        json::Value root;
        if (!json::parse(body, root) || !root["meta"].isObject() || root["meta"]["id"].asString().empty()) {
            return false;
        }
        const json::Value &m = root["meta"];
        iptv::Series &s = out.series;
        out.seriesId = m["id"].asString();
        s.seriesId = out.seriesId;
        s.name = m["name"].asString(out.seriesId);
        s.title = s.name;
        s.cover = posterOf(m["poster"].asString(), out.seriesId);
        s.backdrop = m["background"].asString();
        s.plot = m["description"].asString();
        s.genre = text(m["genres"], 4);
        s.director = text(m["director"], 2);
        s.cast = text(m["cast"], 6);
        s.rating = rating(m["imdbRating"]);
        s.year = yearOfMeta(m);
        std::map<int, iptv::Season> seasons;
        for (const auto &v: m["videos"].items()) {
            iptv::Episode e;
            e.id = v["id"].asString();
            if (e.id.empty()) {
                continue;
            }
            e.season = v.has("season") ? std::max(0, number(v["season"])) : 1;
            if (v.has("season") && v["season"].asInt(-1) == 0) {
                e.season = 0;   // specials
            }
            e.number = number(v.has("episode") ? v["episode"] : v["number"]);
            e.title = v["title"].asString(v["name"].asString());
            e.image = v["thumbnail"].asString();
            e.plot = v["overview"].asString(v["description"].asString());
            iptv::Season &season = seasons[e.season];
            season.number = e.season;
            season.episodes.push_back(std::move(e));
        }
        out.seasons.clear();
        for (auto &kv: seasons) {
            std::stable_sort(kv.second.episodes.begin(), kv.second.episodes.end(),
                             [](const iptv::Episode &a, const iptv::Episode &b) { return a.number < b.number; });
            out.seasons.push_back(std::move(kv.second));
        }
        return true;
    }

    namespace {
        void readStreams(const json::Value &list, Streams &out) {
        for (const auto &s: list.items()) {
            std::string raw = s["url"].asString();
            std::string u = url::lowerScheme(raw);
            bool direct = startsWithNoCase(u, "http://") || startsWithNoCase(u, "https://");
            Stream st;
            if (!direct) {
                // NG27: a torrent - {infoHash, fileIdx, sources} or a magnet link as its url
                torrent::Ref ref;
                std::string hex;
                if (!s["infoHash"].asString().empty() && torrent::parseInfoHash(s["infoHash"].asString(), hex)) {
                    ref.infoHash = hex;
                } else if (torrent::isMagnet(raw)) {
                    torrent::parseMagnet(raw, ref);
                }
                if (!ref.valid()) {
                    out.skipped++;
                    if (!s["ytId"].asString().empty()) {
                        out.skippedYouTube++;
                    } else if (!s["externalUrl"].asString().empty()) {
                        out.skippedExternal++;
                    } else {
                        out.skippedOther++;   // nzbUrl, rarUrls / zipUrls / 7zipUrls / tgzUrls / tarUrls, another scheme
                    }
                    continue;
                }
                if (s["fileIdx"].isNumber()) {
                    int64_t fi = s["fileIdx"].asInt(-1);
                    ref.fileIdx = fi >= 0 && fi < 100000 ? (int) fi : -1;
                }
                std::vector<std::string> extra;
                for (const auto &src: s["sources"].items()) {
                    if (extra.size() < 100) {
                        extra.push_back(src.asString());
                    }
                }
                torrent::addStremioSources(ref, extra);
                ref.filename = s["behaviorHints"]["filename"].asString().substr(0, 500);
                ref.name = s["title"].asString(s["description"].asString()).substr(0, 300);
                st.torrent = ref;
                u = torrent::canonicalMagnet(ref);
            }
            st.url = u;
            st.label = s["name"].asString(s["title"].asString());
            st.name = s["name"].asString();
            st.description = s["description"].asString(s["title"].asString());
            const json::Value &hints = s["behaviorHints"];
            st.filename = hints["filename"].asString();
            st.videoSize = std::max<int64_t>(0, hints["videoSize"].asInt(0));
            st.videoHash = hints["videoHash"].asString();
            st.bingeGroup = hints["bingeGroup"].asString();
            if (st.bingeGroup.size() > 200) {
                st.bingeGroup.clear();
            }
            st.countryLimited = hints["countryWhitelist"].isArray() && hints["countryWhitelist"].size() > 0;
            // (notWebReady: for web players only; this native player opens those streams as any other)
            for (const auto &sub: s["subtitles"].items()) {
                std::string su = sub["url"].asString();
                if ((!startsWithNoCase(su, "http://") && !startsWithNoCase(su, "https://"))
                    || st.subtitles.size() >= MAX_STREAM_SUBTITLES) {
                    continue;   // subtitles inside a torrent, a local streaming server address, ...
                }
                st.subtitles.push_back({su, sub["lang"].asString(), sub["label"].asString()});
            }
            bool cannotSend = false;
            for (const auto &h: s["behaviorHints"]["proxyHeaders"]["request"].members()) {
                std::string value = h.second.asString();
                if (!streamfacts::headerAllowed(h.first, value) || st.headers.size() >= streamfacts::MAX_HEADERS) {
                    cannotSend = true;
                } else if (lower(h.first) == "user-agent") {
                    st.userAgent = value;
                } else {
                    st.headers.emplace_back(h.first, value);
                }
            }
            if (st.isTorrent()) {
                st.headers.clear();   // request headers mean nothing to peers
                st.userAgent.clear();
            } else if (cannotSend) {
                out.skipped++;   // never played without a header it asks for
                out.skippedHeaders++;
                continue;
            }
            out.playable.push_back(std::move(st));
        }
        }
    }

    bool parseStreams(const std::string &body, Streams &out) {
        out = Streams();
        json::Value root;
        if (!json::parse(body, root) || !root.isObject() || !root["streams"].isArray()) {
            return false;
        }
        readStreams(root["streams"], out);
        return true;
    }

    bool parseMetaPlay(const std::string &body, MetaPlay &out) {
        out = MetaPlay();
        json::Value root;
        if (!json::parse(body, root) || !root["meta"].isObject() || root["meta"]["id"].asString().empty()) {
            return false;
        }
        const json::Value &m = root["meta"];
        if (m["type"].asString() == "movie") {
            out.defaultVideoId = m["behaviorHints"]["defaultVideoId"].asString();
            if (out.defaultVideoId.size() > 512) {
                out.defaultVideoId.clear();
            }
        }
        for (const auto &v: m["videos"].items()) {
            std::string id = v["id"].asString();
            if (!id.empty() && v["streams"].isArray() && v["streams"].size() > 0
                && out.inlineStreams.size() < MAX_INLINE_VIDEOS) {
                readStreams(v["streams"], out.inlineStreams[id]);
            }
        }
        return true;
    }

    int runtimeSeconds(const std::string &runtime) {
        int total = 0;
        bool any = false;
        size_t i = 0;
        while (i < runtime.size()) {
            if (runtime[i] < '0' || runtime[i] > '9') {
                i++;
                continue;
            }
            int n = 0;
            while (i < runtime.size() && runtime[i] >= '0' && runtime[i] <= '9' && n < 100000) {
                n = n * 10 + (runtime[i] - '0');
                i++;
            }
            while (i < runtime.size() && runtime[i] == ' ') {
                i++;
            }
            char unit = i < runtime.size() ? (char) (runtime[i] | 0x20) : 'm';
            total += unit == 'h' ? n * 3600 : n * 60;   // "min", "m", or no unit: minutes
            any = true;
        }
        return any && total < 48 * 3600 ? total : 0;
    }

    int yearOf(const std::string &s) {
        for (size_t i = 0; i + 4 <= s.size(); i++) {
            bool digits = true;
            for (size_t k = 0; k < 4; k++) {
                digits &= s[i + k] >= '0' && s[i + k] <= '9';
            }
            if (digits && (i + 4 == s.size() || s[i + 4] < '0' || s[i + 4] > '9')) {
                int y = std::atoi(s.substr(i, 4).c_str());
                if (y >= 1880 && y <= 2100) {
                    return y;
                }
            }
        }
        return 0;
    }
}
