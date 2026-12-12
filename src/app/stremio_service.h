// Stremio add-ons on the job system (iptv/stremio.h). Callbacks run on the main thread. The same outcomes as the
// other services, so the shared screens and the movie player work unchanged.
//
// THE COLLECTION. NG27-FIX1: the user's one Stremio source holds every add-on (app/stremio_account.h: the account's
// and the ones added on the console; setSource gives them, with their saved manifests), and they work together as in
// stremio-core (at most MAX_ADDONS, in the source's order):
//   Movies / Series   the catalogs of every add-on, each add-on's list saved under its own source (one failing add-on
//                     keeps its saved list and never hides the others); a title listed twice appears once
//   details (meta)    the first add-on (in that order) answering "meta" for the type and id with a readable answer
//   streams           every add-on answering "stream" for the type and id, asked at the same time (one job each);
//                     the answers arrive one by one (StreamsUpdate) with each add-on's state
//   search            every catalog that answers a search (Cinemeta's search catalogs, the Internet Archive...)
//   subtitles         every add-on answering "subtitles" (a subtitles add-on is never opened as a source)
//   library           a signed-in source's library (the account's) is the first category of Movies / Series
// Any valid add-on is used for what it offers: a catalog-only or details-only one (Cinemeta), a streams-only one, a
// subtitles-only one (OpenSubtitles v3). Builds before NG27-FIX1 saved one source per add-on ("helper" add-ons were
// sources never opened); those sources are turned into the one Stremio source at start (StremioAccount::migrate), and
// opening an old entry still works the old way (the saved add-on sources together).
// Manifests are read once per app session (shared by the workers); an add-on that cannot be reached three times is
// left out until the app restarts. The built-in Internet Archive add-on (iptv/archive_org.h) is answered here, from
// archive.org's public APIs.
//
// An add-on's address may carry its configuration: it is never logged (only m3u::displayUrl / logUrl: host and file
// name) and its long path parts are registered secrets (storage/profile_store.cpp). Nothing runs in the background.

#ifndef PS4IPTV_APP_STREMIO_SERVICE_H
#define PS4IPTV_APP_STREMIO_SERVICE_H

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "source_types.h"
#include "../iptv/models.h"
#include "../iptv/stremio.h"
#include "../network/jobs.h"

class StremioService {

public:

    static constexpr const char *CACHE_MOVIES = "stremio_movies";
    static constexpr const char *CACHE_SERIES = "stremio_series";
    static constexpr size_t MAX_ADDONS = 12;            // add-ons of the collection used together
    static constexpr int MAX_FAILURES = 3;              // unreachable this often: left out for the app session

    explicit StremioService(JobSystem &jobs);

    // the saved sources (App: the profile store); the Stremio ones form the collection. Unset: an add-on alone.
    void setCollection(std::function<std::vector<iptv::Profile>()> provider) { collectionOf = std::move(provider); }

    struct Member;

    // NG27-FIX1: the Stremio source's add-ons (in use, in order, with their saved manifests), its library titles, and
    // where a manifest read now is kept (main thread)
    void setSource(std::function<std::vector<Member>(const iptv::Profile &)> addons,
                   std::function<void(std::vector<iptv::Movie> &, std::vector<iptv::Series> &)> library,
                   std::function<void(const std::string &url, const std::string &manifestJson)> manifestRead) {
        sourceAddons = std::move(addons);
        libraryOf = std::move(library);
        keepManifest = std::move(manifestRead);
    }

    // the category id of the library of one type ("movie" / "series")
    static std::string libraryCategory(const std::string &type) { return "stremio-library/" + type; }

    // the add-ons opened together with `session` (names, in order; subtitles add-ons last)
    std::vector<std::string> addonNames(const iptv::Profile &session) const;

    // The Stremio source: its add-ons' manifests not saved yet are read (and kept: setSource); ok when at least one add-on
    // offers catalogs, details or streams for films / series. An old add-on source: reads its manifest; ok when the
    // add-on is valid (catalogs, details, streams or subtitles: NG27 wrongly refused one without streams, Cinemeta).
    CancelToken authenticate(const iptv::Profile &profile, sources::AuthCallback callback);

