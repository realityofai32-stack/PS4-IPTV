// Results of the source operations (sign-in, Live TV, Movies / Series catalogs, details) shared by every source
// type: Xtream (app/xtream_service) and Stalker / MAG (app/stalker_service) produce the same outcomes, so the
// screens and the VOD library work with either (app/source_service routes by the profile's source type).

#ifndef PS4IPTV_APP_SOURCE_TYPES_H
#define PS4IPTV_APP_SOURCE_TYPES_H

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../iptv/catalog.h"
#include "../iptv/epg.h"
#include "../iptv/models.h"
#include "../iptv/stream_facts.h"
#include "../torrent/magnet.h"

namespace sources {

    struct AuthOutcome {
        iptv::AuthResult result;
        std::string message;      // user-facing
        bool httpsWarning = false; // API reachable but streams need HTTPS, which this backend cannot play
        // a Stremio helper add-on: usable, but never opened as a source - subtitles only (asked for while a title
        // from a Stremio source plays) or streams only (added to the other add-ons' titles); role: its
        // iptv::Profile::addonRole
        bool helper = false;
        std::string role;
    };

    using AuthCallback = std::function<void(const AuthOutcome &)>;

    struct CategoriesOutcome {
        bool ok = false;
        std::vector<iptv::Category> categories;
        std::string message;      // user-facing error
    };

    using CategoriesCallback = std::function<void(const CategoriesOutcome &)>;

    struct LiveOutcome {
        bool ok = false;
        bool fromCache = false;
        int64_t savedAt = 0;
        std::vector<iptv::Category> categories;
        std::vector<iptv::LiveChannel> channels;
        std::string message;       // user-facing error (or cache notice)
    };

    using LiveCallback = std::function<void(LiveOutcome &)>;

    enum class Source {
        Cache,      // the saved copy only (fast, offline)
        Network     // the provider; a good response replaces the saved copy
    };

    // NG28: a category with more titles at its source (a Stremio add-on's catalog with pages): the category id as the
    // catalog lists it, and where its next page starts (the protocol's "skip")
    struct PageCursor {
        std::string categoryId;
        int skip = 0;
    };

    template<typename Catalog>
    struct CatalogOutcome {
        bool ok = false;
        int64_t savedAt = 0;
        std::shared_ptr<Catalog> catalog;   // parsed and indexed on the worker
        std::string message;               // user-facing error
        std::vector<PageCursor> more;      // NG28: categories with more pages (only the first is loaded at first)
    };

    // NG28: one more page of one category, appended to the catalog shown (a new catalog: the old one stays valid)
    template<typename Catalog>
    struct MoreOutcome {
        bool ok = false;                    // a page arrived (catalog set, even when it added nothing new)
        std::shared_ptr<Catalog> catalog;   // the catalog shown plus the page's new titles (null: nothing new)
        int added = 0;                      // new titles
        bool more = false;                  // the category has a page after this one (next)
        PageCursor next;
        std::string message;                // why it failed (technical; a later request tries again)
    };

    using MoviesOutcome = CatalogOutcome<iptv::MovieCatalog>;
    using SeriesListOutcome = CatalogOutcome<iptv::SeriesCatalog>;

    template<typename Info>
    struct InfoOutcome {
        bool ok = false;
        Info info;
        std::string message;
    };

    // a subtitle file offered together with a resolved stream (a Stremio stream's "subtitles")
    struct SubtitleLink {
        std::string url;           // http(s), may carry a token: never logged
        std::string lang;          // as the source sends it
        std::string label;         // the source's own label ("" = none)
    };

    // one of several streams a source offers for a title (Stremio): what the add-on says about it
    struct StreamOption {
        std::string url;           // never logged
        std::string userAgent;
        streamfacts::Headers headers;   // sent with the stream's requests; never logged
        std::string name;
        std::string description;
        std::string filename;
        int64_t videoSize = 0;
        std::string videoHash;
        std::vector<SubtitleLink> subtitles;
        // the add-on that offered it (several add-ons answer for one title): its name (shown) and manifest id
        // (remembered with a choice; never its address, which can carry a configuration)
        std::string addon;
        std::string addonId;
        std::string bingeGroup;    // behaviorHints.bingeGroup: the same release for the next episode ("" = none)
        bool countryLimited = false;   // NG27: behaviorHints.countryWhitelist given (stremio::Stream)
        // NG27: a torrent (url = its canonical magnet address: hash and file); played by the app's engine
        torrent::Ref torrent;
        bool isTorrent() const { return torrent.valid(); }
    };

    // a playable address resolved at play time (Stalker: create_link)
    struct LinkOutcome {
        bool ok = false;
        std::string url;
        std::string userAgent;     // for the stream request ("" = the player default)
        std::string message;       // user-facing error
        std::vector<SubtitleLink> subtitles;   // offered with this stream (empty for most sources)
        // what the source says about the file (a Stremio stream's behaviorHints): sent to subtitle add-ons
        std::string filename;
        int64_t videoSize = 0;
        std::string videoHash;
        // every playable stream (Stremio) and the one chosen automatically (url ... are its values)
        std::vector<StreamOption> options;
        size_t chosen = 0;
    };

    using LinkCallback = std::function<void(const LinkOutcome &)>;

    // one channel's short programme guide (the live player's guide panel); ok with no programmes: the provider has
    // no program information for the channel
    struct GuideOutcome {
        bool ok = false;
        std::vector<epg::Programme> programmes;
        std::string message;       // user-facing error
    };
    using GuideCallback = std::function<void(GuideOutcome &)>;
}

#endif // PS4IPTV_APP_SOURCE_TYPES_H
