// Onboarding, source (profile) manager and the Xtream profile editor. Sources are Xtream Codes accounts or
// M3U / M3U8 playlists (playlist editor and Playlist Info: playlist_screens.cpp).

#include "common.h"
#include "../app/edition.h"
#include "../core/format.h"
#include "../core/url.h"
#include "../iptv/m3u.h"
#include "../iptv/mediabrowser.h"
#include "../iptv/stremio.h"
#include "../iptv/stalker.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../storage/catalog_cache.h"

using namespace c2d;
using namespace iptv;

namespace {

    ////////////////////////////////////////////////////////////////////////////////////////////////
    class OnboardingScreen : public Screen {
    public:
        explicit OnboardingScreen(App &a) : Screen(a) {
            ui::background(this);
            auto *glow = new ui::Backdrop(FloatRect(theme::SCREEN_W / 2, 0, theme::SCREEN_W / 2, theme::SCREEN_H), 0, 0);
            add(glow);
            float cx = theme::SCREEN_W / 2;
            // the full lockup: [V7 monogram] V7 Player, then the tagline
            auto *brand = new ui::Brand(tr("app.name"), 96, theme::DISPLAY);
            brand->setPosition(std::round(cx - brand->getSize().x / 2), 210);
            add(brand);
            // NG25: the edition, in the brand's own line (a proper name, the same in every language)
            const std::string mark = edition::CURRENT == edition::Kind::Premium ? "PREMIUM" : "LITE";   // i18n-exempt: edition names
            auto *tag = ui::label(this, mark + "  \xC2\xB7  " + tr("app.tagline"), theme::LABEL, 0, 330, ui::Weight::Regular,
                                  theme::textMuted());
            tag->setAlign(ui::Align::Center, theme::SCREEN_W);
            auto *t = ui::label(this, tr("onboarding.welcome"), theme::TITLE, 0, 420, ui::Weight::SemiBold);
            t->setAlign(ui::Align::Center, theme::SCREEN_W);
            auto *s = ui::label(this, tr("onboarding.text"), theme::BODY, 0, 490,
                                ui::Weight::Regular, theme::textSecondary());
            s->setMaxWidth(980);
            s->setMaxLines(3);
            s->setAlign(ui::Align::Center, theme::SCREEN_W);
            // downloads stay playable when every profile was deleted: they are reachable from here too; Local Media
            // needs no source at all
            hasDownloads = !app.downloads().items().empty();
            buttonCount = hasDownloads ? 3 : 2;
            float bw = 420;
            float gap = 24;
            float bx = cx - (buttonCount * bw + (buttonCount - 1) * gap) / 2;
            button = new ui::Button(tr("onboarding.add_source"), FloatRect(bx, 640, bw, 88), true);
            add(button);
            localButton = new ui::Button(tr("home.local_media"), FloatRect(bx + bw + gap, 640, bw, 88));
            add(localButton);
            downloadsButton = new ui::Button(tr("home.downloads"), FloatRect(bx + 2 * (bw + gap), 640, bw, 88));
            downloadsButton->setVisibility(hasDownloads ? Visibility::Visible : Visibility::Hidden);
            add(downloadsButton);
            screens::hintBar(this, {{A::Confirm, tr("common.select")}, {A::Back, tr("common.exit")}});
            refresh();
        }

        const char *name() const override { return "onboarding"; }

        void handleInput(const InputEvent &e) override {
            if (e.button == PadButton::Left || e.button == PadButton::Right) {
                focus = e.button == PadButton::Right ? std::min(buttonCount - 1, focus + 1) : std::max(0, focus - 1);
                refresh();
            } else if (e.button == PadButton::Cross && !e.repeat) {
                if (focus == 2) {
                    app.push(screens::makeDownloads(app));
                } else if (focus == 1) {
                    app.push(screens::makeLocalMedia(app));
                } else {
                    app.push(screens::makeSourceChooser(app));
                }
            } else if (e.button == PadButton::Circle) {
                app.push(screens::makeDialog(app, tr("app.exit_title"), "", {tr("common.cancel"), tr("common.exit")},
                                             [this](int c) {
                                                 if (c == 1) {
                                                     app.quit();
                                                 }
                                             }));
            }
        }

