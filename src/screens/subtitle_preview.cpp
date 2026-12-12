#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "subtitle_preview.h"
#include "../i18n/i18n.h"
#include "../platform/log.h"
#include "../ui/components.h"
#include "../ui/theme.h"
#include "../ui/widgets.h"

using namespace c2d;
using i18n::tr;

namespace screens {

    namespace {
        const float GAP = 16;          // between the screen and the "Actual size" caption
        const float CAPTION_H = 30;
        const float STRIP_H = 172;     // the actual-size strip: one line at the largest size fits
        const int TV_W = 1920, TV_H = 1080;

        // a calm "video": a dusk sky over a dark ground (the subtitle's contrast against light and dark picture)
        RectangleShape *scene(C2DObject *parent, const FloatRect &r) {
            auto *s = ui::box(parent, r, theme::previewScene(), theme::RADIUS);
            ui::fade(s, FloatRect(0, 0, r.width, r.height * 0.6f), theme::previewSky(), ui::Edge::Top);
            ui::fade(s, FloatRect(0, r.height * 0.55f, r.width, r.height * 0.45f), theme::previewGround(), ui::Edge::Bottom);
            s->setOutlineThickness(1);
            s->setOutlineColor(theme::divider());
            return s;
        }
    }

    float SubtitlePreview::height(float width) {
        return std::round(width * 9 / 16) + GAP + CAPTION_H + STRIP_H;
    }

    SubtitlePreview::SubtitlePreview(float x, float y, float width, const std::string &mpvConfigDir)
            : RectangleShape(FloatRect(x, y, width, height(width))), w(width), configDir(mpvConfigDir) {
        setFillColor(theme::none());
        screenH = std::round(width * 9 / 16);
        stripY = screenH + GAP + CAPTION_H;
        stripH = STRIP_H;
        screen = scene(this, FloatRect(0, 0, w, screenH));
        actualLabel = ui::label(this, tr("subtitle.preview_actual"), theme::LABEL - 2, 0, screenH + GAP, ui::Weight::Regular,
                                theme::textMuted());
        strip = scene(this, FloatRect(0, stripY, w, stripH));
        for (Layer *l: {&small, &actual}) {
            l->shape = new RectangleShape(FloatRect(0, 0, 1, 1));
            l->shape->setFillColor(theme::untinted());
            l->shape->setVisibility(Visibility::Hidden);
        }
        screen->add(small.shape);
        strip->add(actual.shape);
        unavailable = ui::label(this, tr("subtitle.preview_unavailable"), theme::LABEL - 2, 16, 16, ui::Weight::Regular,
                                theme::textSecondary());
        unavailable->setMaxWidth(w - 32);
        unavailable->setMaxLines(3);
        unavailable->setVisibility(Visibility::Hidden);
    }

    void SubtitlePreview::place(Layer &layer, const subrender::Picture &p, int cx, int cy, int cw, int ch, float x, float y) {
        cx = std::max(cx, 0);
        cy = std::max(cy, 0);
        cw = std::min(cw, p.w - cx);
        ch = std::min(ch, p.h - cy);
        if (p.empty() || cw <= 0 || ch <= 0 || cw > 2048 || ch > 2048) {
            layer.shape->setVisibility(Visibility::Hidden);
            return;
        }
        auto *tex = new C2DTexture(Vector2f((float) cw, (float) ch), Texture::Format::RGBA8);
        void *pixels = nullptr;
        int pitch = 0;
        if (!tex->available || tex->lock(nullptr, &pixels, &pitch) != 0 || pixels == nullptr) {
            delete tex;
            layer.shape->setVisibility(Visibility::Hidden);
            return;
        }
        for (int row = 0; row < ch; row++) {
            memcpy((uint8_t *) pixels + (size_t) row * (size_t) pitch,
                   p.rgba.data() + ((size_t) (cy + row) * (size_t) p.w + (size_t) cx) * 4, (size_t) cw * 4);
        }
        tex->unlock();
        free(tex->pixels);   // never locked again (as images/image_loader.cpp)
        tex->pixels = nullptr;
        std::shared_ptr<Texture> next(tex);
        layer.shape->setTexture(next.get(), true);
        layer.shape->setTextureRect(IntRect(0, 0, cw, ch));
        layer.texture = next;   // the old one goes after the shape has the new one
        layer.shape->setSize((float) cw, (float) ch);
        layer.shape->setPosition(std::round(x), std::round(y));   // whole pixels: drawn 1:1
        layer.shape->setVisibility(Visibility::Visible);
    }

    void SubtitlePreview::show(const substyle::Style &in, const std::string &sample) {
        const substyle::Style s = substyle::clamp(in);
        if (drawn && s == shown && sample == shownText) {
            return;
        }
        drawn = true;
        shown = s;
        shownText = sample;
        if (!renderer) {
            renderer.reset(new subrender::Renderer(configDir));
            if (!renderer->ok()) {
                LOG_W("subtitles", "preview: libass could not be started");
            }
        }
        subrender::Picture onScreen, onTv;
        const bool ok = renderer->ok() && renderer->render(s, sample, (int) w, (int) screenH, onScreen)
                        && renderer->render(s, sample.substr(0, sample.find('\n')), TV_W, TV_H, onTv);   // one line
        unavailable->setVisibility(ok ? Visibility::Hidden : Visibility::Visible);
        if (!ok) {
            small.shape->setVisibility(Visibility::Hidden);
            actual.shape->setVisibility(Visibility::Hidden);
            return;
        }
        // the small screen: the whole w x screenH picture, where libass put it
        place(small, onScreen, 0, 0, onScreen.w, onScreen.h, (float) onScreen.x, (float) onScreen.y);
        // actual size: the 1080p picture's text, its centre in the strip's centre (wider text is cut at the sides)
        const int sw = (int) w, sh = (int) stripH;
        const int cx = std::max(0, (onTv.w - sw) / 2), cy = std::max(0, (onTv.h - sh) / 2);
        const float x = onTv.w <= sw ? std::round((float) (sw - onTv.w) / 2) : 0;
        const float y = onTv.h <= sh ? std::round((float) (sh - onTv.h) / 2) : 0;
        place(actual, onTv, cx, cy, sw, sh, x, y);
    }
}
