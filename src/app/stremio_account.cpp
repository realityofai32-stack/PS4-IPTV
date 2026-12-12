#include "stremio_account.h"

#include <algorithm>
#include <cstdlib>
#include <set>

#include "../i18n/i18n.h"
#include "../iptv/archive_org.h"
#include "../iptv/m3u.h"
#include "../iptv/stremio.h"
#include "../network/http.h"
#include "../platform/clock.h"
#include "../platform/fs.h"
#include "../platform/log.h"
#include "../platform/redact.h"
#include "../storage/library_store.h"
#include "../storage/profile_store.h"

using namespace iptv;

namespace {
    const size_t MAX_ANSWER = 32u << 20;   // a large library or add-on collection still fits

    struct Answer {
        enum class Kind {
            Ok,
            ApiError,     // the account answered with an error
            Network,      // no answer (message: http::describe)
            Unreadable
        };
        Kind kind = Kind::Network;
        json::Value result;
        stremio_api::ApiError error;
        bool wrongEmail = false;
        bool wrongPassword = false;
        std::string message;
    };

    Answer call(const std::string &url, const std::string *body, const CancelToken &token, long timeoutMs) {
        http::Request req;
        req.url = url;
        req.cancel = token.shared();
        req.connectTimeoutMs = 10000;
        req.totalTimeoutMs = timeoutMs;
        req.maxBytes = MAX_ANSWER;
        if (body != nullptr) {
            req.post = true;
            req.body = *body;
            req.headers.push_back("Content-Type: application/json");
        }
        http::Response r = http::get(req);
        Answer a;
        if (r.error != http::Error::None) {
            a.kind = Answer::Kind::Network;
            a.message = http::describe(r);
            return a;
        }
        // the account answers errors with HTTP 200 or 4xx, both with the JSON envelope
        switch (stremio_api::envelope(r.body, a.result, a.error)) {
            case stremio_api::Envelope::Ok:
                a.kind = Answer::Kind::Ok;
                break;
            case stremio_api::Envelope::Error: {
                a.kind = Answer::Kind::ApiError;
                json::Value root;
                if (json::parse(r.body, root)) {
                    a.wrongEmail = root["error"]["wrongEmail"].asBool(false);
                    a.wrongPassword = root["error"]["wrongPass"].asBool(false);
                }
                break;
            }
            default:
                a.kind = Answer::Kind::Unreadable;
                a.message = r.ok() ? i18n::tr("stremio.account_unreadable") : http::describe(r);
                break;
        }
        return a;
    }

    // what a failed account call means for the user
    std::string userMessage(const Answer &a) {
        if (a.kind == Answer::Kind::ApiError) {
            if (stremio_api::sessionGone(a.error)) {
                return i18n::tr("stremio.session_ended");
            }
            return i18n::tr("stremio.account_error", {a.error.message.empty() ? std::to_string(a.error.code)
                                                                              : a.error.message});
        }
        return a.message;
    }

    const char *kindName(const Answer &a) {
        switch (a.kind) {
            case Answer::Kind::Ok:
                return "ok";
            case Answer::Kind::ApiError:
                return "account error";
            case Answer::Kind::Network:
                return "network";
            default:
                return "unreadable";
        }
    }

    int64_t nowMs() { return clockx::unixNow() * 1000; }
}

StremioAccount::StremioAccount(JobSystem &jobs, std::string dataDir) : jobs(jobs), dataDir(std::move(dataDir)) {
#if !defined(__PS4__) && !defined(__ORBIS__)
    // the PC preview and the tests talk to a local stand-in (tests/ui-preview/mock_source.py); never on the console
    if (const char *api = std::getenv("V7_STREMIO_API")) {
        ends.api = api;
    }
    if (const char *link = std::getenv("V7_STREMIO_LINK")) {
        ends.link = link;
    }
#endif
}

std::string StremioAccount::pathOf(const std::string &profileId) const {
    return fs::join(fs::join(dataDir, "stremio"), profileId + ".json");
}

