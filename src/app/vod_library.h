// Movies and Series catalogs, loaded lazily (never at sign-in).
//
// open*(): the first time a section is opened, the saved copy (dataDir/cache/<profile>/) is loaded and
// shown at once; when it is older than REFRESH_AFTER, or missing, the provider list is fetched in the
// background and replaces it. Detail responses (get_vod_info / get_series_info) are fetched only when a
// detail screen asks, de-duplicated, and kept in small LRU caches.
//
// Screens hold indices into the catalogs: when generation() changes they must rebuild their views.

#ifndef PS4IPTV_APP_VOD_LIBRARY_H
#define PS4IPTV_APP_VOD_LIBRARY_H

#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "source_service.h"
#include "../images/lru_cache.h"
#include "../iptv/catalog.h"

enum class CatalogStatus {
    NotLoaded,
    Loading,      // nothing to show yet
    Ready,
    Failed        // nothing to show, message says why
};

struct SectionStatus {
    CatalogStatus status = CatalogStatus::NotLoaded;
    bool refreshing = false;   // a provider refresh is running while the saved list is shown
    bool fromCache = false;    // the list shown is the saved copy
    int64_t savedAt = 0;
    std::string message;       // user-facing problem ("" when fine)
    // provider refreshes finished so far and how the last one ended (the browser toasts the outcome)
    unsigned refreshes = 0;
    bool lastRefreshOk = false;
    std::string lastRefreshError;
};

class VodLibrary {

public:

    static const int64_t REFRESH_AFTER = 6 * 3600;   // seconds (Xtream; see SourceService::refreshAfter)

    VodLibrary(SourceService &sources, std::string dataDir);

    // a new sign-in: forget the previous profile's catalogs and details
    void reset();

    // run on the main thread when a movie's / series' details arrived (media servers: the server's saved positions
    // become Resume - App)
    std::function<void(const iptv::MovieInfo &)> onMovieInfo;
    std::function<void(const iptv::SeriesInfo &)> onSeriesInfo;

    // offline mode (the provider could not be reached at sign-in): only the saved lists are shown, no provider
    // request is made (refreshes and detail requests report the offline state)
    void setOffline(bool offline);

    bool offline() const { return offlineMode; }

    void openMovies(const iptv::Profile &profile);

    void openSeries(const iptv::Profile &profile);

    // provider refresh now (Triangle in the browser), keeps the current list until it succeeds
    void refreshMovies(const iptv::Profile &profile);

    void refreshSeries(const iptv::Profile &profile);

    const iptv::MovieCatalog &movies() const { return *movieCatalog; }

    const iptv::SeriesCatalog &series() const { return *seriesCatalog; }

    const SectionStatus &movieStatus() const { return movieState; }

    const SectionStatus &seriesStatus() const { return seriesState; }

    // NG28: a Stremio category's next page, when it has one (the browser asks as the selection nears the category's
    // end: the titles arrive before they are reached). categoryId "": the first category with more (the "All" row).
    // At most one page at a time per section; after a failure not again for MORE_RETRY seconds. false: nothing asked.
    bool loadMore(const iptv::Profile &profile, bool movies, const std::string &categoryId);

    // NG28: the category has more titles at its source ("" : any category)
    bool hasMore(bool movies, const std::string &categoryId) const;

    // NG28: a page of the section is being read
    bool loadingMore(bool movies) const { return (movies ? moviePaging : seriesPaging).busy; }

    static constexpr double MORE_RETRY = 10;

    // details: request (no-op when cached or in flight), then read
    void requestMovieInfo(const iptv::Profile &profile, const std::string &streamId);

    std::shared_ptr<const iptv::MovieInfo> movieInfo(const std::string &streamId);

    void requestSeriesInfo(const iptv::Profile &profile, const std::string &seriesId, bool force = false);

    std::shared_ptr<const iptv::SeriesInfo> seriesInfo(const std::string &seriesId);

    // "" unless the last detail request for the id failed
    std::string detailError(const std::string &key) const;

    // changes whenever a catalog or a detail arrives
    unsigned generation() const { return gen; }

    // entries read so far by the first download of a paged (Stalker) list, 0 otherwise
    int loadingProgress(const iptv::Profile &profile, bool movies) const { return xtream.progress(profile, movies); }

private:

    template<typename Catalog>
    void open(const iptv::Profile &profile, bool movies);

    void refresh(const iptv::Profile &profile, bool movies);

    void store(std::shared_ptr<iptv::MovieCatalog> c) {
        movieCatalog = std::move(c);
        moviePaging.version++;
    }

    void store(std::shared_ptr<iptv::SeriesCatalog> c) {
        seriesCatalog = std::move(c);
        seriesPaging.version++;
    }

    // NG28: where the catalog's categories go on (a new catalog brings its own)
    struct Paging {
        std::vector<sources::PageCursor> next;   // categories with more pages, in the catalog's order
        bool busy = false;
        unsigned version = 0;                    // bumps whenever the catalog is replaced
        double retryAt = 0;                      // after a failed page (monotonic seconds)
        int pages = 0, added = 0;                // read since the catalog was loaded (log)
    };

    void setPaging(bool movies, std::vector<sources::PageCursor> more);

    template<typename Catalog>
    void more(const iptv::Profile &profile, bool movies, const sources::PageCursor &cursor);

    SourceService &xtream;   // routes to the Xtream or the Stalker service by the profile's source type
    std::string dir;
    std::shared_ptr<iptv::MovieCatalog> movieCatalog = std::make_shared<iptv::MovieCatalog>();
    std::shared_ptr<iptv::SeriesCatalog> seriesCatalog = std::make_shared<iptv::SeriesCatalog>();
    SectionStatus movieState;
    SectionStatus seriesState;
    Paging moviePaging, seriesPaging;
    images::LruCache<std::shared_ptr<const iptv::MovieInfo>> movieInfos{64, 4ll * 1024 * 1024};
    images::LruCache<std::shared_ptr<const iptv::SeriesInfo>> seriesInfos{12, 8ll * 1024 * 1024};
    std::set<std::string> inFlight;                       // "m<id>" / "s<id>"
    std::unordered_map<std::string, std::string> errors;  // same keys
    std::shared_ptr<int> epoch = std::make_shared<int>(0);  // bumps on reset(): late callbacks are dropped
    unsigned gen = 0;
    bool offlineMode = false;
};

#endif // PS4IPTV_APP_VOD_LIBRARY_H
