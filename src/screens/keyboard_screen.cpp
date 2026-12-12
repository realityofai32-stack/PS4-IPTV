// Modal on-screen keyboard (custom; SceImeDialog is not used).

#include "common.h"
#include "../ui/keyboard_model.h"

using namespace c2d;

namespace {

    const float PANEL_W = 1440;
    const float PANEL_H = 820;
    const float KEY_UNIT = 100;
    const float KEY_GAP = 10;
    const float KEY_H = 74;

    class KeyboardScreen : public Screen {

    public:

        KeyboardScreen(App &a, const std::string &title, const std::string &initial, bool isPassword,
                       std::function<void(const std::string &)> done)
                : Screen(a, true), model(initial, 512), password(isPassword), onDone(std::move(done)) {
            float px = (theme::SCREEN_W - PANEL_W) / 2;
            float py = (theme::SCREEN_H - PANEL_H) / 2 - 20;
            auto *panel = ui::box(this, FloatRect(px, py, PANEL_W, PANEL_H), theme::surface(), 24);
            ui::label(panel, title, theme::HEADING, 60, 40, ui::Weight::SemiBold);

            auto *field = ui::box(panel, FloatRect(60, 104, PANEL_W - 120, 84), theme::background(), theme::RADIUS_SMALL);
            field->setOutlineColor(theme::accent());
            field->setOutlineThickness(2);
            preview = ui::label(field, "", theme::HEADING, 24, ui::Label::centerOffset(theme::HEADING, 84));
            preview->setMaxWidth(PANEL_W - 120 - 48);

            float gridW = KeyboardModel::COLUMNS * KEY_UNIT + (KeyboardModel::COLUMNS - 1) * KEY_GAP;
            float gx = (PANEL_W - gridW) / 2;
            float gy = 220;
            const auto &rows = model.rows();
            for (int r = 0; r < (int) rows.size(); r++) {
                std::vector<KeyView> line;
                for (int c = 0; c < (int) rows[(size_t) r].size(); c++) {
                    const Key &k = rows[(size_t) r][(size_t) c];
                    float x = gx + (float) model.keyStart(r, c) * (KEY_UNIT + KEY_GAP);
                    float w = (float) k.span * KEY_UNIT + (float) (k.span - 1) * KEY_GAP;
                    KeyView v;
                    v.bg = ui::box(panel, FloatRect(x, gy + (float) r * (KEY_H + KEY_GAP), w, KEY_H),
                                   theme::surfaceElevated(), 12);
                    bool special = k.action != KeyAction::Char;
                    v.label = ui::label(v.bg, "", special ? theme::LABEL : theme::HEADING, 0,
                                        ui::Label::centerOffset(special ? theme::LABEL : theme::HEADING, KEY_H),
                                        ui::Weight::SemiBold);
                    v.label->setAlign(ui::Align::Center, w);
                    if (special) {
                        // translated key names ("BÜYÜK HARF") may be longer than the English ones
                        v.label->setText(model.label(k));
                        if (v.label->width() > w - 16) {
                            v.label->setCharSize(theme::CAPTION - 2);
                            v.label->setPosition(0, ui::Label::centerOffset(theme::CAPTION - 2, KEY_H));
                        }
                        v.label->setMaxWidth(w - 12);
                    }
                    line.push_back(v);
                }
                keys.push_back(line);
            }
            screens::hintBar(this, {{A::Type, tr("keyboard.hint_type")},
                                    {A::TextBackspace, tr("keyboard.hint_backspace")},
                                    {A::TextSpace, tr("keyboard.hint_space")}, {A::TextShift, tr("keyboard.hint_shift")},
                                    {A::TextDone, tr("keyboard.hint_done")}, {A::Back, tr("common.cancel")}});
            refresh();
        }

        const char *name() const override { return "keyboard"; }

