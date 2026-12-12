// Settings (main page, Storage & downloads, Diagnostics) and About.
//
// Settings rows: caption on the left, the value in one right-aligned column - a choice (with dots showing
// its position among the options), a switch for On/Off settings, or a short info text for actions. Rows are
// separators on the background; the focused one gets the tinted surface and the accent edge. The column on
// the right (no box) explains the focused setting and its current value. Up/Down move, Left/Right or X
// change a value, X runs an action. Appearance shows the accent presets as a 3 x 3 palette: the D-pad moves
// inside it, X applies a colour. Geometry: ui/layout.h (layout::settings).
//
// Language changes apply at once: the screens are rebuilt (App::applyLanguage) and Settings opens again.

#include <algorithm>

#include "common.h"
#include "subtitle_preview.h"
#include "../ui/option_input.h"
#include "build_info.h"
#include "../app/diagnostics_export.h"
#include "../app/edition.h"
#include "../downloads/download_model.h"
#include "../media/local_media.h"
#include "../player/gpu/device.h"
#include "../player/hwdec/broker.h"
#include "../platform/clock.h"
#include "../platform/fs.h"
#include "../platform/log.h"
#include "../platform/startup_state.h"
#include "../platform/system_info.h"
#include "../storage/catalog_cache.h"
#include "../torrent/engine.h"

using namespace c2d;
using screens::SettingsPage;

namespace {
    // NG16-FIX1: the crash guards' state (app/crash_guard.h) for the diagnostics ZIP
    std::string guardLines(const Settings &set) {
        auto one = [](const char *name, const crashguard::Feature &f) {
            return diag::format("%s: points %d, quiet ends %d, paused starts %d, pauses %d%s\n", name, f.points, f.quiet,   // i18n-exempt: log text
                                f.pausedStarts, f.pauses, f.off ? ", off for this build" : "");   // i18n-exempt: diagnostic text
        };
        return "crash guards\n" + one("  hardware decoding", set.hwGuard) + one("  extended mode", set.extGuard)   // i18n-exempt: diagnostic text
               + one("  graphics processor drawing", set.gpuGuard) + one("  video processing", set.fxGuard);   // i18n-exempt: diagnostic text
    }


    // three columns: categories | the category's settings | what the focused setting does
    namespace L = layout::settings;

    const float VALUE_RIGHT = 24;      // right padding of the value column
    const float VALUE_W = 300;         // the starting width (rows share it by their texts: SettingRow::split)
    const float SWITCH_W = 64;
    const float SWITCH_H = 34;
    const float SWATCH_R = 14;
    const float CELL_GAP = 8;          // between palette cells

    enum class Kind {
        Choice,
        Toggle,
        Action,
        Palette     // a row of accent presets (Appearance): Left / Right pick one, X applies it
    };

    struct SettingItem {
        Kind kind = Kind::Action;
        std::string caption;
        std::vector<std::string> options;         // Choice
        std::function<int()> choice;              // Choice: current option index
        std::function<void(int)> setChoice;
        std::function<bool()> toggle;             // Toggle
        std::function<void(bool)> setToggle;
        std::function<std::string()> info;        // Action: short text in the value column
        std::function<void()> run;                // Action, Swatch
        std::function<std::string()> describe;    // text for the description panel
        std::vector<int> swatches;                // Palette: palette::ACCENTS indices, left to right
        bool subtitlePreview = false;             // NG16-FIX1: the description panel shows the subtitle preview
    };

    struct Category {
        std::string name;
        std::vector<SettingItem> items;
    };

    // Settings > Diagnostics > Export diagnostics (NG15): one ZIP with this build's validation results and logs
    // (app/diagnostics_export.h), on the first USB drive that takes it. Nothing else goes to a drive by itself.
    void exportDiagnostics(App &app) {
        // i18n-exempt-begin: the file's contents and name
        std::vector<std::string> hosts;
        for (const iptv::Profile &p: app.profiles().profiles()) {
            for (const std::string *address: {&p.server, &p.playlistUrl}) {
                const std::string h = report::hostOf(*address);
                if (!h.empty()) hosts.push_back(h);
            }
        }
        const Settings &set = app.settings().get();
        std::vector<report::File> files;
        files.push_back({"build.txt", diag::format("V7 Player %s %s, build %s (%s), firmware %s, %s\npicture %d, motion "
                                                   "smoothing %d (saved; Lite runs both off), hardware decoding %s, "
                                                   "extended %s, GPU drawing %s (crash guards of build '%s'), language "
                                                   "%s\n", edition::name(), APP_VERSION,
                                                   BUILD_CHECKPOINT_ID, BUILD_PACKAGE_VERSION,
                                                   sysinfo::firmwareVersion().c_str(),
                                                   sysinfo::proConsole() ? "PS4 Pro" : "base PS4", set.pictureRestoration,
                                                   set.motionSmoothing, set.hwDecode ? "on" : "off",
                                                   set.hwDecodeExtended ? "on" : "off", set.gpuDrawing ? "on" : "off",
                                                   set.guardBuild.c_str(), set.language.c_str())
                                       + guardLines(set)});
        // i18n-exempt-end
        // NG17-FIX3: the logs are read on a worker; the console keeps the file (<data>/reports/), then the USB copy (app/report_store.h)
        static std::shared_ptr<report::ExportState> running;
        if (running != nullptr && running->now() != report::Phase::Done) {
            app.toast(tr("diagnostics.copy_log.working"), ToastKind::Info);
            return;
        }
        app.toast(tr("diagnostics.copy_log.working"), ToastKind::Info);
        App *owner = &app;   // the App outlives its jobs (JobSystem::stop joins them first)
        running = report::start(app.jobs(), APP_DATA_DIR, BUILD_CHECKPOINT_ID, "Diagnostics", "", std::move(files), true,   // i18n-exempt: a file name part
                                hosts, [owner](const reportstore::Result &r) {
            if (r.usb == reportstore::Usb::Synced) {
                owner->toast(tr("diagnostics.copy_log.done", {fs::shownPath(r.usbPath)}), ToastKind::Success);
            } else {
                owner->toast(tr("diagnostics.copy_log.failed", {r.local ? r.name : r.localError}), ToastKind::Error);
            }
        });
    }

    std::string sizeText(int64_t bytes) {
        if (bytes < 0) {
            return tr("common.unknown");
        }
        return bytes == 0 ? tr("settings.empty") : dl::formatBytes(bytes);
    }

    // one cell of the accent palette: swatch, name, a check mark on the colour in use
    struct PaletteCell {
        RectangleShape *bg;
        CircleShape *swatch;
        ui::Label *name;
        ui::Label *check;
    };

    // one settings row (re-bound to different items while scrolling)
    class SettingRow : public ui::RowFrame {
    public:
        SettingRow(float w, float h) : ui::RowFrame(w, h, 0) {
            caption = ui::label(this, "", theme::BODY, layout::ROW_PAD + 4, ui::Label::centerOffset(theme::BODY, h));
            value = ui::label(this, "", theme::LABEL + 2, 0, ui::Label::centerOffset(theme::LABEL + 2, h),
                              ui::Weight::SemiBold);
            value->setAlign(ui::Align::Right, w - VALUE_RIGHT);
            value->setMaxWidth(VALUE_W);
            for (int i = 0; i < 6; i++) {
                auto *d = new CircleShape(4);
                d->setPointCount(12);
                d->setVisibility(Visibility::Hidden);
                add(d);
                dots.push_back(d);
            }
            float sx = w - VALUE_RIGHT - SWITCH_W;
            track = ui::box(this, FloatRect(sx, (h - SWITCH_H) / 2, SWITCH_W, SWITCH_H), theme::surfaceElevated(),
                            SWITCH_H / 2);
            knob = new CircleShape(SWITCH_H / 2 - 5);
            knob->setPointCount(24);
            track->add(knob);
            switchText = ui::label(this, "", theme::LABEL, 0, ui::Label::centerOffset(theme::LABEL, h),
                                   ui::Weight::Regular, theme::textSecondary());
            switchText->setAlign(ui::Align::Right, sx - 16);
            // palette cells: three per row, each a third of the row
            const float cw = std::floor((w - (L::PALETTE_COLUMNS - 1) * CELL_GAP) / L::PALETTE_COLUMNS);
            for (int i = 0; i < L::PALETTE_COLUMNS; i++) {
                PaletteCell c;
                c.bg = ui::box(this, FloatRect((float) i * (cw + CELL_GAP), 6, cw, h - 12), theme::none(), theme::RADIUS);
                c.swatch = new CircleShape(SWATCH_R);
                c.swatch->setPointCount(24);
                c.swatch->setPosition(20, (h - 12) / 2 - SWATCH_R);
                c.swatch->setOutlineColor(theme::textStrong());
                c.bg->add(c.swatch);
                c.name = ui::label(c.bg, "", theme::LABEL + 2, 20 + 2 * SWATCH_R + 16,
                                   ui::Label::centerOffset(theme::LABEL + 2, h - 12));
                c.name->setMaxWidth(cw - (20 + 2 * SWATCH_R + 16) - 44);
                c.check = ui::label(c.bg, "\xE2\x9C\x93", theme::BODY, 0, ui::Label::centerOffset(theme::BODY, h - 12),
                                    ui::Weight::SemiBold, theme::accentText());
                c.check->setAlign(ui::Align::Right, cw - 18);
                cells.push_back(c);
            }
        }

