#include <algorithm>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "stremio_service.h"
#include "stream_choice.h"
#include "../iptv/archive_org.h"
#include "../iptv/stream_quality.h"
#include "../i18n/i18n.h"
#include "../iptv/m3u.h"
#include "../iptv/mediabrowser.h"
#include "../iptv/xtream.h"
#include "../network/http.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../platform/redact.h"
#include "../storage/catalog_cache.h"

using namespace iptv;

namespace {
    const size_t MAX_BYTES = 16u << 20;

    http::Response get(const std::string &url, const CancelToken &token, long timeoutMs) {
        http::Request req;
        req.url = url;
        req.cancel = token.shared();
        req.connectTimeoutMs = 10000;
        req.totalTimeoutMs = timeoutMs;
        req.maxBytes = MAX_BYTES;
        return http::get(req);
    }

    // an add-on request; the built-in Internet Archive add-on is answered here from archive.org's public APIs
    http::Response fetch(const std::string &url, const CancelToken &token, long timeoutMs) {
        if (!archive::isInternal(url)) {
            return get(url, token, timeoutMs);
        }
        archive::Plan plan = archive::plan(url);
        http::Response r;
        if (plan.kind == archive::Plan::Kind::Manifest) {
            r.status = 200;
            r.body = archive::manifestJson();
            return r;
        }
        if (plan.kind == archive::Plan::Kind::None) {
            r.status = 404;
            return r;
        }
        r = get(plan.url, token, timeoutMs);
        if (!r.ok()) {
            return r;
        }
        // an answer that cannot be translated stays empty: the add-on parsers call it unreadable
        r.body = plan.kind == archive::Plan::Kind::Catalog ? archive::catalogJson(r.body)
                 : plan.kind == archive::Plan::Kind::Meta ? archive::metaJson(r.body, plan.identifier)
                                                          : archive::streamsJson(r.body, plan.identifier);
        return r;
    }

    template<typename Catalog, typename Item>
    std::shared_ptr<Catalog> buildCatalog(std::vector<Category> categories, std::vector<Item> items, int64_t savedAt,
                                          bool fromCache) {
        auto catalog = std::make_shared<Catalog>();
        int parsed = (int) items.size();
        catalog->assign(std::move(categories), std::move(items));
        catalog->buildSearch();
        catalog->buildSortKeys();
        catalog->savedAt = savedAt;
        catalog->fromCache = fromCache;
        CatalogDiagnostics &d = catalog->diagnostics();
        d.parse.raw = parsed;
        d.parse.parsed = parsed;
        d.cached = parsed;
        d.fromCache = fromCache;
        return catalog;
    }

    // every catalog of one type, breadth first: the first page of every catalog, then the second page of every
    // catalog... (skip), so each catalog shows at once; pages after the first stop after PAGING_BUDGET seconds. The
    // first catalog of a title keeps it; a catalog that fails is left out when others answered.
    // NG28: the lists open with FIRST_PAGES page(s) of each catalog (NG27-FIX1 read up to 5 of each: 22 pages, 875
    // titles, 20-36 s before anything was shown); the rest is read a page at a time as the browser nears a category's
    // end (loadMore). `more`: the catalogs with another page, and where it starts.
    const double PAGING_BUDGET = 12;
    const int FIRST_PAGES = 1;

    template<typename Item, typename Parse, typename Id>
    bool crawl(const std::string &base, const stremio::Manifest &m, const std::string &type, const CancelToken &token,
               std::vector<Category> &categories, std::vector<Item> &items, std::string &error, Parse parse, Id id,
               int maxPages, std::vector<sources::PageCursor> &more) {
        struct State {
            const stremio::Catalog *catalog;
            std::string cat;
            int skip = 0;
            bool done = false;
            bool listed = false;
        };
        std::vector<State> states;
        for (const auto &c: m.catalogs) {
            if (c.type == type) {
                states.push_back({&c, stremio::categoryId(c)});
            }
        }
        std::unordered_set<std::string> seen;
        int pages = 0;
        int failed = 0;
        double started = clockx::monotonic();
        bool budgetOver = false;
        for (int page = 0; page < std::min(maxPages, stremio::MAX_PAGES) && !budgetOver; page++) {
            for (auto &st: states) {
                if (st.done || (int) items.size() >= stremio::MAX_ITEMS) {
                    continue;
                }
                if (token.canceled()) {
                    return false;
                }
                if (page > 0 && clockx::monotonic() - started > PAGING_BUDGET) {
                    budgetOver = true;
                    break;
                }
                http::Response r = fetch(stremio::catalogUrl(base, *st.catalog, st.skip), token, 30000);
                std::vector<Item> got;
                int count = 0;
                if (!r.ok() || !parse(r.body, st.cat, got, count)) {
                    if (page == 0) {
                        failed++;
                        error = r.ok() ? i18n::tr("stremio.unreadable") : http::describe(r);
                    }
                    st.done = true;
                    continue;
                }
                pages++;
                int added = 0;
                for (auto &i: got) {
                    if ((int) items.size() < stremio::MAX_ITEMS && seen.insert(id(i)).second) {
                        items.push_back(std::move(i));
                        added++;
                    }
                }
                if (added > 0 && !st.listed) {
                    st.listed = true;
                    categories.push_back({st.cat, st.catalog->name, ""});
                }
                // the end, an add-on that ignores "skip" (the same page again), or a catalog without pages
                st.done = count == 0 || added == 0 || !st.catalog->pages;
                st.skip += count;
            }
        }
        // the categories in the manifest's order (a later page never moves one)
        std::vector<Category> ordered;
        for (const auto &st: states) {
            for (const auto &c: categories) {
                if (c.id == st.cat) {
                    ordered.push_back(c);
                }
            }
        }
        categories = std::move(ordered);
        for (const auto &st: states) {
            if (!st.done && st.listed) {
                more.push_back({st.cat, st.skip});
            }
        }
        LOG_I("stremio", "%s: %d catalogs, %zu titles in %d pages (%d catalogs failed%s), %zu with more pages",
              type.c_str(), (int) categories.size(), items.size(), pages, failed,
              budgetOver ? ", paging time used up" : "", more.size());
        return !items.empty() || failed == 0;
    }

    // the catalog helpers of one item type
    bool parsePage(const std::string &b, const std::string &cat, std::vector<Movie> &got, int &n) {
        return stremio::parseMovies(b, cat, got, n);
    }

    bool parsePage(const std::string &b, const std::string &cat, std::vector<Series> &got, int &n) {
        return stremio::parseSeries(b, cat, got, n);
    }