    private:
        void refresh() {
            button->setFocused(focus == 0);
            localButton->setFocused(focus == 1);
            downloadsButton->setFocused(focus == 2);
        }

        ui::Button *button;
        ui::Button *localButton;
        ui::Button *downloadsButton;
        int buttonCount = 2;
        bool hasDownloads = false;
        int focus = 0;
    };

    ////////////////////////////////////////////////////////////////////////////////////////////////
    class ProfilesScreen : public Screen, public ui::ListView::Adapter {
    public:
        explicit ProfilesScreen(App &a) : Screen(a) {
            ui::background(this);
            screens::header(this, tr("profiles.title"), tr("profiles.subtitle"));
            list = new ui::ListView(FloatRect(theme::SAFE_X, 220, 900, 720), 112, 16, this);
            add(list);
            detail = ui::box(this, FloatRect(1060, 220, 764, 720), theme::surface(), theme::RADIUS_LARGE);
            detailTitle = ui::label(detail, "", theme::HEADING, 48, 44, ui::Weight::SemiBold);
            detailTitle->setMaxWidth(668);
            detailBody = ui::label(detail, "", theme::BODY, 48, 112, ui::Weight::Regular, theme::textSecondary());
            detailBody->setMaxWidth(668);
            detailBody->setMaxLines(12);
            hints = screens::hintBar(this, {});
            refresh();
        }

        ~ProfilesScreen() override {
            refreshToken.cancel();
        }

        const char *name() const override { return "profiles"; }

        void onResume() override {
            list->reload();
            refresh();
        }

        // ListView::Adapter
        int count() override { return (int) app.profiles().profiles().size() + 1; }

        C2DObject *createRow(float w, float h) override {
            auto *row = ui::box(nullptr, FloatRect(0, 0, w, h), theme::card(), theme::RADIUS);
            auto *title = ui::label(row, "", theme::HEADING, 36, 18, ui::Weight::SemiBold);
            title->setMaxWidth(w - 220);
            auto *sub = ui::label(row, "", theme::LABEL, 36, 64, ui::Weight::Regular, theme::textSecondary());
            sub->setMaxWidth(w - 72);
            auto *badge = ui::label(row, "", theme::LABEL, 0, 22, ui::Weight::SemiBold, theme::success());
            badge->setAlign(ui::Align::Right, w - 36);
            rows.push_back({row, title, sub, badge});
            return row;
        }

        void bindRow(C2DObject *obj, int index, bool selected, bool focused) override {
            for (auto &r: rows) {
                if (r.bg != obj) {
                    continue;
                }
                const auto &profiles = app.profiles().profiles();
                bool add = index >= (int) profiles.size();
                r.bg->setFillColor(focused ? theme::cardHover() : theme::card());
                r.bg->setOutlineColor(theme::accent());
                r.bg->setOutlineThickness(focused ? theme::FOCUS_BORDER : 0);
                (void) selected;
                if (add) {
                    r.title->setText("+  " + tr("profiles.add"));
                    r.title->setColor(theme::accentText());
                    r.sub->setText(tr("profiles.add_sub"));
                    r.badge->setText("");
                } else {
                    const Profile &p = profiles[(size_t) index];
                    r.title->setText(p.name);
                    r.title->setColor(theme::textPrimary());
                    r.sub->setText(subtitleOf(p));
                    bool active = p.id == app.profiles().activeId();
                    r.badge->setText(active ? tr("profiles.active_badge") : "");
                }
            }
        }