void StremioAccount::open(const std::string &profileId) {
    if (profileId == current) {
        return;
    }
    current = profileId;
    hubData = hub::HubData();
    playingId.clear();
    if (profileId.empty()) {
        return;
    }
    std::string text;
    std::string err;
    if (fs::exists(pathOf(profileId)) && fs::readFile(pathOf(profileId), text, 64u << 20, &err)) {
        if (!hubData.deserialize(text, &err)) {
            LOG_W("stremio", "the Stremio source's data could not be read (%s): starting again", err.c_str());
            fs::keepDamagedCopy(pathOf(profileId));
            hubData = hub::HubData();
        }
    }
    for (const auto &a: hubData.addons) {
        redact::addUrl(a.url);   // a configured add-on's address carries its configuration
    }
    LOG_I("stremio", "Stremio source: %zu add-ons (%zu in use), %zu library items, %zu changes to send",
          hubData.addons.size(), hubData.activeAddons(100).size(), hubData.library.size(), hubData.pending.size());
}

bool StremioAccount::save() {
    if (current.empty()) {
        return false;
    }
    std::string err;
    fs::ensureDir(fs::join(dataDir, "stremio"), &err);
    if (!fs::writeFileAtomic(pathOf(current), hubData.serialize(), &err)) {
        LOG_E("stremio", "the Stremio source's data could not be saved: %s", err.c_str());
        return false;
    }
    return true;
}

void StremioAccount::forget(const std::string &profileId) {
    if (profileId.empty()) {
        return;
    }
    if (fs::exists(pathOf(profileId))) {
        fs::removeFile(pathOf(profileId));
    }
    if (profileId == current) {
        current.clear();
        hubData = hub::HubData();
        sessionKey.clear();
    }
}

const Profile *StremioAccount::findSource(const ProfileStore &profiles) {
    for (const auto &p: profiles.profiles()) {
        if (p.isStremioSource()) {
            return &p;
        }
    }
    return nullptr;
}

bool StremioAccount::migrate(ProfileStore &profiles) {
    std::vector<Profile> old;
    for (const auto &p: profiles.profiles()) {
        if (p.isAddon() && !p.isStremioSource()) {
            old.push_back(p);
        }
    }
    if (old.empty()) {
        return false;
    }
    const Profile *existing = findSource(profiles);
    Profile target = existing != nullptr ? *existing : old.front();
    bool reused = existing == nullptr;
    std::string activeBefore = profiles.activeId();
    open(target.id);
    if (reused) {
        hubData = hub::HubData();   // a fresh source (the old add-on entry had no data file)
    }
    int moved = 0;
    for (const auto &p: old) {
        std::string err;
        std::string url = stremio::manifestUrl(p.playlistUrl, err);
        if (!url.empty() && hubData.addConsole(url, "")) {
            moved++;
        }
    }
    for (const auto &p: old) {
        if (!(reused && p.id == target.id)) {
            profiles.remove(p.id);
        }
    }
    target.type = SourceType::Stremio;
    target.addonRole = ADDON_ROLE_COLLECTION;
    if (reused) {
        target.name = "Stremio";   // i18n-exempt: the service's name
        target.playlistUrl.clear();
        target.username.clear();
        target.password.clear();
    }
    profiles.upsert(target, clockx::unixNow());
    bool wasAddonActive = false;
    for (const auto &p: old) {
        wasAddonActive |= p.id == activeBefore;
    }
    if (wasAddonActive) {
        profiles.setActive(target.id);
    }
    save();
    std::string err;
    profiles.save(&err);
    LOG_I("stremio", "NG27-FIX1: %zu add-on sources became one Stremio source with %d add-ons", old.size(), moved);
    return true;
}