        // column: the focused palette cell (Palette rows)
        void bind(const SettingItem &item, bool focused, int column) {
            float w = getSize().x;
            float h = getSize().y;
            bool isPalette = item.kind == Kind::Palette;
            bool isToggle = item.kind == Kind::Toggle;
            setDivider(!isPalette);
            setState(focused && !isPalette);   // palette rows: the focused cell carries the focus
            caption->setVisibility(isPalette ? Visibility::Hidden : Visibility::Visible);
            caption->setMaxWidth(0);
            caption->setText(item.caption);
            caption->setColor(focused ? theme::textStrong() : theme::textPrimary());
            track->setVisibility(isToggle ? Visibility::Visible : Visibility::Hidden);
            switchText->setVisibility(isToggle ? Visibility::Visible : Visibility::Hidden);
            value->setVisibility(isToggle || isPalette ? Visibility::Hidden : Visibility::Visible);
            for (auto *d: dots) {
                d->setVisibility(Visibility::Hidden);
            }
            for (size_t i = 0; i < cells.size(); i++) {
                PaletteCell &c = cells[i];
                bool shown = isPalette && i < item.swatches.size();
                c.bg->setVisibility(shown ? Visibility::Visible : Visibility::Hidden);
                if (!shown) {
                    continue;
                }
                int preset = item.swatches[i];
                bool current = preset == theme::accentIndex();
                bool cellFocused = focused && (int) i == column;
                c.bg->setFillColor(cellFocused ? theme::focus() : theme::none());
                c.bg->setOutlineColor(theme::accent());
                c.bg->setOutlineThickness(cellFocused ? theme::ROW_FOCUS_BORDER : 0);
                // the preset's own colour, a white ring and a check mark on the one in use
                c.swatch->setFillColor(theme::swatch(preset));
                c.swatch->setOutlineThickness(current ? 3 : 0);
                c.name->setText(tr(palette::ACCENTS[preset].nameKey));
                c.name->setWeight(current ? ui::Weight::SemiBold : ui::Weight::Regular);
                c.name->setColor(cellFocused ? theme::textStrong() : current ? theme::textPrimary() : theme::textSecondary());
                c.check->setVisibility(current ? Visibility::Visible : Visibility::Hidden);
            }
            if (isPalette) {
                return;
            }
            if (isToggle) {
                bool on = item.toggle();
                track->setFillColor(on ? theme::accent() : theme::switchOff());
                knob->setFillColor(on ? theme::onAccent() : theme::switchKnobOff());
                float r = SWITCH_H / 2 - 5;
                knob->setPosition(on ? SWITCH_W - 5 - 2 * r : 5, 5);
                switchText->setText(tr(on ? "common.on" : "common.off"));
                switchText->setColor(focused ? theme::textPrimary() : theme::textSecondary());
                split(SWITCH_W + 16 + switchText->width());
                return;
            }
            const unsigned vs = theme::LABEL + 2;
            if (item.kind == Kind::Choice) {
                int current = item.choice();
                // position dots only for short choices (language lists are long)
                int n = (int) item.options.size() <= (int) dots.size() ? (int) item.options.size() : 0;
                value->setMaxWidth(0);
                value->setText(item.options[(size_t) current]);
                split(value->width());
                value->setColor(focused ? theme::textStrong() : theme::textPrimary());
                value->setPosition(0, ui::Label::centerOffset(vs, h) - (n > 0 ? 7 : 0));
                // option position: small dots under the value, right-aligned with it
                for (int i = 0; i < n; i++) {
                    CircleShape *d = dots[(size_t) i];
                    d->setPosition(w - VALUE_RIGHT - (float) (n - i) * 16 + 8, h - 18);
                    d->setFillColor(i == current ? theme::accent() : theme::withAlpha(theme::textMuted(), 140));
                    d->setVisibility(Visibility::Visible);
                }
                return;
            }
            value->setMaxWidth(0);
            value->setText(item.info ? item.info() : "");
            split(value->width());
            value->setColor(focused ? theme::textPrimary() : theme::textMuted());
            value->setPosition(0, ui::Label::centerOffset(vs, h));
        }

    private:
        // NG16-FIX1: the caption and the value share the row by what they need (EN and TR alike): both in full when
        // they fit; otherwise the caption keeps its full width up to what leaves the value MIN_VALUE_W
        void split(float valueW) {
            const float room = getSize().x - (layout::ROW_PAD + 4) - VALUE_RIGHT - 32;
            const float cw = caption->width();
            if (cw + valueW <= room) {
                value->setMaxWidth(std::max(valueW, 1.0f) + 1);
                return;
            }
            const float MIN_VALUE_W = 180;
            const float capW = std::min(cw, room - std::min(valueW, MIN_VALUE_W));
            caption->setMaxWidth(capW);
            value->setMaxWidth(room - capW);
        }

        ui::Label *caption;
        ui::Label *value;
        std::vector<CircleShape *> dots;
        RectangleShape *track;
        CircleShape *knob;
        ui::Label *switchText;
        std::vector<PaletteCell> cells;
    };

    class SettingsScreen : public Screen, public ui::ListView::Adapter {
    public:
        SettingsScreen(App &a, SettingsPage p) : Screen(a), categoriesAdapter(this) {
            ui::background(this);
            screens::header(this, tr("settings.title"), "", screens::Section::Settings);
            buildCategories();
            switch (p) {
                case SettingsPage::Storage:
                    catIndex = CAT_DOWNLOADS;
                    break;
                case SettingsPage::Diagnostics:
                    catIndex = CAT_ADVANCED;
                    break;
                default:
                    catIndex = CAT_APPEARANCE;
                    break;
            }
            categoryList = new ui::ListView(FloatRect(layout::RAIL_X, L::SECTION_Y, layout::RAIL_W,
                                                      layout::CONTENT_BOTTOM - L::SECTION_Y), L::CAT_ROW_H,
                                            layout::RAIL_ROW_GAP, &categoriesAdapter);
            add(categoryList);
            // the open category as the heading of its settings
            categoryTitle = ui::label(this, "", theme::HEADING - 2, L::LIST_X + layout::ROW_PAD + 4, L::SECTION_Y,
                                      ui::Weight::SemiBold, theme::textPrimary());
            list = new ui::ListView(FloatRect(L::LIST_X, L::LIST_Y, L::LIST_W, L::LIST_H), L::ROW_H, 0, this);
            add(list);
            // the description: plain text after a thin rule, no box
            ui::box(this, FloatRect(L::DIVIDER_X, L::LIST_Y, 1, L::LIST_H), theme::dividerSoft(), 0);
            panelTitle = ui::label(this, "", theme::LABEL + 2, L::PANEL_X, L::LIST_Y, ui::Weight::SemiBold);
            panelTitle->setMaxWidth(L::PANEL_W);
            panelTitle->setMaxLines(3);
            panelText = ui::label(this, "", theme::LABEL, L::PANEL_X, 0, ui::Weight::Regular, theme::textSecondary());
            panelText->setMaxWidth(L::PANEL_W);
            panelText->setMaxLines(20);
            subPreview = new screens::SubtitlePreview(L::PANEL_X, 0, L::PANEL_W, std::string(APP_DATA_DIR) + "mpv");
            subPreview->setVisibility(Visibility::Hidden);
            add(subPreview);
            hints = screens::hintBar(this, {});
            categoryList->setSelected(catIndex);
            if (p == SettingsPage::Appearance) {
                // back after an accent change: on the preset that was just applied
                list->setSelected(theme::accentIndex() / L::PALETTE_COLUMNS);
                paletteColumn = theme::accentIndex() % L::PALETTE_COLUMNS;
                setFocus(1);
            } else {
                list->setSelected(0);
                setFocus(p == SettingsPage::Main ? 0 : 1);
            }
            refreshStorage();
            selectCategory(catIndex, false);
        }

        const char *name() const override { return "settings"; }

        void onEnter() override {
            refreshImageCacheSize();
        }

        void onResume() override {
            refreshStorage();
            list->reload();
            refreshPanel();
        }

        void onInputDeviceChanged() override {
            refreshPanel();   // descriptions may name a key
        }

        void tick(double now) override {
            // Storage: sizes follow the downloads (at most once per second)
            if (catIndex == CAT_DOWNLOADS && app.downloads().generation() != downloadsGen && now - lastStorage > 1) {
                lastStorage = now;
                refreshStorage();
                list->reload();
                refreshPanel();
                redraw();
            }
        }

        // ------------------------------------------------------------------ settings list (middle column)
        int count() override { return (int) items().size(); }

        C2DObject *createRow(float w, float h) override {
            return new SettingRow(w, h);
        }

        void bindRow(C2DObject *obj, int index, bool, bool focused) override {
            ((SettingRow *) obj)->bind(items()[(size_t) index], focused, paletteColumn);
        }

        void handleInput(const InputEvent &e) override {
            if (focus == 0) {
                categoryInput(e);
                return;
            }
            SettingItem &item = items()[(size_t) list->selected()];
            switch (e.button) {
                case PadButton::Up:
                    list->moveSelection(-1);
                    refreshPanel();
                    return;
                case PadButton::Down:
                    list->moveSelection(1);
                    refreshPanel();
                    return;
                case PadButton::Left:
                case PadButton::Right:
                    if (item.kind == Kind::Palette) {
                        // inside the palette; Left on its first column goes back to the categories
                        int col = paletteColumn + (e.button == PadButton::Right ? 1 : -1);
                        if (col < 0) {
                            if (!e.repeat) {
                                setFocus(0);
                            }
                        } else if (col < (int) item.swatches.size()) {
                            paletteColumn = col;
                            list->reload();
                            refreshPanel();
                        }
                        return;
                    }
                    // the D-pad only navigates (ui/option_input.h): Left goes back to the categories, Right does nothing
                    if (ui::optionCommand(e, optionKind(item)) == ui::OptionCommand::Back) {
                        setFocus(0);
                    }
                    return;
                case PadButton::L1:
                case PadButton::R1:
                    if (!e.repeat) {
                        stepCategory(e.button == PadButton::L1 ? -1 : 1);
                    }
                    return;
                case PadButton::Cross:
                    // a value changes only here: 3+ values in the shared picker, On / Off and 2 values in place
                    switch (ui::optionCommand(e, optionKind(item), (int) item.options.size())) {
                        case ui::OptionCommand::OpenPicker:
                            openPicker(list->selected());
                            break;
                        case ui::OptionCommand::Toggle:
                        case ui::OptionCommand::Cycle:
                        case ui::OptionCommand::Activate:
                            change(item, 1, true);
                            break;
                        default:
                            break;
                    }
                    return;
                case PadButton::Circle:
                    if (!e.repeat) {
                        setFocus(0);
                    }
                    return;
                default:
                    return;
            }
        }