        void handleInput(const InputEvent &e) override {
            const auto &profiles = app.profiles().profiles();
            int index = list->selected();
            bool onAdd = index >= (int) profiles.size();
            switch (e.button) {
                case PadButton::Up:
                    list->moveSelection(-1);
                    break;
                case PadButton::Down:
                    list->moveSelection(1);
                    break;
                case PadButton::Cross:
                    if (e.repeat) {
                        return;
                    }
                    if (onAdd) {
                        app.push(screens::makeSourceChooser(app));
                    } else {
                        open(profiles[(size_t) index]);
                    }
                    return;
                case PadButton::Square:
                    if (!onAdd && !e.repeat) {
                        app.push(screens::makeProfileEdit(app, profiles[(size_t) index]));
                    }
                    return;
                case PadButton::Options:
                    if (!e.repeat) {
                        if (onAdd) {
                            app.push(screens::makeSourceChooser(app));
                        } else {
                            actions(profiles[(size_t) index]);
                        }
                    }
                    return;
                case PadButton::Triangle:
                    if (!onAdd && !e.repeat) {
                        confirmDelete(profiles[(size_t) index]);
                    }
                    return;
                case PadButton::Circle:
                    if (app.session().connected || app.session().offline) {
                        app.replaceAll(screens::makeHome(app));
                    } else {
                        app.push(screens::makeDialog(app, tr("app.exit_title"), "",
                                                     {tr("common.cancel"), tr("common.exit")}, [this](int c) {
                            if (c == 1) {
                                app.quit();
                            }
                        }));
                    }
                    return;
                default:
                    return;
            }
            refresh();
        }

    private:
        struct Row {
            RectangleShape *bg;
            ui::Label *title;
            ui::Label *sub;
            ui::Label *badge;
        };

        // "Xtream Codes  •  host  •  Connected" / "M3U / M3U8  •  1,284 channels"
        std::string subtitleOf(const Profile &p) const {
            const std::string sep = "   \xE2\x80\xA2   ";
            std::string s = screens::sourceTypeName(p.type);
            if (p.isPlaylist()) {
                if (refreshingId == p.id) {
                    return s + sep + tr("m3u.refreshing");
                }
                return s + sep + (p.playlistChannels >= 0 ? i18n::count("m3u.channels", p.playlistChannels)
                                                          : tr("profiles.not_loaded"));
            }
            return s + sep + screens::hostOf(p.server) + (p.lastStatus.empty() ? "" : sep + p.lastStatus);
        }

        void open(const Profile &p) {
            if (p.isHelperAddon()) {
                // used by the other add-ons, never opened: the current source stays the active one
                app.push(screens::makeDialog(app, p.name, tr(p.isSubtitlesAddon() ? "stremio.subtitles_only_info"
                                                                                   : "stremio.streams_only_info"),
                                             {tr("common.close")}, [](int) {}));
                return;
            }
            app.profiles().setActive(p.id);
            app.profiles().save();
            app.replaceAll(screens::makeConnect(app, p));
        }

        // Options on a source: Open, Edit, Refresh Playlist (playlists), Delete, Add Source
        void actions(const Profile &p) {
            std::string id = p.id;
            std::vector<std::string> names = {tr("profiles.open"), tr("common.edit")};
            std::vector<std::function<void()>> acts;
            acts.push_back([this, id] {
                if (const Profile *q = app.profiles().find(id)) {
                    open(*q);
                }
            });
            acts.push_back([this, id] {
                if (const Profile *q = app.profiles().find(id)) {
                    app.push(screens::makeProfileEdit(app, *q));
                }
            });
            if (p.isPlaylist()) {
                names.push_back(tr("m3u.refresh"));
                acts.push_back([this, id] { refreshPlaylist(id); });
            }
            names.push_back(tr("common.delete"));
            acts.push_back([this, id] {
                if (const Profile *q = app.profiles().find(id)) {
                    confirmDelete(*q);
                }
            });
            names.push_back(tr("profiles.add"));
            acts.push_back([this] { app.push(screens::makeSourceChooser(app)); });
            names.push_back(tr("home.local_media"));
            acts.push_back([this] { app.push(screens::makeLocalMedia(app)); });
            names.push_back(tr("playlists.title"));
            acts.push_back([this] { app.push(screens::makeMyPlaylists(app)); });
            app.push(screens::makeMenu(app, p.name, names, -1, whileAlive([acts](int c) {
                if (c >= 0 && c < (int) acts.size()) {
                    acts[(size_t) c]();
                }
            })));
        }

