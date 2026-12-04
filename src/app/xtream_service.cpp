#include <memory>

#include "xtream_service.h"
#include "../iptv/xtream.h"
#include "../network/http.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../storage/catalog_cache.h"
#include "../core/url.h"
#include "../i18n/i18n.h"
#include "../player/protocols.h"

using namespace iptv;

namespace {
    std::string host(const Profile &p) {
        size_t s = p.server.find("://");
        return s == std::string::npos ? p.server : p.server.substr(s + 3);
    }

    // Classify the response without logging its body: IPTV panels can echo account data.
    const char *responseKind(const std::string &body) {
        size_t i = body.find_first_not_of(" \t\r\n");
        if (i == std::string::npos) return "empty";
        if (body[i] == '{' || body[i] == '[') return "json-like";
        if (body.compare(i, 5, "<html") == 0 || body.compare(i, 9, "<!DOCTYPE") == 0
            || body.compare(i, 5, "<?xml") == 0) return "markup";
        return "non-json-text-or-binary";
    }
}

CancelToken XtreamService::authenticate(const Profile &profile, AuthCallback callback) {
    auto out = std::make_shared<AuthOutcome>();
    Profile p = profile;
    return jobs.submit(JobPriority::High, "auth", [p, out](const CancelToken &token) {
        http::Request req;
        req.url = xtream::apiUrl(p);
        req.cancel = token.shared();
        req.totalTimeoutMs = 20000;
        req.maxBytes = 512 * 1024;
        http::Response resp = http::get(req);
        if (resp.error != http::Error::None) {
            out->result.status = AuthStatus::Network;
            out->message = http::describe(resp);
            LOG_W("xtream", "auth %s: %s (%s) after %.1fs", host(p).c_str(), out->message.c_str(),
                  resp.detail.c_str(), resp.seconds);
            return;
        }
        out->result = xtream::parseAuth(resp.status, resp.body, clockx::unixNow());
        out->message = xtream::authStatusText(out->result.status);
        bool httpsServer = p.server.compare(0, 8, "https://") == 0;
        // only a playback backend without TLS has to warn (the rebuilt FFmpeg plays HTTPS)
        out->httpsWarning = out->result.status == AuthStatus::Ok && !protocols::httpsPlayable()
                            && (httpsServer || out->result.account.serverProtocol == "https" || resp.redirectedToHttps);
        LOG_I("xtream", "auth %s: HTTP %ld in %.2fs, content-type '%s', body %s (%zu bytes), %s (%s), max %d / active %d connections%s",
              host(p).c_str(), resp.status, resp.seconds, resp.contentType.c_str(), responseKind(resp.body),
              resp.body.size(), out->message.c_str(), out->result.detail.c_str(),
              out->result.account.maxConnections, out->result.account.activeConnections,
              out->httpsWarning ? ", streams need HTTPS" : "");
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken XtreamService::loadLive(const Profile &profile, const std::string &dataDir, LiveCallback callback,
                                   bool cacheOnly) {
    auto out = std::make_shared<LiveOutcome>();
    Profile p = profile;
    return jobs.submit(JobPriority::High, "live", [p, out, dataDir, cacheOnly](const CancelToken &token) {
        CatalogCache cache(dataDir);
        std::string catBody, streamBody, err;

        http::Request req;
        req.cancel = token.shared();
        req.maxBytes = 8u * 1024 * 1024;
        req.url = xtream::apiUrl(p, "get_live_categories");
        http::Response cats;
        if (!cacheOnly) {
            cats = http::get(req);
        }
        http::Response streams;
        if (cats.ok()) {
            req.url = xtream::apiUrl(p, "get_live_streams");
            req.maxBytes = 96u * 1024 * 1024;
            req.totalTimeoutMs = 120000;
            streams = http::get(req);
        }
        if (token.canceled()) {
            return;
        }
        if (cats.ok() && streams.ok() && xtream::parseCategories(cats.body, out->categories, err)
            && xtream::parseLiveStreams(streams.body, out->channels, err)) {
            out->ok = true;
            catBody = std::move(cats.body);
            streamBody = std::move(streams.body);
            int64_t now = clockx::unixNow();
            std::string cacheErr;
            if (!cache.save(p.id, "live_streams", streamBody, now, (int) out->channels.size(), &cacheErr)
                || !cache.save(p.id, "live_categories", catBody, now, -1, &cacheErr)) {
                LOG_W("xtream", "live cache not saved: %s", cacheErr.c_str());
            }
            LOG_I("xtream", "live: %d categories, %d channels (%zu KiB, %.1fs)", (int) out->categories.size(),
                  (int) out->channels.size(), (streamBody.size() + 1023) / 1024, cats.seconds + streams.seconds);
        } else {
            const http::Response &bad = !cats.ok() ? cats : streams;
            std::string why = cacheOnly ? i18n::tr("connect.offline_mode")
                                        : bad.ok() ? i18n::tr("live.list_unreadable") : http::describe(bad);
            LOG_W("xtream", "live list from network failed: %s (%s%s)", why.c_str(), bad.detail.c_str(),
                  err.empty() ? "" : (", " + err).c_str());
            int64_t savedCats = 0, savedStreams = 0;
            out->categories.clear();
            out->channels.clear();
            if (cache.load(p.id, "live_categories", catBody, savedCats)
                && cache.load(p.id, "live_streams", streamBody, savedStreams)
                && xtream::parseCategories(catBody, out->categories, err)
                && xtream::parseLiveStreams(streamBody, out->channels, err)) {
                out->ok = true;
                out->fromCache = true;
                out->savedAt = savedStreams;
                out->message = i18n::tr("live.showing_saved", {why});
                LOG_I("xtream", "live: using cache from %lld (%d channels)", (long long) savedStreams,
                      (int) out->channels.size());
            } else {
                out->message = why;
            }
        }
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken XtreamService::loadCategories(const Profile &profile, ContentType type, CategoriesCallback callback) {
    auto out = std::make_shared<CategoriesOutcome>();
    Profile p = profile;
    const char *action = type == ContentType::Live ? "get_live_categories"
                         : type == ContentType::Movie ? "get_vod_categories" : "get_series_categories";
    return jobs.submit(JobPriority::High, action, [p, out, action](const CancelToken &token) {
        http::Request req;
        req.url = xtream::apiUrl(p, action);
        req.cancel = token.shared();
        req.maxBytes = 8u * 1024 * 1024;
        http::Response resp = http::get(req);
        if (!resp.ok()) {
            out->message = http::describe(resp);
            LOG_W("xtream", "%s %s: %s (%s)", action, host(p).c_str(), out->message.c_str(), resp.detail.c_str());
            return;
        }
        std::string err;
        out->ok = xtream::parseCategories(resp.body, out->categories, err);
        if (!out->ok) {
            out->message = i18n::tr("catalog.categories_unreadable");
            LOG_W("xtream", "%s: parse failed: %s", action, err.c_str());
            return;
        }
        LOG_I("xtream", "%s: %d categories (%zu bytes, %.2fs)", action, (int) out->categories.size(),
              resp.body.size(), resp.seconds);
    }, [out, callback]() {
        callback(*out);
    });
}

// ------------------------------------------------------------------ Movies / Series

namespace {
    template<typename Item, typename Catalog>
    CancelToken loadCatalog(JobSystem &jobs, const Profile &profile, const std::string &dataDir,
                            XtreamService::Source source, const char *what, const char *catAction,
                            const char *listAction, const char *catCache, const char *listCache,
                            bool (*parseList)(const std::string &, std::vector<Item> &, std::string &, ParseStats *),
                            std::function<void(XtreamService::CatalogOutcome<Catalog> &)> callback) {
        auto out = std::make_shared<XtreamService::CatalogOutcome<Catalog>>();
        Profile p = profile;
        bool fromCache = source == XtreamService::Source::Cache;
        std::string name = std::string(what) + (fromCache ? " (cache)" : "");
        JobPriority priority = fromCache ? JobPriority::High : JobPriority::Normal;
        return jobs.submit(priority, name, [=](const CancelToken &token) {
            CatalogCache cache(dataDir);
            std::string catBody, listBody, err;
            std::vector<Category> categories;
            std::vector<Item> items;
            ParseStats stats;
            CatalogCache::Meta listMeta;
            double seconds = 0;
            if (fromCache) {
                CatalogCache::Meta catMeta;
                if (!cache.load(p.id, catCache, catBody, catMeta) || !cache.load(p.id, listCache, listBody, listMeta)) {
                    out->message = i18n::tr("catalog.no_saved_copy");
                    return;
                }
                if (catMeta.savedAt != listMeta.savedAt) {
                    // the two files come from different refreshes (interrupted save): never mix them
                    LOG_W("xtream", "%s cache: categories and list saved apart, discarded", what);
                    cache.remove(p.id, catCache);
                    cache.remove(p.id, listCache);
                    out->message = i18n::tr("catalog.no_saved_copy");
                    return;
                }
                out->savedAt = listMeta.savedAt;
            } else {
                http::Request req;
                req.cancel = token.shared();
                req.maxBytes = 8u * 1024 * 1024;
                req.url = xtream::apiUrl(p, catAction);
                http::Response cats = http::get(req);
                http::Response list;
                if (cats.ok()) {
                    req.url = xtream::apiUrl(p, listAction);
                    req.maxBytes = 128u * 1024 * 1024;
                    req.totalTimeoutMs = 180000;
                    req.stallTimeoutS = 30;
                    list = http::get(req);
                }
                if (token.canceled()) {
                    return;
                }
                const http::Response &bad = !cats.ok() ? cats : list;
                if (!cats.ok() || !list.ok()) {
                    out->message = http::describe(bad);
                    LOG_W("xtream", "%s from network failed: %s (%s)", what, out->message.c_str(), bad.detail.c_str());
                    return;
                }
                catBody = std::move(cats.body);
                listBody = std::move(list.body);
                out->savedAt = clockx::unixNow();
                seconds = cats.seconds + list.seconds;
            }
            double t0 = clockx::monotonic();
            if (!xtream::parseCategories(catBody, categories, err) || !parseList(listBody, items, err, &stats)) {
                out->message = i18n::tr(std::string(what) == "movies" ? "catalog.movies_unreadable" : "catalog.series_unreadable");
                LOG_W("xtream", "%s%s: parse failed: %s", what, fromCache ? " cache" : "", err.c_str());
                if (fromCache) {
                    cache.remove(p.id, catCache);   // corrupt saved copy: never read it again
                    cache.remove(p.id, listCache);
                }
                return;
            }
            double parseMs = (clockx::monotonic() - t0) * 1000;
            if (fromCache && listMeta.items >= 0 && listMeta.items != (int) items.size()) {
                // the saved copy does not give back the identity set it was saved with
                LOG_W("xtream", "%s cache: %d items parsed, %d saved: discarded", what, (int) items.size(),
                      listMeta.items);
                cache.remove(p.id, catCache);
                cache.remove(p.id, listCache);
                out->message = i18n::tr("catalog.saved_damaged");
                return;
            }
            if (!fromCache && stats.raw == 0) {
                // validation: an empty provider answer never replaces a list (or the saved copy)
                out->message = i18n::tr(std::string(what) == "movies" ? "catalog.movies_empty" : "catalog.series_empty");
                LOG_W("xtream", "%s: provider returned an empty list, kept the current one", what);
                return;
            }
            int cachedItems = fromCache ? (int) items.size() : -1;
            if (!fromCache) {
                std::string cacheErr;
                if (cache.save(p.id, listCache, listBody, out->savedAt, (int) items.size(), &cacheErr)
                    && cache.save(p.id, catCache, catBody, out->savedAt, -1, &cacheErr)) {
                    cachedItems = (int) items.size();
                } else {
                    LOG_W("xtream", "%s cache not saved: %s", what, cacheErr.c_str());
                }
            }
            size_t bytes = listBody.size();
            catBody.clear();
            listBody.clear();
            listBody.shrink_to_fit();
            auto catalog = std::make_shared<Catalog>();
            catalog->assign(std::move(categories), std::move(items));
            double t1 = clockx::monotonic();
            catalog->buildSearch();
            double t2 = clockx::monotonic();
            catalog->buildSortKeys();
            double t3 = clockx::monotonic();
            catalog->savedAt = out->savedAt;
            catalog->fromCache = fromCache;
            CatalogDiagnostics &d = catalog->diagnostics();
            d.parse = stats;
            d.cached = cachedItems;
            d.fromCache = fromCache;
            d.parseMs = parseMs;
            d.indexMs = (t2 - t1) * 1000;
            d.sortMs = (t3 - t2) * 1000;
            out->catalog = catalog;
            out->ok = true;
            LOG_I("xtream", "%s%s: %d categories, %d items (%zu KiB, %.1fs)", what, fromCache ? " from cache" : "",
                  (int) catalog->categories().size(), (int) catalog->size(), (bytes + 1023) / 1024, seconds);
            LOG_I("xtream", "%s audit: provider %d, parsed %d, cached %d, visible %d, indexed %d, uncategorized %d, "
                            "dropped %d (no id %d, duplicate id %d, not object %d); missing name %d, category %d, "
                            "poster %d, extension %d; parse %.0f ms, index %.0f ms (%zu KiB), sort keys %.0f ms",
                  what, stats.raw, stats.parsed, d.cached, d.visible, d.indexed, d.uncategorized, d.dropped(),
                  stats.rejectedMissingId, stats.rejectedDuplicateId, stats.rejectedNotObject, stats.missingName,
                  stats.missingCategory, stats.missingPoster, stats.missingExtension, d.parseMs, d.indexMs,
                  d.indexBytes / 1024, d.sortMs);
        }, [out, callback]() {
            callback(*out);
        });
    }

    template<typename Info>
    CancelToken loadInfo(JobSystem &jobs, const Profile &profile, const char *action, const char *param,
                         const std::string &id, bool (*parse)(const std::string &, Info &, std::string &),
                         std::function<void(XtreamService::InfoOutcome<Info> &)> callback) {
        auto out = std::make_shared<XtreamService::InfoOutcome<Info>>();
        Profile p = profile;
        return jobs.submit(JobPriority::High, action, [=](const CancelToken &token) {
            http::Request req;
            req.cancel = token.shared();
            req.maxBytes = 4u * 1024 * 1024;
            req.totalTimeoutMs = 30000;
            req.url = xtream::apiUrl(p, action, std::string(param) + "=" + url::encode(id));
            http::Response r = http::get(req);
            if (!r.ok()) {
                out->message = http::describe(r);
                LOG_W("xtream", "%s %s: %s (%s)", action, id.c_str(), out->message.c_str(), r.detail.c_str());
                return;
            }
            std::string err;
            if (!parse(r.body, out->info, err)) {
                out->message = i18n::tr("detail.unreadable");
                LOG_W("xtream", "%s %s: %s", action, id.c_str(), err.c_str());
                return;
            }
            out->ok = true;
            LOG_I("xtream", "%s %s: %zu bytes in %.2fs", action, id.c_str(), r.body.size(), r.seconds);
        }, [out, callback]() {
            callback(*out);
        });
    }
}

CancelToken XtreamService::loadMovies(const Profile &profile, const std::string &dataDir, Source source,
                                      std::function<void(MoviesOutcome &)> callback) {
    return loadCatalog<Movie, MovieCatalog>(jobs, profile, dataDir, source, "movies", "get_vod_categories",
                                            "get_vod_streams", "vod_categories", "vod_streams",
                                            &xtream::parseVodStreams, std::move(callback));
}

CancelToken XtreamService::loadSeriesList(const Profile &profile, const std::string &dataDir, Source source,
                                          std::function<void(SeriesListOutcome &)> callback) {
    return loadCatalog<Series, SeriesCatalog>(jobs, profile, dataDir, source, "series", "get_series_categories",
                                              "get_series", "series_categories", "series",
                                              &xtream::parseSeriesList, std::move(callback));
}

CancelToken XtreamService::loadMovieInfo(const Profile &profile, const std::string &streamId,
                                         std::function<void(InfoOutcome<MovieInfo> &)> callback) {
    return loadInfo<MovieInfo>(jobs, profile, "get_vod_info", "vod_id", streamId, &xtream::parseVodInfo,
                               std::move(callback));
}

CancelToken XtreamService::loadShortEpg(const Profile &profile, const std::string &streamId,
                                        sources::GuideCallback callback) {
    auto out = std::make_shared<sources::GuideOutcome>();
    Profile p = profile;
    return jobs.submit(JobPriority::High, "get_short_epg", [p, streamId, out](const CancelToken &token) {
        http::Request req;
        req.cancel = token.shared();
        req.maxBytes = 256u * 1024;     // a few entries: a few kilobytes
        req.totalTimeoutMs = 15000;
        req.url = xtream::apiUrl(p, "get_short_epg", "stream_id=" + url::encode(streamId) + "&limit="
                                                     + std::to_string(epg::REQUEST_LIMIT));
        http::Response r = http::get(req);
        if (!r.ok()) {
            out->message = http::describe(r);
            LOG_W("xtream", "get_short_epg %s: %s (%s)", streamId.c_str(), out->message.c_str(), r.detail.c_str());
            return;
        }
        std::string err;
        if (!epg::parseXtream(r.body, out->programmes, err)) {
            out->message = i18n::tr("live.program_failed");
            LOG_W("xtream", "get_short_epg %s: %s", streamId.c_str(), err.c_str());
            return;
        }
        out->ok = true;
        LOG_I("xtream", "get_short_epg %s: %zu programme(s), %zu bytes in %.2fs", streamId.c_str(),
              out->programmes.size(), r.body.size(), r.seconds);
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken XtreamService::loadSeriesInfo(const Profile &profile, const std::string &seriesId,
                                          std::function<void(InfoOutcome<SeriesInfo> &)> callback) {
    auto wrapped = [seriesId, callback](InfoOutcome<SeriesInfo> &o) {
        o.info.seriesId = seriesId;
        o.info.series.seriesId = seriesId;
        callback(o);
    };
    return loadInfo<SeriesInfo>(jobs, profile, "get_series_info", "series_id", seriesId, &xtream::parseSeriesInfo,
                                wrapped);
}