    private:
        enum CategoryId {
            CAT_APPEARANCE,
            CAT_PLAYBACK,
            CAT_VIDEO,
            CAT_AUDIO,
            CAT_SUBTITLES,   // NG26: out of "Audio & subtitles" (with the live preview of their look)
            CAT_DOWNLOADS,
            CAT_SOURCES,
            CAT_LANGUAGE,
            CAT_ADVANCED,
            CAT_ABOUT
        };

        // ------------------------------------------------------------------ categories (left column)
        struct CategoriesAdapter : ui::ListView::Adapter {
            explicit CategoriesAdapter(SettingsScreen *s) : screen(s) {}

            int count() override { return (int) screen->cats.size(); }

            C2DObject *createRow(float w, float h) override {
                Row r;
                r.bg = new ui::RowFrame(w, h, -1);
                r.name = ui::label(r.bg, "", theme::LABEL + 2, layout::ROW_PAD, ui::Label::centerOffset(theme::LABEL + 2, h));
                r.name->setMaxWidth(w - layout::ROW_PAD - 14);
                rows.push_back(r);
                return r.bg;
            }

            void bindRow(C2DObject *obj, int index, bool selected, bool focused) override {
                bool railFocused = screen->focus == 0;
                for (auto &r: rows) {
                    if (r.bg != obj) {
                        continue;
                    }
                    r.name->setText(screen->cats[(size_t) index].name);
                    // the open category keeps its accent edge while its settings have focus
                    r.bg->setState(focused, selected);
                    r.name->setWeight(selected ? ui::Weight::SemiBold : ui::Weight::Regular);
                    r.name->setColor(focused ? theme::textStrong() : selected ? theme::textPrimary()
                                     : railFocused ? theme::textSecondary() : theme::textMuted());
                }
            }

            struct Row {
                ui::RowFrame *bg;
                ui::Label *name;
            };
            SettingsScreen *screen;
            std::vector<Row> rows;
        };

