// NG27-FIX1: the Stremio account (host-testable; no networking here). The same API the official clients use, as
// stremio-core defines it (src/types/api/request.rs, response.rs, fetch_api.rs, models/link.rs; types/library):
//
//   account    POST https://api.strem.io/api/<method>, a JSON body {"type": "<Request>", "authKey": ..., ...}
//              answered {"result": ...} or {"error": {"message", "code"}}:
//                login              {"type":"Login","email","password","facebook":false} -> {authKey, user}
//                getUser / logout   {"type":"GetUser"|"Logout","authKey"}
//                addonCollectionGet {"type":"AddonCollectionGet","authKey","update":true} -> {addons:[descriptor]}
//                datastoreGet       {"authKey","collection":"libraryItem","ids":[],"all":true} -> [library item]
//                datastorePut       {"authKey","collection":"libraryItem","changes":[library item]}
//   phone link GET https://link.stremio.com/api/v2/create?type=Create -> {code, link, qrcode}: the user opens the
//              link (or scans its QR code) on a phone, signs in there; GET .../api/v2/read?type=Read&code=<code> answers
//              error 101 until then, then {"authKey": ...}, used as the session key (stremio-core PullUserFromAPI).
//
// A descriptor is an installed add-on: {manifest, transportUrl, flags{official, protected}}; its transport address may
// carry the add-on's configuration (an API key, a debrid token): never shown or logged in full.
//
// A library item is the account's record of a title: in the library (removed false), or only watched (removed and
// temp true: Continue Watching while timeOffset > 0). V7 updates an item the way stremio-core's player does
// (timeChanged / seeked / unload below) and keeps every field it does not use as it came (raw), so an item written
// back never loses what another client stored.

#ifndef PS4IPTV_IPTV_STREMIO_API_H
#define PS4IPTV_IPTV_STREMIO_API_H

#include <cstdint>
#include <string>
#include <vector>

#include "../core/json.h"

namespace stremio_api {

    constexpr const char *API_URL = "https://api.strem.io";
    constexpr const char *LINK_URL = "https://link.stremio.com";

    // Stremio's official add-ons (stremio-official-addons index.json): Cinemeta (catalogs and details of films and
    // series by IMDb id: no streams) and OpenSubtitles v3 (subtitles only). The starting set of a Stremio source without
    // an account; an account brings its own list.
    constexpr const char *CINEMETA_URL = "https://v3-cinemeta.strem.io/manifest.json";
    constexpr const char *OPENSUBTITLES_URL = "https://opensubtitles-v3.strem.io/manifest.json";

    // where the account lives (tests and the PC preview point it at a local server)
    struct Endpoints {
        std::string api = API_URL;
        std::string link = LINK_URL;
    };

    std::string methodUrl(const Endpoints &e, const std::string &method);   // <api>/api/<method>

    std::string linkCreateUrl(const Endpoints &e);

    std::string linkReadUrl(const Endpoints &e, const std::string &code);

    // ------------------------------------------------------------------ requests (JSON bodies)
    std::string loginBody(const std::string &email, const std::string &password);

    std::string keyBody(const std::string &type, const std::string &authKey);   // "GetUser" / "Logout"

    std::string collectionGetBody(const std::string &authKey);

    std::string datastoreGetBody(const std::string &authKey, const std::vector<std::string> &ids, bool all);

    struct LibraryItem;

    std::string datastorePutBody(const std::string &authKey, const std::vector<LibraryItem> &changes);

    // ------------------------------------------------------------------ answers
    struct ApiError {
        int64_t code = 0;
        std::string message;   // the server's own text (English)
    };

    enum class Envelope {
        Ok,           // {"result": ...}
        Error,        // {"error": {...}}
        Unreadable
    };

    Envelope envelope(const std::string &body, json::Value &result, ApiError &error);

    // stremio-core LinkRequest::Read before the phone signed in (and for an unknown or expired code)
    constexpr int64_t LINK_NOT_YET = 101;

    // an error that means the session is over (signed out elsewhere, a key that expired): sign in again
    bool sessionGone(const ApiError &e);

    bool parseAuth(const json::Value &result, std::string &authKey, std::string &email);

    bool parseUser(const json::Value &result, std::string &email);