    const std::string &idOf(const Movie &m) { return m.streamId; }

    const std::string &idOf(const Series &s) { return s.seriesId; }

    std::string encode(const std::vector<Category> &c, const std::vector<Movie> &items) {
        return mediabrowser::encodeMovies(c, items);
    }

    std::string encode(const std::vector<Category> &c, const std::vector<Series> &items) {
        return mediabrowser::encodeSeries(c, items);
    }

    bool decode(const std::string &text, std::vector<Category> &c, std::vector<Movie> &items) {
        return mediabrowser::decodeMovies(text, c, items);
    }

    bool decode(const std::string &text, std::vector<Category> &c, std::vector<Series> &items) {
        return mediabrowser::decodeSeries(text, c, items);
    }

    bool parseMeta(const std::string &body, MovieInfo &info) {
        return stremio::parseMovieMeta(body, info);
    }

    bool parseMeta(const std::string &body, SeriesInfo &info) {
        return stremio::parseSeriesMeta(body, info);
    }

    // the library titles of the catalog's item type
    template<typename Item>
    std::vector<Item> pickLibrary(std::vector<Movie> &movies, std::vector<Series> &series);

    template<>
    std::vector<Movie> pickLibrary<Movie>(std::vector<Movie> &movies, std::vector<Series> &) { return std::move(movies); }

    template<>
    std::vector<Series> pickLibrary<Series>(std::vector<Movie> &, std::vector<Series> &series) { return std::move(series); }

    std::string addonName(const StremioService::Addon &a, const StremioService::Member &m) {
        return a.manifest.name.empty() ? m.name : a.manifest.name;
    }
}

StremioService::StremioService(JobSystem &jobs) : jobs(jobs) {}

std::shared_ptr<const StremioService::Addon> StremioService::manifestOf(Manifests &m, const std::string &manifestUrl,
                                                                        const CancelToken &token, std::string *error) {
    {
        std::lock_guard<std::mutex> lock(m.lock);
        auto it = m.known.find(manifestUrl);
        if (it != m.known.end()) {
            return it->second;
        }
        auto f = m.failures.find(manifestUrl);
        if (f != m.failures.end() && f->second >= MAX_FAILURES) {
            if (error != nullptr) {
                *error = i18n::tr("stremio.addon_left_out");
            }
            return nullptr;
        }
    }
    http::Response r = fetch(manifestUrl, token, 15000);
    if (token.canceled()) {
        return nullptr;
    }
    auto made = std::make_shared<Addon>();
    if (!r.ok() || !stremio::parseManifest(r.body, made->manifest)) {
        if (error != nullptr) {
            *error = r.ok() ? i18n::tr("stremio.not_addon") : http::describe(r);
        }
        if (r.error != http::Error::None || r.status >= 500) {
            noteFailure(m, manifestUrl);
        }
        LOG_W("stremio", "add-on manifest unavailable at %s (%s)", m3u::logUrl(manifestUrl).c_str(),
              r.ok() ? "unreadable" : http::describe(r).c_str());
        return nullptr;
    }
    made->manifestUrl = manifestUrl;
    made->base = stremio::baseOf(manifestUrl);
    made->json = r.body;
    std::lock_guard<std::mutex> lock(m.lock);
    m.known[manifestUrl] = made;
    return made;
}

void StremioService::noteFailure(Manifests &m, const std::string &manifestUrl) {
    std::lock_guard<std::mutex> lock(m.lock);
    int &n = m.failures[manifestUrl];
    n++;
    if (n == MAX_FAILURES) {
        LOG_W("stremio", "add-on at %s unreachable %d times: left out until the app restarts",
              m3u::logUrl(manifestUrl).c_str(), n);
    }
}

void StremioService::notePlays(Manifests &m, const Addon &addon, const std::string &type, const std::string &metaId,
                               const stremio::MetaPlay &play) {
    std::lock_guard<std::mutex> lock(m.lock);
    if (m.plays.size() > 2000) {
        m.plays.clear();   // only a shortcut: the next details page fills it again
    }
    std::string movieVideo = play.defaultVideoId.empty() ? metaId : play.defaultVideoId;
    if (type == "movie") {
        bool listed = play.inlineStreams.count(movieVideo) > 0;
        if (movieVideo != metaId || listed) {
            m.plays[type + "/" + metaId] = {addon.manifestUrl, metaId, movieVideo, listed};
        } else {
            m.plays.erase(type + "/" + metaId);
        }
        return;
    }
    for (const auto &v: play.inlineStreams) {
        m.plays[type + "/" + v.first] = {addon.manifestUrl, metaId, v.first, true};
    }
}

void StremioService::readOptions(const stremio::Streams &streams, const Addon &addon, const std::string &name,
                                 std::vector<sources::StreamOption> &out) {
    std::vector<sources::StreamOption> all;
    for (const auto &st: streams.playable) {
        sources::StreamOption o;
        o.url = st.url;
        o.userAgent = st.userAgent;
        o.headers = st.headers;
        o.name = st.name;
        o.description = st.description;
        o.filename = st.filename;
        o.videoSize = st.videoSize;
        o.videoHash = st.videoHash;
        for (const auto &sub: st.subtitles) {
            o.subtitles.push_back({sub.url, sub.lang, sub.label});
        }
        o.addon = name;
        o.addonId = addon.manifest.id;
        o.bingeGroup = st.bingeGroup;
        o.countryLimited = st.countryLimited;
        o.torrent = st.torrent;
        all.push_back(std::move(o));
    }
    // 1.0.0: over MAX_STREAM_OPTIONS, a share of each resolution (streamchoice::keepBalanced), not the add-on's first
    for (size_t i: streamchoice::keepBalanced(all, MAX_STREAM_OPTIONS)) {
        out.push_back(std::move(all[i]));
    }
}

