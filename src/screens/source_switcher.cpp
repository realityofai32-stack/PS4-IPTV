// NG28-FIX1: the source selector (screens::makeSourceSwitcher), opened from the source chip in Home's navigation.
//
//                                                  ┌──────────────────────────────────────┐
//                                                  │ Switch source                        │
//                                                  │ Favorites and history stay with each │
//                                                  │ (E)  Ev                            ✓ │
//                                                  │      Xtream · tv.example.com         │
//                                                  │ (S)  Stremio                         │
//                                                  │      Stremio · Signed in as …        │
//                                                  │ (⚙)  Manage sources                  │
//                                                  └──────────────────────────────────────┘
//
// A narrow glass sheet over Home (Home stays below it, nothing reloads while it is open). The list is
// app/source_switch.h: every saved source the user opens, the Stremio account as ONE source, never its add-ons.
// X on the active source closes the sheet; on another one it becomes the active source and opens through the
// connect screen (the previous session's late answers are ignored, its requests cancelled), which offers to go back
// to this one if it cannot be opened. The last row opens Settings > Sources (add, edit, delete).

#include "common.h"
#include "../app/source_switch.h"
#include "../platform/log.h"

using namespace c2d;

namespace {

    const float SHEET_W = 780;
    const float PAD = 56;
    const float ROW_H = 112;
    const float LIST_Y = 210;
    const float MARK = 52;

    class SourceSwitcher : public Screen, public ui::ListView::Adapter {
    public:
        explicit SourceSwitcher(App &a) : Screen(a, true) {
            load();
            const float x = theme::SCREEN_W - SHEET_W;
            ui::fade(this, FloatRect(x - layout::player::OPTIONS_EDGE_W, 0, layout::player::OPTIONS_EDGE_W,
                                     theme::SCREEN_H), theme::panel(), ui::Edge::Right);
            auto *sheet = ui::box(this, FloatRect(x, 0, SHEET_W, theme::SCREEN_H), theme::panel(), 0);
            const float w = SHEET_W - PAD - theme::SAFE_X;
            auto *heading = ui::label(sheet, tr("switch.title"), theme::TITLE, PAD, theme::SAFE_Y, ui::Weight::SemiBold);
            heading->setMaxWidth(w);
            auto *note = ui::label(sheet, tr("switch.note"), theme::LABEL, PAD, theme::SAFE_Y + 66,
                                   ui::Weight::Regular, theme::textSecondary());
            note->setMaxWidth(w);
            note->setMaxLines(2);
            list = new ui::ListView(FloatRect(PAD - 20, LIST_Y, w + 20 + ui::ScrollBar::WIDTH + ui::ScrollBar::GAP,
                                              layout::CONTENT_BOTTOM - LIST_Y), ROW_H, 4, this);
            sheet->add(list);
            auto *hints = new ui::HintBar();
            hints->setOwner(this);
            hints->setSize(w, layout::HINTS_H);
            hints->setPosition(PAD, layout::HINTS_Y);
            hints->setHints({{A::Confirm, tr("common.select")}, {A::Back, tr("common.back")}});
            sheet->add(hints);
            list->setFocused(true);
            list->setSelected(sourceswitch::activeIndex(entries));
        }

        const char *name() const override { return "source-switcher"; }

        int count() override { return (int) entries.size() + 1; }   // + Manage sources

        C2DObject *createRow(float w, float h) override {
            Row r;
            r.bg = new ui::RowFrame(w, h, 20);
            r.mark = new CircleShape(MARK / 2);
            r.mark->setPointCount(36);
            r.mark->setPosition(20, std::round((h - MARK) / 2));
            r.bg->add(r.mark);
            r.letters = ui::label(r.mark, "", 20, 0, ui::Label::centerOffset(20, MARK), ui::Weight::SemiBold,
                                  theme::textStrong());
            r.letters->setAlign(ui::Align::Center, MARK);
            r.gear = new ui::Pictogram(ui::Pict::Settings, 26, theme::textSecondary());
            r.gear->setPosition(std::round((MARK - 26) / 2), std::round((MARK - 26) / 2));
            r.mark->add(r.gear);
            const float tx = 20 + MARK + 24;
            r.title = ui::label(r.bg, "", theme::BODY, tx, 20, ui::Weight::SemiBold);
            r.title->setMaxWidth(w - tx - 70);
            r.detail = ui::label(r.bg, "", theme::LABEL, tx, 62, ui::Weight::Regular, theme::textSecondary());
            r.detail->setMaxWidth(w - tx - 30);
            r.check = ui::label(r.bg, "", theme::BODY, 0, 20, ui::Weight::SemiBold, theme::accentText());
            r.check->setAlign(ui::Align::Right, w - 24);
            rows.push_back(r);
            return r.bg;
        }