        // physical keyboard: types into the field; Enter confirms, Escape cancels, arrows move the on-screen focus
        bool handleKey(const kbd::Event &k) override {
            switch (model.applyKey(k)) {
                case KeyboardModel::KeyResult::Ok:
                    finish(true);
                    return true;
                case KeyboardModel::KeyResult::Cancel:
                    finish(false);
                    return true;
                case KeyboardModel::KeyResult::Unhandled:
                    return false;
                default:
                    refresh();
                    return true;
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Up:
                    model.move(0, -1);
                    break;
                case PadButton::Down:
                    model.move(0, 1);
                    break;
                case PadButton::Left:
                    model.move(-1, 0);
                    break;
                case PadButton::Right:
                    model.move(1, 0);
                    break;
                case PadButton::Cross:
                    if (e.repeat) {
                        return;
                    }
                    switch (model.press()) {
                        case KeyboardModel::Result::Ok:
                            finish(true);
                            return;
                        case KeyboardModel::Result::Cancel:
                            finish(false);
                            return;
                        default:
                            break;
                    }
                    break;
                case PadButton::Square:
                    model.backspace();
                    break;
                case PadButton::Triangle:
                    model.space();
                    break;
                case PadButton::L2:
                    if (!e.repeat) {
                        model.toggleShift();
                    }
                    break;
                case PadButton::R2:
                case PadButton::Options:
                    if (!e.repeat) {
                        finish(true);
                    }
                    return;
                case PadButton::Circle:
                    finish(false);
                    return;
                default:
                    return;
            }
            refresh();
        }

    private:

        struct KeyView {
            RectangleShape *bg;
            ui::Label *label;
        };

        void finish(bool ok) {
            // pop first: if the callback opens another screen, it must land above the caller
            app.pop();
            if (ok && onDone) {
                onDone(model.text());
            }
        }

        void refresh() {
            std::string shown = password ? screens::mask(model.text()) : model.text();
            preview->setText(shown + "|");
            const auto &rows = model.rows();
            for (int r = 0; r < (int) rows.size(); r++) {
                for (int c = 0; c < (int) rows[(size_t) r].size(); c++) {
                    const Key &k = rows[(size_t) r][(size_t) c];
                    KeyView &v = keys[(size_t) r][(size_t) c];
                    bool focused = r == model.focusRow() && c == model.focusCol();
                    bool active = k.action == KeyAction::Shift && model.shift();
                    v.label->setText(model.label(k));
                    Color bg = focused ? theme::accent() : active ? theme::accentMuted()
                                                                  : k.action == KeyAction::Ok ? theme::accentMuted()
                                                                  : k.action == KeyAction::Char ? theme::surfaceElevated()
                                                                  : theme::cardHover();
                    v.bg->setFillColor(bg);
                    v.bg->setOutlineThickness(0);
                    v.label->setColor(focused ? theme::onAccent() : theme::textPrimary());
                }
            }
        }

        KeyboardModel model;
        bool password;
        std::function<void(const std::string &)> onDone;
        ui::Label *preview = nullptr;
        std::vector<std::vector<KeyView>> keys;
    };

    class DialogScreen : public Screen {

    public:

        DialogScreen(App &a, const std::string &title, const std::string &message,
                     const std::vector<std::string> &buttons, std::function<void(int)> choice, bool destructive)
                : Screen(a, true), onChoice(std::move(choice)) {
            const float w = 980;
            auto *msg = new ui::Label(message, theme::BODY, ui::Weight::Regular, theme::textSecondary());
            msg->setMaxWidth(w - 120);
            msg->setMaxLines(8);
            float msgH = message.empty() ? 0 : msg->height();
            const float bh = layout::home::BUTTON_H;
            float h = 120 + msgH + 40 + bh + 56;
            auto *panel = ui::box(this, FloatRect((theme::SCREEN_W - w) / 2, (theme::SCREEN_H - h) / 2, w, h),
                                  theme::card(), theme::RADIUS_LARGE);
            ui::label(panel, title, theme::HEADING, 60, 48, ui::Weight::SemiBold);
            msg->setPosition(60, 112);
            panel->add(msg);
            const float gap = layout::detail::BUTTON_GAP;
            const float room = (w - 120 - gap * (float) (buttons.size() - 1)) / (float) buttons.size();
            float total = gap * (float) (buttons.size() - 1);
            for (size_t i = 0; i < buttons.size(); i++) {
                // the confirming button of a destructive dialog is red, never the accent; focus starts on the
                // first (safe) button
                auto *b = new ui::Button(buttons[i], FloatRect(0, h - 56 - bh, room, bh));
                b->setDanger(destructive && i == buttons.size() - 1);
                total += b->fitWidth(std::min(room, 180.0f), room);
                panel->add(b);
                btns.push_back(b);
            }
            float x = w - 60 - total;
            for (auto *b: btns) {
                b->setPosition(x, h - 56 - bh);
                x += b->getSize().x + gap;
            }
            // the hints belong to the dialog: a band hides the hints of the screen below (both were drawn at once).
            // NG17-FIX3: in the background colour as the dialog's dimming shows it, never the undimmed background
            // (that drew a lighter block across the bottom of the dimmed screen)
            const c2d::Color bg = theme::background(), dim = theme::scrim();
            const auto under = [&](uint8_t c) { return (uint8_t) ((c * (255 - dim.a) + dim.r * dim.a + 127) / 255); };
            ui::box(this, FloatRect(0, layout::BOTTOM_SOLID_Y, theme::SCREEN_W, theme::SCREEN_H - layout::BOTTOM_SOLID_Y),
                    c2d::Color(under(bg.r), under(bg.g), under(bg.b), 255), 0);
            screens::hintBar(this, {{A::Confirm, tr("common.select")}, {A::Back, tr("common.back")}});
            refresh();
        }

        const char *name() const override { return "dialog"; }

        void handleInput(const InputEvent &e) override {
            if (e.button == PadButton::Left && focus > 0) {
                focus--;
            } else if (e.button == PadButton::Right && focus + 1 < (int) btns.size()) {
                focus++;
            } else if (e.button == PadButton::Cross && !e.repeat) {
                int chosen = focus;
                auto cb = onChoice;
                app.pop();
                if (cb) {
                    cb(chosen);
                }
                return;
            } else if (e.button == PadButton::Circle) {
                auto cb = onChoice;
                app.pop();
                if (cb) {
                    cb(-1);
                }
                return;
            }
            refresh();
        }

    private:

        void refresh() {
            for (size_t i = 0; i < btns.size(); i++) {
                btns[i]->setFocused((int) i == focus);
            }
        }

        std::function<void(int)> onChoice;
        std::vector<ui::Button *> btns;
        int focus = 0;
    };
}

namespace {

    // Options menus: a list in a panel on the right, over a dimmed screen
    class MenuScreen : public Screen, public ui::ListView::Adapter {

    public:

        MenuScreen(App &a, const std::string &title, std::vector<std::string> opts, int checkedIndex,
                   std::function<void(int)> choice, std::vector<std::string> extra)
                : Screen(a, true), options(std::move(opts)), details(std::move(extra)), checked(checkedIndex),
                  onChoice(std::move(choice)) {
            // the same side panel as Playback Options: rows end at the safe edge, soft left edge
            namespace P = layout::player;
            auto *panel = ui::box(this, FloatRect(P::OPTIONS_X, 0, P::OPTIONS_W, theme::SCREEN_H), theme::panel(), 0);
            ui::fade(panel, FloatRect(-P::OPTIONS_EDGE_W, 0, P::OPTIONS_EDGE_W, theme::SCREEN_H), theme::panel(),
                     ui::Edge::Right);
            auto *t = ui::label(panel, title, theme::TITLE, P::OPTIONS_PAD, 70, ui::Weight::SemiBold);
            t->setMaxWidth(P::OPTIONS_LIST_W);
            list = new ui::ListView(FloatRect(P::OPTIONS_PAD, 170, P::OPTIONS_LIST_W + ui::ScrollBar::WIDTH
                                                                    + ui::ScrollBar::GAP, 760), 84, 4, this);
            panel->add(list);
            auto *hints = new ui::HintBar();
            hints->setOwner(this);
            hints->setPosition(P::OPTIONS_PAD, layout::HINTS_Y);
            hints->setHints({{A::Confirm, tr("common.select")}, {A::Back, tr("common.back")}});
            panel->add(hints);
            list->setSelected(checked >= 0 ? checked : 0);
        }

