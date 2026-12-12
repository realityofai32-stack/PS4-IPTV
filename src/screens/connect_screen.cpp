// Sign-in and initial loading: account, then Live categories + streams. Movies and Series are loaded lazily when
// their section opens. Xtream and Stalker / MAG sources share this flow (App::sources routes by source type).
//
// When the provider cannot be reached (no network, server down, expired account...), "Continue offline" opens
// Home with the saved channel / movie / series lists and the Downloads section: completed downloads play
// without any provider request. It is focused first when the failure is a network one and downloads exist.
//
// Playlist (M3U / M3U8) sources have no sign-in: the saved playlist opens Home at once and is refreshed in the
// background when it is older than M3uService::REFRESH_AFTER. Only a source without a saved playlist waits for
// the download (a failure offers Retry / Edit / Profiles; there is nothing to continue offline with).

#include "common.h"
#include "../app/source_switch.h"
#include "../iptv/xtream.h"
#include "../platform/clock.h"
#include "../platform/log.h"

using namespace c2d;
using namespace iptv;

namespace {

    const int BUTTONS = 4;
    enum ButtonId {
        BTN_OFFLINE,
        BTN_RETRY,
        BTN_EDIT,
        BTN_PROFILES
    };

    class ConnectScreen : public Screen {
    public:
        ConnectScreen(App &a, const Profile &p, std::string previous)
                : Screen(a), profile(p), previousId(std::move(previous)) {
            // NG28-FIX1: opened from Home's source selector: a failure offers to go back to the source it came from
            const Profile *prev = previousId.empty() || previousId == p.id ? nullptr : a.profiles().find(previousId);
            if (!prev) {
                previousId.clear();
            }
            ui::background(this);
            auto *t = ui::label(this, tr("connect.title", {p.name}), theme::TITLE, 0, 230, ui::Weight::SemiBold);
            t->setAlign(ui::Align::Center, theme::SCREEN_W);
            t->setMaxWidth(1400);
            auto *h = ui::label(this, screens::sourceLocation(p), theme::BODY, 0, 300, ui::Weight::Regular,
                                theme::textSecondary());
            h->setAlign(ui::Align::Center, theme::SCREEN_W);
            h->setMaxWidth(1400);
            const char *xtreamSteps[] = {"connect.step_account", "connect.step_live"};
            const char *playlistSteps[] = {"connect.step_saved_playlist", "connect.step_download_playlist"};
            const char *mediaSteps[] = {"connect.step_account", "connect.step_media"};
            const char **names = p.isPlaylist() ? playlistSteps : !p.hasLive() ? mediaSteps : xtreamSteps;
            float x = (theme::SCREEN_W - 760) / 2;
            for (int i = 0; i < STEPS; i++) {
                Step &s = steps[i];
                float y = 400 + (float) i * 92;
                s.bg = ui::box(this, FloatRect(x, y, 760, 76), theme::surface(), theme::RADIUS_SMALL);
                s.spinner = new ui::Spinner(14);
                s.spinner->setPosition(30, 31);
                s.bg->add(s.spinner);
                s.mark = ui::label(s.bg, "", theme::HEADING, 30, ui::Label::centerOffset(theme::HEADING, 76),
                                   ui::Weight::SemiBold);
                ui::label(s.bg, tr(names[i]), theme::BODY, 110, ui::Label::centerOffset(theme::BODY, 76),
                          ui::Weight::SemiBold);
                s.detail = ui::label(s.bg, "", theme::LABEL, 0, ui::Label::centerOffset(theme::LABEL, 76),
                                     ui::Weight::Regular, theme::textSecondary());
                s.detail->setAlign(ui::Align::Right, 730);
                s.detail->setMaxWidth(470);
                setStep(i, State::Pending, "");
            }
            message = ui::label(this, "", theme::BODY, 0, 760, ui::Weight::Regular, theme::danger());
            message->setAlign(ui::Align::Center, theme::SCREEN_W);
            message->setMaxWidth(1300);
            message->setMaxLines(3);
            const char *labels[BUTTONS] = {"connect.continue_offline", "common.retry", "connect.edit_profile",
                                           "connect.profiles"};
            const float bw = 330;
            const float gap = 24;
            float bx = (theme::SCREEN_W - (BUTTONS * bw + (BUTTONS - 1) * gap)) / 2;
            for (int i = 0; i < BUTTONS; i++) {
                if (i == BTN_PROFILES && prev) {
                    backText = tr("connect.back_to", {sourceswitch::shortName(prev->name, 18)});
                }
                const std::string text = i == BTN_PROFILES && prev ? backText : tr(labels[i]);
                buttons[i] = new ui::Button(text, FloatRect(bx + (float) i * (bw + gap), 900, bw, 80),
                                            i == BTN_OFFLINE);
                buttons[i]->setVisibility(Visibility::Hidden);
                add(buttons[i]);
            }
            hints = screens::hintBar(this, {{A::Back, tr("common.cancel")}});
        }

