// NG27-FIX1: the Stremio account on the console (iptv/stremio_api.h on the job system) and the Stremio source's data
// (app/stremio_hub.h): sign-in with a phone (Stremio's own link / QR flow) or with e-mail and password, the sync of
// add-ons and library, the playback progress sent back to the account, sign-out. Callbacks run on the main thread.
//
// THE ONE STREMIO SOURCE. Profiles of type Stremio with addonRole ADDON_ROLE_COLLECTION are "the Stremio source": its
// session key is Profile::password, the account's e-mail Profile::username (registered secrets; the console has no
// secure store, as for every source's password). Its add-ons and library are hub::HubData in
// <dataDir>/stremio/<profile id>.json. Builds before NG27-FIX1 kept one source per add-on: migrate() turns them into
// one Stremio source with those add-ons (added on this console), keeping its favorites, progress and downloads (they
// already belonged to the whole collection: iptv::ADDON_LIBRARY_ID).
//
// PRIVACY. Nothing of the account (key, e-mail, add-on addresses) is logged or exported: requests are logged by
// method name and outcome only. Nothing runs in the background: the account is asked when the Stremio source opens,
// when the user asks for a sync, and when playback of one of its titles stops or reaches its end (and every 3 minutes
// while it plays, as Stremio's own player does).

#ifndef PS4IPTV_APP_STREMIO_ACCOUNT_H
#define PS4IPTV_APP_STREMIO_ACCOUNT_H

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "stremio_hub.h"
#include "../iptv/models.h"
#include "../iptv/stremio_api.h"
#include "../network/jobs.h"

class LibraryStore;
class ProfileStore;

class StremioAccount {

public:

    StremioAccount(JobSystem &jobs, std::string dataDir);

    // where the account lives: Stremio's servers; a PC build (the UI preview, tests) may point it elsewhere with
    // V7_STREMIO_API / V7_STREMIO_LINK (never read on the console)
    const stremio_api::Endpoints &endpoints() const { return ends; }

    // ------------------------------------------------------------------ the Stremio source's data
    // the data of the Stremio source `profileId` (read from its file once; "" = none)
    void open(const std::string &profileId);

    const std::string &openId() const { return current; }

    hub::HubData &data() { return hubData; }

    const hub::HubData &data() const { return hubData; }

    bool save();

    // removes the source's file (the source was deleted)
    void forget(const std::string &profileId);

    // the Stremio source among the saved ones (nullptr: none yet)
    static const iptv::Profile *findSource(const ProfileStore &profiles);

    // Builds before NG27-FIX1: one source per add-on. They become one Stremio source (the first one's id) holding
    // their add-ons in their order; the other entries are removed. Returns true when profiles changed (then saved).
    bool migrate(ProfileStore &profiles);

    // a new Stremio source without an account; officialAddons: with Stremio's official Cinemeta (catalogs, details)
    // and OpenSubtitles v3 (subtitles), their manifests read when it opens (a signing-in source gets its account's)
    std::string createSource(ProfileStore &profiles, int64_t now, bool officialAddons = true);

    // ------------------------------------------------------------------ signing in
    struct LinkOutcome {
        bool ok = false;
        stremio_api::LinkCode code;
        std::string message;   // user-facing
    };

    CancelToken linkCreate(std::function<void(const LinkOutcome &)> callback);

    struct ReadOutcome {
        enum class State {
            Waiting,   // the phone has not signed in yet (or the code ran out: the caller makes a new one in time)
            Linked,    // key holds the session key
            Failed     // a network error: try again
        };
        State state = State::Waiting;
        std::string key;
        std::string message;
    };

    CancelToken linkRead(const std::string &code, std::function<void(const ReadOutcome &)> callback);

    struct LoginOutcome {
        bool ok = false;
        std::string key;
        std::string email;
        std::string message;   // user-facing (wrong password, network...)
    };

    CancelToken login(const std::string &email, const std::string &password,
                      std::function<void(const LoginOutcome &)> callback);

    // ------------------------------------------------------------------ sync
    struct SyncOutcome {
        bool ok = false;               // add-ons and library are the account's now
        bool signedOut = false;        // the account ended the session (signed out elsewhere): sign in again
        std::string email;
        std::vector<stremio_api::Descriptor> addons;
        std::vector<stremio_api::LibraryItem> library;
        std::vector<std::string> pushed;   // pending items the account took
        std::string message;           // user-facing when !ok
    };

    // the account of `key`: sends the pending library changes, then reads user, add-ons and library
    CancelToken sync(const std::string &key, std::function<void(const SyncOutcome &)> callback);

    // applies a sync to the open source's data and saves it; the add-ons added / removed
    void applySync(const SyncOutcome &o, int64_t now, int *added = nullptr, int *removed = nullptr);

    // the source's favorites (movies / series) become the account's library; Continue Watching of the account
    // joins the console's (hub::importProgress). The store's profile must be ADDON_LIBRARY_ID.
    void applyLibrary(LibraryStore &store);

    // ends the session at Stremio (no answer awaited) and forgets the account's add-ons and library here
    void signOut(iptv::Profile &profile);

    // ------------------------------------------------------------------ add-ons
    struct ManifestOutcome {
        bool ok = false;
        std::string url;            // the manifest address actually read
        std::string manifestJson;
        std::string name;
        std::string message;        // user-facing
    };

    CancelToken readManifest(const std::string &url, std::function<void(const ManifestOutcome &)> callback);

    // ------------------------------------------------------------------ progress and library from the console
    // the Stremio source signed in (key) and open: progress of its titles goes to the account
    void setSession(const std::string &key) { sessionKey = key; }

    struct Title {
        std::string id;        // the library id: the movie, or the series
        std::string type;      // "movie" / "series"
        std::string name;
        std::string poster;
        std::string videoId;   // the movie's id, or the episode's
    };

    enum class Moment {
        Playing,   // a periodic sample (sent at most every PUSH_EVERY seconds)
        Seek,      // a seek was made (sent with the next sample)
        Paused,    // sent now when changed
        Stopped,   // playback of this video ends (stremio-core unload): sent now
        Finished   // it reached its end / the next episode starts: sent now
    };

    static constexpr double PUSH_EVERY = 180;   // stremio-core PUSH_TO_LIBRARY_EVERY

    // the player's position of a title of the Stremio source (seconds); nextVideoId: the episode that follows ("")
    void progress(const Title &title, Moment moment, double position, double duration, const std::string &nextVideoId,
                  double now);

    // the user added / removed a title of the Stremio source to / from Favorites: the account's library follows
    void favorite(const Title &title, bool inFavorites);

    // sends the pending changes now (no-op when not signed in or one is on its way)
    void flush();

private:

    std::string pathOf(const std::string &profileId) const;

    void push(std::vector<stremio_api::LibraryItem> items);

    JobSystem &jobs;
    std::string dataDir;
    stremio_api::Endpoints ends;
    std::string current;
    hub::HubData hubData;
    std::string sessionKey;
    // the title playing: last push time; its item is in hubData
    std::string playingId;
    double lastPush = -1e9;
    bool pushing = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
};

#endif // PS4IPTV_APP_STREMIO_ACCOUNT_H