        // a playlist source that is not open: download it again into its saved copy
        void refreshPlaylist(const std::string &id) {
            const Profile *p = app.profiles().find(id);
            if (p == nullptr) {
                return;
            }
            if ((app.session().connected || app.session().offline) && app.session().profile.id == id) {
                app.refreshPlaylist(true);   // the open source: its list on screen is replaced too
                return;
            }
            if (!refreshingId.empty()) {
                app.toast(tr("m3u.refresh_running"));
                return;
            }
            refreshingId = id;
            list->reload();
            refreshToken = app.m3u().load(*p, APP_DATA_DIR, M3uService::Source::Network, true,
                                          [this, id](M3uService::Outcome &o) {
                refreshingId.clear();
                if (o.ok) {
                    int n = (int) o.catalog->channels().size();
                    app.notePlaylistLoaded(id, n);
                    app.toast(i18n::count("m3u.refreshed", n), ToastKind::Success);
                } else {
                    app.toast(tr("m3u.refresh_failed", {o.message}), ToastKind::Error);
                }
                list->reload();
                refresh();
            });
        }

        void confirmDelete(const Profile &p) {
            std::string id = p.id;
            app.push(screens::makeDialog(app, tr("profiles.delete_title"), tr("profiles.delete_text", {p.name}),
                                         {tr("common.cancel"), tr("common.delete")}, [this, id](int c) {
                        if (c != 1) {
                            return;
                        }
                        bool wasActive = (app.session().connected || app.session().offline) && app.session().profile.id == id;
                        bool playlist = app.profiles().find(id) && app.profiles().find(id)->isPlaylist();
                        if (app.profiles().find(id) && app.profiles().find(id)->isStremioSource()) {
                            // NG27-FIX1: its session ends at Stremio too; its add-ons and library file go
                            Profile q = *app.profiles().find(id);
                            app.stremio().signOut(q);
                            app.stremio().forget(id);
                        }
                        app.profiles().remove(id);
                        if (playlist) {
                            CatalogCache(APP_DATA_DIR).remove(id, M3uService::CACHE_NAME);   // the saved playlist
                        }
                        std::string err;
                        if (!app.profiles().save(&err)) {
                            LOG_E("profiles", "save failed: %s", err.c_str());
                            app.toast(tr("profiles.save_failed"), ToastKind::Error);
                        }
                        app.syncDownloadProfiles();   // completed downloads stay playable; queued ones stop
                        if (wasActive) {
                            app.resetSession();
                        }
                        if (app.profiles().profiles().empty()) {
                            app.replaceAll(screens::makeOnboarding(app));
                            return;
                        }
                        list->reload();
                        refresh();
                        app.toast(tr("profiles.deleted"), ToastKind::Success);
                    }, true));
        }

        void refresh() {
            const auto &profiles = app.profiles().profiles();
            int index = list->selected();
            if (index >= (int) profiles.size()) {
                detailTitle->setText(tr("profiles.add_title"));
                detailBody->setText(tr("profiles.add_text"));
                hints->setHints({{A::Confirm, tr("common.add")}, {A::Back, tr("common.back")}});
                return;
            }
            const Profile &p = profiles[(size_t) index];
            detailTitle->setText(p.name);
            std::string body = tr("source.type") + "\n" + screens::sourceTypeName(p.type) + "\n\n";
            if (p.isPlaylist()) {
                body += tr("playlist.url") + "\n" + screens::sourceLocation(p) + "\n\n" + tr("playlist.user_agent")
                        + "\n" + (p.userAgent.empty() ? tr("playlist.user_agent_default") : p.userAgent);
            } else if (p.isStalker()) {
                body += tr("stalker.portal_url") + "\n" + screens::hostOf(p.server) + "\n\n" + tr("stalker.mac") + "\n"
                        + stalker::maskedMac(p.mac);
            } else if (p.isStremioSource()) {
                body += tr("stremio.account") + "\n" + screens::sourceLocation(p);
            } else if (p.isAddon()) {
                body += tr("stremio.address") + "\n" + screens::sourceLocation(p);
            } else {
                body += tr("profile.server") + "\n" + screens::hostOf(p.server) + "\n\n" + tr("profile.username")
                        + "\n" + p.username + "\n\n" + tr("profile.password") + "\n" + screens::mask(p.password);
            }
            if (!p.lastStatus.empty()) {
                body += "\n\n" + tr("profiles.last_connection") + "\n" + p.lastStatus;
                if (p.lastUsedAt > 0) {
                    body += " (" + clockx::localDate(p.lastUsedAt) + ")";
                }
            }
            detailBody->setText(body);
            hints->setHints({{A::Confirm, tr(p.isPlaylist() ? "profiles.open" : "profiles.connect")},
                             {A::Edit, tr("common.edit")}, {A::DeleteItem, tr("common.delete")},
                             {A::Options, tr("profiles.options")}, {A::Back, tr("common.back")}});
        }