        ~ConnectScreen() override {
            token.cancel();
        }

        const char *name() const override { return "connect"; }

        void onEnter() override {
            start();
        }

        void tick(double now) override {
            bool changed = false;
            for (auto &s: steps) {
                if (s.state == State::Running) {
                    changed |= s.spinner->tick(now);
                }
            }
            if (changed) {
                redraw();
            }
        }

        void handleInput(const InputEvent &e) override {
            if (failed) {
                if (e.button == PadButton::Left && focus > firstButton()) {
                    focus--;
                } else if (e.button == PadButton::Right && focus < BUTTONS - 1) {
                    focus++;
                } else if (e.button == PadButton::Cross && !e.repeat) {
                    switch (focus) {
                        case BTN_OFFLINE:
                            continueOffline();
                            break;
                        case BTN_RETRY:
                            start();
                            break;
                        case BTN_EDIT:
                            app.replaceAll(screens::makeProfiles(app));
                            app.push(screens::makeProfileEdit(app, profile));
                            break;
                        default:
                            leave();
                            break;
                    }
                    return;
                } else if (e.button == PadButton::Circle) {
                    leave();
                    return;
                }
                for (int i = 0; i < BUTTONS; i++) {
                    buttons[i]->setFocused(i == focus);
                }
            } else if (e.button == PadButton::Circle) {
                token.cancel();
                LOG_I("connect", "canceled by the user");
                leave();
            }
        }

        // Back / the last button: the source the selector came from (NG28-FIX1), else the list of sources
        void leave() {
            const Profile *prev = previousId.empty() ? nullptr : app.profiles().find(previousId);
            if (prev && sourceswitch::listed(*prev)) {
                LOG_I("connect", "back to the previous source");
                const Profile back = *prev;
                app.profiles().setActive(back.id);
                app.profiles().save();
                app.replaceAll(screens::makeConnect(app, back));   // never offers to come back here: no ping-pong
                return;
            }
            app.replaceAll(screens::makeProfiles(app));
        }

    private:
        enum class State {
            Pending,
            Running,
            Done,
            Failed
        };

        struct Step {
            RectangleShape *bg;
            ui::Spinner *spinner;
            ui::Label *mark;
            ui::Label *detail;
            State state = State::Pending;
        };

        void setStep(int i, State state, const std::string &detail) {
            Step &s = steps[i];
            s.state = state;
            s.spinner->setVisibility(state == State::Running ? Visibility::Visible : Visibility::Hidden);
            s.mark->setText(state == State::Done ? "\xE2\x9C\x93" : state == State::Failed ? "!" : "");
            s.mark->setColor(state == State::Done ? theme::success() : theme::danger());
            s.detail->setText(detail);
            s.detail->setColor(state == State::Failed ? theme::danger() : theme::textSecondary());
            s.bg->setFillColor(state == State::Running ? theme::surfaceElevated() : theme::surface());
            redraw();
        }

        void start() {
            failed = false;
            offline = false;
            message->setText("");
            for (auto *b: buttons) {
                b->setVisibility(Visibility::Hidden);
            }
            hints->setHints({{A::Back, tr("common.cancel")}});
            for (int i = 0; i < STEPS; i++) {
                setStep(i, State::Pending, "");
            }
            app.resetSession();
            if (profile.isPlaylist()) {
                startPlaylist();
                return;
            }
            if (profile.isStremioSource()) {
                startStremio();
                return;
            }
            authenticate();
        }

        // NG27-FIX1: the Stremio source: its account first (add-ons, library; app/stremio_account.h), then its add-ons
        void startStremio() {
            StremioAccount &acc = app.stremio();
            acc.open(profile.id);
            acc.setSession("");
            syncNote.clear();
            if (!profile.stremioSignedIn()) {
                authenticate();
                return;
            }
            setStep(0, State::Running, tr("stremio.syncing"));
            token = acc.sync(profile.password, [this](const StremioAccount::SyncOutcome &o) {
                StremioAccount &acc = app.stremio();
                int added = 0;
                int removed = 0;
                acc.applySync(o, clockx::unixNow(), &added, &removed);
                if (o.signedOut) {
                    // signed out elsewhere (or the session ended): the add-ons added here still work
                    acc.signOut(profile);
                    app.profiles().upsert(profile, clockx::unixNow());
                    app.profiles().save();
                    syncNote = tr("stremio.session_ended");
                } else if (o.ok) {
                    acc.setSession(profile.password);
                    if (!o.email.empty() && o.email != profile.username) {
                        profile.username = o.email;
                        app.profiles().upsert(profile, clockx::unixNow());
                        app.profiles().save();
                    }
                    LOG_I("connect", "Stremio account synced: %d add-ons added, %d removed", added, removed);
                } else {
                    // no answer: the add-ons and library saved here (changes are sent next time)
                    acc.setSession(profile.password);
                    syncNote = tr("stremio.sync_failed", {o.message});
                }
                authenticate();
            });
        }

