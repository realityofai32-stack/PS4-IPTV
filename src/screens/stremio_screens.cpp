// NG27-FIX1: Stremio as one source. Signing in with a phone (Stremio's link: a QR code drawn here, or a short code at
// link.stremio.com), or with e-mail and password (V7's own keyboard); or no account (Cinemeta + OpenSubtitles v3). The
// manager: the account (sync, sign out) and the add-ons (the account's and the ones added here: on / off, add by
// address, remove). The account's add-ons are changed in Stremio itself (they come back with the next sync).

#include "common.h"
#include "../app/stremio_account.h"
#include "../iptv/archive_org.h"
#include "../platform/clock.h"
#include "../platform/log.h"
#include "../platform/redact.h"
#include "../ui/qr_code.h"

using namespace c2d;
using namespace iptv;

namespace {

    // an add-on's server as shown: host and port only (a configured add-on's path holds its private settings)
    std::string serverOf(const std::string &url) {
        redact::UrlInfo u = redact::parseUrl(url);
        return u.host.empty() ? std::string("-") : u.host + (u.port.empty() ? "" : ":" + u.port);
    }

    // the Stremio source (made when there is none: with Stremio's official add-ons when it starts without an account;
    // a signed-in one gets its account's): its id
    std::string ensureSource(App &a, bool officialAddons = true) {
        if (const Profile *p = StremioAccount::findSource(a.profiles())) {
            return p->id;
        }
        std::string id = a.stremio().createSource(a.profiles(), clockx::unixNow(), officialAddons);
        std::string err;
        if (!a.profiles().save(&err)) {
            LOG_E("profiles", "save failed: %s", err.c_str());
        }
        LOG_I("stremio", "Stremio source %s made%s", id.c_str(), officialAddons ? " (Cinemeta, OpenSubtitles v3)" : "");
        return id;
    }

    // opens the Stremio source (the connect screen syncs a signed-in one)
    void openSource(App &a) {
        std::string id = ensureSource(a);
        a.profiles().setActive(id);
        a.profiles().save();
        a.replaceAll(screens::makeConnect(a, *a.profiles().find(id)));
    }

    // signed in: the session key is the source's, then it opens
    void signedIn(App &a, const std::string &key, const std::string &email) {
        std::string id = ensureSource(a, false);
        Profile p = *a.profiles().find(id);
        p.password = key;
        p.username = email;
        a.profiles().upsert(p, clockx::unixNow());
        LOG_I("stremio", "signed in to Stremio");
        a.toast(tr("stremio.signed_in"), ToastKind::Success);
        openSource(a);
    }

    // a modal "working" panel for one job: Circle cancels it (the token), done() closes it
    class BusyScreen : public Screen {
    public:
        BusyScreen(App &a, const std::string &title, const std::string &text) : Screen(a, true) {
            const float w = 980;
            const float h = 300;
            auto *panel = ui::box(this, FloatRect((theme::SCREEN_W - w) / 2, (theme::SCREEN_H - h) / 2, w, h),
                                  theme::card(), theme::RADIUS_LARGE);
            ui::label(panel, title, theme::HEADING, 60, 48, ui::Weight::SemiBold);
            spinner = new ui::Spinner(14);
            spinner->setPosition(60, 150);
            panel->add(spinner);
            auto *l = ui::label(panel, text, theme::BODY, 110, 136, ui::Weight::Regular, theme::textSecondary());
            l->setMaxWidth(w - 170);
            screens::hintBar(this, {{A::Back, tr("common.cancel")}});
        }

        ~BusyScreen() override { token.cancel(); }

        const char *name() const override { return "stremio-busy"; }

        void tick(double now) override {
            if (spinner->tick(now)) {
                redraw();
            }
        }

        bool animating() const override { return true; }

        void handleInput(const InputEvent &e) override {
            if (e.button == PadButton::Circle && !e.repeat) {
                token.cancel();
                app.pop();
            }
        }

        CancelToken token;

    private:
        ui::Spinner *spinner;
    };

    void signInWithEmail(App &a, const std::string &initialEmail);