        void categoryInput(const InputEvent &e) {
            switch (e.button) {
                case PadButton::Up:
                case PadButton::Down:
                    if (categoryList->moveSelection(e.button == PadButton::Up ? -1 : 1)) {
                        selectCategory(categoryList->selected(), true);
                    }
                    return;
                case PadButton::L1:
                case PadButton::R1:
                    if (!e.repeat) {
                        stepCategory(e.button == PadButton::L1 ? -1 : 1);
                    }
                    return;
                case PadButton::Right:
                case PadButton::Cross:
                    if (!e.repeat && !items().empty()) {
                        setFocus(1);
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
        }

        void stepCategory(int d) {
            int target = std::min(std::max(catIndex + d, 0), (int) cats.size() - 1);
            if (target != catIndex) {
                categoryList->setSelected(target);
                selectCategory(target, true);
            }
        }

        void selectCategory(int index, bool resetSelection) {
            catIndex = index;
            if (resetSelection) {
                list->setSelected(0);
            }
            list->reload();
            categoryTitle->setText(cats[(size_t) catIndex].name);
            refreshPanel();
        }

        void setFocus(int f) {
            focus = f;
            categoryList->setFocused(focus == 0);
            list->setFocused(focus == 1);
            categoryList->reload();   // the other categories step back while the settings have focus
            if (focus == 0) {
                hints->setHints({{A::Confirm, tr("common.open")},
                                 {A::Tabs, tr("live.category")}, {A::Back, tr("common.back")}});
            } else {
                bool swatches = catIndex == CAT_APPEARANCE;
                // the D-pad only navigates: Cross changes a value (Change is shown only for the palette's swatches)
                screens::Hints h = {{A::Confirm, tr(swatches ? "settings.hint_apply" : "common.select")}};
                if (swatches) {
                    h.push_back({A::Change, tr("settings.hint_change")});
                }
                h.push_back({A::Tabs, tr("live.category")});
                h.push_back({A::Back, tr("settings.hint_categories")});
                hints->setHints(h);
            }
            refreshPanel();
        }

        bool playbackRebuild = false;   // Auto-play or hardware decoding changed: Playback's and Video's rows are built again

        std::vector<SettingItem> &items() { return cats[(size_t) catIndex].items; }

        // Playback's rows depend on Auto-play (the card timing row), Video's on hardware decoding (the extended row):
        // both are built again, the selection kept on its row
        void rebuildPlayback() {
            playbackRebuild = false;
            int at = list->selected();
            cats[CAT_PLAYBACK].items.clear();
            buildPlayback(cats[CAT_PLAYBACK].items);
            cats[CAT_VIDEO].items.clear();
            buildVideo(cats[CAT_VIDEO].items);
            if (catIndex == CAT_PLAYBACK || catIndex == CAT_VIDEO) {
                list->reload();
                list->setSelected(std::min(at, (int) items().size() - 1));
                refreshPanel();
            }
        }

        static ui::OptionKind optionKind(const SettingItem &item) {
            return item.kind == Kind::Toggle ? ui::OptionKind::Toggle : item.kind == Kind::Choice ? ui::OptionKind::Choice
                                                                                                 : ui::OptionKind::Action;
        }

        // the shared choice picker for a Choice row; the value applies when it closes (the row shows it at once)
        void openPicker(int row) {
            const SettingItem &item = items()[(size_t) row];
            int category = catIndex;
            app.push(screens::makeChoicePicker(app, item.caption, item.options, item.choice(), whileAlive([this, category, row](int c) {
                if (c < 0 || category != catIndex || row >= (int) items().size()) {
                    return;   // cancelled (or the page changed meanwhile)
                }
                SettingItem &it = items()[(size_t) row];
                if (it.kind != Kind::Choice || c == it.choice()) {
                    return;
                }
                it.setChoice(c);   // may rebuild every screen (language): nothing of this screen is used after it
            })));
        }

        void change(SettingItem &item, int delta, bool activate) {
            if (item.kind == Kind::Choice) {
                int n = (int) item.options.size();
                int next = item.choice() + delta;
                if (activate) {
                    next = (next + n) % n;      // X cycles
                } else if (next < 0 || next >= n) {
                    return;                     // Left/Right stop at the ends
                }
                item.setChoice(next);
            } else if (item.kind == Kind::Toggle) {
                bool on = item.toggle();
                bool want = activate ? !on : delta > 0;
                if (want == on) {
                    return;
                }
                item.setToggle(want);
                if (playbackRebuild) {
                    rebuildPlayback();   // `item` belongs to the old list: nothing of it is used after this
                    return;
                }
            } else if (activate && item.kind == Kind::Palette) {
                if (paletteColumn < (int) item.swatches.size()) {
                    applyAccent(item.swatches[(size_t) paletteColumn]);
                }
                return;   // the screens are rebuilt with the new accent: this screen is on its way out
            } else if (activate && item.run) {
                item.run();
                return;   // an action may have rebuilt the screens (accent): this screen may be on its way out
            } else {
                return;
            }
            list->reload();
            refreshPanel();
        }

        // saves the preset and rebuilds every screen with it (this one included: nothing of it is used after)
        void applyAccent(int preset) {
            if (preset == theme::accentIndex()) {
                return;
            }
            app.settings().get().accentColor = palette::ACCENTS[preset].key;
            save();
            App &a = app;
            std::string name = tr(palette::ACCENTS[preset].nameKey);
            a.applyAccent(true);   // back here, on Appearance, with the new accent
            a.toast(tr("appearance.accent.applied", {name}), ToastKind::Success);
        }

        void refreshPanel() {
            if (items().empty()) {
                return;
            }
            const SettingItem &item = focus == 0 ? items()[0] : items()[(size_t) list->selected()];
            panelTitle->setText(focus == 0 ? cats[(size_t) catIndex].name : item.caption);
            std::string text = focus == 0 && catIndex == CAT_APPEARANCE ? tr("settings.cat.appearance.desc")
                               : item.describe ? item.describe() : "";
            panelText->setText(text);
            float textY = L::LIST_Y + panelTitle->height() + 14;
            if (focus != 0 && item.subtitlePreview) {
                // NG16-FIX1: the live preview under the setting's name, its description below
                subPreview->setPosition(L::PANEL_X, textY + 4);
                // NG26: drawn by libass as playback draws it; two lines, with the language's own letters
                subPreview->show(app.settings().get().subtitleStyle,
                                 tr("subtitle.preview_sample") + "\n" + tr("subtitle.preview_sample2"));
                subPreview->setVisibility(Visibility::Visible);
                textY += subPreview->getSize().y + 28;
            } else {
                subPreview->setVisibility(Visibility::Hidden);
            }
            panelText->setPosition(L::PANEL_X, textY);
        }

        void save() {
            std::string err;
            if (!app.settings().save(&err)) {
                LOG_E("settings", "save failed: %s", err.c_str());
                app.toast(tr("settings.save_failed"), ToastKind::Error);
            }
        }

        void refreshImageCacheSize() {
            app.images().refreshDiskUsage(guarded([this] {
                list->reload();
                redraw();
            }));
        }

        void refreshStorage() {
            downloadsGen = app.downloads().generation();
            totals = app.downloads().totals();
            freeBytes = app.downloads().freeBytes();
        }

        // "" (Auto) + common languages + languages met in played files + the saved choices
        std::vector<std::string> languageCodes() const {
            std::vector<std::string> codes = {""};
            auto addCode = [&codes](const std::string &c) {
                std::string n = tracks::normalizeLanguage(c);
                if (!n.empty() && std::find(codes.begin(), codes.end(), n) == codes.end()) {
                    codes.push_back(n);
                }
            };
            for (const auto &c: tracks::commonLanguages()) {
                addCode(c);
            }
            for (const auto &c: app.session().seenLanguages) {
                addCode(c);
            }
            addCode(app.settings().get().audioLanguage);
            addCode(app.settings().get().subtitleLanguage);
            return codes;
        }

        void confirm(const std::string &title, const std::string &message, const std::string &button,
                     std::function<void()> action) {
            app.push(screens::makeDialog(app, title, message, {tr("common.cancel"), button}, [action](int c) {
                if (c == 1) {
                    action();
                }
            }, true));
        }

        // every category, in CategoryId order; `items` is filled by each builder
        void buildCategories() {
            // NG26: ten categories, each one subject: a row is where a viewer looks for it (see tests/v7-ng26/UI.md)
            const char *names[] = {"appearance.title", "settings.cat.playback", "settings.cat.video", "settings.cat.audio",
                                   "settings.cat.subtitles", "settings.cat.storage", "profiles.title", "settings.language",
                                   "settings.cat.advanced", "settings.cat.about"};
            for (const char *n: names) {
                cats.push_back({tr(n), {}});
            }
            buildAppearance(cats[CAT_APPEARANCE].items);
            buildPlayback(cats[CAT_PLAYBACK].items);
            buildVideo(cats[CAT_VIDEO].items);
            buildAudio(cats[CAT_AUDIO].items);
            buildSubtitles(cats[CAT_SUBTITLES].items);
            buildStorage(cats[CAT_DOWNLOADS].items);
            buildSources(cats[CAT_SOURCES].items);
            buildLanguage(cats[CAT_LANGUAGE].items);
            buildAdvanced(cats[CAT_ADVANCED].items);
            buildAbout(cats[CAT_ABOUT].items);
        }

        // ------------------------------------------------------------------ NG27: torrents (Storage)
        // the peer-to-peer rows: allowed or not (the notice the player shows before the first torrent), what is
        // uploaded, what is kept on the console
        void buildTorrents(std::vector<SettingItem> &items, Settings &s) {
            SettingItem allow;
            allow.kind = Kind::Toggle;
            allow.caption = tr("settings.torrents");
            allow.toggle = [&s] { return s.torrentsAllowed; };
            allow.setToggle = [this, &s](bool on) {
                s.torrentsAllowed = on;
                save();
            };
            allow.describe = [] { return tr("settings.torrents.desc") + "\n\n" + tr("torrent.notice.text"); };
            items.push_back(allow);

            SettingItem upload;
            upload.kind = Kind::Choice;
            upload.caption = tr("settings.torrent_upload");
            for (int v: torrentUploadChoices()) {
                upload.options.push_back(v == 0 ? tr("settings.torrent_upload.unlimited")
                                                : tr("torrent.speed", {dl::formatBytes((int64_t) v * 1024)}));
            }
            upload.choice = [&s] {
                const auto &c = torrentUploadChoices();
                auto it = std::find(c.begin(), c.end(), s.torrentUploadKiB);
                return it == c.end() ? 2 : (int) (it - c.begin());
            };
            upload.setChoice = [this, &s](int i) {
                const auto &c = torrentUploadChoices();
                s.torrentUploadKiB = c[(size_t) std::min(std::max(i, 0), (int) c.size() - 1)];
                app.applyTorrentSettings();
                save();
            };
            upload.describe = [] { return tr("settings.torrent_upload.desc"); };
            items.push_back(upload);

            SettingItem sharing;
            sharing.kind = Kind::Toggle;
            sharing.caption = tr("settings.torrent_keep_sharing");
            sharing.toggle = [&s] { return s.torrentKeepSharing; };
            sharing.setToggle = [this, &s](bool on) {
                s.torrentKeepSharing = on;
                app.applyTorrentSettings();
                save();
            };
            sharing.describe = [] { return tr("settings.torrent_keep_sharing.desc"); };
            items.push_back(sharing);

            SettingItem dht;
            dht.kind = Kind::Toggle;
            dht.caption = tr("settings.torrent_dht");
            dht.toggle = [&s] { return s.torrentDht; };
            dht.setToggle = [this, &s](bool on) {
                s.torrentDht = on;
                app.applyTorrentSettings();
                save();
            };
            dht.describe = [] { return tr("settings.torrent_dht.desc"); };
            items.push_back(dht);

            SettingItem cache;
            cache.kind = Kind::Choice;
            cache.caption = tr("settings.torrent_cache");
            for (int v: torrentCacheChoices()) {
                cache.options.push_back(dl::formatBytes((int64_t) v << 30));
            }
            cache.choice = [&s] {
                const auto &c = torrentCacheChoices();
                auto it = std::find(c.begin(), c.end(), s.torrentCacheGiB);
                return it == c.end() ? 2 : (int) (it - c.begin());
            };
            cache.setChoice = [this, &s](int i) {
                const auto &c = torrentCacheChoices();
                s.torrentCacheGiB = c[(size_t) std::min(std::max(i, 0), (int) c.size() - 1)];
                app.applyTorrentSettings();
                save();
            };
            cache.describe = [] { return tr("settings.torrent_cache.desc"); };
            items.push_back(cache);

            SettingItem clear;
            clear.caption = tr("settings.torrent_clear");
            clear.info = [this] { return sizeText(torrentBytes); };
            clear.run = [this] {
                confirm(tr("settings.torrent_clear"), tr("settings.torrent_clear.text"), tr("common.clear"), [this] {
                    torrent::Engine *engine = &app.torrents();
                    app.jobs().submit(JobPriority::High, "clear-torrents", [engine](const CancelToken &) {   // i18n-exempt: job name
                        engine->clearCache();   // the torrents that are not playing
                    }, guarded([this] {
                        LOG_I("settings", "torrent cache cleared");
                        app.toast(tr("settings.torrent_cleared"), ToastKind::Success);
                        refreshTorrentBytes();
                    }));
                });
            };
            clear.describe = [] { return tr("settings.torrent_clear.desc"); };
            items.push_back(clear);

            refreshTorrentBytes();
        }

        // the torrent cache's size, read on the worker (a folder walk)
        void refreshTorrentBytes() {
            auto bytes = std::make_shared<int64_t>(-1);
            torrent::Engine *engine = &app.torrents();
            app.jobs().submit(JobPriority::Low, "torrent-cache-size", [engine, bytes](const CancelToken &) {   // i18n-exempt: job name
                *bytes = engine->cacheBytes();
            }, guarded([this, bytes] {
                torrentBytes = *bytes;
                list->reload();
            }));
        }

        // ------------------------------------------------------------------ Appearance
        void buildAppearance(std::vector<SettingItem> &items) {
            Settings &s = app.settings().get();
            (void) s;
            // the presets as rows of three: V7 Blue Cyan Teal / Green Purple Magenta / Red Orange White
            for (int i = 0; i < palette::ACCENT_COUNT; i += L::PALETTE_COLUMNS) {
                SettingItem row;
                row.kind = Kind::Palette;
                row.caption = tr("appearance.accent");
                for (int j = i; j < std::min(palette::ACCENT_COUNT, i + L::PALETTE_COLUMNS); j++) {
                    row.swatches.push_back(j);
                }
                row.describe = [] {
                    return tr("appearance.accent.desc") + "\n\n"
                           + tr("appearance.accent.current", {tr(theme::accentPreset().nameKey),
                                                               screens::keyName(A::Confirm)});
                };
                items.push_back(row);
            }
            SettingItem images;
            images.kind = Kind::Toggle;
            images.caption = tr("settings.images");
            images.toggle = [&s] { return s.loadImages; };
            images.setToggle = [this, &s](bool on) {
                s.loadImages = on;
                app.images().setEnabled(on);
                save();
            };
            images.describe = [] { return tr("settings.images.desc"); };
            items.push_back(images);

            SettingItem scrolling;
            scrolling.kind = Kind::Toggle;
            scrolling.caption = tr("settings.smooth_scrolling");
            scrolling.toggle = [&s] { return s.smoothScrolling; };
            scrolling.setToggle = [this, &s](bool on) {
                s.smoothScrolling = on;
                ui::setSmoothScrolling(on);
                save();
            };
            scrolling.describe = [] { return tr("settings.smooth_scrolling.desc"); };
            items.push_back(scrolling);
        }

        // ------------------------------------------------------------------ Video (NG7: the processing rows, out of
        // Playback: picture and motion smoothing; Playback keeps how playback behaves)
        void buildVideo(std::vector<SettingItem> &items) {
            // NG15: decoding, its extended mode and drawing on the graphics processor are fixed (always used where the
            // PS4 can); only what the viewer sees is a choice here
            Settings &s = app.settings().get();
            if (!edition::has(edition::Feature::PictureRestoration)) {
                buildDisplayDefaults(items);   // NG26: the picture's shape, crop and zoom (were in Playback / Advanced)
                // NG25, Lite: what Premium adds, said once here (no controls that do nothing)
                SettingItem premium;
                premium.kind = Kind::Action;
                premium.caption = tr("edition.premium_title");
                premium.info = [] { return std::string("V7 Player Premium"); };   // i18n-exempt: a product name
                premium.describe = [] { return tr("edition.premium_desc"); };
                items.push_back(premium);
                return;
            }
            SettingItem picture;
            picture.kind = Kind::Choice;
            picture.caption = tr("settings.picture");
            for (int i = 0; i < enhance::PICTURES; i++) {
                picture.options.push_back(tr(enhance::pictureKey((enhance::Picture) i)));
            }
            picture.choice = [&s] { return s.pictureRestoration; };
            picture.setChoice = [this, &s](int i) {
                s.pictureRestoration = (int) enhance::clampPicture(i);
                save();
                app.applyEnhancement();
            };
            picture.describe = [&s] {
                return tr(enhance::pictureDescKey(enhance::clampPicture(s.pictureRestoration))) + "\n\n" + tr("settings.picture.note");
            };
            items.push_back(picture);

            SettingItem smooth;
            smooth.kind = Kind::Choice;
            smooth.caption = tr("settings.smooth");
            for (int i = 0; i < enhance::SMOOTHS; i++) {
                smooth.options.push_back(tr(enhance::smoothKey((enhance::Smooth) i)));
            }
            smooth.choice = [&s] { return s.motionSmoothing; };
            smooth.setChoice = [this, &s](int i) {
                s.motionSmoothing = (int) enhance::clampSmooth(i);
                save();
                app.applyEnhancement();
            };
            smooth.describe = [] {
                double hz = enhance::Control::get().stats().screenHz;
                return tr("settings.smooth.desc") + "\n\n"
                       + (hz > 0 ? tr("settings.smooth.screen", {diag::format("%.2f", hz)})
                                 : tr("settings.smooth.screen_unknown"));
            };
            items.push_back(smooth);
            buildDisplayDefaults(items);
        }

        // NG26: what every playback starts with (the player's Options change only the current one)
        void buildDisplayDefaults(std::vector<SettingItem> &items) {
            Settings &s = app.settings().get();
            // the picture shape every playback starts with (the player's Options change only the current one)
            SettingItem aspect;
            aspect.kind = Kind::Choice;
            aspect.caption = tr("settings.aspect");
            for (int i = 0; i < display::ASPECT_COUNT; i++) {
                aspect.options.push_back(screens::aspectName((display::Aspect) i));
            }
            aspect.choice = [&s] { return (int) s.videoAspect; };
            aspect.setChoice = [this, &s](int i) {
                s.videoAspect = (display::Aspect) i;
                save();
            };
            aspect.describe = [&s] { return tr("settings.aspect.desc", {screens::aspectName(s.videoAspect)}); };
            items.push_back(aspect);

            SettingItem crop;
            crop.kind = Kind::Choice;
            crop.caption = tr("settings.crop");
            for (int i = 0; i < display::CROP_COUNT; i++) {
                crop.options.push_back(screens::cropName((display::Crop) i));
            }
            crop.choice = [&s] { return (int) s.videoCrop; };
            crop.setChoice = [this, &s](int i) {
                s.videoCrop = (display::Crop) i;
                save();
            };
            crop.describe = [&s] { return tr("settings.crop.desc", {screens::cropName(s.videoCrop)}); };
            items.push_back(crop);

            SettingItem zoom;
            zoom.kind = Kind::Choice;
            zoom.caption = tr("settings.zoom");
            for (int z: display::zoomSteps()) {
                zoom.options.push_back(screens::zoomName(z));
            }
            zoom.choice = [&s] {
                const auto &steps = display::zoomSteps();
                for (size_t i = 0; i < steps.size(); i++) {
                    if (steps[i] == display::clampZoom(s.zoomPercent)) {
                        return (int) i;
                    }
                }
                return 0;
            };
            zoom.setChoice = [this, &s](int i) {
                s.zoomPercent = display::zoomSteps()[(size_t) i];
                save();
            };
            zoom.describe = [] { return tr("settings.zoom.desc"); };
            items.push_back(zoom);
        }

        // ------------------------------------------------------------------ Playback
        void buildPlayback(std::vector<SettingItem> &items) {
            // NG15: buffering (the stability preset) is fixed: Balanced
            Settings &s = app.settings().get();
            SettingItem src;
            src.kind = Kind::Choice;
            src.caption = tr("settings.sources");
            src.options = {tr("settings.sources.balanced"), tr("settings.sources.picture"), tr("settings.sources.light")};
            src.choice = [&s] { return (int) s.sourcePreference; };
            src.setChoice = [this, &s](int i) {
                s.sourcePreference = (quality::Preference) std::min(std::max(i, 0), 2);
                save();
            };
            src.describe = [&s] {
                return tr(s.sourcePreference == quality::Preference::Picture ? "settings.sources.picture_desc"
                          : s.sourcePreference == quality::Preference::Light ? "settings.sources.light_desc"
                                                                             : "settings.sources.balanced_desc");
            };
            items.push_back(src);

            SettingItem resume;
            resume.kind = Kind::Toggle;
            resume.caption = tr("settings.resume");
            resume.toggle = [&s] { return s.resumeVod; };
            resume.setToggle = [this, &s](bool on) {
                s.resumeVod = on;
                save();
            };
            resume.describe = [] { return tr("settings.resume.desc"); };
            items.push_back(resume);

            SettingItem autoNext;
            autoNext.kind = Kind::Toggle;
            autoNext.caption = tr("settings.autoplay");
            autoNext.toggle = [&s] { return s.autoPlayNextEpisode; };
            autoNext.setToggle = [this, &s](bool on) {
                s.autoPlayNextEpisode = on;
                save();
                playbackRebuild = true;   // the card timing row appears / disappears (after this call: change())
            };
            autoNext.describe = [] { return tr("settings.autoplay.desc"); };
            items.push_back(autoNext);

            // when the Next Episode card appears (only with Auto-play on); its 7 s countdown never changes
            if (s.autoPlayNextEpisode) {
                SettingItem cardTime;
                cardTime.kind = Kind::Choice;
                cardTime.caption = tr("settings.next_card_time");
                for (int v: nextCardChoices()) {
                    cardTime.options.push_back(i18n::count("settings.next_card_seconds", (long long) v));
                }
                cardTime.choice = [&s] {
                    const std::vector<int> &c = nextCardChoices();
                    int v = clampNextCardSeconds(s.nextCardSeconds);
                    for (size_t i = 0; i < c.size(); i++) {
                        if (c[i] == v) {
                            return (int) i;
                        }
                    }
                    return 0;
                };
                cardTime.setChoice = [this, &s](int i) {
                    const std::vector<int> &c = nextCardChoices();
                    s.nextCardSeconds = c[(size_t) std::min(std::max(i, 0), (int) c.size() - 1)];
                    save();
                };
                cardTime.describe = [] { return tr("settings.next_card_time.desc"); };
                items.push_back(cardTime);
            }
        }

        // ------------------------------------------------------------------ Audio (movies / episodes)
        void buildAudio(std::vector<SettingItem> &items) {
            Settings &s = app.settings().get();
            std::vector<std::string> codes = languageCodes();
            std::vector<std::string> names;
            for (const auto &c: codes) {
                names.push_back(c.empty() ? "" : tracks::languageName(c));
            }
            auto indexOfCode = [codes](const std::string &code) {
                for (size_t i = 0; i < codes.size(); i++) {
                    if (codes[i] == code) {
                        return (int) i;
                    }
                }
                return 0;
            };

            SettingItem audio;
            audio.kind = Kind::Choice;
            audio.caption = tr("settings.audio_language");
            audio.options = names;
            audio.options[0] = tr("settings.audio_language.auto");
            audio.choice = [&s, indexOfCode] { return indexOfCode(s.audioLanguage); };
            audio.setChoice = [this, &s, codes](int i) {
                s.audioLanguage = codes[(size_t) i];
                save();
            };
            audio.describe = [] { return tr("settings.audio_language.desc"); };
            items.push_back(audio);

            // NG21: the sound (player/audio_fx.h); applied to a playing video at once. NG25: Premium only
            const bool premiumSound = edition::has(edition::Feature::DialogueEnhancement);
            SettingItem dialogue;
            dialogue.kind = Kind::Toggle;
            dialogue.caption = tr("settings.dialogue");
            dialogue.toggle = [&s] { return s.dialogueEnhancement; };
            dialogue.setToggle = [this, &s](bool on) {
                s.dialogueEnhancement = on;
                save();
                app.applyAudio();
            };
            dialogue.describe = [] { return tr("settings.dialogue.desc"); };
            if (premiumSound) {
                items.push_back(dialogue);
            }

            SettingItem night;
            night.kind = Kind::Toggle;
            night.caption = tr("settings.night");
            night.toggle = [&s] { return s.nightMode; };
            night.setToggle = [this, &s](bool on) {
                s.nightMode = on;
                save();
                app.applyAudio();
            };
            night.describe = [] { return tr("settings.night.desc"); };
            if (edition::has(edition::Feature::NightMode)) {
                items.push_back(night);
            }

            SettingItem delay;
            delay.kind = Kind::Choice;
            delay.caption = tr("settings.audio_delay");
            for (int ms: audiofx::delayChoices()) {
                delay.options.push_back(screens::audioDelayText(ms));
            }
            delay.choice = [&s] {
                const std::vector<int> &c = audiofx::delayChoices();
                const int v = audiofx::clampDelay(s.audioDelayMs);
                for (size_t i = 0; i < c.size(); i++) {
                    if (c[i] == v) {
                        return (int) i;
                    }
                }
                return 0;
            };
            delay.setChoice = [this, &s](int i) {
                const std::vector<int> &c = audiofx::delayChoices();
                s.audioDelayMs = c[(size_t) std::min(std::max(i, 0), (int) c.size() - 1)];
                save();
                app.applyAudio();
            };
            delay.describe = [] { return tr("settings.audio_delay.desc"); };
            items.push_back(delay);
        }

        // ------------------------------------------------------------------ Subtitles (NG26: its own category)
        void buildSubtitles(std::vector<SettingItem> &items) {
            Settings &s = app.settings().get();
            std::vector<std::string> codes = languageCodes();
            std::vector<std::string> names;
            for (const auto &c: codes) {
                names.push_back(c.empty() ? "" : tracks::languageName(c));
            }
            auto indexOfCode = [codes](const std::string &code) {
                for (size_t i = 0; i < codes.size(); i++) {
                    if (codes[i] == code) {
                        return (int) i;
                    }
                }
                return 0;
            };

            SettingItem subMode;
            subMode.kind = Kind::Choice;
            subMode.caption = tr("settings.subtitles");
            subMode.options = {tr("common.off"), tr("settings.subtitles.auto"), tr("settings.subtitles.always")};
            subMode.choice = [&s] { return (int) s.subtitleMode; };
            subMode.setChoice = [this, &s](int i) {
                s.subtitleMode = (tracks::SubtitleMode) i;
                save();
            };
            subMode.describe = [&s] {
                return tr(s.subtitleMode == tracks::SubtitleMode::Off ? "settings.subtitles.off_desc"
                          : s.subtitleMode == tracks::SubtitleMode::Always ? "settings.subtitles.always_desc"
                                                                           : "settings.subtitles.auto_desc");
            };
            items.push_back(subMode);

            SettingItem subLang;
            subLang.kind = Kind::Choice;
            subLang.caption = tr("settings.subtitle_language");
            subLang.options = names;
            subLang.options[0] = tr("settings.subtitle_language.same");
            subLang.choice = [&s, indexOfCode] { return indexOfCode(s.subtitleLanguage); };
            subLang.setChoice = [this, &s, codes](int i) {
                s.subtitleLanguage = codes[(size_t) i];
                save();
            };
            subLang.describe = [] { return tr("settings.subtitle_language.desc"); };
            items.push_back(subLang);

            // NG16-FIX1: the subtitle style - a preset, its ten attributes, Reset; the panel shows a live preview
            SettingItem presetRow;
            presetRow.kind = Kind::Choice;
            presetRow.caption = tr("subtitle.preset");
            for (int p = 0; p < substyle::PRESETS; p++) {
                presetRow.options.push_back(tr(substyle::presetKey(p)));
            }
            presetRow.options.push_back(tr("subtitle.preset.custom"));
            presetRow.choice = [&s] {
                const int p = substyle::presetOf(s.subtitleStyle);
                return p < 0 ? substyle::PRESETS : p;
            };
            presetRow.setChoice = [this, &s](int i) {
                if (i < substyle::PRESETS) {   // "Custom" is where a change below leads, not a look of its own
                    s.subtitleStyle = substyle::preset(i);
                    save();
                }
            };
            presetRow.describe = [] { return tr("settings.subtitle_preset.desc"); };
            presetRow.subtitlePreview = true;
            items.push_back(presetRow);

            for (int f = 0; f < substyle::FIELDS; f++) {
                const auto field = (substyle::Field) f;
                SettingItem row;
                row.kind = Kind::Choice;
                row.caption = tr(substyle::fieldKey(field));
                for (int v = 0; v < substyle::count(field); v++) {
                    row.options.push_back(tr(substyle::optionKey(field, v)));
                }
                row.choice = [&s, field] { return substyle::clamp(s.subtitleStyle)[field]; };
                row.setChoice = [this, &s, field](int i) {
                    s.subtitleStyle[field] = i;
                    s.subtitleStyle = substyle::clamp(s.subtitleStyle);
                    save();
                };
                row.describe = [field] {
                    return tr(field == substyle::Shadow ? "settings.subtitle_shadow.desc" : "settings.subtitle_style.desc");
                };
                row.subtitlePreview = true;
                items.push_back(row);
            }

            SettingItem reset;
            reset.caption = tr("subtitle.reset");
            reset.info = [] { return std::string(); };
            reset.run = [this, &s] {
                if (s.subtitleStyle != substyle::defaults()) {
                    s.subtitleStyle = substyle::defaults();
                    save();
                    list->reload();
                    refreshPanel();
                }
                app.toast(tr("subtitle.reset_done"), ToastKind::Success);
            };
            reset.describe = [] { return tr("settings.subtitle_reset.desc"); };
            reset.subtitlePreview = true;
            items.push_back(reset);
        }

        void buildStorage(std::vector<SettingItem> &items) {
            SettingItem downloaded;
            downloaded.caption = tr("storage.downloaded");
            downloaded.info = [this] { return sizeText(totals.completedBytes); };
            downloaded.run = [this] { app.push(screens::makeDownloads(app)); };
            downloaded.describe = [this] {
                return tr("storage.downloaded.desc", {i18n::count("storage.items", totals.completed)});
            };
            items.push_back(downloaded);

            SettingItem partial;
            partial.caption = tr("storage.partial");
            partial.info = [this] { return sizeText(totals.partialBytes); };
            partial.run = [this] {
                if (totals.active == 0) {
                    app.toast(tr("storage.partial_none"));
                    return;
                }
                confirm(tr("storage.delete_partial_title"), tr("storage.delete_partial_text"), tr("common.delete"), [this] {
                    int n = app.downloads().removePartials();
                    app.toast(i18n::count("storage.deleted_count", n), ToastKind::Success);
                    refreshStorage();
                    list->reload();
                });
            };
            partial.describe = [] { return tr("storage.partial.desc"); };
            items.push_back(partial);

            SettingItem free;
            free.caption = tr("storage.available");
            free.info = [this] { return sizeText(freeBytes); };
            free.run = [this] {
                refreshStorage();
                list->reload();
            };
            free.describe = [] { return tr("storage.available.desc"); };
            items.push_back(free);

            SettingItem deleteAll;
            deleteAll.caption = tr("storage.delete_completed");
            deleteAll.info = [this] { return i18n::count("storage.items", totals.completed); };
            deleteAll.run = [this] {
                if (totals.completed == 0) {
                    app.toast(tr("storage.completed_none"));
                    return;
                }
                confirm(tr("storage.delete_completed_title"),
                        tr("storage.delete_completed_text", {i18n::count("storage.items", totals.completed),
                                                             dl::formatBytes(totals.completedBytes)}),
                        tr("common.delete"), [this] {
                            int n = app.downloads().removeAllCompleted();
                            app.toast(i18n::count("storage.deleted_count", n), ToastKind::Success);
                            refreshStorage();
                            list->reload();
                        });
            };
            deleteAll.describe = [] { return tr("storage.delete_completed.desc"); };
            items.push_back(deleteAll);

            Settings &s = app.settings().get();
            SettingItem retryDl;
            retryDl.kind = Kind::Toggle;
            retryDl.caption = tr("settings.retry_downloads");
            retryDl.toggle = [&s] { return s.retryDownloads; };
            retryDl.setToggle = [this, &s](bool on) {
                s.retryDownloads = on;
                app.downloads().setAutoRetry(on);
                save();
            };
            retryDl.describe = [] { return tr("settings.retry_downloads.desc"); };
            items.push_back(retryDl);

            SettingItem resumeDl;
            resumeDl.kind = Kind::Toggle;
            resumeDl.caption = tr("settings.resume_downloads");
            resumeDl.toggle = [&s] { return s.resumeDownloadsOnStart; };
            resumeDl.setToggle = [this, &s](bool on) {
                s.resumeDownloadsOnStart = on;
                save();
            };
            resumeDl.describe = [] { return tr("settings.resume_downloads.desc"); };
            items.push_back(resumeDl);

            buildTorrents(items, s);

            SettingItem clearImages;
            clearImages.caption = tr("storage.clear_images");
            clearImages.info = [this] { return sizeText(app.images().diskBytes()); };
            clearImages.run = [this] {
                confirm(tr("storage.clear_images_title"), tr("storage.clear_images_text"), tr("common.clear"), [this] {
                    std::function<void()> done = guarded([this] {
                        app.toast(tr("storage.images_cleared"), ToastKind::Success);
                        list->reload();
                    });
                    app.images().clearCache([done](int64_t) { done(); });
                });
            };
            clearImages.describe = [] { return tr("storage.clear_images.desc"); };
            items.push_back(clearImages);

            SettingItem clearMeta;
            clearMeta.caption = tr("storage.clear_metadata");
            clearMeta.run = [this] {
                confirm(tr("storage.clear_metadata_title"), tr("storage.clear_metadata_text"), tr("common.clear"), [this] {
                    app.jobs().submit(JobPriority::High, "clear-metadata", [](const CancelToken &) {
                        CatalogCache(APP_DATA_DIR).clearAll();
                    }, guarded([this] {
                        LOG_I("settings", "metadata cache cleared");
                        app.toast(tr("storage.metadata_cleared"), ToastKind::Success);
                    }));
                });
            };
            clearMeta.describe = [] { return tr("storage.clear_metadata.desc"); };
            items.push_back(clearMeta);

            SettingItem clearHistory;
            clearHistory.caption = tr("storage.clear_history");
            clearHistory.info = [this] {
                size_t n = app.library().history().size();
                return n == 0 ? tr("settings.empty") : i18n::count("storage.entries", (long long) n);
            };
            clearHistory.run = [this] {
                if (app.library().history().empty()) {
                    app.toast(tr("storage.history_empty"));
                    return;
                }
                confirm(tr("storage.clear_history_title"), tr("storage.clear_history_text"), tr("common.clear"), [this] {
                    app.library().clearHistory();
                    app.saveLibrary();
                    app.toast(tr("storage.history_cleared"), ToastKind::Success);
                    list->reload();
                });
            };
            clearHistory.describe = [] { return tr("storage.clear_history.desc"); };
            items.push_back(clearHistory);
        }

        // ------------------------------------------------------------------ Sources
        void buildSources(std::vector<SettingItem> &items) {
            SettingItem profiles;
            profiles.caption = tr("profiles.title");
            profiles.info = [] { return tr("settings.manage"); };
            profiles.run = [this] { app.push(screens::makeProfiles(app)); };
            profiles.describe = [this] {
                const Session &s = app.session();
                return tr("settings.profiles.desc")
                       + (s.profile.name.empty() ? "" : "\n\n" + tr("settings.sources.active", {s.profile.name}));
            };
            items.push_back(profiles);
        }

        // ------------------------------------------------------------------ Language
        void buildLanguage(std::vector<SettingItem> &items) {
            Settings &s = app.settings().get();
            SettingItem language;
            language.kind = Kind::Choice;
            language.caption = tr("settings.language");
            // each language in its own name: whoever picked the wrong one can still find theirs
            language.options = {i18n::nativeName(i18n::Language::English), i18n::nativeName(i18n::Language::Turkish)};
            language.choice = [&s] { return s.language == "tr" ? 1 : 0; };
            language.setChoice = [this, &s](int i) {
                std::string code = i == 1 ? "tr" : "en";
                if (code == s.language) {
                    return;
                }
                s.language = code;
                save();
                app.applyLanguage(true);   // rebuilds every screen in the new language
            };
            language.describe = [] { return tr("settings.language.desc"); };
            items.push_back(language);

            // a physical USB / Bluetooth keyboard: which characters its keys type
            SettingItem layout;
            layout.kind = Kind::Choice;
            layout.caption = tr("settings.keyboard_layout");
            layout.options = {tr("settings.keyboard_layout.auto"), tr("settings.keyboard_layout.us"),
                              tr("settings.keyboard_layout.tr")};
            layout.choice = [&s] { return s.keyboardLayout == "us" ? 1 : s.keyboardLayout == "tr" ? 2 : 0; };   // i18n-exempt: technical value
            layout.setChoice = [this, &s](int i) {
                s.keyboardLayout = i == 1 ? "us" : i == 2 ? "tr" : "auto";   // i18n-exempt: technical value
                save();
                app.applyKeyboardLayout();
            };
            layout.describe = [] { return tr("settings.keyboard_layout.desc"); };
            items.push_back(layout);
        }

        // "keyboard, player" in the UI language
        static std::string startupParts(const std::set<std::string> &parts) {
            std::string out;
            for (const auto &p: parts) {
                out += (out.empty() ? "" : ", ") + tr(("diagnostics.startup.part." + p).c_str());   // i18n-exempt: key prefix
            }
            return out;
        }

        // ------------------------------------------------------------------ Advanced: technical or rarely changed
        // settings, then what support needs (buildDiagnostics). Saved values keep their keys and defaults.
        void buildAdvanced(std::vector<SettingItem> &items) {
#ifdef PS4IPTV_CONSOLE_TEST
            SettingItem consoleTest;
            consoleTest.caption = tr("ctest.title");
            consoleTest.info = [] { return tr("settings.open"); };
            consoleTest.run = [this] { app.push(screens::makeConsoleTest(app)); };
            consoleTest.describe = [] { return tr("ctest.desc"); };
            items.push_back(consoleTest);
#endif
#ifdef PS4IPTV_ENGINEERING
            SettingItem build;
            build.caption = tr("diagnostics.build");
            build.info = [] { return std::string(BUILD_CHECKPOINT_ID); };
            build.describe = [] {
                return tr("diagnostics.build.desc", {APP_VERSION, BUILD_CHECKPOINT_ID, BUILD_DATE, BUILD_TYPE});
            };
            items.push_back(build);
#endif

            Settings &s = app.settings().get();
            SettingItem format;
            format.kind = Kind::Choice;
            format.caption = tr("settings.stream_format");
            format.options = {tr("settings.stream_format.auto"), tr("settings.stream_format.ts"),
                              tr("settings.stream_format.hls")};
            format.choice = [&s] { return s.streamFormat == StreamFormat::Ts ? 1 : s.streamFormat == StreamFormat::Hls ? 2 : 0; };
            format.setChoice = [this, &s](int i) {
                s.streamFormat = i == 1 ? StreamFormat::Ts : i == 2 ? StreamFormat::Hls : StreamFormat::Auto;
                save();
            };
            format.describe = [&s] {
                return tr(s.streamFormat == StreamFormat::Ts ? "settings.stream_format.ts_desc"
                          : s.streamFormat == StreamFormat::Hls ? "settings.stream_format.hls_desc"
                                                                : "settings.stream_format.auto_desc");
            };
            items.push_back(format);

            SettingItem retry;
            retry.kind = Kind::Toggle;
            retry.caption = tr("settings.retry_stall");
            retry.toggle = [&s] { return s.retryOnStall; };
            retry.setToggle = [this, &s](bool on) {
                s.retryOnStall = on;
                save();
            };
            retry.describe = [&s] { return tr(s.retryOnStall ? "settings.retry_stall.on_desc" : "settings.retry_stall.off_desc"); };
            items.push_back(retry);

            SettingItem tech;
            tech.kind = Kind::Toggle;
            tech.caption = tr("settings.tech_info");
            tech.toggle = [&s] { return s.showTechnicalInfo; };
            tech.setToggle = [this, &s](bool on) {
                s.showTechnicalInfo = on;
                save();
            };
            tech.describe = [] { return tr("settings.tech_info.desc"); };
            items.push_back(tech);

            buildDiagnostics(items);
        }

        void buildDiagnostics(std::vector<SettingItem> &items) {
            // the previous start and the crash guard (platform/startup_state.h); selecting it retries skipped parts.
            // NG26: a consumer release shows it only while the guard holds something back (then it matters)
#ifndef PS4IPTV_ENGINEERING
            const bool guardHolds = !startup::tracker().verdict().skip.empty();
#else
            const bool guardHolds = true;
#endif
            SettingItem startupCheck;
            startupCheck.caption = tr("diagnostics.startup");
            startupCheck.info = [] {
                const auto &skip = startup::tracker().verdict().skip;
                return skip.empty() ? tr("diagnostics.startup.ok")
                                    : tr("diagnostics.startup.skipped", {startupParts(skip)});
            };
            startupCheck.run = [this] {
                if (startup::tracker().verdict().skip.empty()) {
                    return;
                }
                startup::tracker().clearSkips();
                app.toast(tr("diagnostics.startup.cleared"), ToastKind::Success);
                list->reload();
                refreshPanel();
            };
            startupCheck.describe = [] {
                const startup::Verdict &v = startup::tracker().verdict();
                std::string prev;
                switch (v.previous) {
                    case startup::Previous::None:
                        prev = tr("diagnostics.startup.prev_none");
                        break;
                    case startup::Previous::Exited:
                        prev = tr("diagnostics.startup.prev_exited");
                        break;
                    case startup::Previous::Closed:
                        prev = tr("diagnostics.startup.prev_closed");
                        break;
                    case startup::Previous::DiedStarting:
                        prev = tr("diagnostics.startup.prev_died", {v.stage.empty() ? "?" : v.stage});
                        break;
                    default:
                        prev = tr("diagnostics.startup.prev_unreadable");
                        break;
                }
                return tr("diagnostics.startup.desc", {sysinfo::firmwareVersion(), prev,
                                                       v.skip.empty() ? tr("diagnostics.startup.none")
                                                                      : startupParts(v.skip),
                                                       std::to_string(startup::SKIP_STARTS)});
            };
            if (guardHolds) {
                items.push_back(startupCheck);
            }

#ifdef PS4IPTV_ENGINEERING   // NG26: the download engine's counters are for engineering builds
            SettingItem downloads;
            downloads.caption = tr("diagnostics.downloads");
            downloads.info = [] { return tr("settings.open"); };
            downloads.run = [this] { app.push(screens::makeDownloadDiagnostics(app)); };
            downloads.describe = [] { return tr("diagnostics.downloads.desc"); };
            items.push_back(downloads);
#endif

#if defined(PS4IPTV_HWDEC) && !defined(PS4IPTV_HWDEC_VALIDATED)   // the validated backend answers neither
            // what the console's hardware decoder library offers (H.264, HEVC), without creating a decoder
            SettingItem probe;
            probe.caption = tr("diagnostics.hwdec_probe");
            probe.info = [] { return std::string(); };
            probe.run = [this] {
                std::string result = hwdec::Broker::get().probe();
                LOG_I("hwdec", "probe:\n%s", result.c_str());
                hwdec::Status st = hwdec::Broker::get().status();
                std::string text = result + "\n" + tr("diagnostics.hwdec_probe.sessions",
                                                      {std::to_string(st.sessions), std::to_string(st.pictures),
                                                       std::to_string(st.errors)});
                app.push(screens::makeDialog(app, tr("diagnostics.hwdec_probe"), text, {tr("common.close")},
                                             [](int) {}));
            };
            probe.describe = [] { return tr("diagnostics.hwdec_probe.desc"); };
            items.push_back(probe);

            // the decoder's native steps one at a time (HWDEC-1-DIAG1)
            SettingItem decoderTest;
            decoderTest.caption = tr("diagnostics.hwdec_test");
            decoderTest.info = [] { return tr("settings.open"); };
            decoderTest.run = [this] { app.push(screens::makeHwdecTest(app)); };
            decoderTest.describe = [] { return tr("diagnostics.hwdec_test.desc"); };
            items.push_back(decoderTest);
#endif

#if defined(PS4IPTV_HWDEC_VALIDATED) && defined(PS4IPTV_ENGINEERING)
            SettingItem clips;
            clips.caption = tr("diagnostics.test_clips");
            clips.info = [] { return tr("settings.open"); };
            clips.run = [this] { screens::showTestClips(app); };
            clips.describe = [] { return tr("diagnostics.test_clips.desc"); };
            items.push_back(clips);
#endif
            SettingItem copyLog;
            copyLog.caption = tr("diagnostics.copy_log");
            copyLog.info = [] { return std::string(); };
            copyLog.run = [this] { exportDiagnostics(app); };
            copyLog.describe = [] { return tr("diagnostics.copy_log.desc"); };
            items.push_back(copyLog);
        }

        // ------------------------------------------------------------------ About
        void buildAbout(std::vector<SettingItem> &items) {
            SettingItem about;
            about.caption = tr("about.title");
            about.info = [] { return std::string("v") + APP_VERSION + "  \xC2\xB7  " + edition::name(); };   // i18n-exempt: version and edition
            about.run = [this] { app.push(screens::makeAbout(app)); };
            about.describe = [] { return tr("settings.about.desc"); };
            items.push_back(about);
        }

        CategoriesAdapter categoriesAdapter;
        std::vector<Category> cats;
        int catIndex = 0;
        int paletteColumn = 0;   // the focused cell of a palette row
        int focus = 0;
        ui::ListView *categoryList = nullptr;
        ui::ListView *list = nullptr;
        ui::Label *categoryTitle = nullptr;
        ui::Label *panelTitle = nullptr;
        ui::Label *panelText = nullptr;
        screens::SubtitlePreview *subPreview = nullptr;
        ui::HintBar *hints = nullptr;
        dl::Totals totals;
        int64_t freeBytes = -1;
        int64_t torrentBytes = -1;   // NG27: the torrent cache (-1 until read)
        unsigned downloadsGen = 0;
        double lastStorage = 0;
    };

    class AboutScreen : public Screen {
    public:
        explicit AboutScreen(App &a) : Screen(a) {
            ui::background(this);
            screens::header(this, tr("about.title"), tr("about.version", {std::string(APP_VERSION) + " " + edition::name(),
                                                                          BUILD_DATE, BUILD_CHECKPOINT_ID}), screens::Section::Settings);
            // the project names and licences are proper names, identical in every language
            // i18n-exempt-begin
            std::string text = tr("about.license") + "\n" + tr("about.no_content") + "\n\n" + tr("about.built_on") + "\n"
                               "pPlay (Cpasjuste) - GPL-3.0\n"
                               "libcross2d (Cpasjuste) - GPL-3.0\n"
                               "mpv 0.34.1 + PS4 patches (PacBrew) and V7 patches - GPL-2.0-or-later\n"
                               "FFmpeg 5.0 + V7 filters and patches - LGPL-3.0-or-later\n"
                               "SDL 2.0.18 PS4 port (PacBrew) - zlib\n"
                               "libass, FreeType, FriBidi, libpng, zlib, bzip2, Opus - ISC / FTL / LGPL / BSD / zlib\n"
                               "stb_image (Sean Barrett, via libcross2d) - public domain / MIT\n"
                               "libcurl 7.80 (curl license), Mbed TLS 2.16 (Apache-2.0)\n"
                               "OpenOrbis PS4 Toolchain (GPL-3.0), PacBrew musl (MIT), libc++ (Apache-2.0 WITH LLVM-exception)\n"
                               "Inter (Rasmus Andersson) - SIL Open Font License 1.1\n"
                               "DejaVu Sans (Bitstream, DejaVu authors) - Bitstream Vera license / public domain\n"
                               "Droid Sans Fallback (Android Open Source Project) - Apache-2.0\n"
                               "Mozilla CA certificate bundle - MPL-2.0\n\n" + tr("about.notices");
            // i18n-exempt-end
            auto *body = ui::label(this, text, theme::LABEL, theme::SAFE_X, 210, ui::Weight::Regular, theme::textSecondary());
            body->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X);
            body->setMaxLines(24);
            screens::hintBar(this, {{A::Back, tr("common.back")}});
        }

        const char *name() const override { return "about"; }

        void handleInput(const InputEvent &e) override {
            if (e.button == PadButton::Circle || e.button == PadButton::Cross) {
                app.pop();
            }
        }
    };

#ifdef PS4IPTV_ENGINEERING   // NG26: engineering builds only
    // Settings > Diagnostics > Download diagnostics: the download engine's measurements, refreshed 4 times a
    // second. 1 MB = 1,000,000 bytes here (comparable with the PC control measurement).
    class DownloadDiagnosticsScreen : public Screen {
    public:
        explicit DownloadDiagnosticsScreen(App &a) : Screen(a) {
            ui::background(this);
            screens::header(this, tr("dldiag.title"), tr("dldiag.subtitle"), screens::Section::Settings);
            heading = ui::label(this, "", theme::HEADING, theme::SAFE_X, 210, ui::Weight::SemiBold);
            heading->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X);
            names = ui::label(this, "", theme::LABEL, theme::SAFE_X, 290, ui::Weight::Regular, theme::textSecondary());
            names->setMaxLines(MAX_LINES);
            names->setMaxWidth(NAME_W - 40);
            values = ui::label(this, "", theme::LABEL, theme::SAFE_X + NAME_W, 290, ui::Weight::SemiBold);
            values->setMaxLines(MAX_LINES);
            values->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X - NAME_W);
            screens::hintBar(this, {{A::Back, tr("common.back")}});
            refreshStats();
        }