        ui::ListView *list;
        RectangleShape *detail;
        ui::Label *detailTitle;
        ui::Label *detailBody;
        ui::HintBar *hints;
        std::vector<Row> rows;
        std::string refreshingId;   // playlist source being refreshed from this list
        CancelToken refreshToken;
    };

    ////////////////////////////////////////////////////////////////////////////////////////////////
    // Xtream Codes (name, server, username, password), Jellyfin / Emby servers (the same fields; the password may be
    // empty, as such servers allow) and Stalker / MAG (name, portal address, MAC address) sources: the same form,
    // tested with the source's own sign-in before it is saved
    class ProfileEditScreen : public Screen {
    public:
        ProfileEditScreen(App &a, const Profile &p) : Screen(a), profile(p) {
            isNew = p.id.empty();
            portal = p.isStalker();
            media = p.isMediaServer();
            addon = p.isAddon();
            fieldCount = portal ? 3 : addon ? 2 : 4;
            if (!isNew) {
                serverInput = addon ? p.playlistUrl : p.server;
            }
            macInput = p.mac;
            ui::background(this);
            screens::header(this, tr(portal ? (isNew ? "stalker.add_title" : "stalker.edit_title")
                                     : media ? (isNew ? "media.add_title" : "media.edit_title")
                                     : addon ? (isNew ? "stremio.add_title" : "stremio.edit_title")
                                             : (isNew ? "profile.add_title" : "profile.edit_title")),
                            tr(portal ? "stalker.subtitle" : media ? "media.subtitle"
                                                           : addon ? "stremio.subtitle" : "profile.subtitle"));
            static const char *const XTREAM_CAPTIONS[4] = {"profile.name", "profile.server_url", "profile.username",
                                                           "profile.password"};
            static const char *const MEDIA_CAPTIONS[4] = {"profile.name", "media.server_url", "profile.username",
                                                          "profile.password"};
            static const char *const PORTAL_CAPTIONS[3] = {"profile.name", "stalker.portal_url", "stalker.mac"};
            static const char *const ADDON_CAPTIONS[2] = {"profile.name", "stremio.address"};
            // one source for the captions and their number
            const char *const *captions = portal ? PORTAL_CAPTIONS : addon ? ADDON_CAPTIONS
                                                 : media ? MEDIA_CAPTIONS : XTREAM_CAPTIONS;
            fieldCount = portal ? 3 : addon ? 2 : 4;
            for (int i = 0; i < fieldCount; i++) {
                fields[i] = new screens::FieldRow(FloatRect(theme::SAFE_X, 230 + (float) i * 104, 1000, 88),
                                                  tr(captions[i]));
                add(fields[i]);
            }
            const char *labels[] = {"profile.test", "profile.save_connect", "common.cancel"};
            float x = theme::SAFE_X;
            for (int i = 0; i < 3; i++) {
                float w = i == 2 ? 220.0f : 340.0f;
                float by = 230 + (float) fieldCount * 104 + 44;   // under the last field (2: 482, 3: 586, 4: 690)
                buttons[i] = new ui::Button(tr(labels[i]), FloatRect(x, by, w, 84), i == 1);
                add(buttons[i]);
                x += w + 24;
            }
            status = ui::box(this, FloatRect(1160, 230, 664, 544), theme::surface(), theme::RADIUS);
            statusTitle = ui::label(status, tr("profile.connection"), theme::HEADING, 40, 36, ui::Weight::SemiBold);
            statusBody = ui::label(status, "", theme::BODY, 40, 100, ui::Weight::Regular, theme::textSecondary());
            statusBody->setMaxWidth(584);
            statusBody->setMaxLines(11);
            spinner = new ui::Spinner(18);
            spinner->setPosition(40, 110);
            spinner->setVisibility(Visibility::Hidden);
            status->add(spinner);
            screens::hintBar(this, {{A::Confirm, tr("profile.hint_edit")}, {A::Back, tr("common.cancel")}});
            setStatus(tr(isNew ? "profile.status_new" : "profile.status_edit"), theme::textSecondary());
            refresh();
        }