std::vector<StremioService::Member> StremioService::members(const Profile &session) const {
    if (session.isStremioSource()) {
        std::vector<Member> out = sourceAddons ? sourceAddons(session) : std::vector<Member>();
        if (out.size() > MAX_ADDONS) {
            out.resize(MAX_ADDONS);
        }
        // the saved manifests: the source opens without asking every add-on for its manifest first
        std::lock_guard<std::mutex> lock(manifests->lock);
        for (auto &m: out) {
            if (m.manifestJson.empty() || manifests->known.count(m.manifestUrl) > 0) {
                continue;
            }
            auto made = std::make_shared<Addon>();
            if (stremio::parseManifest(m.manifestJson, made->manifest)) {
                made->manifestUrl = m.manifestUrl;
                made->base = stremio::baseOf(m.manifestUrl);
                made->json = m.manifestJson;
                manifests->known[m.manifestUrl] = made;
            }
        }
        for (auto &m: out) {
            auto it = manifests->known.find(m.manifestUrl);
            if (it != manifests->known.end()) {
                m.subtitlesRole = stremio::subtitlesOnly(it->second->manifest);
            }
        }
        return out;
    }
    std::vector<Member> out;
    std::set<std::string> urls;
    auto add = [&out, &urls](const Profile &p) {
        if (!p.isAddon() || out.size() >= MAX_ADDONS) {
            return;
        }
        std::string err;
        std::string u = stremio::manifestUrl(p.playlistUrl, err);
        if (u.empty() || !urls.insert(u).second) {
            return;
        }
        out.push_back({p.id, p.name, u, p.isSubtitlesAddon(), p.id, ""});
    };
    add(session);
    if (collectionOf) {
        for (const auto &p: collectionOf()) {
            add(p);
        }
    }
    return out;
}

std::vector<std::string> StremioService::addonNames(const Profile &session) const {
    std::vector<std::string> names;
    std::vector<std::string> helpers;
    std::lock_guard<std::mutex> lock(manifests->lock);
    for (const auto &m: members(session)) {
        auto it = manifests->known.find(m.manifestUrl);
        std::string name = it != manifests->known.end() && !it->second->manifest.name.empty()
                           ? it->second->manifest.name : m.name;
        (m.subtitlesRole ? helpers : names).push_back(name);
    }
    names.insert(names.end(), helpers.begin(), helpers.end());
    return names;
}

CancelToken StremioService::authenticate(const Profile &profile, sources::AuthCallback callback) {
    if (profile.isStremioSource()) {
        return openSource(profile, std::move(callback));
    }
    auto out = std::make_shared<sources::AuthOutcome>();
    auto made = std::make_shared<Addon>();
    Profile p = profile;
    return jobs.submit(JobPriority::High, "stremio manifest", [out, made, p](const CancelToken &token) {
        std::string err;
        std::string manifest = stremio::manifestUrl(p.playlistUrl, err);
        if (manifest.empty()) {
            out->result.status = AuthStatus::Malformed;
            out->message = err;
            return;
        }
        http::Response r = fetch(manifest, token, 20000);
        if (token.canceled()) {
            return;
        }
        if (r.error != http::Error::None) {
            out->result.status = AuthStatus::Network;
            out->message = http::describe(r);
            out->result.detail = r.detail;
            return;
        }
        stremio::Manifest m;
        if (!r.ok() || !stremio::parseManifest(r.body, m)) {
            out->result.status = AuthStatus::Malformed;
            out->message = i18n::tr("stremio.not_addon");
            out->result.detail = "manifest: HTTP " + std::to_string(r.status);
            return;
        }
        if (m.configurationRequired) {
            out->result.status = AuthStatus::Refused;
            out->message = i18n::tr("stremio.needs_configuration");
            return;
        }
        made->manifestUrl = manifest;
        made->base = stremio::baseOf(manifest);
        made->manifest = m;
        if (stremio::subtitlesOnly(m)) {
            // a subtitles add-on: kept as a source, used while titles of the Stremio sources play
            out->helper = true;
            out->role = ADDON_ROLE_SUBTITLES;
            out->result.status = AuthStatus::Ok;
            out->result.account.status = "Active";   // i18n-exempt: technical value (an Xtream field)
            out->result.account.message = m.name + (m.version.empty() ? "" : " " + m.version) + "  \xC2\xB7  "
                                          + i18n::tr("stremio.subtitles_addon");
            out->message = i18n::tr("stremio.subtitles_addon");
            LOG_I("stremio", "subtitles add-on at %s", m3u::logUrl(manifest).c_str());
            return;
        }
        // NG27-FIX1: a valid add-on is never refused for what it does not offer (Cinemeta: catalogs and details, no
        // streams); an old add-on source opens with the others (members), as before
        if (m.stream && m.catalogs.empty()) {
            // a streams add-on: adds sources to the titles of the other add-ons
            out->helper = true;
            out->role = ADDON_ROLE_STREAMS;
            out->result.status = AuthStatus::Ok;
            out->result.account.status = "Active";   // i18n-exempt: technical value (an Xtream field)
            out->result.account.message = m.name + (m.version.empty() ? "" : " " + m.version) + "  \xC2\xB7  "
                                          + i18n::tr("stremio.streams_addon");
            out->message = i18n::tr("stremio.streams_addon");
            LOG_I("stremio", "streams add-on at %s", m3u::logUrl(manifest).c_str());
            return;
        }
        out->result.status = AuthStatus::Ok;
        out->result.account.status = "Active";   // i18n-exempt: technical value (an Xtream field)
        out->result.account.message = m.name + (m.version.empty() ? "" : " " + m.version) + "  \xC2\xB7  "
                                      + i18n::tr("stremio.catalogs", {std::to_string(m.catalogs.size())});
        out->message = xtream::authStatusText(AuthStatus::Ok);
        LOG_I("stremio", "add-on at %s: %zu catalogs, %zu search catalogs, details %s, streams %s, subtitles %s",
              m3u::logUrl(manifest).c_str(), m.catalogs.size(), m.searchCatalogs.size(), m.meta ? "yes" : "no",
              m.stream ? "yes" : "no", stremio::subtitlesOnly(m) ? "only" : "no");
    }, [this, out, made, p, callback]() {
        if (out->result.status == AuthStatus::Ok) {
            std::lock_guard<std::mutex> lock(manifests->lock);
            manifests->known[made->manifestUrl] = made;
            manifests->failures.erase(made->manifestUrl);
        } else {
            // NG27-FIX1: no empty "()" when there is no detail (NG27's console log)
            LOG_W("stremio", "add-on not usable: %s%s%s%s", out->message.c_str(), out->result.detail.empty() ? "" : " (",
                  out->result.detail.c_str(), out->result.detail.empty() ? "" : ")");
        }
        callback(*out);
    });
}

