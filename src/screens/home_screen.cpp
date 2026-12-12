// Home: top navigation, one cinematic hero for the most meaningful action, and rails of landscape cards.
//
//   navigation   [V7]  Home  Live TV  Movies  Series  Local Media ... (search)(favorites)(downloads)(settings)  clock
//   hero         the most recent Continue Watching item: title, episode, progress, Resume / Details, all
//                over one full-bleed layer made from its poster (no separate poster tile). Without one: "What
//                would you like to watch?" with the sections as buttons.
//   rails        Continue Watching, Recently Watched, Favorites (data the app already has, nothing invented)
//
// Geometry: ui/layout.h (layout::home), docs/v7-ui-v2-layouts.md. Cards are landscape media cards (v3): the whole
// portrait poster on the left at the size of its texture (no 16:9 crop, no upscaling), title / episode / time left /
// progress on a neutral surface beside it; channels show their logo contained in a neutral logo area instead.
// The hero's artwork (images/hero_art.h - provider artwork only, never generated, blurred or cropped):
//   1. the provider's real landscape backdrop (get_vod_info / get_series_info backdrop_path) when it loads and is
//      usable (landscape, >= 640 x 300): full-bleed 1280 x 720, at ~42 % brightness (HERO_BACKDROP_TINT / _SHADE),
//      the strong fade into the page on the left keeps the text readable
//   2. otherwise the SHOWCASE: the clean page (Backdrop::setPlain, a very faint light) and the
//      portrait poster as a sharp framed object on the right (<= 560 px tall, never enlarged, rounded corners, a soft
//      shadow, 94 % brightness) - the detail cover (cover_big / movie_image, series cover) when the provider has a
//      different one, else the list image; under 300 texels tall it is omitted
//   3. no artwork: the clean dark hero
// Every hero art change is logged with what the provider sent and what was chosen (sizes - never a URL). Binding
// always asks for the current hero's images, so a late result for an earlier hero is never shown.
//
// Continue Watching comes from the progress store (LibraryStore::continueWatching): movies and episodes in
// progress, most recent playback first, one card per series. It is rebuilt whenever the store changes
// (generation), so returning from the player shows the new position at once. Live TV never appears there;
// Recently Watched shows at most RECENT_LIVE_MAX channels while movies/episodes can fill the row.
// Remove (Square / Del) on a Recently Watched card forgets its history entry only (LibraryStore::
// removeFromRecentlyWatched): progress, Continue Watching, favorites and downloads stay.
// Square on a Continue Watching card removes it from the row only (LibraryStore::dismissFromContinueWatching):
// the resume position, history, favorite and any download stay; new playback progress brings it back.
//
// Favorites shows channels (the live list is loaded at sign-in), then movies and series whose catalog is already
// in memory (catalogs load lazily when their section opens; Home never loads them). When none of them can be
// shown the rail is one quiet line and takes no focus; the navigation's Favorites button opens the full list.
//
// Playlist (M3U) sources are Live TV only: no Movies / Series sections and no Continue Watching rail (playlist
// channels never have a resume position).
//
// The page scrolls vertically when a lower rail takes the focus (it glides when Smooth scrolling is on); rails
// show four cards and move by whole cards. At rest the first rail peeks out under the bottom fade.

#include "common.h"
#include "../app/source_switch.h"
#include "../app/offline.h"
#include "../images/hero_art.h"
#include "../app/home_cards.h"
#include "../app/home_nav.h"
#include "../ui/scroll_math.h"
#include "../core/format.h"
#include "../platform/clock.h"
#include "../platform/log.h"

using namespace c2d;
using namespace iptv;
using screens::VodItem;

namespace {

    namespace L = layout::home;

    const size_t NAV_SOURCE_CHARS = 14;   // NG28-FIX1: the source's name in the navigation (longer: cut with …)
    const int CW_MAX = 10;
    const int RECENT_MAX = 10;
    const int RECENT_LIVE_MAX = 4;
    const int FAVORITES_MAX = 12;
    const float HERO_ANCHOR = 0.30f;

    enum Zone {
        NAV = 0,
        HERO = 1,
        RAIL = 2   // RAIL + i: rail i
    };

    enum NavItem {
        NAV_HOME,
        NAV_DISCOVER,
        NAV_LIVE,
        NAV_MOVIES,
        NAV_SERIES,
        NAV_LOCAL,
        NAV_SEARCH,
        NAV_FAVORITES,
        NAV_DOWNLOADS,
        NAV_SETTINGS,
        NAV_SOURCE      // NG28-FIX1: the active source's chip: the source selector
    };

    enum class RailKind {
        Continue,
        Recent,
        Favorites
    };

    enum class ItemKind {
        History,      // Continue Watching / Recently Watched entry
        Channel,      // favorite channel (index into the live catalog)
        Movie,        // favorite movie (index into the movie catalog)
        Series        // favorite series
    };

    struct RailItem {
        ItemKind kind = ItemKind::History;
        HistoryEntry history;
        int index = -1;
        bool recent = false;   // a Recently Watched card: identity only (app/home_cards.h)
    };

    // one media card of a rail: [poster or logo area | title, second line, third line, progress] on a neutral surface
    struct Card {
        RectangleShape *root = nullptr;   // the card surface, at its slot in the rail
        RectangleShape *ring = nullptr;   // accent focus ring a few px outside the card (hidden at rest)
        ui::PosterView *poster = nullptr; // movies / episodes / series: the whole poster
        ui::LogoView *logo = nullptr;     // channels: the logo contained in a neutral area
        ui::Label *title = nullptr;
        ui::Label *meta = nullptr;        // episode code / kind
        ui::Label *detail = nullptr;      // time left / watched / year / channel number
        ui::ProgressBar *bar = nullptr;   // in-progress movies and episodes
        std::string image;        // what the artwork shows (for rebinding when images arrive)
        bool live = false;
        bool focused = false;
    };

    struct Rail {
        RailKind kind;
        RectangleShape *layer = nullptr;   // the cards, moved horizontally by whole cards
        ui::Label *heading = nullptr;
        ui::Label *more = nullptr;          // "›" right of the cards: more items off-screen (Continue / Recent)
        ui::Label *empty = nullptr;
        std::vector<RailItem> items;
        std::vector<Card> cards;
        float y = 0;
        int first = 0;
        int index = 0;
    };

    class HomeScreen : public Screen {
    public:
        explicit HomeScreen(App &a) : Screen(a) {
            // a flat page (not the vertical background gradient): the hero's fades end in exactly this colour, so
            // they leave no faint contour where the page is a level or two lighter than the fade colour (v3 capture)
            ui::box(this, FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H), theme::background(), 0);
            const Session &s = app.session();
            playlist = s.profile.isPlaylist();

