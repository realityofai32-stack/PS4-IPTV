// The source sheet (screens::showSourceSheet): where a title can play from.
//
//   Choose a source                                   the title
//   ┌ Automatic                       Best for your languages and this console ┐
//   │ 1080p · H.264 · ≈ 14 Mbit/s                        Stated by the source  │
//   │ Add-on · TR dub · DTS 5.1 · BluRay                                       │
//   │ Server answered (11 GB) · Suited to hardware decoding                    │
//
// 1.0.0: the automatic order's first stream is marked "Recommended for PS4" (in the accent colour) when the console can
// be expected to play it, and the best 4K stream "Best 4K option" (sourceinfo::badges). Every stream stays listed
// and can be picked; warnings ("likely too heavy for PS4", a very high bitrate) only inform.
//
// The first CHECKS streams are checked with their servers (one small request at a time, only while the sheet is open):
// a stream that is gone or refused says so. The order does not change while the sheet is open, so the focused row
// never moves away. Texts: app/source_info.h.

#include "common.h"
#include "../app/source_info.h"

using namespace c2d;

namespace {

    const size_t CHECKS = 6;
    const float SHEET_W = 1120;
    const float PAD = 56;
    const float ROW_H = 140;
    const float LIST_Y = 190;

    class SourceSheet : public Screen, public ui::ListView::Adapter {
    public:
        SourceSheet(App &a, const std::string &title, std::string id, const StremioService::StreamsUpdate &u,
                    double runtimeSeconds, std::function<void(const std::string &, const std::string &)> pick, std::string playingKey)
                : Screen(a, true), itemId(std::move(id)), options(u.options), runtime(runtimeSeconds),
                  onPick(std::move(pick)), playing(std::move(playingKey)), automatic(playing.empty()) {
            order = streamchoice::order(options, context());
            marks = sourceinfo::badges(options, order);
            for (const auto &o: options) {
                several |= o.addonId != options[0].addonId;
            }
            const float x = theme::SCREEN_W - SHEET_W;
            ui::fade(this, FloatRect(x - layout::player::OPTIONS_EDGE_W, 0, layout::player::OPTIONS_EDGE_W,
                                     theme::SCREEN_H), theme::panel(), ui::Edge::Right);
            auto *sheet = ui::box(this, FloatRect(x, 0, SHEET_W, theme::SCREEN_H), theme::panel(), 0);
            const float w = SHEET_W - PAD - theme::SAFE_X;
            auto *heading = ui::label(sheet, tr("source.choose"), theme::TITLE, PAD, theme::SAFE_Y, ui::Weight::SemiBold);
            heading->setMaxWidth(w);
            auto *name = ui::label(sheet, title, theme::LABEL, PAD, theme::SAFE_Y + 66, ui::Weight::Regular,
                                   theme::textSecondary());
            name->setMaxWidth(w);
            list = new ui::ListView(FloatRect(PAD - 20, LIST_Y, w + 20 + ui::ScrollBar::WIDTH + ui::ScrollBar::GAP,
                                              layout::CONTENT_BOTTOM - LIST_Y), ROW_H, 4, this);
            sheet->add(list);
            auto *hints = new ui::HintBar();
            hints->setOwner(this);
            hints->setSize(w, layout::HINTS_H);
            hints->setPosition(PAD, layout::HINTS_Y);
            hints->setHints({{A::Confirm, tr("common.select")}, {A::Back, tr("common.back")}});
            sheet->add(hints);
            const streamchoice::Remembered *picked = app.streamPrefs().item(itemId);
            for (size_t i = 0; i < order.size(); i++) {
                const sources::StreamOption &o = options[order[i]];
                bool isCurrent = automatic ? picked != nullptr && picked->manual && o.addonId == picked->addon
                                             && streamchoice::keyOf(o) == picked->key
                                           : streamchoice::pickKey(o) == playing;
                if (isCurrent && current < 0) {
                    current = (int) i + (automatic ? 1 : 0);
                }
            }
            if (current < 0 && automatic) {
                current = 0;
            }
            list->setFocused(true);
            list->setSelected(std::max(0, current));
            checkNext();
        }

        ~SourceSheet() override {
            token.cancel();
        }

        const char *name() const override { return "source-sheet"; }

        int count() override { return (int) order.size() + (automatic ? 1 : 0); }

        C2DObject *createRow(float w, float h) override {
            Row r;
            r.bg = new ui::RowFrame(w, h, 20);
            r.check = ui::label(r.bg, "", theme::BODY, 20, 14, ui::Weight::SemiBold, theme::accentText());
            r.title = ui::label(r.bg, "", theme::BODY, 60, 14, ui::Weight::SemiBold);
            r.trust = ui::label(r.bg, "", theme::CAPTION, 0, 18, ui::Weight::Regular, theme::textMuted());
            r.trust->setAlign(ui::Align::Right, w - 20);
            r.detail = ui::label(r.bg, "", theme::LABEL, 60, 56, ui::Weight::Regular, theme::textSecondary());
            r.detail->setMaxWidth(w - 80);
            r.status = ui::label(r.bg, "", theme::CAPTION, 60, 94, ui::Weight::Regular, theme::textMuted());
            r.status->setMaxWidth(w - 80);
            rows.push_back(r);
            return r.bg;
        }