CancelToken StremioService::openSource(const Profile &profile, sources::AuthCallback callback) {
    auto out = std::make_shared<sources::AuthOutcome>();
    auto read = std::make_shared<std::vector<std::pair<std::string, std::string>>>();   // url -> manifest read now
    std::vector<Member> list = members(profile);
    std::shared_ptr<Manifests> known = manifests;
    return jobs.submit(JobPriority::High, "stremio source", [out, read, list, known](const CancelToken &token) {
        if (list.empty()) {
            out->result.status = AuthStatus::Refused;
            out->message = i18n::tr("stremio.no_addons");
            return;
        }
        int usable = 0;
        int subtitlesOnly = 0;
        int failed = 0;
        std::string firstError;
        for (const auto &m: list) {
            bool had;
            {
                std::lock_guard<std::mutex> lock(known->lock);
                had = known->known.count(m.manifestUrl) > 0;
            }
            std::string err;
            std::shared_ptr<const Addon> a = manifestOf(*known, m.manifestUrl, token, &err);
            if (token.canceled()) {
                return;
            }
            if (!a) {
                failed++;
                firstError = firstError.empty() ? err : firstError;
                continue;
            }
            if (!had && !a->json.empty()) {
                read->emplace_back(m.manifestUrl, a->json);
            }
            const stremio::Manifest &mf = a->manifest;
            bool media = !mf.catalogs.empty() || !mf.searchCatalogs.empty() || mf.meta || mf.stream;
            if (stremio::subtitlesOnly(mf)) {
                subtitlesOnly++;
            } else if (media) {
                usable++;
            }
        }
        LOG_I("stremio", "Stremio source: %zu add-ons, %d for films / series, %d subtitles only, %d unreachable, %zu "
                         "manifests read now", list.size(), usable, subtitlesOnly, failed, read->size());
        if (usable == 0) {
            out->result.status = failed > 0 ? AuthStatus::Network : AuthStatus::Refused;
            out->message = failed > 0 ? firstError : i18n::tr("stremio.no_media_addons");
            return;
        }
        out->result.status = AuthStatus::Ok;
        out->result.account.status = "Active";   // i18n-exempt: technical value (an Xtream field)
        out->result.account.message = i18n::count("stremio.addons_in_use", usable + subtitlesOnly)
                                      + (failed > 0 ? "  \xC2\xB7  " + i18n::count("stremio.addons_unreachable", failed) : "");
        out->message = xtream::authStatusText(AuthStatus::Ok);
    }, [this, out, read, callback]() {
        if (keepManifest) {
            for (const auto &r: *read) {
                keepManifest(r.first, r.second);
            }
        }
        if (out->result.status != AuthStatus::Ok) {
            LOG_W("stremio", "the Stremio source cannot open: %s", out->message.c_str());
        }
        callback(*out);
    });
}