        void authenticate() {
            setStep(0, State::Running, tr("connect.signing_in"));
            // the token is canceled in the destructor, so the callback never runs after this screen is gone
            token = app.sources().authenticate(profile, [this](const XtreamService::AuthOutcome &o) {
                onAuth(o);
            });
        }

        void onAuth(const XtreamService::AuthOutcome &o) {
            int64_t now = clockx::unixNow();
            app.profiles().setLastStatus(profile.id, o.message, now);
            if (o.result.status == AuthStatus::Ok && o.helper) {
                // a Stremio helper add-on (subtitles / streams; its role was lost, e.g. saved by an older build):
                // remembered again, and
                // the most recently used other source becomes the active one again
                app.profiles().setAddonRole(profile.id, o.role);
                const Profile *other = nullptr;
                for (const auto &p: app.profiles().profiles()) {
                    if (p.id != profile.id && !p.isHelperAddon() && (other == nullptr || p.lastUsedAt > other->lastUsedAt)) {
                        other = &p;
                    }
                }
                if (other != nullptr) {
                    app.profiles().setActive(other->id);
                }
                app.profiles().save();
                setStep(0, State::Done, o.result.account.message);
                fail(tr(o.role == iptv::ADDON_ROLE_STREAMS ? "stremio.streams_only_info" : "stremio.subtitles_only_info"),
                     false);
                return;
            }
            app.profiles().save();
            if (o.result.status != AuthStatus::Ok) {
                setStep(0, State::Failed, o.message);
                std::string msg = o.message;
                if (o.result.status == AuthStatus::Expired && o.result.account.expiresAt > 0) {
                    msg = tr("connect.expired_on", {msg, clockx::localDate(o.result.account.expiresAt)});
                } else if (o.result.status == AuthStatus::Network) {
                    msg = tr("connect.check_network", {msg});
                }
                fail(msg, o.result.status == AuthStatus::Network);
                return;
            }
            Session &s = app.session();
            s.profile = profile;
            s.account = o.result.account;
            s.httpsWarning = o.httpsWarning;
            app.library().setProfile(iptv::libraryIdOf(profile));
            if (profile.isStremioSource()) {
                app.stremio().applyLibrary(app.library());   // favorites and Continue Watching of the account
                if (!syncNote.empty()) {
                    app.toast(syncNote, ToastKind::Error);
                }
            }
            app.vod().reset();   // Movies/Series of this profile load when first opened
            app.vod().setOffline(false);
            setStep(0, State::Done, !profile.hasLive() ? o.result.account.message
                                    : o.result.account.expiresAt > 0
                                      ? tr("connect.active_until", {clockx::localDate(o.result.account.expiresAt)})
                                      : tr("account.active"));
            loadLive(false);
        }

        // the provider cannot be reached: the saved lists and the downloads
        void continueOffline() {
            LOG_I("connect", "continuing offline with profile %s", profile.id.c_str());
            failed = false;
            offline = true;
            for (auto *b: buttons) {
                b->setVisibility(Visibility::Hidden);
            }
            message->setText("");
            app.resetSession();
            Session &s = app.session();
            s.profile = profile;
            s.offline = true;
            app.library().setProfile(iptv::libraryIdOf(profile));
            if (profile.isStremioSource()) {
                app.stremio().open(profile.id);
                app.stremio().setSession("");   // nothing is sent while offline (changes wait in the source's file)
            }
            app.vod().reset();
            app.vod().setOffline(true);
            loadLive(true);
        }

        void loadLive(bool cacheOnly) {
            if (!profile.hasLive()) {
                // media servers / add-ons: no Live TV; Movies / Series load when opened (the saved copy first)
                Session &s = app.session();
                s.connected = !offline;
                setStep(1, State::Done, tr(cacheOnly ? "connect.media_saved" : "connect.media_ready"));
                LOG_I("connect", "media server ready%s", offline ? " (offline)" : "");
                app.replaceAll(screens::makeHome(app));
                return;
            }
            setStep(1, State::Running, tr(cacheOnly ? "connect.loading_saved" : "connect.loading_channels"));
            token = app.sources().loadLive(profile, APP_DATA_DIR, [this](XtreamService::LiveOutcome &o) {
                Session &s = app.session();
                if (o.ok) {
                    s.categories[0] = o.categories;
                    s.categoriesLoaded[0] = true;
                    s.live.assign(std::move(o.categories), std::move(o.channels));
                    s.live.fromCache = o.fromCache;
                    s.live.loadedAt = o.fromCache ? o.savedAt : clockx::unixNow();
                    s.liveLoaded = true;
                    s.liveNotice = o.fromCache ? o.message : "";
                    app.applyUserGroups();   // the user's playlists as Live TV groups
                    std::string detail = i18n::count("connect.categories", (long long) s.live.categories().size())
                                         + "  \xE2\x80\xA2  "
                                         + i18n::count("home.channels", (long long) s.live.channels().size());
                    setStep(1, State::Done, o.fromCache ? tr("connect.saved_list", {detail}) : detail);
                } else {
                    setStep(1, State::Failed, o.message);
                }
                s.connected = !offline;
                LOG_I("connect", "ready%s: live %d categories / %d channels", offline ? " (offline)" : "",
                      (int) s.categories[0].size(), (int) s.live.channels().size());
                app.replaceAll(screens::makeHome(app));
            }, cacheOnly);
        }