        const char *name() const override { return "menu"; }

        int count() override { return (int) options.size(); }

        C2DObject *createRow(float w, float h) override {
            Row r;
            r.bg = new ui::RowFrame(w, h, -1);
            r.check = ui::label(r.bg, "", theme::BODY, 20, ui::Label::centerOffset(theme::BODY, h), ui::Weight::SemiBold,
                                theme::accentText());
            r.name = ui::label(r.bg, "", theme::BODY, 56, ui::Label::centerOffset(theme::BODY, h));
            r.name->setMaxWidth(w - 56 - 24);
            r.detail = ui::label(r.bg, "", theme::CAPTION, 56, ui::Label::centerOffset(theme::BODY, h) + 22,
                                 ui::Weight::Regular, theme::textMuted());
            r.detail->setMaxWidth(w - 56 - 24);
            rows.push_back(r);
            return r.bg;
        }

        void bindRow(C2DObject *obj, int i, bool, bool focused) override {
            bool hasDetail = i < (int) details.size() && !details[(size_t) i].empty();
            for (auto &r: rows) {
                if (r.bg != obj) {
                    continue;
                }
                r.check->setText(i == checked ? "\xE2\x9C\x93" : "");
                r.name->setText(options[(size_t) i]);
                r.name->setPosition(56, ui::Label::centerOffset(theme::BODY, 84) - (hasDetail ? 12 : 0));
                r.detail->setText(hasDetail ? details[(size_t) i] : "");
                r.name->setColor(focused ? theme::textStrong() : theme::textPrimary());
                r.name->setWeight(focused ? ui::Weight::SemiBold : ui::Weight::Regular);
                r.bg->setState(focused);
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Up:
                    list->moveSelection(-1);
                    return;
                case PadButton::Down:
                    list->moveSelection(1);
                    return;
                case PadButton::Cross:
                case PadButton::Circle:
                case PadButton::Options: {
                    if (e.repeat) {
                        return;
                    }
                    int chosen = e.button == PadButton::Cross ? list->selected() : -1;
                    auto cb = onChoice;
                    app.pop();   // first: a callback may open another screen
                    if (cb) {
                        cb(chosen);
                    }
                    return;
                }
                default:
                    return;
            }
        }

    private:

        struct Row {
            ui::RowFrame *bg;
            ui::Label *check;
            ui::Label *name;
            ui::Label *detail;
        };

        std::vector<std::string> options;
        std::vector<std::string> details;
        int checked;
        std::function<void(int)> onChoice;
        ui::ListView *list = nullptr;
        std::vector<Row> rows;
    };
}

namespace screens {

    Screen *makeMenu(App &app, const std::string &title, const std::vector<std::string> &options, int checked,
                     std::function<void(int)> onChoice, const std::vector<std::string> &details) {
        return new MenuScreen(app, title, options, checked, std::move(onChoice), details);
    }

    Screen *makeKeyboard(App &app, const std::string &title, const std::string &initial, bool password,
                         std::function<void(const std::string &)> onDone) {
        return new KeyboardScreen(app, title, initial, password, std::move(onDone));
    }

    Screen *makeDialog(App &app, const std::string &title, const std::string &message,
                       const std::vector<std::string> &buttons, std::function<void(int)> onChoice, bool destructive) {
        return new DialogScreen(app, title, message, buttons, std::move(onChoice), destructive);
    }
}