template<typename Catalog, typename Item>
CancelToken StremioService::loadCatalog(const Profile &profile, const std::string &dataDir, sources::Source source,
                                        bool movies, std::function<void(sources::CatalogOutcome<Catalog> &)> callback) {
    auto out = std::make_shared<sources::CatalogOutcome<Catalog>>();
    std::vector<Member> list = members(profile);
    std::shared_ptr<Manifests> known = manifests;
    bool fromCache = source == sources::Source::Cache;
    // NG27-FIX1: the account's library, first (its titles keep their add-on category too)
    std::vector<Movie> libraryMovies;
    std::vector<Series> librarySeries;
    if (profile.isStremioSource() && libraryOf) {
        libraryOf(libraryMovies, librarySeries);
    }
    std::vector<Item> library = pickLibrary<Item>(libraryMovies, librarySeries);
    std::string name = std::string("stremio ") + (movies ? "movies" : "series") + (fromCache ? " (cache)" : "");
    return jobs.submit(fromCache ? JobPriority::High : JobPriority::Normal, name, [=](const CancelToken &token) {
        const char *type = movies ? "movie" : "series";
        const char *cacheName = movies ? CACHE_MOVIES : CACHE_SERIES;
        CatalogCache cache(dataDir);
        struct Part {
            std::string addon;
            std::string prefix;   // category ids of this add-on: "<source id>/<type>/<catalog id>"
            std::vector<Category> categories;
            std::vector<Item> items;
            std::vector<sources::PageCursor> more;   // NG28: this add-on's catalogs with more pages
        };
        std::vector<Part> parts;
        int answered = 0;
        std::string firstError;
        int64_t oldest = 0;
        int64_t now = clockx::unixNow();
        for (const auto &m: list) {
            if (m.subtitlesRole) {
                continue;
            }
            if (token.canceled()) {
                return;
            }
            Part part;
            part.addon = m.name;
            const std::string cacheKey = m.key.empty() ? m.profileId : m.key;
            part.prefix = cacheKey + "/";
            bool got = false;
            if (!fromCache) {
                std::string err;
                std::shared_ptr<const Addon> a = manifestOf(*known, m.manifestUrl, token, &err);
                if (token.canceled()) {
                    return;
                }
                if (a) {
                    part.addon = addonName(*a, m);
                    bool any = false;
                    for (const auto &c: a->manifest.catalogs) {
                        any |= c.type == type;
                    }
                    if (!any) {
                        continue;   // a streams add-on, or one without this type: nothing to list
                    }
                    std::string e;
                    bool ok = crawl<Item>(a->base, a->manifest, type, token, part.categories, part.items, e,
                                          [](const std::string &b, const std::string &cat, std::vector<Item> &g, int &n) {
                                              return parsePage(b, cat, g, n);
                                          }, [](const Item &i) { return idOf(i); }, FIRST_PAGES, part.more);
                    if (token.canceled()) {
                        return;
                    }
                    if (ok) {
                        answered++;
                        got = true;
                        if (!part.items.empty()) {
                            cache.save(cacheKey, cacheName, encode(part.categories, part.items), now);
                        }
                    } else if (firstError.empty()) {
                        firstError = e;
                    }
                } else if (firstError.empty()) {
                    firstError = err;
                }
            }
            if (!got) {
                // the saved copy: Cache mode, or this add-on cannot be reached now (it never hides the others)
                part.categories.clear();
                part.items.clear();
                std::string body;
                CatalogCache::Meta meta;
                if (cache.load(cacheKey, cacheName, body, meta) && decode(body, part.categories, part.items)) {
                    oldest = oldest == 0 ? meta.savedAt : std::min(oldest, meta.savedAt);
                    got = true;
                    // NG28: a saved list does not say where its catalogs ended: each may go on after its titles
                    // (loadMore finds out: an add-on without pages, or the end, stops it)
                    part.more.clear();
                    std::unordered_map<std::string, int> counts;
                    for (const auto &i: part.items) {
                        counts[i.categoryId]++;
                    }
                    for (const auto &c: part.categories) {
                        if (counts[c.id] > 0) {
                            part.more.push_back({c.id, counts[c.id]});
                        }
                    }
                }
            }
            if (got && !part.items.empty()) {
                parts.push_back(std::move(part));
            }
        }
        if (!fromCache && answered == 0 && !firstError.empty()) {
            out->message = firstError;   // no add-on answered: the list on screen stays
            return;
        }
        // one list: each add-on's catalogs in collection order, named after the add-on when several contribute
        std::vector<Category> categories;
        std::vector<Item> items;
        std::unordered_set<std::string> seen;
        for (auto &part: parts) {
            std::unordered_set<std::string> used;   // categories keeping at least one title (not all listed before)
            for (auto &i: part.items) {
                if ((int) items.size() < stremio::MAX_ITEMS && seen.insert(idOf(i)).second) {
                    used.insert(i.categoryId);
                    i.categoryId = part.prefix + i.categoryId;
                    items.push_back(std::move(i));
                }
            }
            for (const auto &c: part.categories) {
                if (used.count(c.id) > 0) {
                    categories.push_back({part.prefix + c.id,
                                          parts.size() > 1 ? c.name + "  \xC2\xB7  " + part.addon : c.name, ""});
                }
            }
            for (const auto &m: part.more) {
                if (used.count(m.categoryId) > 0) {
                    out->more.push_back({part.prefix + m.categoryId, m.skip});
                }
            }
        }
        std::vector<std::string> libraryIds;
        const std::string libraryId = libraryCategory(type);
        std::vector<Item> titles = library;
        for (auto &i: titles) {
            libraryIds.push_back(idOf(i));
            if ((int) items.size() < stremio::MAX_ITEMS && seen.insert(idOf(i)).second) {
                i.categoryId = libraryId;   // in no add-on's list: only in the library
                items.push_back(std::move(i));
            }
        }
        if (!libraryIds.empty()) {
            categories.insert(categories.begin(), {libraryId, i18n::tr("stremio.library"), ""});
        }
        if (items.empty()) {
            out->message = fromCache ? i18n::tr("catalog.no_saved_copy")
                                     : i18n::tr(movies ? "catalog.movies_empty" : "catalog.series_empty");
            return;
        }
        out->savedAt = fromCache ? oldest : now;
        LOG_I("stremio", "%s: %zu titles from %zu add-ons%s", type, items.size(), parts.size(),
              fromCache ? " (saved lists)" : "");
        out->catalog = buildCatalog<Catalog>(std::move(categories), std::move(items), out->savedAt, fromCache);
        if (!libraryIds.empty()) {
            out->catalog->shareCategory({libraryId, i18n::tr("stremio.library"), ""}, libraryIds);   // every library title, also those listed elsewhere
        }
        out->ok = true;
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken StremioService::loadMovies(const Profile &profile, const std::string &dataDir, sources::Source source,
                                       std::function<void(sources::MoviesOutcome &)> callback) {
    return loadCatalog<MovieCatalog, Movie>(profile, dataDir, source, true, std::move(callback));
}

CancelToken StremioService::loadSeriesList(const Profile &profile, const std::string &dataDir, sources::Source source,
                                           std::function<void(sources::SeriesListOutcome &)> callback) {
    return loadCatalog<SeriesCatalog, Series>(profile, dataDir, source, false, std::move(callback));
}

template<typename Catalog, typename Item>
CancelToken StremioService::loadMore(const Profile &profile, std::shared_ptr<const Catalog> current,
                                     const sources::PageCursor &cursor, bool movies,
                                     std::function<void(sources::MoreOutcome<Catalog> &)> callback) {
    auto out = std::make_shared<sources::MoreOutcome<Catalog>>();
    out->next = cursor;
    std::vector<Member> list = members(profile);
    std::shared_ptr<Manifests> known = manifests;
    const std::string library = libraryCategory(movies ? "movie" : "series");
    return jobs.submit(JobPriority::Normal, movies ? "stremio movies page" : "stremio series page",
                       [out, list, known, current, cursor, movies, library](const CancelToken &token) {
        const std::string type = movies ? "movie" : "series";
        // the category is "<add-on key>/<type>/<catalog id>" (loadCatalog's prefix and stremio::categoryId)
        const Member *member = nullptr;
        std::string rest;
        for (const auto &m: list) {
            const std::string key = m.key.empty() ? m.profileId : m.key;
            if (!m.subtitlesRole && cursor.categoryId.size() > key.size() + 1
                && cursor.categoryId.compare(0, key.size() + 1, key + "/") == 0) {
                member = &m;
                rest = cursor.categoryId.substr(key.size() + 1);
                break;
            }
        }
        if (member == nullptr || !current) {
            out->message = "the category's add-on is no longer in use";   // i18n-exempt: log text
            return;   // more stays false: never asked again
        }
        std::string err;
        std::shared_ptr<const Addon> a = manifestOf(*known, member->manifestUrl, token, &err);
        if (token.canceled()) {
            return;
        }
        if (!a) {
            out->message = err;
            out->more = true;   // unreachable now: a later request may try again
            return;
        }
        const stremio::Catalog *catalog = nullptr;
        for (const auto &c: a->manifest.catalogs) {
            if (c.type == type && stremio::categoryId(c) == rest) {
                catalog = &c;
                break;
            }
        }
        if (catalog == nullptr || !catalog->pages) {
            out->ok = true;   // a catalog without pages (or no longer offered): this was all of it
            return;
        }
        http::Response r = fetch(stremio::catalogUrl(a->base, *catalog, cursor.skip), token, 30000);
        if (token.canceled()) {
            return;
        }
        std::vector<Item> got;
        int count = 0;
        if (!r.ok() || !parsePage(r.body, cursor.categoryId, got, count)) {
            out->message = r.ok() ? "unreadable answer" : http::describe(r);   // i18n-exempt: log text
            out->more = true;
            return;
        }
        out->ok = true;
        out->next.skip = cursor.skip + count;
        const auto &old = current->items();
        std::vector<Item> items;
        std::vector<Item> fresh;
        for (auto &i: got) {
            if ((int) (old.size() + fresh.size()) < stremio::MAX_ITEMS && current->find(idOf(i)) == nullptr) {
                bool repeated = false;
                for (const auto &f: fresh) {
                    repeated |= idOf(f) == idOf(i);
                }
                if (!repeated) {
                    fresh.push_back(std::move(i));
                }
            }
        }
        out->added = (int) fresh.size();
        // the end, an add-on that ignores "skip" (the same page again), or the title limit
        out->more = count > 0 && !fresh.empty() && (int) (old.size() + fresh.size()) < stremio::MAX_ITEMS;
        if (fresh.empty()) {
            return;
        }
        // the titles shown keep their places (screens hold indices); the page's new ones follow
        items.reserve(old.size() + fresh.size());
        items.insert(items.end(), old.begin(), old.end());
        for (auto &f: fresh) {
            items.push_back(std::move(f));
        }
        std::vector<Category> categories;
        std::vector<std::string> libraryIds;
        Category libraryCat;
        for (const auto &c: current->categories()) {
            if (c.id == library) {
                libraryCat = c;
                for (int i: current->inCategory(c.id)) {
                    libraryIds.push_back(idOf(old[(size_t) i]));
                }
            }
            categories.push_back(c);   // the library too: its own titles (in no add-on's list) carry its id
        }
        out->catalog = buildCatalog<Catalog>(std::move(categories), std::move(items), current->savedAt,
                                             current->fromCache);
        if (!libraryIds.empty()) {
            out->catalog->shareCategory(libraryCat, libraryIds);
        }
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken StremioService::loadMoreMovies(const Profile &profile, std::shared_ptr<const MovieCatalog> current,
                                           const sources::PageCursor &cursor,
                                           std::function<void(sources::MoreOutcome<MovieCatalog> &)> callback) {
    return loadMore<MovieCatalog, Movie>(profile, std::move(current), cursor, true, std::move(callback));
}

CancelToken StremioService::loadMoreSeries(const Profile &profile, std::shared_ptr<const SeriesCatalog> current,
                                           const sources::PageCursor &cursor,
                                           std::function<void(sources::MoreOutcome<SeriesCatalog> &)> callback) {
    return loadMore<SeriesCatalog, Series>(profile, std::move(current), cursor, false, std::move(callback));
}

template<typename Info>
CancelToken StremioService::loadInfo(const Profile &profile, const std::string &id, bool series,
                                     std::function<void(sources::InfoOutcome<Info> &)> callback) {
    auto out = std::make_shared<sources::InfoOutcome<Info>>();
    std::vector<Member> list = members(profile);
    std::shared_ptr<Manifests> known = manifests;
    return jobs.submit(JobPriority::High, series ? "stremio series meta" : "stremio meta",
                       [out, list, known, id, series](const CancelToken &token) {
        const char *type = series ? "series" : "movie";
        std::string firstError;
        bool asked = false;
        for (const auto &m: list) {
            if (m.subtitlesRole) {
                continue;
            }
            std::string err;
            std::shared_ptr<const Addon> a = manifestOf(*known, m.manifestUrl, token, &err);
            if (token.canceled()) {
                return;
            }
            if (!a) {
                firstError = firstError.empty() ? err : firstError;
                continue;
            }
            if (!stremio::answers(a->manifest, "meta", type, id)) {
                continue;
            }
            asked = true;
            http::Response r = fetch(stremio::metaUrl(a->base, type, id), token, 20000);
            if (token.canceled()) {
                return;
            }
            Info info;
            if (r.ok() && parseMeta(r.body, info)) {
                stremio::MetaPlay play;
                if (stremio::parseMetaPlay(r.body, play)) {
                    notePlays(*known, *a, type, id, play);
                }
                out->info = std::move(info);
                out->ok = true;
                return;
            }
            if (firstError.empty()) {
                firstError = r.ok() ? i18n::tr("stremio.unreadable") : http::describe(r);
            }
        }
        if (!series && !asked && firstError.empty()) {
            out->ok = true;   // no add-on has details: the list entry is all there is (playing still works)
            return;
        }
        out->message = !firstError.empty() ? firstError : i18n::tr("stremio.no_details");   // a series needs episodes
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken StremioService::loadMovieInfo(const Profile &profile, const std::string &id,
                                          std::function<void(sources::InfoOutcome<MovieInfo> &)> callback) {
    return loadInfo<MovieInfo>(profile, id, false, [id, callback](sources::InfoOutcome<MovieInfo> &o) {
        o.info.streamId = id;
        callback(o);
    });
}

CancelToken StremioService::loadSeriesInfo(const Profile &profile, const std::string &id,
                                           std::function<void(sources::InfoOutcome<SeriesInfo> &)> callback) {
    return loadInfo<SeriesInfo>(profile, id, true, std::move(callback));
}

CancelToken StremioService::streams(const Profile &session, bool episode, const std::string &id,
                                    std::function<void(const StreamsUpdate &)> onUpdate) {
    struct Answer {
        bool asked = false;      // the add-on answers "stream" for the title (or could not be read)
        AddonState state;
        std::vector<sources::StreamOption> options;
    };
    struct Shared {
        std::vector<Answer> answers;   // one per member; main thread only (each job hands its answer over)
        size_t pending = 0;
    };
    std::vector<Member> list;
    for (const auto &m: members(session)) {
        if (!m.subtitlesRole) {
            list.push_back(m);
        }
    }
    auto shared = std::make_shared<Shared>();
    shared->answers.resize(list.size());
    shared->pending = list.size();
    CancelToken parent;
    std::shared_ptr<Manifests> known = manifests;
    std::string type = stremio::contentType(episode);
    Play play;
    play.videoId = id;
    {
        std::lock_guard<std::mutex> lock(known->lock);
        auto it = known->plays.find(type + "/" + id);
        if (it != known->plays.end()) {
            for (const auto &m: list) {
                if (m.manifestUrl == it->second.manifestUrl) {
                    play = it->second;   // its add-on is still part of the collection
                }
            }
        }
    }
    auto publish = [shared, onUpdate]() {
        StreamsUpdate u;
        for (const auto &a: shared->answers) {
            if (!a.asked) {
                continue;
            }
            u.addons.push_back(a.state);
            streamchoice::merge(u.options, a.options);
        }
        u.done = shared->pending == 0;
        onUpdate(u);
    };
    if (list.empty()) {
        jobs.submit(JobPriority::High, "stremio streams", [](const CancelToken &) {}, [parent, publish]() {
            if (!parent.canceled()) {
                publish();
            }
        });
        return parent;
    }
    for (size_t k = 0; k < list.size(); k++) {
        Member m = list[k];
        auto mine = std::make_shared<Answer>();   // the job's own answer: handed to the main thread by its callback
        jobs.submit(JobPriority::High, "stremio stream", [mine, m, known, parent, type, play](const CancelToken &) {
            Answer &a = *mine;
            if (play.inlineStreams && m.manifestUrl != play.manifestUrl) {
                return;   // the title's details list its streams: only they are offered (the protocol's rule)
            }
            a.state.name = m.name;
            std::string err;
            std::shared_ptr<const Addon> addon = manifestOf(*known, m.manifestUrl, parent, &err);
            if (parent.canceled()) {
                return;
            }
            if (!addon) {
                a.asked = true;   // shown: an add-on of the collection that could not be asked
                a.state.state = AddonState::State::Failed;
                a.state.message = err;
                return;
            }
            a.state.name = addonName(*addon, m);
            if (!play.inlineStreams && !stremio::answers(addon->manifest, "stream", type, play.videoId)) {
                return;   // not an add-on for this title (another id prefix / type)
            }
            a.asked = true;
            http::Response r = fetch(play.inlineStreams ? stremio::metaUrl(addon->base, type, play.metaId)
                                                        : stremio::streamUrl(addon->base, type, play.videoId),
                                     parent, 15000);
            if (parent.canceled()) {
                return;
            }
            stremio::Streams s;
            stremio::MetaPlay fresh;
            bool readable = r.ok() && (play.inlineStreams ? stremio::parseMetaPlay(r.body, fresh)
                                                          : stremio::parseStreams(r.body, s));
            if (readable && play.inlineStreams) {
                s = fresh.inlineStreams[play.videoId];
            }
            if (!readable) {
                a.state.state = AddonState::State::Failed;
                a.state.message = r.ok() ? i18n::tr("stremio.unreadable") : http::describe(r);
                if (r.error != http::Error::None) {
                    noteFailure(*known, m.manifestUrl);
                }
                return;
            }
            readOptions(s, *addon, a.state.name, a.options);
            a.state.streams = (int) a.options.size();
            a.state.skipped = s.skipped;
            a.state.state = a.options.empty() ? AddonState::State::None : AddonState::State::Streams;
            int torrents = 0;
            for (const auto &o: a.options) {
                torrents += o.isTorrent() ? 1 : 0;
            }
            LOG_I("stremio", "streams of an add-on: %d playable (%d torrents), %d skipped (YouTube %d, external %d, "
                             "Usenet / archive / other %d, headers that cannot be sent %d)", a.state.streams, torrents,
                  a.state.skipped, s.skippedYouTube, s.skippedExternal, s.skippedOther, s.skippedHeaders);
        }, [=]() {
            if (parent.canceled()) {
                return;
            }
            shared->answers[k] = std::move(*mine);
            shared->pending--;
            bool found = false;
            for (const auto &a: shared->answers) {
                found |= !a.options.empty();
            }
            if (shared->pending > 0 || found || episode || !play.metaId.empty()) {
                publish();
                return;
            }
            // a movie nobody has a stream for, its details never opened in this run (Continue Watching): they can
            // name another video to ask for (defaultVideoId). Read once, then asked again only if they do.
            loadMovieInfo(session, id, [=](sources::InfoOutcome<MovieInfo> &) {
                if (parent.canceled()) {
                    return;
                }
                bool other;
                {
                    std::lock_guard<std::mutex> lock(known->lock);
                    auto it = known->plays.find(type + "/" + id);
                    other = it != known->plays.end() && std::any_of(list.begin(), list.end(), [&it](const Member &m) {
                        return m.manifestUrl == it->second.manifestUrl;
                    });
                }
                if (!other) {
                    publish();
                    return;
                }
                streams(session, false, id, [parent, onUpdate](const StreamsUpdate &u) {
                    if (!parent.canceled()) {
                        onUpdate(u);
                    }
                });
            });
        });
    }
    return parent;
}

CancelToken StremioService::check(const sources::StreamOption &option,
                                  std::function<void(const streamfacts::Check &)> callback) {
    auto out = std::make_shared<streamfacts::Check>();
    return jobs.submit(JobPriority::High, "stream check", [out, option](const CancelToken &token) {
        bool hls = streamfacts::looksLikeHls(option.url);
        http::Request req;
        req.url = option.url;
        req.cancel = token.shared();
        req.connectTimeoutMs = 4000;
        req.totalTimeoutMs = 6000;
        req.stallTimeoutS = 5;
        req.retries = 0;
        req.userAgent = option.userAgent;
        for (const auto &h: option.headers) {
            redact::addSecret(h.second);   // only for the streams that are used: the list of secrets stays small
            req.headers.push_back(h.first + ": " + h.second);
        }
        if (!hls) {
            req.headers.push_back("Range: bytes=0-1023");   // i18n-exempt: an HTTP header
        }
        std::string body;
        size_t most = hls ? 256 * 1024 : 1024;   // a server that ignores Range is stopped, never downloaded
        req.sink = [&body, most](const char *data, size_t size) {
            body.append(data, std::min(size, most - body.size()));
            return body.size() < most;
        };
        http::Response r = http::get(req);
        if (token.canceled() || (r.error != http::Error::None && r.error != http::Error::Stopped)) {
            return;   // no clear answer (a redirect to another host too): unknown
        }
        *out = streamfacts::checkOf(r.status, r.contentType, r.rangeTotal, body);
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken StremioService::resolve(const Profile &profile, bool episode, const std::string &id,
                                    const std::string &preferredLanguage, sources::LinkCallback callback) {
    return streams(profile, episode, id, [preferredLanguage, callback](const StreamsUpdate &u) {
        if (!u.done) {
            return;
        }
        sources::LinkOutcome out;
        if (u.options.empty()) {
            // every add-on failed: its reason; otherwise there is nothing playable for the title
            bool allFailed = !u.addons.empty();
            for (const auto &a: u.addons) {
                allFailed &= a.state == AddonState::State::Failed;
            }
            out.message = allFailed ? u.addons[0].message : i18n::tr("stremio.no_stream");
            callback(out);
            return;
        }
        out.options = u.options;
        streamchoice::Context context;
        context.audioLanguage = preferredLanguage;
        std::vector<size_t> order = streamchoice::order(out.options, context);
        out.chosen = order.empty() ? 0 : order[0];
        const sources::StreamOption &c = out.options[out.chosen];
        out.ok = true;
        out.url = c.url;
        out.userAgent = c.userAgent;
        out.filename = c.filename;
        out.videoSize = c.videoSize;
        out.videoHash = c.videoHash;
        out.subtitles = c.subtitles;
        LOG_I("stremio", "stream %zu of %zu chosen (%zu add-ons)", out.chosen + 1, out.options.size(), u.addons.size());
        callback(out);
    });
}

CancelToken StremioService::search(const Profile &session, const std::string &query,
                                   std::function<void(const SearchUpdate &)> onUpdate) {
    struct Answer {
        bool searchable = false;
        bool answered = false;
        std::vector<Movie> movies;
        std::vector<Series> series;
    };
    struct Shared {
        std::vector<Answer> answers;
        size_t pending = 0;
    };
    std::vector<Member> list;
    for (const auto &m: members(session)) {
        if (!m.subtitlesRole) {
            list.push_back(m);
        }
    }
    auto shared = std::make_shared<Shared>();
    shared->answers.resize(list.size());
    shared->pending = list.size();
    CancelToken parent;
    std::shared_ptr<Manifests> known = manifests;
    auto publish = [shared, onUpdate]() {
        SearchUpdate u;
        std::unordered_set<std::string> seen;
        for (const auto &a: shared->answers) {
            u.asked += a.searchable ? 1 : 0;
            u.answered += a.searchable && a.answered ? 1 : 0;
            for (const auto &m: a.movies) {
                if (u.movies.size() < MAX_SEARCH_RESULTS && seen.insert("m" + m.streamId).second) {
                    u.movies.push_back(m);
                }
            }
            for (const auto &s: a.series) {
                if (u.series.size() < MAX_SEARCH_RESULTS && seen.insert("s" + s.seriesId).second) {
                    u.series.push_back(s);
                }
            }
        }
        u.done = shared->pending == 0;
        onUpdate(u);
    };
    if (list.empty()) {
        jobs.submit(JobPriority::High, "stremio search", [](const CancelToken &) {}, [parent, publish]() {
            if (!parent.canceled()) {
                publish();
            }
        });
        return parent;
    }
    for (size_t k = 0; k < list.size(); k++) {
        Member m = list[k];
        auto mine = std::make_shared<Answer>();   // the job's own answer: handed to the main thread by its callback
        jobs.submit(JobPriority::High, "stremio search", [mine, m, known, parent, query](const CancelToken &) {
            Answer &a = *mine;
            std::shared_ptr<const Addon> addon = manifestOf(*known, m.manifestUrl, parent, nullptr);
            if (!addon || parent.canceled()) {
                return;
            }
            int asked = 0;
            for (const auto &c: addon->manifest.searchCatalogs) {
                if (parent.canceled() || asked >= 4) {
                    break;
                }
                asked++;
                a.searchable = true;
                http::Response r = fetch(stremio::searchUrl(addon->base, c, query), parent, 12000);
                int count = 0;
                bool ok = r.ok() && (c.type == "movie" ? stremio::parseMovies(r.body, "", a.movies, count)
                                                       : stremio::parseSeries(r.body, "", a.series, count));
                a.answered |= ok;
                if (!ok && !parent.canceled()) {
                    LOG_W("stremio", "search: a catalog answered %s", r.ok() ? "unreadably" : http::describe(r).c_str());
                }
            }
        }, [shared, k, mine, parent, publish]() {
            if (parent.canceled()) {
                return;
            }
            shared->answers[k] = std::move(*mine);
            shared->pending--;
            publish();
        });
    }
    return parent;
}

CancelToken StremioService::subtitles(const Profile &session, const std::string &type,
                                      const std::string &id, const stremio::VideoInfo &video,
                                      std::function<void(std::vector<AddonSubtitles> &)> callback) {
    std::vector<Member> list;
    for (const auto &m: members(session)) {
        if (list.size() >= MAX_SUBTITLE_ADDONS) {
            break;
        }
        std::lock_guard<std::mutex> lock(manifests->lock);
        auto known = manifests->known.find(m.manifestUrl);
        if (known != manifests->known.end() && !stremio::answers(known->second->manifest, "subtitles", type, id)) {
            continue;   // known not to have subtitles for this title
        }
        list.push_back(m);
    }
    // NG28: every add-on at once (one job each, NG27-FIX1 asked them one after the other on one worker: an add-on that
    // answered late held back those after it); the answers in the collection's order once all are in
    struct Gather {
        std::vector<std::unique_ptr<AddonSubtitles>> found;   // per add-on, in order (null: nothing from it)
        size_t pending = 0;
        CancelToken all;
    };
    auto g = std::make_shared<Gather>();
    g->found.resize(list.size());
    g->pending = list.size();
    std::shared_ptr<Manifests> known = manifests;
    auto finish = [g, callback]() {
        std::vector<AddonSubtitles> out;
        for (auto &f: g->found) {
            if (f) {
                out.push_back(std::move(*f));
            }
        }
        callback(out);
    };
    if (list.empty()) {
        jobs.submit(JobPriority::Normal, "stremio subtitles", [](const CancelToken &) {}, finish);
        return g->all;
    }
    for (size_t k = 0; k < list.size(); k++) {
        const Member m = list[k];
        auto result = std::make_shared<std::unique_ptr<AddonSubtitles>>();
        jobs.submit(JobPriority::Normal, "stremio subtitles",
                                      [m, type, id, video, known, result, g](const CancelToken &) {
            const CancelToken &token = g->all;   // the caller's: cancelling it stops every request
            if (token.canceled()) {
                return;
            }
            std::shared_ptr<const Addon> a = manifestOf(*known, m.manifestUrl, token, nullptr);
            if (!a || !stremio::answers(a->manifest, "subtitles", type, id)) {
                return;
            }
            const std::string url = stremio::subtitlesUrl(a->base, type, id, video);
            http::Response r = fetch(url, token, 20000);
            if (token.canceled()) {
                return;
            }
            auto found = std::make_unique<AddonSubtitles>();
            found->addon = addonName(*a, m);
            std::string why;
            if (!r.ok() || !stremio::parseSubtitles(r.body, found->subtitles, &why)) {
                // the host only (m3u::logUrl): never a configured add-on's path
                LOG_W("stremio", "subtitles from %s: %s", m3u::logUrl(a->base).c_str(),
                      r.ok() ? ("unreadable answer: " + why + " (" + std::to_string(r.body.size()) + " bytes, "
                                + (r.contentType.empty() ? std::string("no type") : r.contentType) + ")").c_str()
                             : http::describe(r).c_str());
                return;
            }
            LOG_I("stremio", "subtitles: %zu from an add-on", found->subtitles.size());
            *result = std::move(found);
        }, [g, k, result, finish]() {
            g->found[k] = std::move(*result);
            if (--g->pending == 0 && !g->all.canceled()) {
                finish();
            }
        });
    }
    return g->all;
}