    CancelToken loadMovies(const iptv::Profile &profile, const std::string &dataDir, sources::Source source,
                           std::function<void(sources::MoviesOutcome &)> callback);

    CancelToken loadSeriesList(const iptv::Profile &profile, const std::string &dataDir, sources::Source source,
                               std::function<void(sources::SeriesListOutcome &)> callback);

    // NG28: the next page of one category of the catalog shown (a cursor of its CatalogOutcome / last MoreOutcome),
    // appended to a copy of it on the worker; the catalog shown stays valid until the callback replaces it
    CancelToken loadMoreMovies(const iptv::Profile &profile, std::shared_ptr<const iptv::MovieCatalog> current,
                               const sources::PageCursor &cursor,
                               std::function<void(sources::MoreOutcome<iptv::MovieCatalog> &)> callback);

    CancelToken loadMoreSeries(const iptv::Profile &profile, std::shared_ptr<const iptv::SeriesCatalog> current,
                               const sources::PageCursor &cursor,
                               std::function<void(sources::MoreOutcome<iptv::SeriesCatalog> &)> callback);

    CancelToken loadMovieInfo(const iptv::Profile &profile, const std::string &id,
                              std::function<void(sources::InfoOutcome<iptv::MovieInfo> &)> callback);

    CancelToken loadSeriesInfo(const iptv::Profile &profile, const std::string &id,
                               std::function<void(sources::InfoOutcome<iptv::SeriesInfo> &)> callback);

    // ------------------------------------------------------------------ streams of a title, from every add-on
    struct AddonState {
        enum class State {
            Asking,
            Streams,      // answered with playable streams
            None,         // answered: nothing playable here (or only torrents / YouTube / links)
            Failed        // unreachable, an error, an unreadable answer
        };
        std::string name;
        State state = State::Asking;
        int streams = 0;           // playable
        int skipped = 0;           // YouTube, external links, Usenet / archives, streams needing other headers
        std::string message;       // Failed: user-facing reason
    };

    struct StreamsUpdate {
        std::vector<sources::StreamOption> options;   // every add-on's playable streams, add-ons in collection order
        std::vector<AddonState> addons;               // the add-ons asked (those answering "stream" for the title)
        bool done = false;                            // every add-on answered (the last update)
    };

    // asks every add-on answering "stream" for the title at once; onUpdate (main thread) after each answer, the last
    // one with done = true (also when no add-on answers for the title: no add-ons, done)
    CancelToken streams(const iptv::Profile &session, bool episode, const std::string &id,
                        std::function<void(const StreamsUpdate &)> onUpdate);

    static constexpr size_t MAX_STREAM_OPTIONS = 60;

    // Asks the stream's server for its first bytes (or its playlist): available, refused or gone, its size, an
    // adaptive stream's variants. One small request, no retries; only on the user's request (the Source menu) or for
    // an HLS playlist about to play - never for a whole list in the background.
    CancelToken check(const sources::StreamOption &option, std::function<void(const streamfacts::Check &)> callback);

    // every add-on's streams in one outcome once all answered, with the automatic choice (stream_choice::order:
    // console fit, preferred audio language, ...)
    CancelToken resolve(const iptv::Profile &profile, bool episode, const std::string &id,
                        const std::string &preferredLanguage, sources::LinkCallback callback);

    // ------------------------------------------------------------------ search
    struct SearchUpdate {
        std::vector<iptv::Movie> movies;      // in collection order, each title once
        std::vector<iptv::Series> series;
        int asked = 0;                        // add-ons with a search catalog
        int answered = 0;
        bool done = false;
    };

    static constexpr size_t MAX_SEARCH_RESULTS = 100;   // per type

    CancelToken search(const iptv::Profile &session, const std::string &query,
                       std::function<void(const SearchUpdate &)> onUpdate);

    // ------------------------------------------------------------------ subtitles
    // the subtitles one add-on offers for the playing title
    struct AddonSubtitles {
        std::string addon;                         // its name (for the track title)
        std::vector<stremio::Subtitle> subtitles;
    };