        ~ProfileEditScreen() override {
            testToken.cancel();
        }

        const char *name() const override { return "profile-edit"; }

        bool animating() const override { return false; }

        void tick(double now) override {
            if (testing && spinner->tick(now)) {
                redraw();
            }
        }

        // physical keyboard: typing on a focused field opens its editor with what was typed
        bool handleKey(const kbd::Event &k) override {
            if (k.key != kbd::Key::Char || focus >= fieldCount || testing) {
                return false;
            }
            seed = k.text;
            activate();
            return true;
        }

        void handleInput(const InputEvent &e) override {
            const int firstButton = fieldCount;
            switch (e.button) {
                case PadButton::Up:
                    if (focus >= firstButton) {
                        focus = firstButton - 1;
                    } else if (focus > 0) {
                        focus--;
                    }
                    break;
                case PadButton::Down:
                    if (focus < firstButton) {
                        focus++;
                    }
                    break;
                case PadButton::Left:
                    if (focus > firstButton) {
                        focus--;
                    }
                    break;
                case PadButton::Right:
                    if (focus >= firstButton && focus < firstButton + 2) {
                        focus++;
                    }
                    break;
                case PadButton::Cross:
                    if (!e.repeat) {
                        activate();
                    }
                    return;
                case PadButton::Circle:
                    app.pop();
                    return;
                default:
                    return;
            }
            refresh();
        }

    private:

        void activate() {
            if (addon) {
                switch (focus) {
                    case 0:
                        edit(tr("profile.name"), profile.name, false, [this](const std::string &v) { profile.name = v; });
                        return;
                    case 1:
                        edit(tr("stremio.address"), serverInput, false, [this](const std::string &v) { serverInput = v; });
                        return;
                    case 2:
                        test(false);
                        return;
                    case 3:
                        test(true);
                        return;
                    default:
                        app.pop();
                        return;
                }
            }
            if (portal) {
                switch (focus) {
                    case 0:
                        edit(tr("profile.name"), profile.name, false, [this](const std::string &v) { profile.name = v; });
                        return;
                    case 1:
                        edit(tr("stalker.portal_url"), serverInput, false, [this](const std::string &v) { serverInput = v; });
                        return;
                    case 2:
                        edit(tr("stalker.mac"), macInput, false, [this](const std::string &v) { macInput = v; });
                        return;
                    case 3:
                        test(false);
                        return;
                    case 4:
                        test(true);
                        return;
                    default:
                        app.pop();
                        return;
                }
            }
            switch (focus) {
                case 0:
                    edit(tr("profile.name"), profile.name, false, [this](const std::string &v) { profile.name = v; });
                    break;
                case 1:
                    edit(tr(media ? "media.server_url" : "profile.server_url"), serverInput, false,
                         [this](const std::string &v) { serverInput = v; });
                    break;
                case 2:
                    edit(tr("profile.username"), profile.username, false, [this](const std::string &v) { profile.username = v; });
                    break;
                case 3:
                    edit(tr("profile.password"), profile.password, true, [this](const std::string &v) { profile.password = v; });
                    break;
                case 4:
                    test(false);
                    break;
                case 5:
                    test(true);
                    break;
                default:
                    app.pop();
                    break;
            }
        }

        void edit(const std::string &title, const std::string &value, bool secret, std::function<void(const std::string &)> set) {
            std::string initial = value + seed;   // a character typed on a physical keyboard opened the editor
            seed.clear();
            app.push(screens::makeKeyboard(app, title, initial, secret, [this, set](const std::string &v) {
                set(v);
                tested = false;
                refresh();
            }));
        }

