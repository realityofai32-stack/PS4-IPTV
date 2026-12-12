// Settings > Diagnostics > Hardware decoder test (HWDEC-1-DIAG1).
//
// HWDEC-1-FIX1 closed with CE-34878-0 as soon as a stream reached the hardware decoder, and no log said where. This
// page runs the decoder's native steps one press at a time (hwdec::Broker::testStep): load the library, check its
// functions, query the memory, allocate it, the compute queue, the decoder, decode one known picture, take it, copy
// it (compared bit for bit with FFmpeg's decoding), show it, and last the free-memory query FIX1 added. Each step is
// written to the crash guard's file before it runs, so if V7 Player closes, the next start names that step.
//
// Three set-ups, each in its own app run: XCloud4's hardware-proven 640x368 decoder, 1080p with the 4 reference
// frames a level 4.x stream needs, and 1080p as V7 plays (16 reference frames).

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "common.h"
#include "build_info.h"
#include "../player/hwdec/broker.h"
#include "../player/hwdec/test_frames.h"
#include "../platform/log.h"

using namespace c2d;

namespace {

    struct Choice {
        const char *key;      // the option's text
        hwdec::Shape shape;
        int frame;            // hwdec::testframes::FRAMES
    };

    std::vector<Choice> choices() {
        // the shape names go to the log only
        return {
            {"diagnostics.hwdec_test.small",
             {"640x368, 4 reference frames, pictures in garlic (XCloud4's proven set-up)",   // i18n-exempt: log text
              640, 368, 66, 30, 4, true}, 0},
            {"diagnostics.hwdec_test.fullhd4",
             {"1080p, 4 reference frames, pictures in onion", 1920, 1088, 100, 41, 4, false},   // i18n-exempt: log text
             1},
            {"diagnostics.hwdec_test.playback", hwdec::PLAYBACK_SHAPE, 1},
        };
    }

    const int STAGES = 11;
    const char *const STAGE_KEYS[STAGES] = {
            "diagnostics.hwdec_test.stage1", "diagnostics.hwdec_test.stage2", "diagnostics.hwdec_test.stage3",
            "diagnostics.hwdec_test.stage4", "diagnostics.hwdec_test.stage5", "diagnostics.hwdec_test.stage6",
            "diagnostics.hwdec_test.stage7", "diagnostics.hwdec_test.stage8", "diagnostics.hwdec_test.stage9",
            "diagnostics.hwdec_test.stage10", "diagnostics.hwdec_test.stage11"};
    const float LIST_X = theme::SAFE_X;
    const float LIST_W = 1060;
    const float SIDE_X = theme::SAFE_X + LIST_W + 40;
    const float SIDE_W = theme::SCREEN_W - theme::SAFE_X - SIDE_X;
    const float TOP = 190;
    const float ROW = 50;

    // the decoded picture, scaled to fit the side panel (BT.601 colours: a preview, not a reference)
    std::shared_ptr<c2d::Texture> previewTexture(const hwdec::TestPicture &p, int &outW, int &outH) {
        if (p.width <= 0 || p.height <= 0 || p.y.empty()) {
            return nullptr;
        }
        float scale = std::min(SIDE_W / (float) p.width, 315.0f / (float) p.height);
        int w = std::max(2, (int) ((float) p.width * scale)) & ~1;
        int h = std::max(2, (int) ((float) p.height * scale)) & ~1;
        auto *tex = new c2d::C2DTexture(c2d::Vector2f((float) w, (float) h), c2d::Texture::Format::RGBA8);
        void *pixels = nullptr;
        int pitch = 0;
        if (!tex->available || tex->lock(nullptr, &pixels, &pitch) != 0 || pixels == nullptr || pitch < w * 4) {
            delete tex;
            return nullptr;
        }
        auto clamp = [](int v) { return (uint8_t) (v < 0 ? 0 : v > 255 ? 255 : v); };
        for (int y = 0; y < h; y++) {
            int sy = std::min(p.height - 1, (int) ((float) y / scale));
            auto *row = (uint8_t *) pixels + (size_t) y * (size_t) pitch;
            for (int x = 0; x < w; x++) {
                int sx = std::min(p.width - 1, (int) ((float) x / scale));
                int luma = p.y[(size_t) sy * (size_t) p.width + (size_t) sx] - 16;
                size_t c = (size_t) (sy / 2) * (size_t) (p.width / 2) + (size_t) (sx / 2);
                int u = p.u[c] - 128;
                int v = p.v[c] - 128;
                luma = luma < 0 ? 0 : luma;
                row[x * 4 + 0] = clamp((298 * luma + 409 * v + 128) >> 8);
                row[x * 4 + 1] = clamp((298 * luma - 100 * u - 208 * v + 128) >> 8);
                row[x * 4 + 2] = clamp((298 * luma + 516 * u + 128) >> 8);
                row[x * 4 + 3] = 255;
            }
        }
        tex->unlock();
        free(tex->pixels);
        tex->pixels = nullptr;
        glBindTexture(GL_TEXTURE_2D, tex->texID);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        outW = w;
        outH = h;
        return std::shared_ptr<c2d::Texture>(tex);
    }