        // ------------------------------------------------------------------ playlist sources
        void startPlaylist() {
            Session &s = app.session();
            s.profile = profile;
            app.library().setProfile(iptv::libraryIdOf(profile));
            app.vod().reset();
            app.vod().setOffline(false);
            setStep(0, State::Running, tr("connect.loading_saved"));
            token = app.m3u().load(profile, APP_DATA_DIR, M3uService::Source::Cache, false, [this](M3uService::Outcome &o) {
                if (!o.ok) {
                    setStep(0, State::Done, tr("connect.no_saved_playlist"));
                    downloadPlaylist();
                    return;
                }
                setStep(0, State::Done, playlistDetail(o));
                bool stale = clockx::unixNow() - o.info.savedAt > M3uService::REFRESH_AFTER;
                setStep(1, State::Done, tr(stale ? "connect.update_background" : "connect.playlist_current"));
                finishPlaylist(o, stale);
            });
        }

        void downloadPlaylist() {
            setStep(1, State::Running, tr("connect.downloading_playlist"));
            token = app.m3u().load(profile, APP_DATA_DIR, M3uService::Source::Network, true, [this](M3uService::Outcome &o) {
                if (!o.ok) {
                    setStep(1, State::Failed, o.message);
                    app.profiles().setLastStatus(profile.id, o.message, clockx::unixNow());
                    app.profiles().save();
                    fail(o.networkFailure ? tr("connect.check_playlist_network", {o.message}) : o.message, false);
                    return;
                }
                setStep(1, State::Done, playlistDetail(o));
                finishPlaylist(o, false);
            });
        }

        static std::string playlistDetail(const M3uService::Outcome &o) {
            return i18n::count("connect.categories", (long long) o.catalog->categories().size()) + "  \xE2\x80\xA2  "
                   + i18n::count("home.channels", (long long) o.catalog->channels().size());
        }

        void finishPlaylist(M3uService::Outcome &o, bool refreshAfter) {
            int channels = (int) o.catalog->channels().size();
            Session &s = app.session();
            s.connected = true;
            app.setPlaylist(o.catalog, o.info);
            app.notePlaylistLoaded(profile.id, channels);
            LOG_I("connect", "playlist ready: %d groups / %d channels%s", (int) s.live.categories().size(), channels,
                  refreshAfter ? ", refreshing in the background" : "");
            app.replaceAll(screens::makeHome(app));
            if (refreshAfter) {
                app.refreshPlaylist(false);
            }
        }

        // playlist sources have nothing to continue offline with: the buttons start at Retry
        int firstButton() const {
            return profile.isPlaylist() ? BTN_RETRY : BTN_OFFLINE;
        }

        void fail(const std::string &msg, bool networkProblem) {
            failed = true;
            message->setText(msg);
            // with downloads on the console and no connection, watching them is the likely wish
            dl::Totals t = app.downloads().totals();
            focus = networkProblem && t.completed > 0 && !profile.isPlaylist() ? BTN_OFFLINE : BTN_RETRY;
            for (int i = 0; i < BUTTONS; i++) {
                buttons[i]->setVisibility(i >= firstButton() ? Visibility::Visible : Visibility::Hidden);
                buttons[i]->setFocused(i == focus);
            }
            hints->setHints({{A::Confirm, tr("common.select")},
                             {A::Back, previousId.empty() ? tr("connect.profiles") : backText}});
        }

        static constexpr int STEPS = 2;

        Profile profile;
        std::string previousId;
        std::string backText;   // "Back to <previous source>"
        Step steps[STEPS];
        ui::Label *message;
        ui::Button *buttons[BUTTONS];
        ui::HintBar *hints;
        CancelToken token;
        bool failed = false;
        std::string syncNote;
        bool offline = false;
        int focus = 0;
    };
}

namespace screens {
    Screen *makeConnect(App &app, const Profile &profile, const std::string &previousId) {
        return new ConnectScreen(app, profile, previousId);
    }
}