        // validates the form into `profile`; returns an error message or ""
        std::string validate() {
            if (portal) {
                stalker::Portal pt = stalker::portalFor(serverInput);
                if (!pt.ok) {
                    return tr(pt.error.c_str());
                }
                std::string mac;
                if (!stalker::normalizeMac(macInput, mac)) {
                    return tr("stalker.error.mac");
                }
                std::string server = url::trim(serverInput);
                if (url::lower(server).find("://") == std::string::npos) {
                    server = "http://" + server;   // i18n-exempt: technical value
                }
                profile.type = SourceType::Stalker;
                profile.server = server;
                profile.mac = mac;
                macInput = mac;
                if (url::trim(profile.name).empty()) {
                    profile.name = screens::hostOf(pt.origin);
                }
                return "";
            }
            if (addon) {
                std::string err;
                std::string manifest = stremio::manifestUrl(serverInput, err);
                if (manifest.empty()) {
                    return err;
                }
                profile.type = SourceType::Stremio;
                profile.playlistUrl = manifest;
                serverInput = manifest;
                if (url::trim(profile.name).empty()) {
                    profile.name = screens::hostOf(stremio::baseOf(manifest));
                    size_t slash = profile.name.find('/');
                    profile.name = profile.name.substr(0, slash);   // the host only (the path may hold a configuration)
                }
                return "";
            }
            if (media) {
                std::string err;
                std::string base = mediabrowser::serverBase(serverInput, err);
                if (base.empty()) {
                    return err;
                }
                if (url::trim(profile.username).empty()) {
                    return tr("profile.error.username");
                }
                profile.type = SourceType::Jellyfin;
                profile.server = base;
                profile.username = url::trim(profile.username);
                if (url::trim(profile.name).empty()) {
                    profile.name = screens::hostOf(base);
                }
                return "";   // (a password may be empty)
            }
            url::Server s = url::normalizeServer(serverInput);
            if (!s.ok) {
                return s.error;
            }
            if (url::trim(profile.username).empty()) {
                return tr("profile.error.username");
            }
            if (profile.password.empty()) {
                return tr("profile.error.password");
            }
            profile.server = s.base;
            profile.username = url::trim(profile.username);
            if (url::trim(profile.name).empty()) {
                profile.name = s.displayHost;
            }
            return "";
        }

        void test(bool thenSave) {
            if (testing) {
                return;
            }
            std::string err = validate();
            if (!err.empty()) {
                setStatus(err, theme::danger());
                refresh();
                return;
            }
            if (thenSave && tested) {
                save();
                return;
            }
            testing = true;
            spinner->setVisibility(Visibility::Visible);
            setStatus("", theme::textSecondary());
            statusTitle->setText(tr("profile.testing"));
            LOG_I("profiles", "testing connection to %s", screens::hostOf(profile.server).c_str());
            testToken = app.sources().authenticate(profile, [this, thenSave](const XtreamService::AuthOutcome &o) {
                testing = false;
                spinner->setVisibility(Visibility::Hidden);
                statusTitle->setText(tr("profile.connection"));
                if (o.result.status == AuthStatus::Ok) {
                    tested = true;
                    testedRole = o.helper ? o.role : "";
                    std::string body = tr("auth.ok") + "\n\n" + (media || addon ? o.result.account.message
                                                                                : screens::accountSummary(o.result.account));
                    if (o.httpsWarning) {
                        body += "\n\n" + tr("profile.https_warning");
                    }
                    setStatus(body, o.httpsWarning ? theme::warning() : theme::success());
                    if (thenSave) {
                        save();
                    }
                } else {
                    tested = false;
                    std::string body = o.message;
                    if (media && o.result.status == AuthStatus::Network) {
                        body += "\n\n" + tr("media.port_hint");
                    }
                    if (o.result.status == AuthStatus::Expired && o.result.account.expiresAt > 0) {
                        body += "\n" + tr("profile.expired_on", {clockx::localDate(o.result.account.expiresAt)});
                    }
                    if (!o.result.account.message.empty()) {
                        body += "\n\n" + tr("profile.provider_message", {o.result.account.message});
                    }
                    if (thenSave) {
                        body += "\n\n" + tr("profile.not_saved");
                    }
                    setStatus(body, theme::danger());
                }
                refresh();
            });
            refresh();
        }

