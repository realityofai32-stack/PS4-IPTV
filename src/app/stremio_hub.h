// NG27-FIX1: the Stremio source's own data (host-testable; no networking): its add-ons and the account's library.
//
// ONE STREMIO SOURCE. The user has one Stremio source (iptv::Profile, type Stremio, addonRole "collection"); its
// add-ons work together as in Stremio itself (catalogs from all, details from the first that has them, streams and
// subtitles from all). The source is signed in to a Stremio account (Profile::password holds the session key,
// Profile::username the account's e-mail; both registered secrets) or not.
//
//   add-ons   the account's installed add-ons in the account's order (origin Account: replaced at every sync, the
//             user's on/off choice kept by address), then the add-ons added on this console (origin Console: kept
//             across syncs and sign-outs). Each keeps its manifest, so the source opens without asking every add-on
//             first. An add-on can be switched off on this console; one added here can be removed (an account's add-on
//             is managed in the account: switching it off here never changes the account).
//   library   the account's library items as the last sync brought them (stremio_api::LibraryItem), with the changes
//             made here that the account does not have yet (pending: sent again at the next sync).
//
// Stored in <dataDir>/stremio/<profile id>.json (crash-safe write). Add-on addresses can carry a configuration
// (an API key, a debrid token): registered as secrets when loaded, never logged or shown in full.

#ifndef PS4IPTV_APP_STREMIO_HUB_H
#define PS4IPTV_APP_STREMIO_HUB_H

#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "../iptv/models.h"
#include "../iptv/stremio.h"
#include "../iptv/stremio_api.h"

class LibraryStore;

namespace hub {

    enum class Origin {
        Account,   // installed in the Stremio account
        Console    // added on this console (by address, or one of the offered ones)
    };

    struct Addon {
        std::string url;            // manifest address (a secret when it carries a configuration)
        Origin origin = Origin::Console;
        bool enabled = true;        // used on this console
        bool official = false;      // Stremio's official add-on
        bool protectedAddon = false;
        std::string manifestJson;   // the manifest as last read ("" = not read yet)
        // from the manifest (filled by HubData::refreshFacts)
        std::string id;
        std::string name;
        std::string version;
        bool catalogs = false;      // lists movies / series
        bool meta = false;
        bool streams = false;
        bool subtitles = false;
        bool other = false;         // only types / resources V7 does not use (YouTube channels, live TV, ...)
        bool configurationRequired = false;
        bool localOnly = false;     // the Stremio desktop app's own server (127.0.0.1): cannot work here
    };

    // why an add-on cannot be used on this console ("" = usable)
    std::string unusableReason(const Addon &a);   // i18n key

    // usable and switched on: asked by the source
    bool active(const Addon &a);

    class HubData {

    public:

        static constexpr size_t MAX_ADDONS = 40;           // kept (the source asks at most StremioService::MAX_ADDONS)
        static constexpr size_t MAX_LIBRARY = 5000;

        std::vector<Addon> addons;
        std::vector<stremio_api::LibraryItem> library;
        std::set<std::string> pending;   // library item ids changed here, not yet in the account
        int64_t syncedAt = 0;            // unix seconds of the last complete sync (0 = never)

        // the account's add-ons replace the Account ones (in the account's order, before the Console ones); the
        // on/off choice of an address that stays is kept; a Console add-on with the same address becomes an Account
        // one. Returns how many were added / removed.
        void mergeAccount(const std::vector<stremio_api::Descriptor> &account, int *added = nullptr,
                          int *removed = nullptr);

        // after signing out: the account's add-ons go, the console's stay
        void dropAccount();

        // adds (or updates the manifest of) an add-on added on this console; false: already there (its manifest is
        // updated) or the list is full
        bool addConsole(const std::string &url, const std::string &manifestJson);

        bool remove(const std::string &url);   // Console add-ons only

        bool setEnabled(const std::string &url, bool enabled);

        bool setManifest(const std::string &url, const std::string &manifestJson);

        const Addon *find(const std::string &url) const;

        // fills every add-on's facts from its manifest
        void refreshFacts();

        // the add-ons the source asks, in order (at most `limit`)
        std::vector<const Addon *> activeAddons(size_t limit) const;

        // library ------------------------------------------------------------------------------------
        // the account's items (a full pull): replaces the library; an item changed here and still pending keeps
        // the newer of the two (by _mtime; equal: the account's, as stremio-core does)
        void mergeLibrary(std::vector<stremio_api::LibraryItem> pulled);

        const stremio_api::LibraryItem *item(const std::string &id) const;

        // stores a changed item and marks it pending
        void putItem(const stremio_api::LibraryItem &item);

        void markPushed(const std::vector<std::string> &ids);

        std::vector<stremio_api::LibraryItem> pendingItems() const;

        // the titles of the user's library of one type ("movie" / "series"), most recently changed first
        std::vector<const stremio_api::LibraryItem *> libraryTitles(const std::string &type) const;

        // file ---------------------------------------------------------------------------------------
        std::string serialize() const;

        bool deserialize(const std::string &text, std::string *error = nullptr);
    };

    // a short stable name of an add-on address (its saved lists, category ids): FNV-1a 64 in hex
    std::string addonKey(const std::string &url);

    // the add-on facts of a manifest (HubData::refreshFacts for one)
    void readFacts(Addon &a);

    // ---------------------------------------------------------------- the account's progress on this console
    // Continue Watching of the account into the source's progress store (LibraryStore, profile ADDON_LIBRARY_ID): an
    // item whose last watch is newer than the console's own record of that movie / episode replaces it (oldest first,
    // so the newest stays the most recent activity). Returns how many were taken over.
    int importProgress(const std::vector<stremio_api::LibraryItem> &library, LibraryStore &store);

    // the movie / episode a library item resumes ("" when none): movie -> its video id or its id; series -> the
    // episode id (video_id)
    std::string resumeVideo(const stremio_api::LibraryItem &item);

    // ---------------------------------------------------------------- titles of the library for the catalogs
    void libraryMovies(const HubData &d, const std::string &categoryId, std::vector<iptv::Movie> &out);

    void librarySeries(const HubData &d, const std::string &categoryId, std::vector<iptv::Series> &out);
}

#endif // PS4IPTV_APP_STREMIO_HUB_H
