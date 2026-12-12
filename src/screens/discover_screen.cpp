// SPDX-License-Identifier: GPL-3.0-or-later
// Discover: whole shelves of large posters and one quiet line about the focused title. Provider data and the user's
// favorites only (app/discovery.h) - nothing is ranked or invented. Up / Down glide between shelves, Left / Right
// along one; the next shelf's top and each shelf's last poster run off the screen, so no counters or previews are
// needed. Three recycled shelves of eight posters (layout::discover), images from the bounded LRU.
#include <algorithm>
#include <cmath>
#include "common.h"
#include "../app/discovery.h"
#include "../core/format.h"

using namespace c2d;
using namespace iptv;

namespace {
    namespace D = layout::discover;
    using discovery::Row;

    struct Shelf {
        RectangleShape *root;
        ui::Label *heading;
        // a poster moves by its cell: PosterView::setFocused shifts the poster itself to grow around its centre, so
        // its own position must not be set again
        std::vector<RectangleShape *> cells;
        std::vector<ui::PosterView *> posters;
    };

    class DiscoverScreen final : public Screen {
    public:
        explicit DiscoverScreen(App &a) : Screen(a) {
            ui::background(this);
            screens::breadcrumb(this, screens::Section::Discover);   // the page's name stays small: the focused title leads
            title = ui::label(this, "", theme::DISPLAY, theme::SAFE_X, D::TITLE_Y, ui::Weight::SemiBold,
                              theme::textStrong());
            title->setMaxWidth(theme::CONTENT_W);
            meta = ui::label(this, "", theme::BODY, theme::SAFE_X, D::META_Y, ui::Weight::Regular,
                             theme::textSecondary());
            meta->setMaxWidth(theme::CONTENT_W);
            // the panel reaches the right screen edge: a shelf's next poster shows there
            const float left = theme::SAFE_X - D::PANEL_BLEED;
            panel = new ui::ClipPanel(FloatRect(left, D::PANEL_Y, theme::SCREEN_W - left, D::PANEL_BOTTOM - D::PANEL_Y));
            add(panel);
            for (int i = 0; i < D::SHELVES; i++) {
                Shelf s;
                s.root = new RectangleShape(FloatRect(0, 0, panel->getSize().x, D::SHELF_PITCH));
                s.root->setFillColor(theme::none());
                panel->add(s.root);
                s.heading = ui::label(s.root, "", theme::BODY, D::PANEL_BLEED, 4, ui::Weight::SemiBold,
                                      theme::textStrong());
                s.heading->setMaxWidth(theme::CONTENT_W);
                for (int p = 0; p < D::SLOTS; p++) {
                    auto *cell = new RectangleShape(FloatRect(0, D::POSTER_TOP, D::POSTER_W, D::POSTER_H));
                    cell->setFillColor(theme::none());
                    s.root->add(cell);
                    s.cells.push_back(cell);
                    auto *poster = new ui::PosterView(FloatRect(0, 0, D::POSTER_W, D::POSTER_H), theme::BODY);
                    poster->setFocusScale(1.04f);
                    cell->add(poster);
                    s.posters.push_back(poster);
                }
                shelves.push_back(s);
            }
            screens::bottomFade(this);   // the next shelf melts into the hint area
            empty = new ui::EmptyState(FloatRect(theme::SAFE_X, 270, theme::CONTENT_W, 450));
            add(empty);
            spinner = new ui::Spinner(40);
            spinner->setPosition(theme::SAFE_X, 330);
            add(spinner);
            screens::hintBar(this, {{A::Confirm, tr("browse.details")}, {A::Back, tr("common.back")}});
            if (app.session().profile.hasVod()) {
                app.vod().openMovies(app.session().profile);
                app.vod().openSeries(app.session().profile);
            }
            rebuild();
        }

        const char *name() const override { return "discover"; }

        void onEnter() override { requestImages(); }

        void onResume() override {
            rebuild();
        }

        void onPause() override { app.images().want(std::vector<ImageRequest>()); }

        bool animating() const override { return loading || moving(); }

        void tick(double now) override {
            if (vodGeneration != app.vod().generation() || libraryGeneration != app.library().generation()) {
                rebuild();
            }
            if (imageGeneration != app.images().generation()) {
                imageGeneration = app.images().generation();
                place();
                redraw();
            }
            if (moving()) {
                const double dt = lastTick > 0 ? now - lastTick : 0.016;
                across.step((float) active().first, dt);
                down.step((float) focusRow, dt);
                place();
                redraw();
            }
            lastTick = now;
            if (loading && spinner->tick(now)) {
                redraw();
            }
        }