    class HwdecTestScreen : public Screen {
    public:
        explicit HwdecTestScreen(App &a) : Screen(a), options(choices()) {
            ui::background(this);
            screens::header(this, tr("diagnostics.hwdec_test"), tr("diagnostics.hwdec_test.sub"), screens::Section::Settings);
            float y = 150;
            const std::string &previous = app.hwdecCrashStepAtStart();
            if (!previous.empty()) {
                // NG13-FIX2: the state now, not only then: hardware decoding may have started normally since
                const bool since = hwdec::Broker::get().usable();
                auto *l = ui::label(this, tr(since ? "diagnostics.hwdec_test.previous_recovered"
                                                   : "diagnostics.hwdec_test.previous", {previous}),
                                    theme::LABEL, LIST_X, y, ui::Weight::SemiBold, since ? theme::textSecondary() : theme::warning());
                l->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X);
                l->setMaxLines(2);
                y += 70;
            }
            intro = ui::label(this, tr("diagnostics.hwdec_test.choose"), theme::BODY, LIST_X, y);
            intro->setMaxWidth(LIST_W);
            for (size_t i = 0; i < options.size(); i++) {
                auto *l = ui::label(this, tr(options[i].key), theme::BODY, LIST_X + 30, y + 60 + (float) i * 56);
                l->setMaxWidth(LIST_W + SIDE_W);
                optionLabels.push_back(l);
            }
            for (int i = 0; i < STAGES; i++) {
                auto *l = ui::label(this, "", theme::LABEL, LIST_X, TOP + (float) i * ROW);
                l->setMaxWidth(LIST_W);
                l->setVisibility(Visibility::Hidden);
                stageLabels.push_back(l);
            }
            detail = ui::label(this, "", theme::CAPTION, SIDE_X, TOP, ui::Weight::Regular, theme::textSecondary());
            detail->setMaxWidth(SIDE_W);
            detail->setMaxLines(9);
            verdict = ui::label(this, "", theme::LABEL, SIDE_X, TOP + 640, ui::Weight::SemiBold);
            verdict->setMaxWidth(SIDE_W);
            verdict->setMaxLines(2);
            done = ui::label(this, "", theme::BODY, LIST_X, TOP + (float) STAGES * ROW + 30, ui::Weight::SemiBold);
            done->setMaxWidth(LIST_W);
            done->setMaxLines(3);
            preview = new RectangleShape(FloatRect(SIDE_X, TOP + 300, 2, 2));
            preview->setVisibility(Visibility::Hidden);
            add(preview);
            startHints = screens::hintBar(this, {{A::Confirm, tr("diagnostics.hwdec_test.start")},
                                                 {A::Back, tr("common.back")}});
            stepHints = screens::hintBar(this, {{A::Confirm, tr("diagnostics.hwdec_test.next")},
                                                {A::Back, tr("common.back")}});
            stepHints->setVisibility(Visibility::Hidden);
            bind();
        }

        ~HwdecTestScreen() override {
            preview->setTexture(nullptr);
        }

        const char *name() const override { return "hwdec-test"; }

        void handleInput(const InputEvent &e) override {
            if (e.repeat) {
                return;
            }
            if (e.button == PadButton::Circle) {
                app.pop();
                return;
            }
            if (!started) {
                if (e.button == PadButton::Up || e.button == PadButton::Down) {
                    int f = focus + (e.button == PadButton::Up ? -1 : 1);
                    if (f >= 0 && f < (int) options.size()) {
                        focus = f;
                        bind();
                    }
                } else if (e.button == PadButton::Cross) {
                    begin();
                }
                return;
            }
            if (e.button == PadButton::Cross && !finished) {
                next();
            }
        }