            // ---- scrolling page: backdrop, hero, rails
            page = new RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H));
            page->setFillColor(theme::none());
            add(page);
            backdrop = new ui::Backdrop(FloatRect(L::BACKDROP_X, 0, theme::SCREEN_W - L::BACKDROP_X, L::BACKDROP_H),
                                        L::BACKDROP_FADE_LEFT, L::BACKDROP_FADE_BOTTOM, L::BACKDROP_FADE_TOP);
            backdrop->setAnchor(HERO_ANCHOR);
            page->add(backdrop);
            buildShowcase();   // above the backdrop's fades: the poster is never faded
            buildHero();
            if (!playlist) {
                rails.push_back({RailKind::Continue});
            }
            rails.push_back({RailKind::Recent});
            rails.push_back({RailKind::Favorites});
            for (size_t i = 0; i < rails.size(); i++) {
                buildRail(rails[i], L::RAILS_Y + (float) i * L::RAIL_PITCH);
            }

            // ---- fixed chrome: the page slides under a band behind the navigation and the hints
            screens::bottomFade(this);
            topSolid = ui::box(this, FloatRect(0, 0, theme::SCREEN_W, L::NAV_BAND_H), theme::background(), 0);
            topFade = ui::fade(this, FloatRect(0, L::NAV_BAND_H, theme::SCREEN_W, L::NAV_FADE_H), theme::background(),
                               ui::Edge::Top);
            topSolid->setVisibility(Visibility::Hidden);   // shown once the page has scrolled (see layoutPage)
            topFade->setVisibility(Visibility::Hidden);

            std::vector<screens::Section> sections = {screens::Section::Home};
            navIds = {NAV_HOME};
            if (!playlist) {
                sections.push_back(screens::Section::Discover);   // movies and series together (Movies / Series sources)
                navIds.push_back(NAV_DISCOVER);
            }
            if (s.profile.hasLive()) {
                sections.push_back(screens::Section::Live);
                navIds.push_back(NAV_LIVE);
            }
            if (!playlist) {
                sections.push_back(screens::Section::Movies);
                sections.push_back(screens::Section::Series);
                navIds.push_back(NAV_MOVIES);
                navIds.push_back(NAV_SERIES);
            }
            sections.push_back(screens::Section::Local);   // the console's own files, whatever the source
            navIds.push_back(NAV_LOCAL);
            for (int id: {NAV_SEARCH, NAV_FAVORITES, NAV_DOWNLOADS, NAV_SETTINGS}) {
                navIds.push_back(id);
            }
            screens::setNavSections(sections);   // every other page draws the same navigation
            std::vector<ui::NavSection> tabs;
            for (screens::Section sc: sections) {
                tabs.push_back(screens::navEntry(sc));
            }
            // NG28-FIX1: the active source in the navigation of Home and of every page
            ui::TopNav::setSource(sourceswitch::shortName(s.profile.name, NAV_SOURCE_CHARS),
                                  sourceswitch::initials(s.profile.name));
            nav = new ui::TopNav(tabs, tr("home.search"));
            if (nav->hasSource()) {
                navIds.push_back(NAV_SOURCE);
            }
            nav->setCurrent(0);
            nav->setClock(clockx::localTime());
            add(nav);

            // under the navigation, only when there is something to know: offline, plain HTTP, account expiring
            std::string notice;
            int64_t now = clockx::unixNow();
            if (s.offline) {
                notice = tr("home.offline_notice");
            } else if (s.httpsWarning) {
                notice = tr("home.https_notice");
            } else if (s.account.expiresAt > 0 && s.account.expiresAt - now < 7 * 86400) {
                notice = tr("home.expiry_notice", {clockx::localDate(s.account.expiresAt)});
            }
            if (!notice.empty()) {
                auto *n = ui::label(this, notice, theme::CAPTION, theme::SAFE_X, L::NAV_Y + L::NAV_H + 6,
                                    ui::Weight::SemiBold, theme::warning());
                n->setMaxWidth(900);
            }

            hints = screens::hintBar(this, {});
            rebuildRows();
            zone = HERO;
            refresh();
        }

        const char *name() const override { return "home"; }

        void onResume() override {
            rebuildRows();
            refresh();
            requestImages();
        }

        void onEnter() override {
            requestImages();
        }

        void onPause() override {
            app.images().want(std::vector<ImageRequest>());
        }

        bool animating() const override {
            return std::fabs(scrollPos - scrollTarget) > 0.5f;
        }

        void tick(double t) override {
            std::string time = clockx::localTime();
            if (time != nav->clockText()) {
                nav->setClock(time);
                redraw();
            }
            if (app.downloads().generation() != downloadsGen && t - lastDownloadsRefresh > 1.0) {
                lastDownloadsRefresh = t;   // the downloads badge (at most once per second)
                downloadsGen = app.downloads().generation();
                nav->setBadge(2, app.downloads().totals().active);
                redraw();
            }
            if (app.vod().generation() != vodGen || app.library().generation() != libraryGen
                || app.session().liveGeneration != liveGen) {
                rebuildRows();
                refresh();
                requestImages();
                redraw();
            } else if (app.images().generation() != imageGen) {
                bindImages();
                redraw();
            }
            // the page glides to its target (Smooth scrolling), at most 1/60 s steps
            if (animating()) {
                double dt = lastTick > 0 ? std::min(0.05, t - lastTick) : 1.0 / 60;
                float k = (float) std::min(1.0, dt * 14.0);
                scrollPos += (scrollTarget - scrollPos) * k;
                if (std::fabs(scrollPos - scrollTarget) <= 0.5f) {
                    scrollPos = scrollTarget;
                }
                page->setPosition(0, -std::round(scrollPos));
                redraw();
            }
            lastTick = t;
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Left:
                    moveFocus(-1);
                    break;
                case PadButton::Right:
                    moveFocus(1);
                    break;
                case PadButton::L1:
                case PadButton::R1:
                    // straight through the top navigation from anywhere on Home (app/home_nav.h); never a rail scroll
                    if (e.repeat && zone != NAV) {
                        return;
                    }
                    navIndex = homenav::shoulder(navIndex, nav->itemCount(), e.button == PadButton::L1 ? -1 : 1);
                    zone = NAV;
                    break;
                case PadButton::Down:
                    if (e.repeat) {
                        return;   // rails are a few zones: one press each (a hold never runs into the navigation)
                    }
                    for (int z = zone + 1; z < RAIL + (int) rails.size(); z++) {
                        if (zoneSize(z) > 0) {
                            zone = z;
                            break;
                        }
                    }
                    break;
                case PadButton::Up:
                    if (e.repeat) {
                        return;
                    }
                    for (int z = zone - 1; z >= NAV; z--) {
                        if (zoneSize(z) > 0) {
                            zone = z;
                            break;
                        }
                    }
                    break;
                case PadButton::Cross:
                    if (!e.repeat) {
                        activate();
                    }
                    return;
                case PadButton::Triangle:
                    if (!e.repeat) {
                        openNav(NAV_SEARCH);
                    }
                    return;
                case PadButton::Square:
                    // Remove (DS4 Square / keyboard Del): the focused card of Continue Watching or Recently Watched.
                    // A copy of the focused entry is taken now, before the row is rebuilt: the row re-indexes after the
                    // removal, and a held key never repeats (one card per press).
                    if (!e.repeat && zone >= RAIL) {
                        Rail &r = rails[(size_t) (zone - RAIL)];
                        if (r.index < (int) r.items.size() && r.items[(size_t) r.index].kind == ItemKind::History) {
                            const HistoryEntry focused = r.items[(size_t) r.index].history;
                            if (r.kind == RailKind::Continue) {
                                removeFromContinueWatching(focused);
                            } else if (r.kind == RailKind::Recent) {
                                removeFromRecentlyWatched(focused);
                            }
                        }
                    }
                    return;
                case PadButton::Options:
                    if (!e.repeat) {
                        openNav(NAV_SETTINGS);
                    }
                    return;
                case PadButton::R3:
                    // NG16-FIX1: R3 on a Continue Watching item opens its movie / series page (X still resumes)
                    if (!e.repeat && zone >= RAIL) {
                        Rail &r = rails[(size_t) (zone - RAIL)];
                        if (r.kind == RailKind::Continue && r.index < (int) r.items.size()
                            && r.items[(size_t) r.index].kind == ItemKind::History
                            && r.items[(size_t) r.index].history.type != ContentType::Live) {
                            openRecent(r.items[(size_t) r.index].history);
                        }
                    }
                    return;
                case PadButton::Circle:
                    if (e.repeat) {
                        return;
                    }
                    if (zone != HERO) {
                        zone = HERO;
                        break;
                    }
                    app.push(screens::makeDialog(app, tr("app.exit_title"), "", {tr("common.cancel"), tr("common.exit")},
                                                 [this](int c) {
                        if (c == 1) {
                            app.quit();
                        }
                    }));
                    return;
                default:
                    return;
            }
            refresh();
        }

    private:
        // ------------------------------------------------------------------ building
        void buildHero() {
            heroEyebrow = ui::label(page, "", theme::LABEL, L::TEXT_X, 0, ui::Weight::SemiBold, theme::accentText());
            heroEyebrow->setMaxWidth(L::TEXT_W);
            heroTitle = ui::label(page, "", theme::HERO, L::TEXT_X, 0, ui::Weight::SemiBold, theme::textStrong());
            heroTitle->setMaxWidth(L::TEXT_W);
            heroTitle->setMaxLines(2);
            heroSubtitle = ui::label(page, "", theme::BODY + 2, L::TEXT_X, 0, ui::Weight::Regular, theme::textSecondary());
            heroSubtitle->setMaxWidth(L::TEXT_W);
            heroSubtitle->setMaxLines(2);
            heroPlot = ui::label(page, "", theme::LABEL, L::TEXT_X, 0, ui::Weight::Regular, theme::textSecondary());
            heroPlot->setMaxWidth(L::PLOT_W);
            heroPlot->setMaxLines(3);
            heroMeta = ui::label(page, "", theme::LABEL, L::TEXT_X, 0, ui::Weight::Regular, theme::textSecondary());
            heroMeta->setMaxWidth(L::TEXT_W);
            const float barY = L::BUTTONS_Y - L::PROGRESS_TO_BUTTONS;
            heroBar = new ui::ProgressBar(FloatRect(L::TEXT_X, barY, L::PROGRESS_W, L::PROGRESS_H));
            page->add(heroBar);
            // the time row over the bar: "3:37 / 47:15" ........ "44 min left"
            const float timeY = barY - L::TIME_TO_PROGRESS - 30;
            heroTime = ui::label(page, "", theme::LABEL, L::TEXT_X, timeY, ui::Weight::Regular, theme::textSecondary());
            heroLeft = ui::label(page, "", theme::LABEL, 0, timeY, ui::Weight::Regular, theme::textSecondary());
            heroLeft->setAlign(ui::Align::Right, L::TEXT_X + L::PROGRESS_W);
            for (int i = 0; i < HERO_BUTTONS; i++) {
                heroButtons[i] = new ui::Button("", FloatRect(0, L::BUTTONS_Y, L::SECONDARY_W, L::BUTTON_H), i == 0);
                heroButtons[i]->setHero(true);   // NG22: v0.5.0's hero buttons
                page->add(heroButtons[i]);
            }
            // the hairline between the hero and the rails
            ui::box(page, FloatRect(theme::SAFE_X, L::DIVIDER_Y, theme::CONTENT_W, 1), theme::divider(), 0);
        }

        void buildRail(Rail &r, float y) {
            r.y = y;
            const char *key = r.kind == RailKind::Continue ? "home.continue_watching"
                              : r.kind == RailKind::Recent ? "home.recently_watched" : "home.favorites";
            r.heading = ui::label(page, tr(key), theme::HEADING, theme::SAFE_X, y, ui::Weight::SemiBold);
            r.layer = new RectangleShape(FloatRect(theme::SAFE_X, y + L::RAIL_HEADING_H, theme::CONTENT_W, L::CARD_H));
            r.layer->setFillColor(theme::none());
            page->add(r.layer);
            r.empty = ui::label(page, "", theme::BODY, theme::SAFE_X, y + L::RAIL_HEADING_H + 8, ui::Weight::Regular,
                                theme::textMuted());
            r.empty->setMaxWidth(theme::CONTENT_W);
            r.empty->setMaxLines(2);
            if (r.kind == RailKind::Continue || r.kind == RailKind::Recent) {
                // a quiet chevron when more items lie off-screen (never accent): on the heading line, its right edge at
                // the rail's right edge - inside the TV-safe area, never over a card
                r.more = ui::label(page, "\xE2\x80\xBA", theme::DISPLAY, 0, 0, ui::Weight::Regular, theme::textMuted());
                r.more->setAlign(ui::Align::Right, L::RAIL_MORE_RIGHT);
                r.more->setPosition(0, y + L::RAIL_MORE_CENTER_Y - std::round(r.more->height() / 2));
                r.more->setVisibility(Visibility::Hidden);
            }
        }

        // ------------------------------------------------------------------ data
        int zoneSize(int z) const {
            if (z == NAV) {
                return nav->itemCount();
            }
            if (z == HERO) {
                return heroCount;
            }
            return (int) rails[(size_t) (z - RAIL)].items.size();
        }

        static std::string titleOf(const HistoryEntry &h) {
            return h.type == ContentType::Series && !h.seriesName.empty() ? h.seriesName : h.name;
        }

        static std::string episodeLine(const HistoryEntry &h) {
            return homecards::episodeLine(h);
        }

        static bool isUpNext(const HistoryEntry &h) {
            return homecards::isUpNext(h);
        }

        void rebuildRows() {
            vodGen = app.vod().generation();
            libraryGen = app.library().generation();
            liveGen = app.session().liveGeneration;
            imageGen = app.images().generation();
            for (Rail &r: rails) {
                r.items.clear();
                switch (r.kind) {
                    case RailKind::Continue:
                        for (const HistoryEntry *h: app.library().continueWatching(CW_MAX)) {
                            RailItem it;
                            it.history = *h;
                            r.items.push_back(it);
                        }
                        break;
                    case RailKind::Recent:
                        for (const HistoryEntry *h: app.library().recentlyWatched(RECENT_MAX, RECENT_LIVE_MAX)) {
                            RailItem it;
                            it.history = *h;
                            it.recent = true;
                            r.items.push_back(it);
                        }
                        break;
                    case RailKind::Favorites:
                        collectFavorites(r.items);
                        break;
                }
                buildCards(r);
                r.index = std::min(r.index, std::max(0, (int) r.items.size() - 1));
                r.first = std::min(r.first, std::max(0, (int) r.items.size() - L::CARDS_VISIBLE));
            }
            hero = nullptr;
            if (!playlist && !rails.empty() && rails[0].kind == RailKind::Continue && !rails[0].items.empty()) {
                heroEntry = rails[0].items[0].history;
                hero = &heroEntry;
            }
            bindHero();
            if (zoneSize(zone) == 0) {
                zone = HERO;
            }
        }

        void collectFavorites(std::vector<RailItem> &out) {
            const Session &s = app.session();
            size_t total = 0;
            for (ContentType t: {ContentType::Live, ContentType::Movie, ContentType::Series}) {
                total += app.library().favorites(t).size();
            }
            favoritesTotal = total;
            if (total == 0) {
                return;
            }
            auto add = [&out](ItemKind kind, const std::vector<int> &indices) {
                for (int i: indices) {
                    if ((int) out.size() >= FAVORITES_MAX) {
                        return;
                    }
                    RailItem it;
                    it.kind = kind;
                    it.index = i;
                    out.push_back(it);
                }
            };
            if (s.liveLoaded) {
                add(ItemKind::Channel, s.live.favorites(app.library().favorites(ContentType::Live)));
            }
            if (!playlist) {
                // only catalogs already in memory: Home never starts a catalog load
                add(ItemKind::Movie, app.vod().movies().favorites(app.library().favorites(ContentType::Movie)));
                add(ItemKind::Series, app.vod().series().favorites(app.library().favorites(ContentType::Series)));
            }
        }

        // artwork, title and two lines of one rail item
        void describe(const RailItem &it, std::string &title, std::string &second, std::string &third,
                      std::string &image, bool &live, float &progress) const {
            live = false;
            progress = 0;
            switch (it.kind) {
                case ItemKind::History: {
                    const HistoryEntry &h = it.history;
                    title = titleOf(h);
                    image = h.icon;
                    live = h.type == ContentType::Live;
                    std::string number;
                    if (live && it.recent) {
                        const LiveChannel *c = app.session().live.find(h.id);
                        number = c && c->num > 0 ? std::to_string(c->num) : "";
                    }
                    // Continue Watching: where playback stopped; Recently Watched: what it is (app/home_cards.h)
                    homecards::Text t = homecards::historyCard(h, it.recent ? homecards::Rail::Recent
                                                                            : homecards::Rail::Continue, number);
                    second = t.second;
                    third = t.third;
                    progress = t.progress;
                    return;
                }
                case ItemKind::Channel: {
                    const LiveChannel &c = app.session().live.channels()[(size_t) it.index];
                    title = c.name;
                    second = tr("home.kind_live");
                    third = c.num > 0 ? std::to_string(c.num) : "";
                    image = c.icon;
                    live = true;
                    return;
                }
                case ItemKind::Movie: {
                    const Movie &m = app.vod().movies().items()[(size_t) it.index];
                    title = m.title;
                    second = tr("home.kind_movie");
                    third = m.year > 0 ? std::to_string(m.year) : "";
                    image = m.icon;
                    return;
                }
                case ItemKind::Series: {
                    const Series &s = app.vod().series().items()[(size_t) it.index];
                    title = s.title;
                    second = tr("home.kind_series");
                    third = s.year > 0 ? std::to_string(s.year) : "";
                    image = s.cover;
                    return;
                }
            }
        }

        void buildCards(Rail &r) {
            for (auto *c: r.layer->getChilds()) {
                r.layer->remove(c);
                delete c;
            }
            r.cards.clear();
            for (size_t i = 0; i < r.items.size(); i++) {
                const RailItem &it = r.items[i];
                std::string title, second, third, image;
                bool live = false;
                float progress = 0;
                describe(it, title, second, third, image, live, progress);
                Card c;
                c.image = image;
                c.live = live;
                c.root = ui::box(r.layer, FloatRect((float) i * (L::CARD_W + L::CARD_GAP), 0, L::CARD_W, L::CARD_H),
                                 theme::none(), theme::RADIUS);
                // the focused surface: a little larger than the card, with the accent ring (hidden at rest)
                const float g = L::CARD_RING_GAP;
                c.ring = ui::box(c.root, FloatRect(-g, -g, L::CARD_W + 2 * g, L::CARD_H + 2 * g), theme::focus(),
                                 theme::RADIUS + 2);
                c.ring->setOutlineColor(theme::accent());
                c.ring->setOutlineThickness(theme::FOCUS_RING);
                c.ring->setVisibility(Visibility::Hidden);
                const FloatRect art(0, 0, L::CARD_ART_W, L::CARD_H);
                if (live) {
                    // the logo whole, centred in a neutral area (never cropped, never stretched into artwork)
                    c.logo = new ui::LogoView(art, theme::HEADING, L::CARD_LOGO_PAD, 1.6f);
                    c.logo->setCornersRadius(theme::RADIUS_SMALL);
                    c.root->add(c.logo);
                } else {
                    // the whole poster, drawn smaller than its texture (ui/image_fit.h Poster: never enlarged)
                    c.poster = new ui::PosterView(art, theme::CAPTION);
                    c.poster->setCornersRadius(theme::RADIUS_SMALL);
                    c.root->add(c.poster);
                }
                const float tx = L::CARD_TEXT_X;
                // title, one line of what to watch ("S4 E2 · Next episode", "Movie · 1 h 9 min left"), the progress:
                // centred on the thumbnail
                c.title = ui::label(c.root, title, theme::BODY, tx, 0, ui::Weight::SemiBold, theme::textPrimary());
                c.title->setMaxWidth(L::CARD_TEXT_W);
                c.title->setMaxLines(1);
                std::string line = second;
                if (!third.empty()) {
                    line += (line.empty() ? "" : "  \xC2\xB7  ") + third;
                }
                c.meta = ui::label(c.root, line, theme::LABEL, tx, 0, ui::Weight::Regular, theme::textSecondary());
                c.meta->setMaxWidth(L::CARD_TEXT_W);
                c.detail = ui::label(c.root, "", theme::CAPTION, tx, 0, ui::Weight::Regular, theme::textMuted());
                const float textH = c.title->height() + 12 + c.meta->height() + (progress > 0 ? 24 + 4 : 0);
                float ty = std::round((L::CARD_H - textH) / 2);
                c.title->setPosition(tx, ty);
                ty += c.title->height() + 12;
                c.meta->setPosition(tx, ty);
                ty += c.meta->height() + 24;
                if (progress > 0) {
                    c.bar = new ui::ProgressBar(FloatRect(tx, ty, L::CARD_BAR_W, L::PROGRESS_H));
                    c.bar->setFraction(progress);
                    c.root->add(c.bar);
                }
                r.cards.push_back(c);
                bindCardImage(r.cards.back(), title);
            }
            const char *emptyKey = r.kind == RailKind::Continue ? "home.continue_empty"
                                   : r.kind == RailKind::Recent ? "home.recent_empty" : "home.favorites_empty";
            // favorites exist but only movies / series whose section was not opened yet: say why they are missing
            if (r.kind == RailKind::Favorites && r.items.empty() && favoritesTotal > 0) {
                emptyKey = "home.favorites_more";
            }
            r.empty->setText(r.items.empty() ? tr(emptyKey) : "");
        }

        // movies / episodes: the grid poster, whose texture is exactly the card's poster area (1:1); channels: the
        // large logo variant, contained
        void bindCardImage(Card &c, const std::string &title) {
            if (c.logo) {
                std::shared_ptr<ImageSet> img = app.images().get(ImageKind::Logo, c.image);
                bool large = img && img->variants.size() > 1;
                c.logo->set(title, img ? img->at(large ? 1 : 0).texture : nullptr,
                            img ? img->at(large ? 1 : 0).size : Vector2i());
            } else if (c.poster) {
                std::shared_ptr<ImageSet> img = app.images().get(ImageKind::Poster, c.image);
                c.poster->set(title, img ? img->at(0).texture : nullptr, img ? img->at(0).size : Vector2i());
            }
        }

        // images arrived: only the artwork is bound again (no labels are rebuilt)
        void bindImages() {
            imageGen = app.images().generation();
            for (Rail &r: rails) {
                for (size_t i = 0; i < r.cards.size(); i++) {
                    std::string title, second, third, image;
                    bool live = false;
                    float progress = 0;
                    describe(r.items[i], title, second, third, image, live, progress);
                    bindCardImage(r.cards[i], title);
                }
            }
            bindHeroImages();
        }

        // ------------------------------------------------------------------ hero
        void bindHero() {
            heroBar->setVisibility(Visibility::Hidden);
            heroTime->setText("");
            heroLeft->setText("");
            heroMeta->setText("");
            if (hero) {
                const HistoryEntry &h = *hero;
                // design-references/home.webp: "Continue watching" / the title / the episode / where it stopped
                heroEyebrow->setText(tr(isUpNext(h) ? "home.up_next" : "home.continue_watching"));
                heroTitle->setText(titleOf(h));
                heroSubtitle->setText(h.type == ContentType::Series ? episodeLine(h) : tr("home.kind_movie"));
                if (!isUpNext(h) && h.duration > 0) {
                    heroTime->setText(fmt::clock(h.position) + " / " + fmt::clock(h.duration));
                    heroLeft->setText(fmt::remaining(h.position, h.duration));
                    heroBar->setFraction(std::max(0.02f, (float) progress::fraction(h.position, h.duration)));
                    heroBar->setVisibility(Visibility::Visible);
                }
                heroIds = {HERO_RESUME, HERO_DETAILS};
            } else {
                heroEyebrow->setText("");
                heroTitle->setText(tr("home.hero_start_title"));
                bool media = !app.session().profile.hasLive();   // media servers / add-ons
                heroSubtitle->setText(tr(playlist ? "home.hero_start_text_playlist"
                                                  : media ? "home.hero_start_text_media" : "home.hero_start_text"));
                heroMeta->setText(sectionCounts());
                if (playlist) {
                    heroIds = {HERO_LIVE, HERO_SEARCH};
                } else if (media) {
                    heroIds = {HERO_MOVIES, HERO_SERIES, HERO_SEARCH};
                } else {
                    heroIds = {HERO_LIVE, HERO_MOVIES, HERO_SERIES};
                }
            }
            heroCount = (int) heroIds.size();
            requestHeroInfo();
            layoutHeroText();
            float x = L::TEXT_X;
            for (int i = 0; i < HERO_BUTTONS; i++) {
                bool shown = i < heroCount;
                heroButtons[i]->setVisibility(shown ? Visibility::Visible : Visibility::Hidden);
                if (shown) {
                    heroButtons[i]->setText(heroButtonText(i));
                    heroButtons[i]->setIcon(hero && i == 0 ? ui::Pict::Play : ui::Pict::None);
                    const float w0 = i == 0 && hero ? L::RESUME_W : L::SECONDARY_W;   // NG22: v0.5.0's widths
                    heroButtons[i]->setWidth(w0);
                    const float w = heroButtons[i]->getSize().x;   // wider only for a caption that needs it
                    heroButtons[i]->setPrimary(i == 0);
                    heroButtons[i]->setPosition(x, L::BUTTONS_Y);
                    x += w + L::BUTTON_GAP;
                }
            }
            bindHeroImages();
        }

        // the text stack hangs above the buttons (they keep their line): [meta | time row], episode, title, eyebrow
        void layoutHeroText() {
            float y;
            if (!heroTime->getText().empty()) {
                y = heroTime->getPosition().y - 34;
            } else if (!heroMeta->getText().empty()) {
                y = L::BUTTONS_Y - 40 - heroMeta->height();
                heroMeta->setPosition(L::TEXT_X, y);
                y -= 22;
            } else {
                y = L::BUTTONS_Y - 44;
            }
            heroPlot->setText("");   // the design shows no synopsis on Home (the details page has it)
            if (!heroSubtitle->getText().empty()) {
                y -= heroSubtitle->height();
                heroSubtitle->setPosition(L::TEXT_X, y);
                y -= 10;
            }
            // one line at the hero size; a title that needs two lines is set smaller
            heroTitle->setCharSize(theme::HERO);
            heroTitle->setMaxLines(2);
            if (heroTitle->height() > heroTitle->lineHeight() * 1.5f) {
                heroTitle->setCharSize(theme::DISPLAY);
            }
            y -= heroTitle->height();
            heroTitle->setPosition(L::TEXT_X, y);
            y -= 4;
            if (!heroEyebrow->getText().empty()) {
                y -= heroEyebrow->height();
                heroEyebrow->setPosition(L::TEXT_X, y);
            }
        }

        std::string heroPlotText() const {
            if (hero->type == ContentType::Series) {
                auto info = app.vod().seriesInfo(hero->seriesId);
                return info ? info->series.plot : "";
            }
            auto info = app.vod().movieInfo(hero->id);
            return info ? info->plot : "";
        }

        std::string heroButtonText(int i) const {
            if (hero) {
                if (i != 0) {
                    return tr("home.hero_details");
                }
                // NG22: where it resumes, as v0.5.0 said it
                return isUpNext(*hero) ? tr("home.hero_play_next", {fmt::episodeCode(hero->season, hero->episode)})
                                       : tr("home.hero_resume_at", {fmt::clock(hero->position)});
            }
            switch (heroIds[(size_t) i]) {
                case HERO_LIVE:
                    return tr("home.live_tv");
                case HERO_MOVIES:
                    return tr("home.movies");
                case HERO_SERIES:
                    return tr("home.series");
                default:
                    return tr("home.search");
            }
        }

        // "573 channels · 19,798 movies" for what is loaded (never a load just for the count)
        std::string sectionCounts() const {
            const Session &s = app.session();
            std::string out;
            auto addPart = [&out](const std::string &p) {
                if (!p.empty()) {
                    out += (out.empty() ? "" : "   \xC2\xB7   ") + p;
                }
            };
            if (s.liveLoaded) {
                addPart(i18n::count("home.channels", (long long) s.live.providerCount()));
            }
            if (!playlist && !app.vod().movies().empty()) {
                addPart(i18n::count("home.movie_count", (long long) app.vod().movies().size()));
            }
            if (!playlist && !app.vod().series().empty()) {
                addPart(i18n::count("home.series_count", (long long) app.vod().series().size()));
            }
            return out;
        }

        // the hero's real landscape backdrop: backdrop_path of the item's get_vod_info / get_series_info, when the
        // provider sends one and the response is cached ("" otherwise: the poster is used)
        std::string heroBackdropUrl() const {
            // the V7 design (design-references/home.webp) shows the framed poster on the plain page, never a
            // full-bleed backdrop: none is asked for
            if (!hero || true) {
                return "";
            }
            if (hero->type == ContentType::Movie) {
                std::shared_ptr<const MovieInfo> info = app.vod().movieInfo(hero->id);
                return info ? info->backdrop : "";
            }
            if (hero->type == ContentType::Series) {
                std::shared_ptr<const SeriesInfo> info = app.vod().seriesInfo(hero->seriesId);
                return info ? info->series.backdrop : "";
            }
            return "";
        }

        // one detail request for the hero item (the same one its Details page makes, cached by VodLibrary), at most
        // once per item while Home lives: a failing request is never retried in a loop
        void requestHeroInfo() {
            if (!hero || playlist || !app.settings().get().loadImages) {
                return;
            }
            std::string key = (hero->type == ContentType::Series ? "s" + hero->seriesId : "m" + hero->id);
            if (key == heroInfoRequested) {
                return;
            }
            heroInfoRequested = key;
            if (hero->type == ContentType::Movie) {
                app.vod().requestMovieInfo(app.session().profile, hero->id);
            } else if (hero->type == ContentType::Series) {
                app.vod().requestSeriesInfo(app.session().profile, hero->seriesId);
            }
        }

        // the showcase poster: its edge light and shadow (one texture), the poster (rounded like the poster tiles), a thin frame
        void buildShowcase() {
            showcase = new RectangleShape(FloatRect(0, 0, 1, 1));
            showcase->setFillColor(theme::none());
            heroLight = new ui::AmbientLight();   // around the poster, with its shadow
            page->add(heroLight);
            page->add(showcase);
            showcaseImage = new RectangleShape(FloatRect(0, 0, 1, 1));
            showcaseImage->setCornersRadius(L::SHOWCASE_RADIUS);
            showcaseImage->setCornerPointCount(8);
            const uint8_t t = (uint8_t) L::SHOWCASE_TINT;
            showcaseImage->setFillColor(Color(t, t, t, 255));   // texture modulation: 94 %, nearly untouched
            showcase->add(showcaseImage);
            showcaseFrame = ui::box(showcase, FloatRect(0, 0, 1, 1), theme::none(), L::SHOWCASE_RADIUS);
            showcaseFrame->setOutlineColor(theme::divider());
            showcaseFrame->setOutlineThickness(1.5f);
            showcase->setVisibility(Visibility::Hidden);
        }

        // ---- hero artwork (see the top of this file)
        struct HeroArt {
            std::shared_ptr<ImageSet> art;   // what to draw (nullptr: the clean dark hero)
            std::string backdropUrl;         // the provider's backdrop_path ("" when none or not known yet)
            bool backdropFailed = false;
            std::shared_ptr<ImageSet> backdropSet;
            std::string coverUrl;            // the detail cover when it differs from the list image ("" otherwise)
            images::hero::Plan plan;
        };

        // the detail cover of the hero item (movies: cover_big / movie_image of get_vod_info; series: the cover of
        // get_series_info), when the provider has one that differs from the list image
        std::string heroCoverUrl() const {
            std::string c;
            if (hero->type == ContentType::Movie) {
                std::shared_ptr<const MovieInfo> info = app.vod().movieInfo(hero->id);
                c = info ? info->coverBig : "";
            } else if (hero->type == ContentType::Series) {
                std::shared_ptr<const SeriesInfo> info = app.vod().seriesInfo(hero->seriesId);
                c = info ? info->series.cover : "";
            }
            return c == hero->icon ? "" : c;
        }

        HeroArt heroArt() {
            HeroArt h;
            if (!hero) {
                return h;
            }
            images::hero::Inputs in;
            h.backdropUrl = heroBackdropUrl();
            in.backdropKnown = !h.backdropUrl.empty();
            if (in.backdropKnown) {
                h.backdropFailed = in.backdropFailed = app.images().failed(ImageKind::Backdrop, h.backdropUrl);
                h.backdropSet = h.backdropFailed ? nullptr : app.images().get(ImageKind::Backdrop, h.backdropUrl);
                in.backdropLoaded = (bool) h.backdropSet;
                in.backdropW = h.backdropSet ? h.backdropSet->source.x : 0;
                in.backdropH = h.backdropSet ? h.backdropSet->source.y : 0;
            }
            h.coverUrl = heroCoverUrl();
            in.coverKnown = !h.coverUrl.empty();
            std::shared_ptr<ImageSet> cover;
            if (in.coverKnown) {
                in.coverFailed = app.images().failed(ImageKind::HeroPoster, h.coverUrl);
                cover = app.images().get(ImageKind::HeroPoster, h.coverUrl);
                in.coverLoaded = (bool) cover;
            }
            in.posterKnown = !hero->icon.empty();
            std::shared_ptr<ImageSet> poster;
            if (in.posterKnown) {
                in.posterFailed = app.images().failed(ImageKind::HeroPoster, hero->icon);
                poster = app.images().get(ImageKind::HeroPoster, hero->icon);
                in.posterLoaded = (bool) poster;
            }
            h.plan = images::hero::plan(in);
            switch (h.plan.show) {
                case images::hero::Show::Backdrop:
                    h.art = h.backdropSet;
                    break;
                case images::hero::Show::Cover:
                    h.art = cover;
                    break;
                case images::hero::Show::Poster:
                    h.art = poster;
                    break;
                default:
                    break;
            }
            return h;
        }

        // the hero layer: the usable backdrop full-bleed, else the showcase poster on its ambient field, else the
        // clean dark hero
        void bindHeroImages() {
            HeroArt h = heroArt();
            if (h.plan.wantBackdrop != heroBackdropWanted) {
                requestImages();   // the backdrop failed / turned out unusable: ask for the poster instead
            }
            showcaseShown = {};
            heroLight->hide();
            if (!h.art) {
                backdrop->set(nullptr, Vector2i(), ui::Backdrop::Art::Landscape);
                showcase->setVisibility(Visibility::Hidden);
                logHeroArt(h);
                return;
            }
            if (h.plan.show == images::hero::Show::Backdrop) {
                backdrop->setLevel((uint8_t) L::HERO_BACKDROP_TINT, (uint8_t) L::HERO_BACKDROP_SHADE);
                backdrop->set(h.art->at(0).texture, h.art->at(0).size, ui::Backdrop::Art::Landscape);
                showcase->setVisibility(Visibility::Hidden);
                logHeroArt(h);
                return;
            }
            // the showcase: the poster as a sharp framed object on the right, on the clean page
            const ImageVariant &v = h.art->at(0);
            showcaseShown = images::hero::showcase(v.size.x, v.size.y);
            if (!showcaseShown.shown) {
                backdrop->set(nullptr, Vector2i(), ui::Backdrop::Art::Landscape);   // too small: the clean dark hero
                showcase->setVisibility(Visibility::Hidden);
                logHeroArt(h);
                return;
            }
            backdrop->setPlain();
            heroLight->show(FloatRect(showcaseShown.x, showcaseShown.y, showcaseShown.w, showcaseShown.h),
                            L::SHOWCASE_RADIUS, h.art->edges);
            if (showcaseTexture != v.texture) {
                showcaseImage->setTexture(v.texture.get(), true);
                showcaseTexture = v.texture;   // kept alive while it is shown
            }
            showcaseImage->setTextureRect(IntRect(0, 0, v.size.x, v.size.y));
            const float w = showcaseShown.w;
            const float hh = showcaseShown.h;
            showcase->setPosition(showcaseShown.x, showcaseShown.y);
            showcaseImage->setSize(w, hh);
            showcaseImage->setCornersRadius(L::SHOWCASE_RADIUS);
            showcaseFrame->setSize(w, hh);
            showcase->setVisibility(Visibility::Visible);
            logHeroArt(h);
        }

        // once per hero art change: why the hero looks the way it does (sizes - never a URL or a host)
        void logHeroArt(const HeroArt &h) {
            const void *id = h.art ? h.art->at(0).texture.get() : nullptr;
            std::string key = std::string(hero ? hero->id : "") + (h.backdropUrl.empty() ? "0" : "1")
                              + (h.backdropFailed ? "f" : "") + (h.backdropSet ? "l" : "") + (h.coverUrl.empty() ? "" : "c");
            if (id == heroArtLogged && key == heroArtKey) {
                return;
            }
            heroArtLogged = id;
            heroArtKey = key;
            if (!hero) {
                return;
            }
            // i18n-exempt-begin: log values
            const char *type = hero->type == ContentType::Series ? "series" : "movie";
            const bool detailsKnown = hero->type == ContentType::Series ? (bool) app.vod().seriesInfo(hero->seriesId)
                                                                        : (bool) app.vod().movieInfo(hero->id);
            const char *available = h.backdropUrl.empty() ? (detailsKnown ? "no" : "unknown (details pending)") : "yes";
            const char *usable = h.backdropUrl.empty() ? "-" : h.backdropFailed ? "no (failed to load)"
                                 : !h.backdropSet ? "loading" : h.plan.backdropUsable ? "yes" : "no (portrait or too small)";
            if (!h.art) {
                LOG_I("home", "hero art: %s, provider backdrop available %s, usable %s, detail cover %s - clean dark hero",
                      type, available, usable, h.coverUrl.empty() ? "none" : "loading / failed");
                return;
            }
            const ImageVariant &v = h.art->at(0);
            if (h.plan.show == images::hero::Show::Backdrop) {
                const ui::Backdrop::Shown &s = backdrop->shownArt();
                LOG_I("home", "hero art: %s, provider backdrop available %s, usable %s -> backdrop: source %dx%d, texture "
                              "%dx%d, drawn %.0fx%.0f (visible %.0fx%.0f, %.2fx), brightness tint %d shade %d", type,
                      available, usable, h.art->source.x, h.art->source.y, v.size.x, v.size.y, s.drawn.w, s.drawn.h,
                      s.inBox.w, s.inBox.h, s.scale, L::HERO_BACKDROP_TINT, L::HERO_BACKDROP_SHADE);
                return;
            }
            const char *which = h.plan.show == images::hero::Show::Cover ? "detail cover" : "list image";
            if (!showcaseShown.shown) {
                LOG_I("home", "hero art: %s, provider backdrop available %s, usable %s -> showcase %s: source %dx%d, "
                              "texture %dx%d under %.0f px - omitted, clean dark hero", type, available, usable, which,
                      h.art->source.x, h.art->source.y, v.size.x, v.size.y, images::hero::SHOWCASE_MIN_H);
                return;
            }
            LOG_I("home", "hero art: %s, provider backdrop available %s, usable %s -> showcase %s: source %dx%d, texture "
                          "%dx%d, drawn %.0fx%.0f at %.0f,%.0f (%.2fx, never enlarged)", type, available, usable, which,
                  h.art->source.x, h.art->source.y, v.size.x, v.size.y, showcaseShown.w, showcaseShown.h,
                  showcaseShown.x, showcaseShown.y, showcaseShown.scale);
            // i18n-exempt-end
        }

        // the hero's artwork, then the cards on screen in every rail (+ the next one): posters / logos
        void requestImages() {
            if (!app.settings().get().loadImages) {
                return;
            }
            std::vector<ImageRequest> req;
            heroBackdropWanted = false;
            if (hero) {
                HeroArt h = heroArt();
                heroBackdropWanted = h.plan.wantBackdrop;
                if (heroBackdropWanted) {
                    req.push_back({ImageKind::Backdrop, h.backdropUrl});
                }
                if (h.plan.wantCover) {
                    req.push_back({ImageKind::HeroPoster, h.coverUrl});
                }
                if (h.plan.wantPoster) {
                    req.push_back({ImageKind::HeroPoster, hero->icon});
                }
            }
            for (const Rail &r: rails) {
                int last = std::min((int) r.cards.size(), r.first + L::CARDS_VISIBLE + 1);
                for (int i = r.first; i < last; i++) {
                    const Card &c = r.cards[(size_t) i];
                    if (!c.image.empty()) {
                        req.push_back({c.live ? ImageKind::Logo : ImageKind::Poster, c.image});
                    }
                }
            }
            app.images().want(req);
        }

        // ------------------------------------------------------------------ actions
        void moveFocus(int d) {
            int n = zoneSize(zone);
            if (zone == NAV) {
                navIndex = std::min(std::max(navIndex + d, 0), n - 1);
            } else if (zone == HERO) {
                heroIndex = std::min(std::max(heroIndex + d, 0), n - 1);
            } else {
                Rail &r = rails[(size_t) (zone - RAIL)];
                r.index = std::min(std::max(r.index + d, 0), std::max(0, n - 1));
            }
        }

        void activate() {
            if (zone == NAV) {
                openNav(navIds[(size_t) navIndex]);
            } else if (zone == HERO) {
                activateHero(heroIds[(size_t) heroIndex]);
            } else {
                Rail &r = rails[(size_t) (zone - RAIL)];
                if (r.index >= (int) r.items.size()) {
                    return;
                }
                const RailItem &it = r.items[(size_t) r.index];
                switch (it.kind) {
                    case ItemKind::History:
                        if (r.kind == RailKind::Continue) {
                            resume(it.history);
                        } else {
                            openRecent(it.history);
                        }
                        return;
                    case ItemKind::Channel: {
                        // zapping goes through the favorite channels, like in Favorites
                        std::vector<int> list = app.session().live.favorites(app.library().favorites(ContentType::Live));
                        int at = 0;
                        for (size_t i = 0; i < list.size(); i++) {
                            if (list[i] == it.index) {
                                at = (int) i;
                            }
                        }
                        app.push(screens::makeLivePlayer(app, list.empty() ? std::vector<int>{it.index} : list, at, nullptr,
                                                         list.empty() ? livenav::Group()
                                                                      : livenav::Group::of(livenav::Group::Kind::Favorites)));
                        return;
                    }
                    case ItemKind::Movie:
                        app.push(screens::makeMovieDetail(app, app.vod().movies().items()[(size_t) it.index]));
                        return;
                    case ItemKind::Series:
                        app.push(screens::makeSeriesDetail(app, app.vod().series().items()[(size_t) it.index]));
                        return;
                }
            }
        }

        enum HeroAction {
            HERO_RESUME,
            HERO_DETAILS,
            HERO_LIVE,
            HERO_MOVIES,
            HERO_SERIES,
            HERO_SEARCH
        };

        void activateHero(int action) {
            switch (action) {
                case HERO_RESUME:
                    if (hero) {
                        resume(*hero);
                    }
                    return;
                case HERO_DETAILS:
                    if (hero) {
                        openRecent(*hero);
                    }
                    return;
                case HERO_LIVE:
                    openNav(NAV_LIVE);
                    return;
                case HERO_MOVIES:
                    openNav(NAV_MOVIES);
                    return;
                case HERO_SERIES:
                    openNav(NAV_SERIES);
                    return;
                default:
                    openNav(NAV_SEARCH);
                    return;
            }
        }

        void openNav(int item) {
            switch (item) {
                case NAV_HOME:
                    zone = HERO;
                    refresh();
                    return;
                case NAV_DISCOVER:
                    app.push(screens::makeDiscover(app));
                    return;
                case NAV_LIVE:
                    app.push(screens::makeLive(app));
                    return;
                case NAV_MOVIES:
                    app.push(screens::makeMovies(app));
                    return;
                case NAV_SERIES:
                    app.push(screens::makeSeries(app));
                    return;
                case NAV_LOCAL:
                    app.push(screens::makeLocalMedia(app));
                    return;
                case NAV_SEARCH:
                    app.push(screens::makeSearch(app));
                    return;
                case NAV_FAVORITES:
                    app.push(screens::makeFavorites(app));
                    return;
                case NAV_DOWNLOADS:
                    app.push(screens::makeDownloads(app));
                    return;
                case NAV_SOURCE:
                    app.push(screens::makeSourceSwitcher(app));
                    return;
                default:
                    app.push(screens::makeSettings(app));
                    return;
            }
        }

        static VodItem itemOf(const HistoryEntry &h) {
            VodItem it;
            it.type = h.type;
            it.id = h.id;
            it.extension = h.extension.empty() ? "mkv" : h.extension;
            it.title = h.name;
            it.image = h.icon;
            it.seriesId = h.seriesId;
            it.seriesName = h.seriesName;
            it.season = h.season;
            it.episode = h.episode;
            it.durationHint = h.duration;
            return it;
        }

        // Continue Watching / the hero's Resume: play at once from the saved position. An episode gets the same
        // context as one started in Series Detail (screens::playSeriesEpisode: the series' episodes, a downloaded
        // copy from the disk, offline the downloaded episodes; the player completes it when the catalog arrives).
        void resume(const HistoryEntry &h) {
            VodItem it = itemOf(h);
            offline::preferLocal(app.downloads(), it, iptv::libraryIdOf(app.session().profile));   // a downloaded copy plays from the disk
            if (h.type == ContentType::Series) {
                app.push(screens::playSeriesEpisode(app, it, true));
                return;
            }
            app.push(screens::makeVodPlayer(app, {it}, 0, true));
        }

        // hides the card at once (the next card moves into its place); progress, history and downloads stay
        void removeFromContinueWatching(const HistoryEntry &h) {
            if (!app.library().dismissFromContinueWatching(h.type, h.id)) {
                return;
            }
            app.saveLibrary();
            rebuildRows();
            refresh();
            requestImages();
            redraw();
            app.toast(tr("home.cw_removed"));
        }

        // the card disappears at once; only the history entry goes (progress, favorites, downloads stay). The focus
        // stays at the same place in the row: on the card that moved into it, or the new last one.
        void removeFromRecentlyWatched(const HistoryEntry &h) {
            if (!app.library().removeFromRecentlyWatched(h)) {
                return;
            }
            app.saveLibrary();
            rebuildRows();
            refresh();
            requestImages();
            redraw();
            app.toast(tr("home.recent_removed"));
        }

        void openRecent(const HistoryEntry &h) {
            switch (h.type) {
                case ContentType::Live: {
                    const auto &live = app.session().live;
                    for (int i = 0; i < (int) live.channels().size(); i++) {
                        if (live.channels()[(size_t) i].id == h.id) {
                            app.push(screens::makeLivePlayer(app, {i}, 0));
                            return;
                        }
                    }
                    app.toast(tr("live.channel_gone"), ToastKind::Error);
                    return;
                }
                case ContentType::Movie: {
                    const Movie *m = app.vod().movies().find(h.id);
                    if (m) {
                        app.push(screens::makeMovieDetail(app, *m));
                    } else {
                        Movie fallback;   // catalog not loaded yet: what the history knows is enough
                        fallback.streamId = h.id;
                        fallback.name = fallback.title = h.name;
                        fallback.icon = h.icon;
                        fallback.extension = h.extension;
                        app.push(screens::makeMovieDetail(app, fallback));
                    }
                    return;
                }
                default: {
                    const Series *s = app.vod().series().find(h.seriesId);
                    if (s) {
                        app.push(screens::makeSeriesDetail(app, *s));
                    } else {
                        Series fallback;
                        fallback.seriesId = h.seriesId;
                        fallback.name = fallback.title = h.seriesName;
                        fallback.cover = h.icon;
                        app.push(screens::makeSeriesDetail(app, fallback));
                    }
                    return;
                }
            }
        }

        // ------------------------------------------------------------------ focus and layout
        void refresh() {
            navIndex = std::min(navIndex, nav->itemCount() - 1);
            heroIndex = std::min(heroIndex, std::max(0, heroCount - 1));
            nav->setFocus(zone == NAV ? navIndex : -1);
            if (zone == NAV && navIndex >= nav->sectionCount()) {
                static const char *names[] = {"home.search", "home.favorites", "home.downloads", "home.settings",
                                              "home.switch_source"};
                const int name = navIndex - nav->sectionCount();
                if (name >= 0 && name < (int) (sizeof(names) / sizeof(names[0]))) {
                    nav->setIconCaption(tr(names[name]));
                }
            }
            for (int i = 0; i < heroCount; i++) {
                heroButtons[i]->setFocused(zone == HERO && i == heroIndex);
            }
            for (size_t ri = 0; ri < rails.size(); ri++) {
                Rail &r = rails[ri];
                bool active = zone == RAIL + (int) ri;
                // whole cards: the focused one is always among the four on screen
                int before = r.first;
                if (r.index < r.first) {
                    r.first = r.index;
                } else if (r.index >= r.first + L::CARDS_VISIBLE) {
                    r.first = r.index - L::CARDS_VISIBLE + 1;
                }
                if (r.first != before) {
                    imagesDue = true;   // other cards came on screen
                }
                r.layer->setPosition(theme::SAFE_X - (float) r.first * (L::CARD_W + L::CARD_GAP), r.y + L::RAIL_HEADING_H);
                if (r.more) {
                    // more cards to the right: after every move, rebuild and removal (refresh runs after each)
                    bool more = scroll::moreAfter(r.first, L::CARDS_VISIBLE, (int) r.items.size());
                    r.more->setVisibility(more ? Visibility::Visible : Visibility::Hidden);
                }
                for (int i = 0; i < (int) r.cards.size(); i++) {
                    Card &c = r.cards[(size_t) i];
                    bool f = active && i == r.index;
                    bool onScreen = i >= r.first && i < r.first + L::CARDS_VISIBLE;
                    c.root->setVisibility(onScreen ? Visibility::Visible : Visibility::Hidden);
                    focusCard(c, f);
                }
            }
            layoutPage();
            refreshHints();
            if (imagesDue) {
                imagesDue = false;
                requestImages();
            }
        }

        // focused: a raised neutral surface, the accent ring around the card, the artwork at full brightness and
        // brighter text. Nothing is scaled: the poster stays at its texture's size (sharp).
        static void focusCard(Card &c, bool f) {
            // no box at rest: artwork and text on the page; focused: the tinted surface with the accent ring
            c.ring->setVisibility(f ? Visibility::Visible : Visibility::Hidden);
            if (c.poster) {
                c.poster->setDimmed(!f);
            }
            c.focused = f;
            c.title->setColor(f ? theme::textStrong() : theme::textPrimary());
            c.meta->setColor(f ? theme::textPrimary() : theme::textSecondary());
            c.detail->setColor(f ? theme::textSecondary() : theme::textMuted());
        }

        // the page scrolls so that the focused rail is completely above the hint bar
        void layoutPage() {
            float target = 0;
            if (zone >= RAIL) {
                const Rail &r = rails[(size_t) (zone - RAIL)];
                target = std::max(0.0f, r.y + L::RAIL_HEADING_H + L::CARD_H - L::VIEW_BOTTOM);
            }
            if ((zone >= RAIL) != heroCompact) {
                heroCompact = zone >= RAIL;
                layoutHeroText();
            }
            scrollTarget = target;
            if (!ui::smoothScrolling()) {
                scrollPos = target;
            }
            page->setPosition(0, -std::round(scrollPos));
            // once the page moves, the navigation sits on a solid band (rails slide under it)
            bool scrolled = target > 0;
            topSolid->setVisibility(scrolled ? Visibility::Visible : Visibility::Hidden);
            topFade->setVisibility(scrolled ? Visibility::Visible : Visibility::Hidden);
        }

        void refreshHints() {
            screens::Hints h;
            bool cw = zone >= RAIL && rails[(size_t) (zone - RAIL)].kind == RailKind::Continue;
            bool recent = zone >= RAIL && rails[(size_t) (zone - RAIL)].kind == RailKind::Recent
                          && !rails[(size_t) (zone - RAIL)].items.empty();
            bool resumeAction = cw || (zone == HERO && hero && heroIndex == 0);
            h.push_back({A::Confirm, tr(resumeAction ? "common.resume" : "common.open")});
            if (cw) {
                const Rail &r = rails[(size_t) (zone - RAIL)];
                if (r.index < (int) r.items.size() && r.items[(size_t) r.index].kind == ItemKind::History
                    && r.items[(size_t) r.index].history.type != ContentType::Live) {
                    h.push_back({A::OpenDetails, tr("home.hero_details")});
                }
                h.push_back({A::Remove, tr("home.cw_remove")});
            } else if (recent) {
                h.push_back({A::Remove, tr("home.recent_remove")});   // DS4 Square / keyboard Del (input_actions)
            }
            h.push_back({A::Search, tr("home.search")});
            h.push_back({A::Options, tr("home.settings")});
            h.push_back({A::Back, tr(zone == HERO ? "common.exit" : "common.back")});
            hints->setHints(h);
        }

        static const int HERO_BUTTONS = 3;

        bool playlist = false;
        RectangleShape *page;
        RectangleShape *topSolid = nullptr;
        RectangleShape *topFade = nullptr;
        ui::TopNav *nav;
        std::vector<int> navIds;
        ui::Backdrop *backdrop;
        ui::Label *heroEyebrow = nullptr;     // "Continue watching" / "Up next" in the accent
        ui::Label *heroTitle = nullptr;
        ui::Label *heroSubtitle = nullptr;
        ui::Label *heroTime = nullptr;        // "3:37 / 47:15" over the bar
        ui::Label *heroLeft = nullptr;        // "44 min left" at the bar's right end
        ui::Label *heroMeta = nullptr;
        ui::AmbientLight *heroLight = nullptr;
        ui::Label *heroPlot = nullptr;
        bool heroCompact = false;   // a rail has the focus: no synopsis
        ui::ProgressBar *heroBar = nullptr;
        ui::Button *heroButtons[HERO_BUTTONS] = {nullptr, nullptr, nullptr};
        std::vector<int> heroIds;
        int heroCount = 0;
        HistoryEntry heroEntry;
        const HistoryEntry *hero = nullptr;
        std::string heroInfoRequested;   // "m<id>" / "s<id>" whose detail info Home asked for
        bool heroBackdropWanted = false; // the last request asked for the backdrop (else the hero poster)
        const void *heroArtLogged = nullptr;
        std::string heroArtKey;           // what the last hero art log line described
        RectangleShape *showcase = nullptr;        // the showcase poster: shadow, image, frame
        RectangleShape *showcaseImage = nullptr;
        RectangleShape *showcaseFrame = nullptr;
        std::shared_ptr<c2d::Texture> showcaseTexture;
        images::hero::Showcase showcaseShown;
        std::vector<Rail> rails;
        size_t favoritesTotal = 0;
        bool imagesDue = false;
        ui::HintBar *hints;
        int zone = HERO;
        int navIndex = 0;
        int heroIndex = 0;
        float scrollPos = 0;
        float scrollTarget = 0;
        double lastTick = -1;
        unsigned liveGen = 0;
        unsigned vodGen = 0;
        unsigned imageGen = 0;
        unsigned libraryGen = 0;
        unsigned downloadsGen = (unsigned) -1;
        double lastDownloadsRefresh = -10;
    };

    class SectionScreen : public Screen {
    public:
        SectionScreen(App &a, const std::string &title, const std::string &message) : Screen(a) {
            ui::background(this);
            screens::header(this, title);
            auto *m = ui::label(this, message, theme::BODY, 0, 480, ui::Weight::Regular, theme::textSecondary());
            m->setAlign(ui::Align::Center, theme::SCREEN_W);
            m->setMaxWidth(1200);
            m->setMaxLines(3);
            screens::hintBar(this, {{A::Back, tr("common.back")}});
        }

        const char *name() const override { return "section"; }

        void handleInput(const InputEvent &e) override {
            if (e.button == PadButton::Circle || e.button == PadButton::Cross) {
                app.pop();
            }
        }
    };
}

namespace screens {
    Screen *makeHome(App &app) {
        return new HomeScreen(app);
    }

    Screen *makeSection(App &app, const std::string &title, const std::string &message) {
        return new SectionScreen(app, title, message);
    }
}