std::string StremioAccount::createSource(ProfileStore &profiles, int64_t now, bool officialAddons) {
    Profile p;
    p.type = SourceType::Stremio;
    p.addonRole = ADDON_ROLE_COLLECTION;
    p.name = "Stremio";   // i18n-exempt: the service's name
    std::string id = profiles.upsert(p, now);
    current.clear();
    open(id);
    hubData = hub::HubData();
    if (officialAddons) {
        hubData.addConsole(stremio_api::CINEMETA_URL, "");
        hubData.addConsole(stremio_api::OPENSUBTITLES_URL, "");
    }
    save();
    return id;
}

CancelToken StremioAccount::linkCreate(std::function<void(const LinkOutcome &)> callback) {
    auto out = std::make_shared<LinkOutcome>();
    stremio_api::Endpoints e = ends;
    return jobs.submit(JobPriority::High, "stremio link", [out, e](const CancelToken &token) {
        Answer a = call(stremio_api::linkCreateUrl(e), nullptr, token, 15000);
        if (a.kind == Answer::Kind::Ok && stremio_api::parseLinkCreate(a.result, out->code, e.link)) {
            out->ok = true;
            return;
        }
        out->message = a.kind == Answer::Kind::Ok ? i18n::tr("stremio.account_unreadable") : userMessage(a);
        LOG_W("stremio", "sign-in code not created (%s)", kindName(a));
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken StremioAccount::linkRead(const std::string &code, std::function<void(const ReadOutcome &)> callback) {
    auto out = std::make_shared<ReadOutcome>();
    stremio_api::Endpoints e = ends;
    return jobs.submit(JobPriority::Normal, "stremio link read", [out, e, code](const CancelToken &token) {
        Answer a = call(stremio_api::linkReadUrl(e, code), nullptr, token, 15000);
        if (a.kind == Answer::Kind::Ok && stremio_api::parseLinkRead(a.result, out->key)) {
            out->state = ReadOutcome::State::Linked;
            redact::addSecret(out->key);
        } else if (a.kind == Answer::Kind::ApiError) {
            out->state = ReadOutcome::State::Waiting;   // 101 until the phone signed in
        } else {
            out->state = ReadOutcome::State::Failed;
            out->message = a.kind == Answer::Kind::Ok ? i18n::tr("stremio.account_unreadable") : userMessage(a);
        }
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken StremioAccount::login(const std::string &email, const std::string &password,
                                  std::function<void(const LoginOutcome &)> callback) {
    auto out = std::make_shared<LoginOutcome>();
    stremio_api::Endpoints e = ends;
    redact::addSecret(password);
    redact::addSecret(email);
    return jobs.submit(JobPriority::High, "stremio login", [out, e, email, password](const CancelToken &token) {
        std::string body = stremio_api::loginBody(email, password);
        Answer a = call(stremio_api::methodUrl(e, "login"), &body, token, 20000);
        if (a.kind == Answer::Kind::Ok && stremio_api::parseAuth(a.result, out->key, out->email)) {
            out->ok = true;
            redact::addSecret(out->key);
            if (out->email.empty()) {
                out->email = email;
            }
            return;
        }
        if (a.kind == Answer::Kind::ApiError && (a.wrongEmail || a.error.code == 2)) {
            out->message = i18n::tr("stremio.login_no_user");
        } else if (a.kind == Answer::Kind::ApiError && (a.wrongPassword || a.error.code == 3)) {
            out->message = i18n::tr("stremio.login_wrong_password");
        } else {
            out->message = a.kind == Answer::Kind::Ok ? i18n::tr("stremio.account_unreadable") : userMessage(a);
        }
        LOG_W("stremio", "sign-in failed (%s, code %lld)", kindName(a), (long long) a.error.code);
    }, [out, callback]() {
        callback(*out);
    });
}

CancelToken StremioAccount::sync(const std::string &key, std::function<void(const SyncOutcome &)> callback) {
    auto out = std::make_shared<SyncOutcome>();
    stremio_api::Endpoints e = ends;
    std::vector<stremio_api::LibraryItem> pendingItems = hubData.pendingItems();
    return jobs.submit(JobPriority::High, "stremio sync", [out, e, key, pendingItems](const CancelToken &token) {
        double started = clockx::monotonic();
        auto fail = [&out](const Answer &a, const char *step) {
            out->signedOut = a.kind == Answer::Kind::ApiError && stremio_api::sessionGone(a.error);
            out->message = a.kind == Answer::Kind::Ok ? i18n::tr("stremio.account_unreadable") : userMessage(a);
            LOG_W("stremio", "sync: %s failed (%s)", step, kindName(a));
        };
        // 1. what changed here first (the pull below then already has it)
        if (!pendingItems.empty()) {
            std::string body = stremio_api::datastorePutBody(key, pendingItems);
            Answer a = call(stremio_api::methodUrl(e, "datastorePut"), &body, token, 30000);
            if (token.canceled()) {
                return;
            }
            if (a.kind == Answer::Kind::Ok) {
                for (const auto &i: pendingItems) {
                    out->pushed.push_back(i.id);
                }
            } else if (a.kind == Answer::Kind::ApiError && stremio_api::sessionGone(a.error)) {
                fail(a, "datastorePut");
                return;
            }   // otherwise they stay pending: sent next time
        }
        // 2. the account
        std::string body = stremio_api::keyBody("GetUser", key);
        Answer user = call(stremio_api::methodUrl(e, "getUser"), &body, token, 20000);
        if (token.canceled()) {
            return;
        }
        if (user.kind != Answer::Kind::Ok || !stremio_api::parseUser(user.result, out->email)) {
            fail(user, "getUser");
            return;
        }
        // 3. its add-ons
        body = stremio_api::collectionGetBody(key);
        Answer col = call(stremio_api::methodUrl(e, "addonCollectionGet"), &body, token, 30000);
        if (token.canceled()) {
            return;
        }
        if (col.kind != Answer::Kind::Ok || !stremio_api::parseCollection(col.result, out->addons)) {
            fail(col, "addonCollectionGet");
            return;
        }
        // 4. its library (stremio-core's sign-in: the whole collection)
        body = stremio_api::datastoreGetBody(key, {}, true);
        Answer lib = call(stremio_api::methodUrl(e, "datastoreGet"), &body, token, 60000);
        if (token.canceled()) {
            return;
        }
        if (lib.kind != Answer::Kind::Ok || !stremio_api::parseLibrary(lib.result, out->library)) {
            fail(lib, "datastoreGet");
            return;
        }
        for (const auto &d: out->addons) {
            redact::addUrl(d.transportUrl);
        }
        out->ok = true;
        LOG_I("stremio", "sync: %zu add-ons, %zu library items, %zu changes sent, %.2f s", out->addons.size(),
              out->library.size(), out->pushed.size(), clockx::monotonic() - started);
    }, [out, callback]() {
        callback(*out);
    });
}

void StremioAccount::applySync(const SyncOutcome &o, int64_t now, int *added, int *removed) {
    hubData.markPushed(o.pushed);
    if (!o.ok) {
        save();
        return;
    }
    hubData.mergeAccount(o.addons, added, removed);
    hubData.mergeLibrary(o.library);
    hubData.syncedAt = now;
    save();
}

void StremioAccount::applyLibrary(LibraryStore &store) {
    if (store.profileId() != ADDON_LIBRARY_ID || hubData.syncedAt == 0) {
        return;
    }
    // favorites = the account's library (a change made here is in the library already: putItem)
    for (int t = 0; t < 2; t++) {
        ContentType type = t == 0 ? ContentType::Movie : ContentType::Series;
        std::set<std::string> want;
        for (const auto *i: hubData.libraryTitles(t == 0 ? "movie" : "series")) {
            want.insert(i->id);
        }
        std::set<std::string> have = store.favorites(type);
        for (const auto &id: have) {
            if (want.count(id) == 0) {
                // removed from the library elsewhere; a favorite the account never had (made before signing in)
                // stays on this console only
                if (hubData.item(id) != nullptr) {
                    store.toggleFavorite(type, id);
                }
            }
        }
        for (const auto &id: want) {
            if (have.count(id) == 0) {
                store.toggleFavorite(type, id);
            }
        }
    }
    int taken = hub::importProgress(hubData.library, store);
    LOG_I("stremio", "library: %zu films and %zu series in the library, %d positions taken from the account",
          hubData.libraryTitles("movie").size(), hubData.libraryTitles("series").size(), taken);
    save();
}

void StremioAccount::signOut(Profile &profile) {
    std::string key = profile.password;
    if (!key.empty()) {
        stremio_api::Endpoints e = ends;
        jobs.submit(JobPriority::Normal, "stremio logout", [e, key](const CancelToken &token) {
            std::string body = stremio_api::keyBody("Logout", key);
            Answer a = call(stremio_api::methodUrl(e, "logout"), &body, token, 15000);
            LOG_I("stremio", "signed out at Stremio (%s)", kindName(a));
        }, []() {});
    }
    profile.password.clear();
    profile.username.clear();
    sessionKey.clear();
    open(profile.id);
    hubData.dropAccount();
    save();
}

CancelToken StremioAccount::readManifest(const std::string &input, std::function<void(const ManifestOutcome &)> callback) {
    auto out = std::make_shared<ManifestOutcome>();
    std::string err;
    std::string url = stremio::manifestUrl(input, err);
    if (url.empty()) {
        out->message = err;
        callback(*out);
        return CancelToken();
    }
    redact::addUrl(url);
    return jobs.submit(JobPriority::High, "stremio manifest", [out, url](const CancelToken &token) {
        out->url = url;
        if (archive::isInternal(url)) {   // the built-in Internet Archive add-on (iptv/archive_org.h)
            out->ok = true;
            out->manifestJson = archive::manifestJson();
            out->name = "Internet Archive";   // i18n-exempt: a name
            return;
        }
        http::Request req;
        req.url = url;
        req.cancel = token.shared();
        req.connectTimeoutMs = 10000;
        req.totalTimeoutMs = 20000;
        req.maxBytes = 4u << 20;
        http::Response r = http::get(req);
        out->url = url;
        stremio::Manifest m;
        if (r.error != http::Error::None || !r.ok()) {
            out->message = http::describe(r);
        } else if (!stremio::parseManifest(r.body, m)) {
            out->message = i18n::tr("stremio.not_addon");
        } else {
            out->ok = true;
            out->manifestJson = r.body;
            out->name = m.name;
        }
        LOG_I("stremio", "manifest at %s: %s", m3u::logUrl(url).c_str(), out->ok ? "read" : "not usable");
    }, [out, callback]() {
        callback(*out);
    });
}

void StremioAccount::progress(const Title &title, Moment moment, double position, double duration,
                              const std::string &nextVideoId, double now) {
    if (sessionKey.empty() || title.id.empty() || title.videoId.empty()) {
        return;
    }
    const stremio_api::LibraryItem *before = hubData.item(title.id);
    if (before == nullptr && position < 5 && moment != Moment::Finished) {
        return;   // opened and left at once: nothing worth an entry in the account
    }
    int64_t tms = nowMs();
    stremio_api::LibraryItem item = before != nullptr ? *before
                                                      : stremio_api::newItem(title.id, title.type, title.name,
                                                                             title.poster, tms);
    if (item.name.empty()) {
        item.name = title.name;
    }
    if (item.poster.empty()) {
        item.poster = title.poster;
    }
    int64_t pos = (int64_t) (std::max(0.0, position) * 1000);
    int64_t dur = (int64_t) (std::max(0.0, duration) * 1000);
    if (playingId != title.id + "/" + title.videoId) {
        playingId = title.id + "/" + title.videoId;
        lastPush = now;   // stremio-core: the first push 3 minutes after playback began
    }
    bool sendNow = false;
    switch (moment) {
        case Moment::Seek:
            stremio_api::seeked(item, title.videoId, pos, dur, tms);
            break;
        case Moment::Playing:
            stremio_api::timeChanged(item, title.videoId, pos, dur, tms);
            sendNow = now - lastPush >= PUSH_EVERY;
            break;
        case Moment::Paused:
            stremio_api::timeChanged(item, title.videoId, pos, dur, tms);
            sendNow = true;
            break;
        case Moment::Stopped:
            stremio_api::timeChanged(item, title.videoId, pos, dur, tms);
            stremio_api::unload(item, nextVideoId);
            sendNow = true;
            playingId.clear();
            break;
        case Moment::Finished:
            stremio_api::timeChanged(item, title.videoId, std::max(pos, dur), dur, tms);
            stremio_api::unload(item, nextVideoId);
            sendNow = true;
            playingId.clear();
            break;
    }
    if (before != nullptr && stremio_api::sameExceptMtime(item, *before)) {
        return;   // nothing changed (stremio-core pushes only a change)
    }
    item.mtimeMs = tms;
    hubData.putItem(item);
    if (sendNow) {
        lastPush = now;
        save();
        flush();
    }
}

void StremioAccount::favorite(const Title &title, bool inFavorites) {
    if (sessionKey.empty() || title.id.empty()) {
        return;
    }
    const stremio_api::LibraryItem *before = hubData.item(title.id);
    int64_t tms = nowMs();
    stremio_api::LibraryItem item = before != nullptr ? *before
                                                      : stremio_api::newItem(title.id, title.type, title.name,
                                                                             title.poster, tms);
    if (item.name.empty()) {
        item.name = title.name;
    }
    if (item.poster.empty()) {
        item.poster = title.poster;
    }
    if (inFavorites) {
        stremio_api::addToLibrary(item);
    } else {
        stremio_api::removeFromLibrary(item);
    }
    item.mtimeMs = tms;
    hubData.putItem(item);
    save();
    flush();
}

void StremioAccount::flush() {
    push(hubData.pendingItems());
}

void StremioAccount::push(std::vector<stremio_api::LibraryItem> items) {
    if (sessionKey.empty() || items.empty() || pushing) {
        return;
    }
    pushing = true;
    auto ok = std::make_shared<bool>(false);
    auto gone = std::make_shared<bool>(false);
    std::vector<std::string> ids;
    for (const auto &i: items) {
        ids.push_back(i.id);
    }
    std::string key = sessionKey;
    stremio_api::Endpoints e = ends;
    std::string source = current;
    std::weak_ptr<bool> life = alive;
    jobs.submit(JobPriority::Normal, "stremio library", [ok, gone, items, key, e](const CancelToken &token) {
        std::string body = stremio_api::datastorePutBody(key, items);
        Answer a = call(stremio_api::methodUrl(e, "datastorePut"), &body, token, 30000);
        *ok = a.kind == Answer::Kind::Ok;
        *gone = a.kind == Answer::Kind::ApiError && stremio_api::sessionGone(a.error);
        LOG_I("stremio", "library: %zu item(s) sent (%s)", items.size(), kindName(a));
    }, [this, ok, ids, source, life, items]() {
        if (life.expired()) {
            return;
        }
        pushing = false;
        if (*ok && source == current) {
            // only what was sent: a later change of the same item stays pending
            std::vector<std::string> done;
            for (const auto &sent: items) {
                const stremio_api::LibraryItem *now = hubData.item(sent.id);
                if (now != nullptr && now->mtimeMs == sent.mtimeMs) {
                    done.push_back(sent.id);
                }
            }
            hubData.markPushed(done);
            save();
            // a change made while this one was on its way (it waited: one request at a time)
            if (!hubData.pendingItems().empty()) {
                flush();
            }
        }
    });
}