        void save() {
            Profile p = profile;
            if (addon) {
                p.addonRole = testedRole;
            }
            if (p.isHelperAddon()) {
                // a helper add-on (subtitles / streams) is not opened as a source: back to the sources, the active one unchanged
                std::string id = app.profiles().upsert(p, clockx::unixNow());
                std::string err;
                if (!app.profiles().save(&err)) {
                    LOG_E("profiles", "save failed: %s", err.c_str());
                    setStatus(tr("profile.save_failed"), theme::danger());
                    return;
                }
                LOG_I("profiles", "profile %s saved (helper add-on)", id.c_str());
                app.replaceAll(screens::makeProfiles(app));
                app.toast(tr(p.isSubtitlesAddon() ? "stremio.subtitles_added" : "stremio.streams_added"), ToastKind::Success);
                return;
            }
            std::string id = app.profiles().upsert(p, clockx::unixNow());
            app.profiles().setActive(id);
            std::string err;
            if (!app.profiles().save(&err)) {
                LOG_E("profiles", "save failed: %s", err.c_str());
                setStatus(tr("profile.save_failed"), theme::danger());
                return;
            }
            app.syncDownloadProfiles();
            LOG_I("profiles", "profile %s saved (%s)", id.c_str(), screens::hostOf(p.server).c_str());
            app.replaceAll(screens::makeConnect(app, *app.profiles().find(id)));
        }

        void setStatus(const std::string &text, const Color &color) {
            statusBody->setText(text);
            statusBody->setColor(color);
        }

        void refresh() {
            fields[0]->setValue(profile.name.empty() ? tr("profile.name_placeholder") : profile.name, profile.name.empty());
            if (addon) {
                fields[1]->setValue(serverInput.empty() ? "https://addon.example.com/manifest.json"   // i18n-exempt
                                                        : m3u::displayUrl(serverInput), serverInput.empty());
            } else if (portal) {
                fields[1]->setValue(serverInput.empty() ? "http://example.com:8080/c/" : serverInput, serverInput.empty());   // i18n-exempt: technical value
                fields[2]->setValue(macInput.empty() ? "00:1A:79:00:00:00" : macInput, macInput.empty());
            } else {
                const char *example = media ? "http://192.168.1.10:8096" : "http://example.com:8080";   // i18n-exempt
                fields[1]->setValue(serverInput.empty() ? example : serverInput, serverInput.empty());
                fields[2]->setValue(profile.username.empty() ? tr("profile.required") : profile.username,
                                    profile.username.empty());
                fields[3]->setValue(profile.password.empty() ? tr(media ? "media.password_optional" : "profile.required")
                                                             : screens::mask(profile.password),
                                    profile.password.empty());
            }
            for (int i = 0; i < fieldCount; i++) {
                fields[i]->setFocused(focus == i);
            }
            for (int i = 0; i < 3; i++) {
                buttons[i]->setFocused(focus == fieldCount + i);
                buttons[i]->setEnabled(!testing || i == 2);
            }
        }

        Profile profile;
        std::string serverInput;
        std::string macInput;
        std::string seed;          // character typed on a physical keyboard that opened the field's editor
        bool isNew;
        bool portal = false;       // Stalker / MAG source
        bool media = false;        // Jellyfin / Emby server
        bool addon = false;        // Stremio add-on
        int fieldCount = 4;
        bool tested = false;
        std::string testedRole;   // the tested source is a Stremio helper add-on: its role (subtitles / streams)
        bool testing = false;
        int focus = 0;
        screens::FieldRow *fields[4] = {};
        ui::Button *buttons[3];
        RectangleShape *status;
        ui::Label *statusTitle;
        ui::Label *statusBody;
        ui::Spinner *spinner;
        CancelToken testToken;
    };
}

namespace screens {
    Screen *makeOnboarding(App &app) {
        return new OnboardingScreen(app);
    }

    Screen *makeProfiles(App &app) {
        return new ProfilesScreen(app);
    }

    Screen *makeProfileEdit(App &app, const Profile &profile) {
        if (profile.isStremioSource()) {
            return makeStremioManager(app);   // its account and add-ons
        }
        if (profile.isPlaylist()) {
            return makePlaylistEdit(app, profile);
        }
        return new ProfileEditScreen(app, profile);
    }
}