    struct Descriptor {
        std::string transportUrl;   // manifest address (may carry a configuration: a secret)
        std::string manifestJson;   // the manifest as the account stores it
        std::string id;             // manifest id ("com.linvo.cinemeta")
        std::string name;
        bool official = false;
        bool protectedAddon = false;   // Stremio's own core add-ons (Cinemeta, Local Files): cannot be removed there
    };

    // the account's installed add-ons, in the account's order; an entry without a transport address or manifest is
    // left out
    bool parseCollection(const json::Value &result, std::vector<Descriptor> &out);

    // an add-on Stremio installs that cannot work on a console: one served by the desktop app's own streaming server
    // (127.0.0.1 / localhost on its ports 11470 (http) or 12470 (https), "Local Files"). Another loopback address is not
    // judged here: it is asked like any add-on and shown unreachable when nothing answers.
    bool localOnly(const std::string &transportUrl);
    bool localOnly(const std::string &transportUrl);

    struct LinkCode {
        std::string code;   // "89WL"
        std::string link;   // https://link.stremio.com/89WL: shown, and in the QR code
    };

    // the link must be https, or under `service` (the link service's own address: a local stand-in in tests)
    bool parseLinkCreate(const json::Value &result, LinkCode &out, const std::string &service = "");

    bool parseLinkRead(const json::Value &result, std::string &authKey);

    // ------------------------------------------------------------------ library items
    struct LibraryState {
        int64_t lastWatchedMs = 0;   // unix ms (0 = none)
        int64_t timeWatched = 0;     // ms
        int64_t timeOffset = 0;      // ms: where playback resumes
        int64_t overallTimeWatched = 0;
        int64_t timesWatched = 0;
        int64_t flaggedWatched = 0;
        int64_t duration = 0;        // ms
        std::string videoId;         // the episode (or movie video) the offset belongs to ("" = none)
    };

    struct LibraryItem {
        json::Value raw;             // the item as it came (unknown fields kept)
        std::string id;              // "tt0111161" (series: the series id)
        std::string name;
        std::string type;            // "movie" / "series" / "channel" / "tv" / "other"
        std::string poster;
        bool removed = false;
        bool temp = false;
        int64_t ctimeMs = 0;
        int64_t mtimeMs = 0;
        LibraryState state;
    };

    bool parseLibrary(const json::Value &result, std::vector<LibraryItem> &out);

    // the item as JSON: raw with every field V7 knows written from the struct
    json::Value toJson(const LibraryItem &item);

    // RFC 3339 as stremio-core writes it ("2026-12-10T05:23:46Z", millisecond precision when not whole seconds)
    std::string isoTime(int64_t unixMs);

    int64_t parseIsoTime(const std::string &text);   // 0 when unreadable

    // a title not in the account's library yet, as stremio-core's player creates it (removed and temp: watched only)
    LibraryItem newItem(const std::string &id, const std::string &type, const std::string &name,
                        const std::string &poster, int64_t nowMs);

    // stremio-core player TimeChanged: the position of `videoId` (movie: its id) is timeMs of durationMs
    void timeChanged(LibraryItem &item, const std::string &videoId, int64_t timeMs, int64_t durationMs, int64_t nowMs);

    // Seek: the new position, without counting the skipped time as watched
    void seeked(LibraryItem &item, const std::string &videoId, int64_t timeMs, int64_t durationMs, int64_t nowMs);

    // playback of the item ends (unload): past 90 % the offset goes back to 0 and the series moves to the next episode
    // (nextVideoId; "" = none)
    void unload(LibraryItem &item, const std::string &nextVideoId);

    void addToLibrary(LibraryItem &item);

    void removeFromLibrary(LibraryItem &item);

    // stremio-core LibraryItem::is_in_continue_watching
    bool inContinueWatching(const LibraryItem &item);

    // in the user's library (not removed) and a type V7 lists
    bool inLibrary(const LibraryItem &item);

    // fields stremio-core compares to decide that something changed (all but _mtime)
    bool sameExceptMtime(const LibraryItem &a, const LibraryItem &b);

    // a Cinemeta-style episode id "tt0944947:1:2" -> season 1, episode 2 (false when it is not one)
    bool episodeOf(const std::string &videoId, std::string &seriesId, int &season, int &episode);
}

#endif // PS4IPTV_IPTV_STREMIO_API_H