        void bindRow(C2DObject *obj, int i, bool, bool focused) override {
            for (auto &r: rows) {
                if (r.bg != obj) {
                    continue;
                }
                sourceinfo::Info info;
                sourceinfo::Badge badge = sourceinfo::Badge::None;
                if (automatic && i == 0) {
                    info.title = tr("source.automatic");
                    info.detail = tr("source.automatic_desc");
                    info.status = order.empty() ? "" : tr("source.automatic_now", {describe(0).title});
                } else {
                    const size_t rank = (size_t) (i - (automatic ? 1 : 0));
                    info = describe(rank);
                    // a stream the server check found wrong (gone, refused, a status clip) is never recommended
                    badge = rank < marks.size() && !info.problem ? marks[rank] : sourceinfo::Badge::None;
                    if (badge != sourceinfo::Badge::None) {
                        info.status = sourceinfo::badgeText(badge)
                                      + (info.status.empty() ? "" : "  \xC2\xB7  " + info.status);
                    }
                }
                std::string trust = sourceinfo::trustText(info.trust);
                r.check->setText(i == current ? "\xE2\x9C\x93" : "");
                r.trust->setText(trust);
                r.title->setMaxWidth(r.bg->getSize().x - 100 - (trust.empty() ? 0 : r.trust->width() + 24));
                r.title->setText(info.title);
                r.title->setColor(focused ? theme::textStrong() : theme::textPrimary());
                r.detail->setText(info.detail);
                r.status->setText(info.status);
                r.status->setColor(info.problem ? theme::warning()
                                   : badge == sourceinfo::Badge::Recommended ? theme::accentText()
                                   : info.trust == streamfacts::Trust::Measured ? theme::success() : theme::textMuted());
                r.bg->setState(focused, i == current);
            }
        }

        void handleInput(const InputEvent &e) override {
            switch (e.button) {
                case PadButton::Up:
                case PadButton::Down:
                    list->moveSelection(e.button == PadButton::Up ? -1 : 1);
                    break;
                case PadButton::L2:
                case PadButton::R2:
                    list->moveSelection(e.button == PadButton::L2 ? -list->pageSize() : list->pageSize());
                    break;
                case PadButton::Cross: {
                    if (e.repeat || count() == 0) {
                        return;
                    }
                    int i = list->selected();
                    bool isAutomatic = automatic && i == 0;
                    std::string key, url;
                    if (!isAutomatic) {
                        const sources::StreamOption &o = options[order[(size_t) (i - (automatic ? 1 : 0))]];
                        key = streamchoice::pickKey(o);
                        url = o.url;
                    }
                    if (isAutomatic) {
                        app.streamPrefs().forget(itemId);   // back to the automatic choice for this title
                    }
                    auto pick = onPick;
                    app.pop();   // first: the callback opens the player
                    pick(key, url);
                    return;
                }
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
            ui::Label *check, *title, *trust, *detail, *status;
        };

        streamchoice::Context context() {
            streamchoice::Context c = screens::sourceContext(app, runtime);
            c.checks = &checks;
            return c;
        }

        sourceinfo::Info describe(size_t rank) {
            const sources::StreamOption &o = options[order[rank]];
            return sourceinfo::describe(o, context(), screens::measuredStream(app, itemId, o), several);
        }

        // one after the other; the sheet's end cancels the one running (the callback never runs then)
        void checkNext() {
            if (!automatic || checking >= std::min(CHECKS, order.size())) {
                return;   // in the player: never a second connection to a provider while a stream of it plays
            }
            const sources::StreamOption o = options[order[checking++]];
            token = app.sources().addons().check(o, [this, url = o.url](const streamfacts::Check &c) {
                checks[url] = c;
                list->reload();
                redraw();
                checkNext();
            });
        }

        std::string itemId;
        std::vector<sources::StreamOption> options;
        std::vector<size_t> order;
        std::vector<sourceinfo::Badge> marks;   // 1.0.0: per position of `order`
        std::map<std::string, streamfacts::Check> checks;   // by address
        double runtime;
        std::function<void(const std::string &, const std::string &)> onPick;
        std::string playing;
        bool automatic;
        bool several = false;
        int current = -1;
        size_t checking = 0;
        CancelToken token;
        ui::ListView *list = nullptr;
        std::vector<Row> rows;
    };
}

namespace screens {
    void showSourceSheet(App &app, const std::string &title, const std::string &itemId,
                         const StremioService::StreamsUpdate &u, double runtimeSeconds,
                         std::function<void(const std::string &, const std::string &)> onPick, const std::string &playing) {
        app.push(new SourceSheet(app, title, itemId, u, runtimeSeconds, std::move(onPick), playing));
    }
}