        void bindRow(C2DObject *obj, int i, bool, bool focused) override {
            for (auto &r: rows) {
                if (r.bg != obj) {
                    continue;
                }
                const bool manage = i >= (int) entries.size();
                r.gear->setVisibility(manage ? Visibility::Visible : Visibility::Hidden);
                r.letters->setVisibility(manage ? Visibility::Hidden : Visibility::Visible);
                if (manage) {
                    r.title->setText(tr("switch.manage"));
                    r.detail->setText(tr("switch.manage_detail"));
                    r.check->setText("");
                    r.mark->setFillColor(theme::none());
                    r.mark->setOutlineThickness(theme::EDGE);
                    r.mark->setOutlineColor(theme::divider());
                    r.gear->setColor(focused ? theme::textStrong() : theme::textSecondary());
                } else {
                    const sourceswitch::Entry &e = entries[(size_t) i];
                    r.letters->setText(sourceswitch::initials(e.name));
                    r.title->setText(e.name);
                    r.detail->setText(detailOf(e));
                    r.check->setText(e.active ? "\xE2\x9C\x93" : "");
                    r.mark->setFillColor(e.active ? theme::accentMuted() : theme::surface());
                    r.mark->setOutlineThickness(e.active ? theme::FOCUS_RING : theme::EDGE);
                    r.mark->setOutlineColor(e.active ? theme::accent() : theme::divider());
                }
                r.title->setColor(focused ? theme::textStrong() : theme::textPrimary());
                r.bg->setState(focused, !manage && entries[(size_t) i].active);
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Up:
                case PadButton::Down:
                    list->moveSelection(e.button == PadButton::Up ? -1 : 1);
                    break;
                case PadButton::Cross:
                    if (!e.repeat) {
                        choose(list->selected());
                    }
                    return;
                case PadButton::Circle:
                    if (!e.repeat) {
                        app.pop();
                    }
                    return;
                default:
                    return;
            }
            redraw();
        }

    private:
        struct Row {
            ui::RowFrame *bg;
            CircleShape *mark;
            ui::Label *letters, *title, *detail, *check;
            ui::Pictogram *gear;
        };

        void load() {
            const iptv::Profile *active = app.profiles().active();
            activeId = active ? active->id : "";
            entries = sourceswitch::entries(app.profiles().profiles(), activeId);
        }

        // the kind of source; the Stremio source: the account and its add-ons in one (no account name: it may be an
        // e-mail address, and the sheet is shown on a TV)
        static std::string detailOf(const sourceswitch::Entry &e) {
            if (e.stremio) {
                return tr(e.signedIn ? "switch.stremio_account" : "switch.stremio_console");
            }
            return screens::sourceTypeName(e.type);
        }

        void choose(int i) {
            if (i >= (int) entries.size()) {
                app.replaceAll(screens::makeProfiles(app));   // add, edit or delete sources
                return;
            }
            const std::string id = entries[(size_t) i].id;
            switch (sourceswitch::choose(entries, activeId, id)) {
                case sourceswitch::Action::Stay:
                    app.pop();
                    return;
                case sourceswitch::Action::Gone:
                    break;
                case sourceswitch::Action::Switch: {
                    const iptv::Profile *p = app.profiles().find(id);
                    if (!p || !sourceswitch::listed(*p)) {
                        break;   // deleted or changed meanwhile: the list is read again
                    }
                    LOG_I("source", "switching the active source from Home (%s)", iptv::sourceTypeKey(p->type));
                    const iptv::Profile next = *p;
                    const std::string previous = activeId;
                    app.profiles().setActive(next.id);
                    app.profiles().save();
                    app.replaceAll(screens::makeConnect(app, next, previous));
                    return;
                }
            }
            load();
            list->reload();
            list->setSelected(std::min(list->selected(), count() - 1));
            redraw();
        }

        std::vector<sourceswitch::Entry> entries;
        std::string activeId;
        ui::ListView *list = nullptr;
        std::vector<Row> rows;
    };
}

namespace screens {
    Screen *makeSourceSwitcher(App &app) {
        return new SourceSwitcher(app);
    }
}