    void askPassword(App &a, const std::string &email) {
        a.push(screens::makeKeyboard(a, tr("stremio.password"), "", true, [ap = &a, email](const std::string &password) {
            if (password.empty()) {
                return;
            }
            auto *busy = new BusyScreen(*ap, tr("stremio.sign_in_email"), tr("stremio.signing_in"));
            ap->push(busy);
            busy->token = ap->stremio().login(email, password, [ap, email](const StremioAccount::LoginOutcome &o) {
                ap->pop();   // the busy panel (its token ran: this callback)
                if (o.ok) {
                    signedIn(*ap, o.key, o.email);
                    return;
                }
                ap->push(screens::makeDialog(*ap, tr("stremio.sign_in_failed"), o.message,
                                             {tr("common.cancel"), tr("common.retry")}, [ap, email](int c) {
                            if (c == 1) {
                                signInWithEmail(*ap, email);
                            }
                        }));
            });
        }));
    }

    void signInWithEmail(App &a, const std::string &initialEmail) {
        a.push(screens::makeKeyboard(a, tr("stremio.email"), initialEmail, false, [ap = &a](const std::string &text) {
            std::string email = text;
            while (!email.empty() && email.back() == ' ') {
                email.pop_back();
            }
            while (!email.empty() && email.front() == ' ') {
                email.erase(0, 1);
            }
            if (email.empty()) {
                return;
            }
            if (email.find('@') == std::string::npos) {
                ap->toast(tr("stremio.email_invalid"), ToastKind::Error);
                signInWithEmail(*ap, email);
                return;
            }
            askPassword(*ap, email);
        }));
    }

    void signInWithPhone(App &a) {
        a.push(screens::makeStremioLink(a, [ap = &a](const std::string &key) {
            signedIn(*ap, key, "");
        }));
    }