    static constexpr size_t MAX_SUBTITLE_ADDONS = 6;

    // Subtitles for a title of a Stremio source (type "movie" / "series", the video id): every add-on of the source
    // whose manifest offers subtitles for that type and id prefix is asked (NG28: all at once, one job each; the answers
    // in the collection's order). An add-on that fails is skipped (logged with its host and what it answered); the
    // callback (main thread) runs once every add-on answered, possibly with nothing (not after a cancel).
    CancelToken subtitles(const iptv::Profile &session, const std::string &type, const std::string &id,
                          const stremio::VideoInfo &video, std::function<void(std::vector<AddonSubtitles> &)> callback);

    struct Addon {
        std::string manifestUrl;
        std::string base;
        stremio::Manifest manifest;
        std::string json;          // the manifest as read
    };

    // one add-on of the collection as the jobs see it
    struct Member {
        std::string profileId;     // the source
        std::string name;          // the source's name (the manifest's name once read)
        std::string manifestUrl;
        bool subtitlesRole = false;
        std::string key;           // its saved lists and category ids ("" = profileId: an old add-on source)
        std::string manifestJson;  // its saved manifest ("" = read when needed)
    };

private:

    // how a title plays, when its details say so (stremio::MetaPlay); asked again from that add-on for fresh links
    struct Play {
        std::string manifestUrl;
        std::string metaId;
        std::string videoId;          // the video to ask streams for
        bool inlineStreams = false;   // the details list that video's streams: no other add-on is asked
    };

    // manifests read in this app session, shared by the workers
    struct Manifests {
        std::map<std::string, Play> plays;   // "<type>/<movie or video id>" (only titles whose details say something)
        std::mutex lock;
        std::map<std::string, std::shared_ptr<const Addon>> known;   // manifest address -> add-on
        std::map<std::string, int> failures;                         // manifest address -> unreachable count
    };

    // worker: the add-on of a manifest address (read now when not known); nullptr when unreachable / not an add-on
    static std::shared_ptr<const Addon> manifestOf(Manifests &m, const std::string &manifestUrl,
                                                   const CancelToken &token, std::string *error);

    static void notePlays(Manifests &m, const Addon &addon, const std::string &type, const std::string &metaId,
                          const stremio::MetaPlay &play);

    static void readOptions(const stremio::Streams &streams, const Addon &addon, const std::string &name,
                            std::vector<sources::StreamOption> &out);

    static void noteFailure(Manifests &m, const std::string &manifestUrl);

    // the collection opened with `session`: the Stremio source's add-ons; an old add-on source first, then the other
    // saved add-ons (no duplicates)
    std::vector<Member> members(const iptv::Profile &session) const;

    // authenticate() of the Stremio source
    CancelToken openSource(const iptv::Profile &profile, sources::AuthCallback callback);

    template<typename Catalog, typename Item>
    CancelToken loadCatalog(const iptv::Profile &profile, const std::string &dataDir, sources::Source source,
                            bool movies, std::function<void(sources::CatalogOutcome<Catalog> &)> callback);

    template<typename Catalog, typename Item>
    CancelToken loadMore(const iptv::Profile &profile, std::shared_ptr<const Catalog> current,
                         const sources::PageCursor &cursor, bool movies,
                         std::function<void(sources::MoreOutcome<Catalog> &)> callback);

    template<typename Info>
    CancelToken loadInfo(const iptv::Profile &profile, const std::string &id, bool series,
                         std::function<void(sources::InfoOutcome<Info> &)> callback);

    JobSystem &jobs;
    std::function<std::vector<iptv::Profile>()> collectionOf;
    std::function<std::vector<Member>(const iptv::Profile &)> sourceAddons;
    std::function<void(std::vector<iptv::Movie> &, std::vector<iptv::Series> &)> libraryOf;
    std::function<void(const std::string &, const std::string &)> keepManifest;
    std::shared_ptr<Manifests> manifests = std::make_shared<Manifests>();
};

#endif // PS4IPTV_APP_STREMIO_SERVICE_H