        const char *name() const override { return "download-diagnostics"; }

        void tick(double now) override {
            if (now - lastUpdate >= 0.25) {
                lastUpdate = now;
                refreshStats();
            }
        }

        void handleInput(const InputEvent &e) override {
            if (!e.repeat && (e.button == PadButton::Circle || e.button == PadButton::Cross)) {
                app.pop();
            }
        }

    private:
        static const int MAX_LINES = 20;
        static constexpr float NAME_W = 620;

        // units (MB/s, Mbit/s, MB, KB, s) are the same in every language
        // i18n-exempt-begin
        // "2.45 MB/s (19.6 Mbit/s)" with the language's decimal point
        static std::string rate(double bytesPerSecond) {
            if (bytesPerSecond <= 0) {
                return "-";
            }
            return decimal(bytesPerSecond / 1e6, 2) + " MB/s  (" + decimal(bytesPerSecond * 8 / 1e6, 1) + " Mbit/s)";
        }

        static std::string decimal(double v, int places) {
            char buf[48];
            snprintf(buf, sizeof(buf), "%.*f", places, v);
            std::string s = buf;
            size_t dot = s.find('.');
            if (dot != std::string::npos) {
                s.replace(dot, 1, tr("format.decimal_point"));
            }
            return s;
        }

        static std::string megabytes(double bytes) {
            return decimal(bytes / 1e6, 1) + " MB";
        }