        void handleInput(const InputEvent &e) override {
            if (e.button == PadButton::Circle && !e.repeat) {
                app.pop();
                return;
            }
            if (rows.empty()) {
                return;
            }
            if (e.button == PadButton::Up || e.button == PadButton::Down) {
                const int at = focusRow + (e.button == PadButton::Up ? -1 : 1);
                if (at >= 0 && at < (int) rows.size()) {
                    focusRow = at;
                    across.snap((float) active().first);   // a shelf keeps its own place
                    if (!ui::smoothScrolling()) {
                        down.snap((float) focusRow);
                    }
                    refresh();
                }
                return;
            }
            Row &r = active();
            const int dx = e.button == PadButton::Left ? -1 : e.button == PadButton::Right ? 1
                           : e.button == PadButton::L2 ? -D::COLUMNS : e.button == PadButton::R2 ? D::COLUMNS : 0;
            if (dx != 0) {
                r.focus = std::max(0, std::min((int) r.items.size() - 1, r.focus + dx));
                r.first = scroll::firstVisible(r.focus, r.first, D::COLUMNS, (int) r.items.size(), 1);
                if (!ui::smoothScrolling() || std::abs(dx) > 1) {
                    across.snap((float) r.first);
                }
                refresh();
                return;
            }
            if (e.button == PadButton::Cross && !e.repeat) {
                const size_t i = (size_t) r.items[(size_t) r.focus];
                app.push(r.series ? screens::makeSeriesDetail(app, app.vod().series().items()[i])
                                  : screens::makeMovieDetail(app, app.vod().movies().items()[i]));
            }
        }

    private:
        Row &active() { return rows[(size_t) focusRow]; }

        const Row &active() const { return rows[(size_t) focusRow]; }

        bool moving() const {
            return !rows.empty() && (!across.settled((float) active().first) || !down.settled((float) focusRow));
        }

        std::string heading(const Row &r) const {
            switch (r.kind) {
                case discovery::Kind::Favorites:
                    return tr(r.series ? "discover.favorite_series" : "discover.favorite_movies");
                case discovery::Kind::Recent:
                    return tr(r.series ? "discover.recent_series" : "discover.recent_movies");
                case discovery::Kind::Explore:
                    return tr(r.series ? "discover.explore_series" : "discover.explore_movies");
                default:
                    return r.title;
            }
        }

        std::string identity(const Row &r, int i) const {
            return r.series ? app.vod().series().items()[(size_t) i].seriesId
                            : app.vod().movies().items()[(size_t) i].streamId;
        }

        std::string image(const Row &r, int i) const {
            return r.series ? app.vod().series().items()[(size_t) i].cover : app.vod().movies().items()[(size_t) i].icon;
        }

        std::string nameOf(const Row &r, int i) const {
            if (r.series) {
                const auto &v = app.vod().series().items()[(size_t) i];
                return discovery::displayTitle(v.title.empty() ? v.name : v.title, tr("discover.untitled"));
            }
            const auto &v = app.vod().movies().items()[(size_t) i];
            return discovery::displayTitle(v.title.empty() ? v.name : v.title, tr("discover.untitled"));
        }

        void rebuild() {
            const std::string key = rows.empty() ? "" : active().key;
            const std::vector<Row> previous = rows;
            rows = discovery::build(app.vod().movies(), app.vod().series(),
                                    app.library().favorites(ContentType::Movie),
                                    app.library().favorites(ContentType::Series), app.session().profile.isAddon());
            focusRow = 0;
            for (size_t n = 0; n < rows.size(); n++) {
                Row &r = rows[n];
                for (const Row &old: previous) {
                    if (r.key != old.key) {
                        continue;
                    }
                    r.focus = std::min(old.focus, (int) r.items.size() - 1);
                    for (size_t j = 0; j < r.items.size(); j++) {
                        if (identity(r, r.items[j]) == old.focusedId) {
                            r.focus = (int) j;
                        }
                    }
                    r.first = scroll::firstVisible(r.focus, old.first, D::COLUMNS, (int) r.items.size(), 1);
                }
                if (r.key == key) {
                    focusRow = (int) n;
                }
            }
            vodGeneration = app.vod().generation();
            libraryGeneration = app.library().generation();
            if (!rows.empty()) {
                across.snap((float) active().first);
                down.snap((float) focusRow);
            }
            refresh();
        }