    // the ways to sign in (and, before there is a source, to go without an account)
    void signInMenu(App &a, bool withoutAccount) {
        std::vector<std::string> names = {tr("stremio.sign_in_phone"), tr("stremio.sign_in_email")};
        std::vector<std::string> details = {tr("stremio.sign_in_phone_desc"), tr("stremio.sign_in_email_desc")};
        if (withoutAccount) {
            names.push_back(tr("stremio.without_account"));
            details.push_back(tr("stremio.without_account_desc"));
        }
        a.push(screens::makeMenu(a, tr("source.type_stremio_short"), names, -1, [ap = &a](int c) {
            if (c == 0) {
                signInWithPhone(*ap);
            } else if (c == 1) {
                signInWithEmail(*ap, "");
            } else if (c == 2) {
                openSource(*ap);
            }
        }, details));
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////
    // signing in with a phone: Stremio's link flow (stremio-core's LinkApi: create, then read until the phone signed in)
    class StremioLinkScreen : public Screen {
    public:
        static constexpr double POLL_EVERY = 3;        // s between two questions (Stremio's web app asks as often)
        static constexpr double POLL_AFTER_ERROR = 6;
        static constexpr double RENEW_AFTER = 600;     // a fresh code after 10 minutes

        StremioLinkScreen(App &a, std::function<void(const std::string &)> done) : Screen(a), onKey(std::move(done)) {
            ui::background(this);
            screens::header(this, tr("stremio.sign_in_phone"), tr("source.type_stremio_short"));
            // the code on white, at its own pixel size (sharp)
            const float qx = theme::SAFE_X + 40;
            const float qy = 230;
            qrFrame = ui::box(this, FloatRect(qx, qy, QR_SIDE + 40, QR_SIDE + 40), theme::qrPaper(),
                              theme::RADIUS_LARGE);
            qrImage = ui::box(qrFrame, FloatRect(20, 20, QR_SIDE, QR_SIDE), theme::qrPaper(), 0);
            qrWait = new ui::Spinner(18);
            qrWait->setPosition(20 + QR_SIDE / 2 - 18, 20 + QR_SIDE / 2 - 18);
            qrFrame->add(qrWait);
            const float tx = qx + QR_SIDE + 40 + 90;
            const float tw = theme::SCREEN_W - theme::SAFE_X - tx;
            auto *s1 = ui::label(this, tr("stremio.link_step_scan"), theme::HEADING, tx, 240, ui::Weight::SemiBold);
            s1->setMaxWidth(tw);
            auto *s2 = ui::label(this, tr("stremio.link_step_code", {"link.stremio.com"}), theme::BODY, tx, 330,
                                 ui::Weight::Regular, theme::textSecondary());
            s2->setMaxWidth(tw);
            s2->setMaxLines(2);
            codeLabel = ui::label(this, "", theme::DISPLAY, tx, 420, ui::Weight::SemiBold, theme::accentText());
            auto *s3 = ui::label(this, tr("stremio.link_step_confirm"), theme::BODY, tx, 560, ui::Weight::Regular,
                                 theme::textSecondary());
            s3->setMaxWidth(tw);
            s3->setMaxLines(3);
            statusLabel = ui::label(this, "", theme::LABEL, tx, 700, ui::Weight::Regular, theme::textMuted());
            statusLabel->setMaxWidth(tw);
            statusLabel->setMaxLines(3);
            screens::hintBar(this, {{A::Refresh, tr("stremio.link_new_code")}, {A::Back, tr("common.cancel")}});
        }

        ~StremioLinkScreen() override {
            createToken.cancel();
            readToken.cancel();
        }

        const char *name() const override { return "stremio-link"; }

        void onEnter() override { create(); }

        bool animating() const override { return code.empty(); }

        void tick(double now) override {
            clock = now;
            if (code.empty()) {
                if (qrWait->tick(now)) {
                    redraw();
                }
                return;
            }
            if (now - createdAt >= RENEW_AFTER && !creating) {
                create();
                return;
            }
            if (!reading && now >= nextRead) {
                read();
            }
        }

        void handleInput(const InputEvent &e) override {
            if (e.repeat) {
                return;
            }
            if (e.button == PadButton::Circle) {
                app.pop();
            } else if (e.button == PadButton::Triangle && !creating) {
                create();
            }
        }

    private:
        static constexpr float QR_SIDE = 512;

        void create() {
            creating = true;
            readToken.cancel();
            reading = false;
            code.clear();
            codeLabel->setText("");
            qrImage->setTexture(nullptr);
            qrWait->setVisibility(Visibility::Visible);
            statusLabel->setText(tr("stremio.link_getting_code"));
            statusLabel->setColor(theme::textMuted());
            redraw();
            createToken = app.stremio().linkCreate([this](const StremioAccount::LinkOutcome &o) {
                creating = false;
                if (!o.ok) {
                    statusLabel->setText(tr("stremio.link_no_code", {o.message}));
                    statusLabel->setColor(theme::danger());
                    redraw();
                    return;
                }
                show(o.code);
            });
        }

        void show(const stremio_api::LinkCode &c) {
            code = c.code;
            createdAt = clock;
            nextRead = clock + POLL_EVERY;
            codeLabel->setText(code);
            qrWait->setVisibility(Visibility::Hidden);
            int w = (int) QR_SIDE;
            std::vector<uint8_t> pixels = qr::rgba(qr::encode(c.link), w);
            texture = makeTexture(pixels, w);
            if (texture) {
                qrImage->setTexture(texture.get(), true);
                qrImage->setTextureRect(IntRect(0, 0, w, w));
                qrImage->setSize(QR_SIDE, QR_SIDE);
            }
            statusLabel->setText(tr("stremio.link_waiting"));
            statusLabel->setColor(theme::textMuted());
            LOG_I("stremio", "sign-in code shown (QR %s)", texture ? "drawn" : "not drawn");
            redraw();
        }

        void read() {
            reading = true;
            readToken = app.stremio().linkRead(code, [this](const StremioAccount::ReadOutcome &o) {
                reading = false;
                switch (o.state) {
                    case StremioAccount::ReadOutcome::State::Linked: {
                        auto done = onKey;
                        std::string key = o.key;
                        app.pop();   // first: done opens the source (replaceAll)
                        if (done) {
                            done(key);
                        }
                        return;
                    }
                    case StremioAccount::ReadOutcome::State::Failed:
                        nextRead = clock + POLL_AFTER_ERROR;
                        statusLabel->setText(tr("stremio.link_retrying", {o.message}));
                        statusLabel->setColor(theme::warning());
                        break;
                    default:
                        nextRead = clock + POLL_EVERY;
                        statusLabel->setText(tr("stremio.link_waiting"));
                        statusLabel->setColor(theme::textMuted());
                        break;
                }
                redraw();
            });
        }

        static std::shared_ptr<Texture> makeTexture(const std::vector<uint8_t> &rgba, int side) {
            if (rgba.empty()) {
                return nullptr;
            }
            auto *tex = new C2DTexture(Vector2f((float) side, (float) side), Texture::Format::RGBA8);
            void *pixels = nullptr;
            int pitch = 0;
            if (!tex->available || tex->lock(nullptr, &pixels, &pitch) != 0 || pixels == nullptr || pitch < side * 4) {
                delete tex;
                return nullptr;
            }
            for (int y = 0; y < side; y++) {
                memcpy((uint8_t *) pixels + (size_t) y * (size_t) pitch, &rgba[(size_t) y * (size_t) side * 4],
                       (size_t) side * 4);
            }
            tex->unlock();
            free(tex->pixels);
            tex->pixels = nullptr;
            tex->setFilter(Texture::Filter::Point);
            return std::shared_ptr<Texture>(tex);
        }

        std::function<void(const std::string &)> onKey;
        RectangleShape *qrFrame;
        RectangleShape *qrImage;
        ui::Spinner *qrWait;
        ui::Label *codeLabel;
        ui::Label *statusLabel;
        std::shared_ptr<Texture> texture;
        CancelToken createToken;
        CancelToken readToken;
        std::string code;
        bool creating = false;
        bool reading = false;
        double clock = 0;
        double createdAt = 0;
        double nextRead = 0;
    };

    ////////////////////////////////////////////////////////////////////////////////////////////////
    // the Stremio source's account and add-ons
    class StremioManagerScreen : public Screen, public ui::ListView::Adapter {
    public:
        explicit StremioManagerScreen(App &a) : Screen(a) {
            sourceId = ensureSource(app);
            app.stremio().open(sourceId);
            ui::background(this);
            screens::header(this, tr("stremio.manager_title"), tr("stremio.manager_subtitle"));
            list = new ui::ListView(FloatRect(theme::SAFE_X, 220, 900, 720), 112, 16, this);
            add(list);
            detail = ui::box(this, FloatRect(1060, 220, 764, 720), theme::surface(), theme::RADIUS_LARGE);
            detailTitle = ui::label(detail, "", theme::HEADING, 48, 44, ui::Weight::SemiBold);
            detailTitle->setMaxWidth(668);
            detailBody = ui::label(detail, "", theme::BODY, 48, 112, ui::Weight::Regular, theme::textSecondary());
            detailBody->setMaxWidth(668);
            detailBody->setMaxLines(13);
            hints = screens::hintBar(this, {});
            rebuild();
        }

        ~StremioManagerScreen() override { token.cancel(); }

        const char *name() const override { return "stremio-manager"; }

        void onResume() override { rebuild(); }

        int count() override { return (int) entries.size(); }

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

        void bindRow(C2DObject *obj, int index, bool, bool focused) override {
            for (auto &r: rows) {
                if (r.bg != obj || index >= (int) entries.size()) {
                    continue;
                }
                const Entry &e = entries[(size_t) index];
                r.bg->setFillColor(focused ? theme::cardHover() : theme::card());
                r.bg->setOutlineColor(theme::accent());
                r.bg->setOutlineThickness(focused ? theme::FOCUS_BORDER : 0);
                r.title->setText(e.title);
                r.title->setColor(e.kind == Kind::Addon ? theme::textPrimary() : theme::accentText());
                r.sub->setText(e.sub);
                r.badge->setText(e.badge);
                r.badge->setColor(e.badgeWarning ? theme::warning() : theme::success());
            }
        }

        void handleInput(const InputEvent &e) override {
            int index = list->selected();
            switch (e.button) {
                case PadButton::Up:
                    list->moveSelection(-1);
                    break;
                case PadButton::Down:
                    list->moveSelection(1);
                    break;
                case PadButton::Cross:
                    if (!e.repeat && index >= 0 && index < (int) entries.size()) {
                        choose(entries[(size_t) index]);
                    }
                    return;
                case PadButton::Triangle:
                    if (!e.repeat && index >= 0 && index < (int) entries.size()
                        && entries[(size_t) index].kind == Kind::Addon) {
                        removeAddon(entries[(size_t) index].url);
                    }
                    return;
                case PadButton::Circle:
                    if (!e.repeat) {
                        leave();
                    }
                    return;
                default:
                    return;
            }
            showDetail();
        }

    private:
        enum class Kind {
            Account,
            Sync,
            AddAddress,
            AddArchive,
            Open,
            Addon
        };

        struct Entry {
            Kind kind;
            std::string title;
            std::string sub;
            std::string badge;
            bool badgeWarning = false;
            std::string detailTitle;
            std::string detail;
            std::string url;   // an add-on
        };

        struct Row {
            RectangleShape *bg;
            ui::Label *title;
            ui::Label *sub;
            ui::Label *badge;
        };

        const Profile *source() const { return app.profiles().find(sourceId); }

        static std::string offers(const hub::Addon &a) {
            std::vector<std::string> parts;
            if (a.catalogs) {
                parts.push_back(tr("stremio.offers_catalogs"));
            }
            if (a.meta) {
                parts.push_back(tr("stremio.offers_details"));
            }
            if (a.streams) {
                parts.push_back(tr("stremio.offers_streams"));
            }
            if (a.subtitles) {
                parts.push_back(tr("stremio.offers_subtitles"));
            }
            std::string out;
            for (const auto &p: parts) {
                out += (out.empty() ? "" : ", ") + p;
            }
            return out.empty() ? tr("stremio.offers_unknown") : out;
        }

        void rebuild() {
            if (source() == nullptr) {
                sourceId = ensureSource(app);
            }
            app.stremio().open(sourceId);
            const Profile &p = *source();
            const hub::HubData &d = app.stremio().data();
            entries.clear();
            Entry acc{Kind::Account};
            if (p.stremioSignedIn()) {
                acc.title = tr("stremio.account");
                acc.sub = p.username.empty() ? tr("stremio.signed_in") : tr("stremio.signed_in_as", {p.username});
                acc.badge = tr("stremio.sign_out");
                acc.detailTitle = tr("stremio.account");
                // i18n-exempt: Stremio's type names ("movie", "series")
                const size_t films = d.libraryTitles("movie").size();   // i18n-exempt: a Stremio type
                const size_t shows = d.libraryTitles("series").size();   // i18n-exempt: a Stremio type
                acc.detail = tr("stremio.account_detail", {std::to_string(films), std::to_string(shows),
                                                           d.syncedAt > 0 ? clockx::localDate(d.syncedAt) : "-"});
            } else {
                acc.title = tr("stremio.sign_in");
                acc.sub = tr("stremio.sign_in_sub");
                acc.detailTitle = tr("stremio.sign_in");
                acc.detail = tr("stremio.sign_in_detail");
            }
            entries.push_back(acc);
            if (p.stremioSignedIn()) {
                entries.push_back({Kind::Sync, tr("stremio.sync_now"), tr("stremio.sync_now_sub"), "", false,
                                   tr("stremio.sync_now"), tr("stremio.sync_now_detail")});
            }
            entries.push_back({Kind::Open, tr("stremio.open_source"), tr("stremio.open_source_sub"), "", false,
                               tr("stremio.open_source"), tr("stremio.open_source_sub")});
            entries.push_back({Kind::AddAddress, "+  " + tr("stremio.choice_address"), tr("stremio.choice_address_desc"),
                               "", false, tr("stremio.choice_address"), tr("stremio.add_address_detail")});
            if (d.find(archive::MANIFEST) == nullptr) {
                entries.push_back({Kind::AddArchive, "+  " + tr("archive.choice"), tr("archive.choice_desc"), "", false,
                                   tr("archive.choice"), tr("archive.choice_desc")});
            }
            for (const auto &a: d.addons) {
                Entry e{Kind::Addon};
                e.url = a.url;
                e.title = a.name.empty() ? serverOf(a.url) : a.name;
                std::string reason = hub::unusableReason(a);
                e.sub = (a.origin == hub::Origin::Account ? tr("stremio.from_account") : tr("stremio.added_here"))
                        + "  \xC2\xB7  " + (a.manifestJson.empty() ? tr("stremio.offers_unknown") : offers(a));
                e.badge = !reason.empty() ? tr("stremio.addon_unusable") : a.enabled ? tr("stremio.addon_on")
                                                                                     : tr("stremio.addon_off");
                e.badgeWarning = !reason.empty() || !a.enabled;
                e.detailTitle = e.title;
                e.detail = (a.version.empty() ? "" : tr("stremio.addon_version", {a.version}) + "\n")
                           + tr("stremio.addon_host", {serverOf(a.url)}) + "\n"
                           + (a.manifestJson.empty() ? tr("stremio.offers_unknown") : offers(a)) + "\n\n"
                           + (!reason.empty() ? tr(reason.c_str()) + "\n\n" : "")
                           + tr(a.origin == hub::Origin::Account ? "stremio.addon_account_help"
                                                                 : "stremio.addon_console_help");
                entries.push_back(e);
            }
            list->reload();
            showDetail();
        }

        void showDetail() {
            int i = list->selected();
            if (i < 0 || i >= (int) entries.size()) {
                return;
            }
            const Entry &e = entries[(size_t) i];
            detailTitle->setText(e.detailTitle);
            detailBody->setText(e.detail);
            screens::Hints h = {{A::Confirm, e.kind == Kind::Addon ? tr("stremio.addon_toggle")
                                                                               : tr("common.select")}};
            if (e.kind == Kind::Addon) {
                const hub::Addon *a = app.stremio().data().find(e.url);
                if (a != nullptr && a->origin == hub::Origin::Console) {
                    h.push_back({A::DeleteItem, tr("common.remove")});
                }
            }
            h.push_back({A::Back, tr("common.back")});
            hints->setHints(h);
            redraw();
        }

        void choose(const Entry &e) {
            switch (e.kind) {
                case Kind::Account:
                    if (source()->stremioSignedIn()) {
                        confirmSignOut();
                    } else {
                        signInMenu(app, false);
                    }
                    return;
                case Kind::Sync:
                    syncNow();
                    return;
                case Kind::Open:
                    openSource(app);
                    return;
                case Kind::AddAddress:
                    addByAddress("");
                    return;
                case Kind::AddArchive:
                    addAddon(archive::MANIFEST);
                    return;
                case Kind::Addon: {
                    hub::HubData &d = app.stremio().data();
                    const hub::Addon *a = d.find(e.url);
                    if (a == nullptr) {
                        return;
                    }
                    d.setEnabled(e.url, !a->enabled);
                    app.stremio().save();
                    changed = true;
                    rebuild();
                    return;
                }
            }
        }

        void confirmSignOut() {
            app.push(screens::makeDialog(app, tr("stremio.sign_out"), tr("stremio.sign_out_text"),
                                         {tr("common.cancel"), tr("stremio.sign_out")}, whileAlive([this](int c) {
                        if (c != 1 || source() == nullptr) {
                            return;
                        }
                        Profile p = *source();
                        app.stremio().signOut(p);
                        app.profiles().upsert(p, clockx::unixNow());
                        app.profiles().save();
                        changed = true;
                        app.toast(tr("stremio.signed_out"));
                        rebuild();
                    }), true));
        }

        void syncNow() {
            const Profile *p = source();
            if (p == nullptr || !p->stremioSignedIn()) {
                return;
            }
            auto *busy = new BusyScreen(app, tr("stremio.sync_now"), tr("stremio.syncing"));
            app.push(busy);
            std::weak_ptr<bool> life = lifetime;
            busy->token = app.stremio().sync(p->password, [this, life](const StremioAccount::SyncOutcome &o) {
                app.pop();
                if (life.expired()) {
                    return;
                }
                int added = 0;
                int removed = 0;
                app.stremio().applySync(o, clockx::unixNow(), &added, &removed);
                if (o.signedOut) {
                    Profile q = *source();
                    app.stremio().signOut(q);
                    app.profiles().upsert(q, clockx::unixNow());
                    app.profiles().save();
                    app.toast(tr("stremio.session_ended"), ToastKind::Error);
                } else if (!o.ok) {
                    app.toast(tr("stremio.sync_failed", {o.message}), ToastKind::Error);
                } else {
                    app.toast(tr("stremio.synced", {std::to_string(o.addons.size()), std::to_string(o.library.size())}),
                              ToastKind::Success);
                    if (app.session().profile.id == sourceId && app.library().profileId() == ADDON_LIBRARY_ID) {
                        app.stremio().applyLibrary(app.library());
                    }
                }
                changed = true;
                rebuild();
            });
        }

        void addByAddress(const std::string &initial) {
            app.push(screens::makeKeyboard(app, tr("stremio.address"), initial, false, whileAliveText([this](const std::string &t) {
                if (!t.empty()) {
                    addAddon(t);
                }
            })));
        }

        template<typename F>
        std::function<void(const std::string &)> whileAliveText(F f) {
            std::weak_ptr<bool> life = lifetime;
            return [life, f](const std::string &t) {
                if (!life.expired()) {
                    f(t);
                }
            };
        }

        void addAddon(const std::string &input) {
            auto *busy = new BusyScreen(app, tr("stremio.add_title"), tr("stremio.reading_addon"));
            app.push(busy);
            std::weak_ptr<bool> life = lifetime;
            busy->token = app.stremio().readManifest(input, [this, life, input](const StremioAccount::ManifestOutcome &o) {
                app.pop();
                if (life.expired()) {
                    return;
                }
                if (!o.ok) {
                    app.push(screens::makeDialog(app, tr("stremio.add_title"), o.message,
                                                 {tr("common.cancel"), tr("common.edit")}, whileAlive([this, input](int c) {
                                if (c == 1) {
                                    addByAddress(input);
                                }
                            })));
                    return;
                }
                hub::HubData &d = app.stremio().data();
                if (d.find(o.url) != nullptr) {
                    d.setManifest(o.url, o.manifestJson);
                    d.setEnabled(o.url, true);
                    app.toast(tr("stremio.addon_already", {o.name}));
                } else if (!d.addConsole(o.url, o.manifestJson)) {
                    app.toast(tr("stremio.addon_limit"), ToastKind::Error);
                } else {
                    const hub::Addon *a = d.find(o.url);
                    std::string reason = a != nullptr ? hub::unusableReason(*a) : "";
                    app.toast(reason.empty() ? tr("stremio.addon_added", {o.name}) : tr(reason.c_str()),
                              reason.empty() ? ToastKind::Success : ToastKind::Error);
                }
                app.stremio().save();
                changed = true;
                rebuild();
            });
        }

        void removeAddon(const std::string &url) {
            const hub::Addon *a = app.stremio().data().find(url);
            if (a == nullptr) {
                return;
            }
            if (a->origin == hub::Origin::Account) {
                app.toast(tr("stremio.addon_account_help"));
                return;
            }
            std::string name = a->name.empty() ? serverOf(url) : a->name;
            app.push(screens::makeDialog(app, tr("stremio.remove_addon"), tr("stremio.remove_addon_text", {name}),
                                         {tr("common.cancel"), tr("common.remove")}, whileAlive([this, url](int c) {
                        if (c == 1 && app.stremio().data().remove(url)) {
                            app.stremio().save();
                            changed = true;
                            rebuild();
                        }
                    }), true));
        }

        // back: a change of add-ons opens the source again when it is the one in use (its lists come from them)
        void leave() {
            bool inUse = (app.session().connected || app.session().offline) && app.session().profile.id == sourceId;
            if (changed && inUse && source() != nullptr) {
                Profile p = *source();
                app.replaceAll(screens::makeConnect(app, p));
                return;
            }
            app.pop();
        }

        std::string sourceId;
        std::vector<Entry> entries;
        std::vector<Row> rows;
        ui::ListView *list;
        RectangleShape *detail;
        ui::Label *detailTitle;
        ui::Label *detailBody;
        ui::HintBar *hints;
        CancelToken token;
        bool changed = false;
        std::shared_ptr<bool> lifetime = std::make_shared<bool>(true);
    };
}

namespace screens {

    void openStremio(App &app) {
        if (StremioAccount::findSource(app.profiles()) != nullptr) {
            app.push(new StremioManagerScreen(app));
        } else {
            signInMenu(app, true);
        }
    }

    Screen *makeStremioManager(App &app) {
        return new StremioManagerScreen(app);
    }

    Screen *makeStremioLink(App &app, std::function<void(const std::string &key)> onKey) {
        return new StremioLinkScreen(app, std::move(onKey));
    }
}