    private:
        void begin() {
            std::string why;
            const Choice &c = options[(size_t) focus];
            if (!hwdec::Broker::get().testBegin(c.shape, c.frame, why)) {
                intro->setText(tr("diagnostics.hwdec_test.unavailable", {why}));
                intro->setColor(theme::danger());
                intro->setMaxLines(3);
                redraw();
                return;
            }
            started = true;
            stage = 1;
            intro->setText(tr(c.key));
            intro->setColor(theme::textSecondary());
            for (auto *l: optionLabels) {
                l->setVisibility(Visibility::Hidden);
            }
            bind();
        }

        void next() {
            if (stage == 10) {   // the screen's own stage: show the copied picture
                int w = 0, h = 0;
                texture = previewTexture(picture, w, h);
                if (texture != nullptr) {
                    preview->setTexture(texture.get(), true);
                    preview->setTextureRect(IntRect(0, 0, w, h));
                    preview->setSize((float) w, (float) h);
                    preview->setVisibility(Visibility::Visible);
                }
                results[9] = texture != nullptr ? Result::Passed : Result::Failed;
                detail->setText(texture != nullptr ? tr("diagnostics.hwdec_test.shown") : "");
                LOG_I("hwdec", "self-test stage 10 %s: the picture %s", texture != nullptr ? "passed" : "FAILED",
                      texture != nullptr ? "is shown" : "could not be shown");   // i18n-exempt: log text
                stage = 11;
                bind();
                return;
            }
            hwdec::TestStep r = hwdec::Broker::get().testStep(picture);
            if (r.stage >= 1 && r.stage <= STAGES) {
                results[r.stage - 1] = r.ok ? Result::Passed : Result::Failed;
            }
            detail->setText(r.text);
            if (r.stage == 9 && r.ok) {
                verdict->setText(tr(picture.matches ? "diagnostics.hwdec_test.matches" : "diagnostics.hwdec_test.differs"));
                verdict->setColor(picture.matches ? theme::success() : theme::danger());
            }
            if (r.finished) {
                finished = true;
                done->setText(r.ok ? tr("diagnostics.hwdec_test.done")
                                   : tr("diagnostics.hwdec_test.failed", {std::to_string(r.stage)}));
                done->setColor(r.ok ? theme::success() : theme::danger());
            } else {
                stage = r.stage == 9 ? 10 : r.stage + 1;
            }
            bind();
        }

        void bind() {
            for (size_t i = 0; i < optionLabels.size(); i++) {
                bool on = (int) i == focus;
                optionLabels[i]->setText((on ? "\xE2\x80\xBA  " : "    ") + tr(options[i].key));
                optionLabels[i]->setColor(on ? theme::accent() : theme::textPrimary());
            }
            for (int i = 0; i < STAGES && started; i++) {
                ui::Label *l = stageLabels[(size_t) i];
                const char *mark = results[i] == Result::Passed ? "\xE2\x9C\x93" : results[i] == Result::Failed ? "\xE2\x9C\x97"
                                   : (i + 1 == stage && !finished) ? "\xE2\x80\xBA" : "\xC2\xB7";
                l->setText(std::string(mark) + "  " + std::to_string(i + 1) + "  " + tr(STAGE_KEYS[i]));
                l->setColor(results[i] == Result::Passed ? theme::success() : results[i] == Result::Failed ? theme::danger()
                            : (i + 1 == stage && !finished) ? theme::accent() : theme::textSecondary());
                l->setVisibility(Visibility::Visible);
            }
            if (started) {
                intro->setPosition(LIST_X, TOP - 50);
                startHints->setVisibility(Visibility::Hidden);
                stepHints->setVisibility(finished ? Visibility::Hidden : Visibility::Visible);
            }
            redraw();
        }

        enum class Result { None, Passed, Failed };

        std::vector<Choice> options;
        std::vector<ui::Label *> optionLabels;
        std::vector<ui::Label *> stageLabels;
        ui::Label *intro = nullptr;
        ui::Label *detail = nullptr;
        ui::Label *verdict = nullptr;
        ui::Label *done = nullptr;
        ui::HintBar *startHints = nullptr;
        ui::HintBar *stepHints = nullptr;
        RectangleShape *preview = nullptr;
        std::shared_ptr<c2d::Texture> texture;
        hwdec::TestPicture picture;
        Result results[STAGES] = {};
        int focus = 0;
        int stage = 0;
        bool started = false;
        bool finished = false;
    };
}

namespace screens {
    Screen *makeHwdecTest(App &app) {
        return new HwdecTestScreen(app);
    }
}