        // after a focus or content change: the text, the shelves and the wanted images
        void refresh() {
            const bool has = !rows.empty();
            auto pending = [](CatalogStatus s) { return s == CatalogStatus::Loading || s == CatalogStatus::NotLoaded; };
            loading = !has && (pending(app.vod().movieStatus().status) || pending(app.vod().seriesStatus().status));
            for (C2DObject *o: std::vector<C2DObject *>{title, meta, panel}) {
                o->setVisibility(has ? Visibility::Visible : Visibility::Hidden);
            }
            spinner->setVisibility(loading ? Visibility::Visible : Visibility::Hidden);
            empty->set(has ? "" : loading ? tr("common.loading") : tr("discover.empty"),
                       has || loading ? "" : tr("discover.empty_help"));
            if (has) {
                Row &r = active();
                const int i = r.items[(size_t) r.focus];
                r.focusedId = identity(r, i);
                title->setText(nameOf(r, i));
                const int year = r.series ? app.vod().series().items()[(size_t) i].year
                                          : app.vod().movies().items()[(size_t) i].year;
                const float rating = r.series ? app.vod().series().items()[(size_t) i].rating
                                              : app.vod().movies().items()[(size_t) i].rating;
                std::string text = year >= 1800 && year <= 3000 ? std::to_string(year) : "";
                if (rating > 0 && rating <= 10) {
                    text += (text.empty() ? "" : "   ·   ") + fmt::rating(rating);
                }
                meta->setText(text);
                place();
            }
            requestImages();
            redraw();
        }

        void place() {
            if (rows.empty()) {
                return;
            }
            const int top = (int) std::floor(down.pos);
            for (size_t n = 0; n < shelves.size(); n++) {
                Shelf &s = shelves[n];
                const int at = top + (int) n;
                const bool shown = at >= 0 && at < (int) rows.size();
                s.root->setVisibility(shown ? Visibility::Visible : Visibility::Hidden);
                if (!shown) {
                    continue;
                }
                const Row &r = rows[(size_t) at];
                const bool current = at == focusRow;
                s.root->setPosition(0, ((float) at - down.pos) * D::SHELF_PITCH);
                s.heading->setText(heading(r));
                s.heading->setColor(current ? theme::textStrong() : theme::textMuted());
                const float pos = current ? across.pos : (float) r.first;
                const int start = (int) std::floor(pos);
                for (size_t p = 0; p < s.posters.size(); p++) {
                    ui::PosterView *poster = s.posters[p];
                    const int item = start + (int) p;
                    const bool visible = item >= 0 && item < (int) r.items.size();
                    s.cells[p]->setVisibility(visible ? Visibility::Visible : Visibility::Hidden);
                    if (!visible) {
                        continue;
                    }
                    s.cells[p]->setPosition(D::PANEL_BLEED + ((float) item - pos) * (D::POSTER_W + D::GAP), D::POSTER_TOP);
                    const int index = r.items[(size_t) item];
                    const std::string url = image(r, index);
                    auto art = url.empty() ? nullptr : app.images().get(ImageKind::HeroPoster, url);
                    poster->set(nameOf(r, index), art ? art->at(0).texture : nullptr,
                                art ? art->at(0).size : Vector2i());
                    poster->setDimmed(!current);
                    poster->setFocused(current && item == r.focus);
                }
            }
        }

        // nearest first: the focused title, its shelf, the shelf below (its top is on screen), the one above
        void requestImages() {
            std::vector<ImageRequest> req;
            if (app.settings().get().loadImages && !rows.empty()) {
                auto add = [&](int row, int item) {
                    if (row < 0 || row >= (int) rows.size() || item < 0
                        || item >= (int) rows[(size_t) row].items.size()) {
                        return;
                    }
                    const std::string url = image(rows[(size_t) row], rows[(size_t) row].items[(size_t) item]);
                    if (!url.empty()) {
                        req.push_back({ImageKind::HeroPoster, url});
                    }
                };
                add(focusRow, active().focus);
                for (int row: {focusRow, focusRow + 1, focusRow - 1}) {
                    if (row < 0 || row >= (int) rows.size()) {
                        continue;
                    }
                    const int first = rows[(size_t) row].first;
                    for (int i = first - (row == focusRow ? 1 : 0); i <= first + D::COLUMNS; i++) {
                        add(row, i);
                    }
                }
            }
            app.images().want(req);
        }

        ui::Label *title;
        ui::Label *meta;
        ui::ClipPanel *panel;
        ui::EmptyState *empty;
        ui::Spinner *spinner;
        std::vector<Shelf> shelves;
        std::vector<Row> rows;
        int focusRow = 0;
        scroll::Smooth across;   // the active shelf's first poster
        scroll::Smooth down;     // the shelf at the top of the panel
        bool loading = false;
        unsigned vodGeneration = 0, libraryGeneration = 0, imageGeneration = 0;
        double lastTick = 0;
    };
}

Screen *screens::makeDiscover(App &app) {
    return new DiscoverScreen(app);
}