        static std::string kilobytes(double bytes) {
            return bytes < 0 ? tr("common.unknown") : decimal(bytes / 1024, bytes < 10240 ? 1 : 0) + " KB";
        }

        static std::string seconds(double s) {
            return s < 0 ? "-" : decimal(s, s < 10 ? 2 : 1) + " s";
        }
        // i18n-exempt-end

        void refreshStats() {
            dl::TransferStats s = app.downloads().transferStats();
            std::string text, vals;
            if (s.title.empty()) {
                heading->setText(tr("dldiag.none"));
            } else {
                heading->setText(tr(s.active ? "dldiag.active" : "dldiag.last", {s.title}));
                std::string resumed = s.startOffset > 0
                                      ? "  (" + tr("dldiag.from", {megabytes((double) s.startOffset)}) + ")" : "";
                std::string callbackRange = kilobytes((double) s.minCallback) + " / "
                                            + kilobytes((double) s.maxCallback);
                std::string flushes = tr("dldiag.flushes_value", {std::to_string(s.syncs), seconds(s.syncSeconds)});
                std::vector<std::pair<const char *, std::string>> rows = {
                        {"dldiag.current", rate(s.smoothed)},
                        {"dldiag.average", rate(s.average())},
                        {"dldiag.peak", rate(s.peak)},
                        {"dldiag.network", rate(s.networkSpeed())},
                        {"dldiag.disk", rate(s.diskSpeed())},
                        {"dldiag.transferred", megabytes((double) s.bytes) + resumed},
                        {"dldiag.elapsed", seconds(s.elapsed)},
                        {"dldiag.first_byte", seconds(s.firstByte)},
                        {"dldiag.callbacks", tr("dldiag.callbacks_value", {std::to_string(s.callbacks),
                                                                           kilobytes(s.averageCallback()),
                                                                           decimal(s.callbacksPerSecond(), 0)})},
                        {"dldiag.callback_range", callbackRange},
                        {"dldiag.flushes", flushes},
                        {"dldiag.manifest", std::to_string(s.manifestWrites)},
                        {"dldiag.http", s.httpStatus > 0 ? std::to_string(s.httpStatus) : "-"},
                        {"dldiag.length", tr(s.lengthKnown ? "common.yes" : "common.no")},
                        {"dldiag.range", s.rangeSupport < 0 ? tr("common.unknown")
                                                            : tr(s.rangeSupport > 0 ? "common.yes" : "common.no")},
                        {"dldiag.rcvbuf", tr("dldiag.rcvbuf_value", {kilobytes(s.receiveBufferDefault),
                                                                     kilobytes(s.receiveBuffer)})},
                        {"dldiag.curlbuf", kilobytes((double) s.transferBuffer)}};
                for (const auto &r: rows) {
                    text += (text.empty() ? "" : "\n") + tr(r.first);
                    vals += (vals.empty() ? "" : "\n") + r.second;
                }
            }
            if (text != names->getText() || vals != values->getText()) {
                names->setText(text);
                values->setText(vals);
                redraw();
            }
        }

        ui::Label *heading;
        ui::Label *names;
        ui::Label *values;
        double lastUpdate = 0;
    };
#endif
}

namespace screens {
#ifdef PS4IPTV_ENGINEERING
    Screen *makeDownloadDiagnostics(App &app) {
        return new DownloadDiagnosticsScreen(app);
    }
#endif

    Screen *makeSettings(App &app, SettingsPage page) {
        return new SettingsScreen(app, page);
    }

    Screen *makeAbout(App &app) {
        return new AboutScreen(app);
    }
}
