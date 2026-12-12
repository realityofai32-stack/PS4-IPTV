#include <algorithm>
#include <cmath>

#include "components.h"
#include "scroll_math.h"
#include "widgets.h"
#include "focus_colors.h"
#include "../i18n/i18n.h"
#include "../core/utf8.h"
#include "../platform/clock.h"

using namespace c2d;

namespace ui {

    RectangleShape *box(C2DObject *parent, const FloatRect &rect, const Color &color, float radius) {
        auto *r = new RectangleShape(rect);
        r->setFillColor(color);
        if (radius > 0) {
            r->setCornersRadius(radius);
            r->setCornerPointCount(8);
        }
        if (parent) {
            parent->add(r);
        }
        return r;
    }

    Label *label(C2DObject *parent, const std::string &text, unsigned size, float x, float y, Weight weight,
                 Color color) {
        auto *l = new Label(text, size, weight, color);
        l->setPosition(x, y);
        if (parent) {
            parent->add(l);
        }
        return l;
    }

    C2DObject *background(C2DObject *parent) {
        // one flat colour: the old gradient spanned three colour levels, which shows as three bands on a TV
        auto *g = new RectangleShape(FloatRect(0, 0, theme::SCREEN_W, theme::SCREEN_H));
        g->setFillColor(theme::background());
        if (parent) {
            parent->add(g);
        }
        return g;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    ButtonGlyph::ButtonGlyph(Glyph glyph, float s) : RectangleShape(FloatRect(0, 0, s, s)) {
        setFillColor(theme::none());
        const Color fg = theme::textPrimary();
        const float t = std::max(1.5f, std::round(s * 0.07f * 2) / 2);
        // V7 design: a dark cap with a quiet edge, the symbol in its DualShock colour
        auto *cap = new CircleShape(s / 2.0f - 1);
        cap->setPosition(1, 1);
        cap->setFillColor(theme::surfaceElevated());
        cap->setOutlineColor(theme::divider());
        cap->setOutlineThickness(1);
        cap->setPointCount(24);
        add(cap);
        const float c = s / 2.0f;
        switch (glyph) {
            case Glyph::Cross: {
                for (float angle: {45.0f, -45.0f}) {
                    auto *bar = new RectangleShape(FloatRect(c, c, s * 0.46f, t));
                    bar->setOrigin(Origin::Center);
                    bar->setRotation(angle);
                    bar->setFillColor(theme::padCross());
                    add(bar);
                }
                break;
            }
            case Glyph::Circle: {
                auto *ring = new CircleShape(s * 0.22f);
                ring->setOrigin(Origin::Center);
                ring->setPosition(c, c);
                ring->setFillColor(theme::none());
                ring->setOutlineColor(theme::padCircle());
                ring->setOutlineThickness(t);
                ring->setPointCount(24);
                add(ring);
                break;
            }
            case Glyph::Square: {
                auto *sq = new RectangleShape(FloatRect(c, c, s * 0.40f, s * 0.40f));
                sq->setOrigin(Origin::Center);
                sq->setFillColor(theme::none());
                sq->setOutlineColor(theme::padSquare());
                sq->setOutlineThickness(t);
                add(sq);
                break;
            }
            case Glyph::Triangle: {
                auto *tri = new ConvexShape(3);
                float r = s * 0.25f;
                tri->setPoint(0, Vector2f(c, c - r));
                tri->setPoint(1, Vector2f(c + r * 0.95f, c + r * 0.62f));
                tri->setPoint(2, Vector2f(c - r * 0.95f, c + r * 0.62f));
                tri->setFillColor(theme::none());
                tri->setOutlineColor(theme::padTriangle());
                tri->setOutlineThickness(t);
                add(tri);
                break;
            }
            case Glyph::DPadLeft:
            case Glyph::DPadRight: {
                // the arrow head of one d-pad direction (filled, in the text colour)
                const float r = s * 0.19f;
                const float dir = glyph == Glyph::DPadLeft ? -1.0f : 1.0f;
                auto *head = new ConvexShape(3);
                head->setPoint(0, Vector2f(c + dir * r, c));
                head->setPoint(1, Vector2f(c - dir * r * 0.75f, c - r));
                head->setPoint(2, Vector2f(c - dir * r * 0.75f, c + r));
                head->setFillColor(fg);
                add(head);
                break;
            }
            default: {
                // shoulder / options buttons: a text pill instead of a round cap
                remove(cap);
                delete cap;
                const char *txt = glyph == Glyph::L1 ? "L1" : glyph == Glyph::R1 ? "R1" : glyph == Glyph::L2 ? "L2"
                                  : glyph == Glyph::R2 ? "R2" : glyph == Glyph::R3 ? "R3" : glyph == Glyph::DPad ? "D-PAD"
                                  : "OPTIONS";
                const bool small = glyph == Glyph::Options || glyph == Glyph::DPad;
                const unsigned ts = (unsigned) std::round(s * (small ? 0.36f : 0.42f));
                auto *l = new Label(txt, ts, Weight::SemiBold, fg);
                float w = std::max(s, l->width() + s * 0.6f);
                setSize(w, s);
                // a small key: rounded corners and a quiet edge (OPTIONS, L1, R1)
                auto *pill = box(nullptr, FloatRect(1, 1, w - 2, s - 2), theme::surfaceElevated(), s * 0.22f);
                pill->setOutlineColor(theme::divider());
                pill->setOutlineThickness(1);
                add(pill);
                l->setAlign(Align::Center, w);
                l->setPosition(0, Label::centerOffset(ts, s));
                add(l);
                break;
            }
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    KeyCap::KeyCap(const std::string &text, float s) : RectangleShape(FloatRect(0, 0, s, s)) {
        setFillColor(theme::none());
        const unsigned size = (unsigned) std::round(s * 0.42f);
        auto *l = new Label(text, size, Weight::SemiBold, theme::textPrimary());
        float w = std::max(s, l->width() + s * 0.5f);
        setSize(w, s);
        auto *cap = box(nullptr, FloatRect(0, 0, w, s), theme::surfaceElevated(), std::round(s * 0.22f));
        cap->setOutlineColor(theme::divider());
        cap->setOutlineThickness(1.5f);
        add(cap);
        l->setAlign(Align::Center, w);
        l->setPosition(0, Label::centerOffset(size, s));
        add(l);
    }

    namespace {
        Glyph glyphOf(PadButton b) {
            switch (b) {
                case PadButton::Cross:
                    return Glyph::Cross;
                case PadButton::Circle:
                    return Glyph::Circle;
                case PadButton::Square:
                    return Glyph::Square;
                case PadButton::Triangle:
                    return Glyph::Triangle;
                case PadButton::L1:
                    return Glyph::L1;
                case PadButton::R1:
                    return Glyph::R1;
                case PadButton::L2:
                    return Glyph::L2;
                case PadButton::R2:
                    return Glyph::R2;
                case PadButton::Options:
                    return Glyph::Options;
                case PadButton::R3:
                    return Glyph::R3;
                case PadButton::Left:
                    return Glyph::DPadLeft;
                case PadButton::Right:
                    return Glyph::DPadRight;
                default:
                    return Glyph::DPad;
            }
        }

        std::vector<HintBar *> &bars() {
            static std::vector<HintBar *> list;
            return list;
        }
    }

    float actionGlyph(C2DObject *parent, actions::Action action, float x, float y, float size,
                      actions::Device device) {
        const actions::Binding &b = actions::binding(action);
        float start = x;
        if (device == actions::Device::Keyboard) {
            if (!actions::hasKeyboard(action)) {
                return 0;
            }
            for (int i = 0; i < 2; i++) {
                if (b.keys[i].kind == actions::KeyKind::None) {
                    continue;
                }
                if (x > start) {
                    x += 6;
                }
                auto *k = new KeyCap(actions::keyLabel(b.keys[i], i18n::tr("keys.space")), size);
                k->setPosition(x, y);
                parent->add(k);
                x += k->getSize().x;
            }
            return x - start;
        }
        auto *g = new ButtonGlyph(b.dpad ? Glyph::DPad : glyphOf(b.pad), size);
        g->setPosition(x, y);
        parent->add(g);
        x += g->getSize().x;
        if (!b.dpad && b.pad2 != PadButton::Count) {
            auto *g2 = new ButtonGlyph(glyphOf(b.pad2), size);
            g2->setPosition(x + 6, y);
            parent->add(g2);
            x += 6 + g2->getSize().x;
        }
        return x - start;
    }

    HintBar::HintBar() : RectangleShape(FloatRect(theme::SAFE_X, theme::SCREEN_H - theme::SAFE_Y - 40,
                                                  theme::SCREEN_W - 2 * theme::SAFE_X, 40)) {
        setFillColor(theme::none());
        bars().push_back(this);
    }

    HintBar::~HintBar() {
        auto &list = bars();
        list.erase(std::remove(list.begin(), list.end(), this), list.end());
    }

    void HintBar::setHints(const std::vector<Hint> &hints) {
        if (hints == current && drawnFor == actions::tracker().active() && (!hints.empty() || getChilds().empty())) {
            return;
        }
        current = hints;
        rebuild();
    }

    void HintBar::setShortcuts(const std::vector<actions::Action> &shortcuts) {
        extra = shortcuts;
    }

    std::vector<actions::Action> HintBar::declared(const C2DObject *owner) {
        std::vector<actions::Action> out;
        if (owner == nullptr) {
            return out;
        }
        for (HintBar *b: bars()) {
            if (b->ownerScreen != owner) {
                continue;
            }
            for (const Hint &h: b->current) {
                out.push_back(h.action);
            }
            out.insert(out.end(), b->extra.begin(), b->extra.end());
        }
        return out;
    }

    void HintBar::refreshAll() {
        for (HintBar *b: bars()) {
            if (b->drawnFor != actions::tracker().active()) {
                b->rebuild();
            }
        }
    }

    void HintBar::rebuild() {
        drawnFor = actions::tracker().active();
        // regular spacing first; a compact layout when the hints do not fit (longer translations)
        const struct {
            unsigned size;
            float gap;
        } layouts[] = {{theme::CAPTION, 34}, {20, 20}};
        for (const auto &layout: layouts) {
            for (auto *child: getChilds()) {
                remove(child);
                delete child;
            }
            float x = 0;
            bool any = false;
            for (const auto &h: current) {
                float w = actionGlyph(this, h.action, x, (getSize().y - GLYPH) / 2, GLYPH, drawnFor);
                if (w <= 0) {
                    continue;   // no key for it on this device: not shown
                }
                any = true;
                x += w + 12;
                auto *l = label(this, h.text, layout.size, x, Label::centerOffset(layout.size, 40), Weight::Regular,
                                theme::textSecondary());
                x += l->width() + layout.gap;
            }
            width = any ? x - layout.gap : 0;
            if (width <= getSize().x) {
                break;
            }
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    Button::Button(const std::string &text, const FloatRect &rect, bool isPrimary)
            : RectangleShape(rect), primary(isPrimary) {
        setCornersRadius(theme::RADIUS_BUTTON);
        setCornerPointCount(8);
        caption = new Label(text, theme::BUTTON_TEXT, Weight::SemiBold, theme::textPrimary());
        caption->setAlign(Align::Center, rect.width);
        add(caption);
        fit();
        refresh();
    }

    void Button::setIcon(Pict kind) {
        if (icon && icon->kind() == kind) {
            return;
        }
        if (icon) {
            remove(icon);
            delete icon;
            icon = nullptr;
        }
        if (kind != Pict::None) {
            icon = new Pictogram(kind, iconSize(), theme::textPrimary());
            add(icon);
        }
        fit();
        refresh();
    }

    float Button::iconSize() const {
        return std::round(std::min(26.0f, getSize().y * 0.36f));
    }

    // NG16-FIX1: one text size in every language: a longer caption (a translation, "Resume offline 1:02:15") makes the
    // button wider instead of its text smaller or shortened
    void Button::fit() {
        const float iconW = icon ? iconSize() + ICON_GAP : 0;
        caption->setMaxWidth(0);
        const unsigned size = theme::BUTTON_TEXT;
        caption->setCharSize(size);
        if (caption->width() > getSize().x - 32 - iconW) {
            setSize(std::ceil(caption->width() + 32 + iconW), getSize().y);
            shape();
        }
        const float room = getSize().x - 32 - iconW;
        caption->setMaxWidth(room);
        const float y = Label::centerOffset(size, getSize().y);
        if (!icon) {
            caption->setAlign(Align::Center, getSize().x);
            caption->setPosition(0, y);
            return;
        }
        // the icon and the caption centred together
        const float total = iconW + std::min(room, caption->width());
        const float x = std::round((getSize().x - total) / 2);
        icon->setPosition(x, std::round((getSize().y - iconSize()) / 2));
        caption->setAlign(Align::Left, 0);
        caption->setPosition(x + iconW, y);
    }

    void Button::setFocused(bool f) {
        focused = f;
        refresh();
    }

    void Button::setEnabled(bool e) {
        enabled = e;
        refresh();
    }

    void Button::setText(const std::string &text) {
        if (text != caption->getText()) {
            caption->setText(text);
            fit();
        }
    }

    void Button::setWidth(float w) {
        if (w == getSize().x) {
            return;
        }
        setSize(w, getSize().y);
        shape();
        fit();
    }

    void Button::setHero(bool h) {
        if (h == hero) {
            return;
        }
        hero = h;
        if (hero && ring == nullptr) {
            ring = box(this, FloatRect(0, 0, 1, 1), theme::none(), 0);
            ring->setCornerPointCount(10);
            ring->setOutlineThickness(theme::ROW_FOCUS_BORDER);
        }
        setCornerPointCount(hero ? 10 : 8);
        shape();
        refresh();
    }

    void Button::shape() {
        const Vector2f s = getSize();
        setCornersRadius(hero ? s.y / 2.0f : theme::RADIUS_BUTTON);
        if (ring) {
            const float g = HERO_RING_GAP;
            ring->setPosition(-g, -g);
            ring->setSize(s.x + 2 * g, s.y + 2 * g);
            ring->setCornersRadius(s.y / 2.0f + g);
        }
    }

    float Button::fitWidth(float minWidth, float maxWidth) {
        caption->setMaxWidth(0);
        caption->setCharSize(theme::BUTTON_TEXT);
        const float iconW = icon ? iconSize() + ICON_GAP : 0;
        float w = std::round(std::min(maxWidth, std::max(minWidth, caption->width() + iconW + 2 * PADDING)));
        setWidth(w);
        fit();   // also when the width stays: the caption was measured at its full size
        return w;
    }

    void Button::setDanger(bool d) {
        if (d != danger) {
            danger = d;
            refresh();
        }
    }

    void Button::setPrimary(bool p) {
        if (p != primary) {
            primary = p;
            refresh();
        }
    }

    void Button::refresh() {
        // ui/focus_style.h: the focused button has the accent ring; the primary one is light at rest
        namespace F = focus;
        const F::Role role = danger ? F::Role::Danger
                             : hero ? (primary ? F::Role::HeroPrimary : F::Role::HeroSecondary)
                             : primary ? F::Role::Primary : F::Role::Secondary;
        F::Look l = F::look(role, focused, false, enabled);
        if (hero && ring) {
            // v0.5.0: the ring outside, with a dark gap; the pill itself has no edge
            setOutlineThickness(0);
            ring->setOutlineColor(theme::accent());
            ring->setVisibility(focused && enabled ? c2d::Visibility::Visible : c2d::Visibility::Hidden);
        } else {
            setOutlineThickness(F::ringWidth(l));
            setOutlineColor(F::ringColor(l));
        }
        setFillColor(F::color(l.fill));
        caption->setColor(F::color(l.text));
        if (icon) {
            icon->setColor(F::color(l.text));
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    Monogram::Monogram(float size, unsigned fontSize) : RectangleShape(FloatRect(0, 0, size, size)) {
        setCornersRadius(size * 0.18f);
        setCornerPointCount(8);
        letters = new Label("", fontSize, Weight::SemiBold, theme::textStrong());
        letters->setAlign(Align::Center, size);
        letters->setPosition(0, Label::centerOffset(fontSize, size));
        add(letters);
        setFillColor(theme::surfaceElevated());
    }

    std::string Monogram::initials(const std::string &name) {
        std::u32string s = utf8::decode(name);
        std::vector<std::u32string> words;
        std::u32string w;
        for (char32_t c: s) {
            bool sep = c == U' ' || c == U'|' || c == U'-' || c == U'_' || c == U'.' || c == U'(' || c == U')'
                       || c == U'[' || c == U']';
            if (sep) {
                if (!w.empty()) {
                    words.push_back(w);
                }
                w.clear();
            } else {
                w.push_back(c);
            }
        }
        if (!w.empty()) {
            words.push_back(w);
        }
        // drop a country/provider prefix such as "TR:" or "UK:"
        if (words.size() > 1 && words[0].size() <= 4 && words[0].back() == U':') {
            words.erase(words.begin());
        }
        std::string out;
        for (size_t i = 0; i < words.size() && i < 2; i++) {
            char32_t c = words[i][0];
            if (c == U':') {
                continue;
            }
            if (c >= 'a' && c <= 'z') {
                c -= 32;
            }
            out += utf8::encode(c);
        }
        return out.empty() ? "?" : out;
    }

    Color Monogram::color(const std::string &name) {
        uint32_t h = 2166136261u;
        for (unsigned char c: name) {
            h = (h ^ c) * 16777619u;
        }
        return theme::monogram(h);
    }

    void Monogram::setName(const std::string &name) {
        if (name == current) {
            return;
        }
        current = name;
        letters->setText(initials(name));
        setFillColor(color(name));
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    LogoView::LogoView(const FloatRect &rect, unsigned initialsSize, float pad, float upscale)
            : RectangleShape(rect), padding(pad), maxUpscale(upscale) {
        setCornersRadius(std::min(rect.width, rect.height) * 0.16f);
        setCornerPointCount(8);
        setFillColor(theme::logoTile());
        image = new RectangleShape(FloatRect(0, 0, 1, 1));
        image->setFillColor(theme::untinted());
        image->setVisibility(Visibility::Hidden);
        add(image);
        initials = new Label("", initialsSize, Weight::SemiBold, theme::textStrong());
        initials->setAlign(Align::Center, rect.width);
        initials->setMaxWidth(rect.width - 8);
        initials->setPosition(0, Label::centerOffset(initialsSize, rect.height));
        add(initials);
    }

    void LogoView::set(const std::string &name, const std::shared_ptr<Texture> &texture, const Vector2i &size) {
        bool hasImage = texture != nullptr && size.x > 0 && size.y > 0;
        if (name == currentName && hasImage == showingImage && (!hasImage || texture == shown)) {
            return;   // unchanged: rows are rebound on every move, keep that free
        }
        currentName = name;
        showingImage = hasImage;
        if (!hasImage) {
            // the hidden image shape still points at `shown`, which stays referenced until replaced
            image->setVisibility(Visibility::Hidden);
            initials->setText(Monogram::initials(name));
            initials->setVisibility(Visibility::Visible);
            setFillColor(Monogram::color(name));
            return;
        }
        if (texture != shown) {
            image->setTexture(texture.get(), true);
            image->setTextureRect(IntRect(0, 0, size.x, size.y));
            shown = texture;   // the previous texture is released only now
        }
        // Logo: the whole logo inside the padding, centred, enlarged at most maxUpscale - never cropped
        fit::Options o;
        o.padding = padding;
        o.maxUpscale = maxUpscale;
        fit::Placement p = fit::place(fit::Mode::Logo, (float) size.x, (float) size.y, getSize().x, getSize().y, o);
        const fit::Rect d = fit::pixelSnap(p.dst);
        image->setSize(d.w, d.h);
        image->setPosition(d.x, d.y);
        image->setVisibility(p.valid ? Visibility::Visible : Visibility::Hidden);
        initials->setVisibility(Visibility::Hidden);
        setFillColor(theme::logoTile());
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    ScrollBar::ScrollBar(float x, float y, float height) : RectangleShape(FloatRect(x, y, WIDTH, height)) {
        setCornersRadius(WIDTH / 2);
        setCornerPointCount(6);
        setFillColor(theme::scrollTrack());
        thumb = box(this, FloatRect(0, 0, WIDTH, WIDTH * 8), theme::scrollThumb(), WIDTH / 2);
        thumb->setCornerPointCount(6);
        setVisibility(Visibility::Hidden);
    }

    void ScrollBar::setRange(int total, int visible, int first) {
        scroll::Thumb t = scroll::thumb(getSize().y, total, visible, first, 48);
        setVisibility(t.visible ? Visibility::Visible : Visibility::Hidden);
        if (t.visible) {
            thumb->setSize(WIDTH, std::round(t.length));
            thumb->setPosition(0, std::round(t.offset));
        }
    }

    void ScrollBar::setActive(bool a) {
        active = a;
        thumb->setFillColor(active ? theme::scrollThumb() : theme::scrollThumbIdle());
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    Spinner::Spinner(float size) : RectangleShape(FloatRect(0, 0, size * 3.6f, size)) {
        setFillColor(theme::none());
        for (int i = 0; i < 3; i++) {
            dots[i] = new CircleShape(size / 2.0f);
            dots[i]->setPointCount(16);
            dots[i]->setPosition((float) i * size * 1.3f, 0);
            dots[i]->setFillColor(theme::textMuted());
            add(dots[i]);
        }
    }

    bool Spinner::tick(double now) {
        int p = (int) (now / 0.12) % 6;  // ~8 visual steps per second: cheap redraws
        if (p == phase) {
            return false;
        }
        phase = p;
        for (int i = 0; i < 3; i++) {
            bool lit = (p % 3) == i;
            dots[i]->setFillColor(lit ? theme::accent() : theme::textMuted());
        }
        return true;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    PosterView::PosterView(const FloatRect &rect, unsigned textSize) : RectangleShape(rect) {
        setCornersRadius(theme::RADIUS_SMALL);
        setCornerPointCount(8);
        setFillColor(theme::surfaceElevated());
        image = new RectangleShape(FloatRect(0, 0, 1, 1));
        image->setFillColor(theme::untinted());
        image->setVisibility(Visibility::Hidden);
        add(image);
        fallback = new Label("", textSize, Weight::SemiBold, theme::textSecondary());
        fallback->setAlign(Align::Center, rect.width);
        fallback->setMaxWidth(rect.width - 20);
        fallback->setMaxLines(4);
        add(fallback);
        barTrack = box(this, FloatRect(10, rect.height - 16, rect.width - 20, 6), theme::progressTrackOnImage(), 3);
        barFill = box(barTrack, FloatRect(0, 0, 1, 6), theme::accent(), 3);
        barTrack->setVisibility(Visibility::Hidden);
        float r = std::max(12.0f, rect.width * 0.09f);
        badge = new CircleShape(r);
        badge->setPointCount(20);
        badge->setFillColor(theme::success());
        badge->setPosition(rect.width - 2 * r - 8, 8);
        add(badge);
        badgeMark = new Label("\xE2\x9C\x93", (unsigned) (r * 1.3f), Weight::SemiBold, theme::textStrong());  // check mark
        badgeMark->setAlign(Align::Center, 2 * r);
        badgeMark->setPosition(0, Label::centerOffset((unsigned) (r * 1.3f), 2 * r));
        badge->add(badgeMark);
        badge->setVisibility(Visibility::Hidden);
        downloadBadge = new CircleShape(r);
        downloadBadge->setPointCount(20);
        downloadBadge->setFillColor(theme::overlayPanel());
        downloadBadge->setOutlineColor(theme::accent());
        downloadBadge->setOutlineThickness(2);
        downloadBadge->setPosition(8, 8);
        add(downloadBadge);
        auto *arrow = new Label("\xE2\x86\x93", (unsigned) (r * 1.3f), Weight::SemiBold, theme::accentText());  // down arrow
        arrow->setAlign(Align::Center, 2 * r);
        arrow->setPosition(0, Label::centerOffset((unsigned) (r * 1.3f), 2 * r));
        downloadBadge->add(arrow);
        downloadBadge->setVisibility(Visibility::Hidden);
    }

    void PosterView::setDownloaded(bool downloaded) {
        downloadBadge->setVisibility(downloaded ? Visibility::Visible : Visibility::Hidden);
    }

    void PosterView::set(const std::string &title, const std::shared_ptr<Texture> &texture, const Vector2i &size) {
        bool hasImage = texture != nullptr && size.x > 0 && size.y > 0;
        if (title == currentTitle && hasImage == showingImage && (!hasImage || texture == shown)) {
            return;
        }
        currentTitle = title;
        showingImage = hasImage;
        if (!hasImage) {
            image->setVisibility(Visibility::Hidden);   // keeps pointing at `shown`, still referenced
            fallback->setText(title);
            fallback->setPosition(0, std::round((getSize().y - fallback->height()) / 2));
            fallback->setVisibility(Visibility::Visible);
            return;
        }
        if (texture != shown) {
            image->setTexture(texture.get(), true);
            shown = texture;
        }
        place(size);
        image->setVisibility(Visibility::Visible);
        fallback->setVisibility(Visibility::Hidden);
    }

    void PosterView::place(const Vector2i &size) {
        shownSize = size;
        // Poster: a portrait poster fills a tile of (nearly) its shape and is shown whole in any other tile;
        // Cover: always fill (episode stills in a 16:9 tile)
        fit::Options o;
        o.anchorY = anchor;
        fit::Placement p = fit::place(cover ? fit::Mode::Cover : fit::Mode::Poster, (float) size.x, (float) size.y,
                                      getSize().x, getSize().y, o);
        if (!p.valid) {
            image->setVisibility(Visibility::Hidden);
            return;
        }
        const fit::Rect d = fit::pixelSnap(p.dst);
        image->setTextureRect(texelRect(p.src));
        image->setSize(d.w, d.h);
        image->setPosition(d.x, d.y);
        bool fills = d.w >= getSize().x - 0.5f && d.h >= getSize().y - 0.5f;
        // artwork that fills the tile follows its rounded corners
        image->setCornersRadius(fills ? getCornersRadius() : 0);
        image->setCornerPointCount(8);
    }

    void PosterView::setCover(bool c, float anchorY) {
        cover = c;
        anchor = std::min(1.0f, std::max(0.0f, anchorY));
        if (showingImage) {
            place(shownSize);
        }
    }

    void PosterView::setFocusScale(float scale) {
        focusScale = scale;
    }

    void PosterView::setDimmed(bool d) {
        if (d != dimmed) {
            dimmed = d;
            image->setFillColor(dimmed ? theme::artworkDim() : theme::untinted());
        }
    }

    void PosterView::setProgress(float fraction) {
        bool show = fraction > 0.001f;
        barTrack->setVisibility(show ? Visibility::Visible : Visibility::Hidden);
        if (show) {
            float w = barTrack->getSize().x;
            barFill->setSize(std::max(6.0f, std::round(w * std::min(1.0f, fraction))), 6);
        }
    }

    void PosterView::setWatched(bool watched) {
        badge->setVisibility(watched ? Visibility::Visible : Visibility::Hidden);
    }

    void PosterView::setFocused(bool focused) {
        if (focused == lifted && getOutlineThickness() == (focused ? theme::FOCUS_BORDER : 0)) {
            return;
        }
        setOutlineColor(theme::accent());
        setOutlineThickness(focused ? theme::FOCUS_BORDER : 0);
        Vector2f p = getPosition();
        if (focusScale > 1.0f) {
            // grows around its centre (children scale with it): no animation, no shadow, no layout change
            float dx = getSize().x * (focusScale - 1.0f) / 2;
            float dy = getSize().y * (focusScale - 1.0f) / 2;
            p.x += (lifted ? dx : 0) - (focused ? dx : 0);
            p.y += (lifted ? dy : 0) - (focused ? dy : 0);
            setScale(focused ? focusScale : 1.0f, focused ? focusScale : 1.0f);
        } else {
            // a focused poster rises a little: a position change, no animation and no shadow
            p.y += (lifted ? theme::FOCUS_LIFT : 0) - (focused ? theme::FOCUS_LIFT : 0);
        }
        setPosition(p);
        lifted = focused;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////
    // Smooth scrolling and its clip region
    //
    // libcross2d has no clipping. Its GL2 renderer issues each object's draw call immediately (no batching), so
    // a GL scissor rectangle set before a list's children are drawn and removed after them clips exactly those
    // children. The scissor is used only while a list is gliding (a row is partially outside the list); a list
    // at rest draws exactly as before, unclipped.

    namespace {
        bool g_smooth = true;
        double g_scrollingUntil = 0;

        double clockNow() {
            return clockx::monotonic();
        }

#if defined(__PS4__) || defined(V7_UI_PREVIEW)
        struct Scissor {
            GLint x, y, w, h;
        };
        std::vector<Scissor> g_scissors;

        // screen rectangle in UI coordinates (= framebuffer pixels: the renderer's projection is the drawable size)
        void pushClip(const FloatRect &r) {
            GLint vp[4] = {0, 0, (GLint) theme::SCREEN_W, (GLint) theme::SCREEN_H};
            glGetIntegerv(GL_VIEWPORT, vp);
            Scissor s{(GLint) std::floor(r.left), (GLint) vp[3] - (GLint) std::ceil(r.top + r.height),
                      (GLint) std::ceil(r.width), (GLint) std::ceil(r.height)};
            if (!g_scissors.empty()) {
                // nested lists: the intersection
                const Scissor &o = g_scissors.back();
                GLint x2 = std::min(s.x + s.w, o.x + o.w);
                GLint y2 = std::min(s.y + s.h, o.y + o.h);
                s.x = std::max(s.x, o.x);
                s.y = std::max(s.y, o.y);
                s.w = std::max(0, x2 - s.x);
                s.h = std::max(0, y2 - s.y);
            }
            g_scissors.push_back(s);
            glEnable(GL_SCISSOR_TEST);
            glScissor(s.x, s.y, s.w, s.h);
        }

        void popClip() {
            if (g_scissors.empty()) {
                return;
            }
            g_scissors.pop_back();
            if (g_scissors.empty()) {
                glDisable(GL_SCISSOR_TEST);   // the renderer and mpv never see a scissor left behind
            } else {
                const Scissor &s = g_scissors.back();
                glScissor(s.x, s.y, s.w, s.h);
            }
        }
#else
        void pushClip(const FloatRect &) {}

        void popClip() {}
#endif

        // the list / grid area on screen, from the draw transform
        FloatRect screenRect(const Transform &combined, float w, float h, float marginX) {
            Vector2f a = combined.transformPoint(-marginX, 0);
            Vector2f b = combined.transformPoint(w + marginX, h);
            return {std::min(a.x, b.x), std::min(a.y, b.y), std::fabs(b.x - a.x), std::fabs(b.y - a.y)};
        }

        // focus borders and the poster lift reach a little outside the cells: kept visible at the sides
        const float CLIP_MARGIN_X = 12;
    }

    void ClipPanel::onDraw(Transform &transform, bool draw) {
        if (draw) pushClip(screenRect(transform * getTransform(),getSize().x,getSize().y,0));
        RectangleShape::onDraw(transform,draw);
        if (draw) popClip();
    }

    void setSmoothScrolling(bool on) {
        g_smooth = on;
    }

    bool smoothScrolling() {
        return g_smooth;
    }

    bool scrolling(double now) {
        return now < g_scrollingUntil;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    GridView::GridView(const FloatRect &rect, float cellW, float cellH, int columns, int visibleRows, Adapter *a,
                       int peekRows)
            : RectangleShape(rect), adapter(a), cols(std::max(1, columns)), rows(std::max(1, visibleRows)),
              peek(std::max(0, peekRows)) {
        setFillColor(theme::none());
        float usableW = rect.width - ScrollBar::WIDTH - ScrollBar::GAP;
        gapX = cols > 1 ? std::max(0.0f, (usableW - (float) cols * cellW) / (float) (cols - 1)) : 0;
        float gapY = rows > 1 ? std::max(0.0f, (rect.height - (float) rows * cellH) / (float) (rows - 1)) : 0;
        cellWidth = cellW;
        cellHeight = cellH;
        pitchY = cellH + gapY;
        extent = (float) rows * cellH + (float) (rows - 1) * gapY;
        // one extra row: while gliding, a row enters as another leaves (after the peek rows)
        for (int r = 0; r <= rows + peek; r++) {
            for (int c = 0; c < cols; c++) {
                C2DObject *cell = adapter->createCell(cellW, cellH);
                add(cell);
                cells.push_back(cell);
            }
        }
        bar = new ScrollBar(rect.width - ScrollBar::WIDTH, 0, rect.height);
        add(bar);
        binder.resize((int) cells.size());
        reload();
    }

    void GridView::reload() {
        int count = adapter->count();
        sel = count == 0 ? 0 : std::min(std::max(sel, 0), count - 1);
        layout(false);
    }

    void GridView::setSelected(int index) {
        int count = adapter->count();
        sel = count == 0 ? 0 : std::min(std::max(index, 0), count - 1);
        layout(false);   // a jump: no glide from unrelated content
    }

    bool GridView::navigate(int dx, int dy) {
        int target = scroll::gridMove(sel, dx, dy, cols, adapter->count());
        if (target < 0 || target == sel) {
            return false;
        }
        sel = target;
        layout(true);
        return true;
    }

    bool GridView::page(int pages) {
        int target = scroll::gridPage(sel, pages, rows, cols, adapter->count());
        if (target == sel) {
            return false;
        }
        sel = target;
        layout(true);
        return true;
    }

    void GridView::setFocused(bool f) {
        if (f != focus) {
            focus = f;
            bar->setActive(focus);
            layout(false);
        }
    }

    void GridView::layout(bool animate) {
        int count = adapter->count();
        int totalRows = count == 0 ? 0 : (count - 1) / cols + 1;
        // keep one row of context above/below while scrolling (selection in the middle row of three)
        firstRow = scroll::firstVisible(sel / cols, firstRow, rows, totalRows, rows >= 3 ? 1 : 0);
        float maxPos = (float) std::max(0, totalRows - rows);
        if (!animate || !g_smooth) {
            smooth.snap((float) firstRow);
        } else {
            smooth.pos = std::min(std::max(smooth.pos, 0.0f), maxPos);
        }
        binder.invalidate();   // data, selection or focus changed: every shown cell binds again
        place();
        bar->setRange(totalRows, rows, firstRow);
    }

    // positions and binds the cells for the drawn position smooth.pos: a cell is bound whenever it is shown for an
    // item it was not bound to (scroll::SlotBinder) - also a cell that becomes visible frames after the row offset
    // changed (the top row while gliding up)
    void GridView::place() {
        int count = adapter->count();
        int base = (int) std::floor(smooth.pos);
        float frac = smooth.pos - (float) base;
        const int drawn = rows + peek;
        const float drawnExtent = extent + (float) peek * pitchY;
        for (int r = 0; r <= drawn; r++) {
            float y = ((float) r - frac) * pitchY;
            bool rowShown = scroll::slotShown(r, drawn, frac, pitchY, cellHeight, drawnExtent);
            for (int c = 0; c < cols; c++) {
                int i = r * cols + c;
                int index = (base + r) * cols + c;
                C2DObject *cell = cells[(size_t) i];
                ((Transformable *) cell)->setPosition(std::round((float) c * (cellWidth + gapX)), std::round(y));
                if (rowShown && index < count) {
                    cell->setVisibility(Visibility::Visible);
                    if (binder.needsBind(i, index)) {
                        adapter->bindCell(cell, index, focus && index == sel);
                    }
                } else {
                    cell->setVisibility(Visibility::Hidden);
                }
            }
        }
    }

    void GridView::onUpdate() {
        double now = clockNow();
        if (!smooth.settled((float) firstRow)) {
            smooth.step((float) firstRow, lastUpdate < 0 ? 1.0 / 60 : now - lastUpdate);
            place();
            g_scrollingUntil = now + 0.05;   // keep drawing frames until settled
        }
        lastUpdate = now;
        RectangleShape::onUpdate();
    }

    void GridView::onDraw(Transform &transform, bool draw) {
        bool gliding = draw && isVisible() && !smooth.settled((float) firstRow);
        if (gliding) {
            // the peek rows glide with the others (the page's bottom fade hides where they end)
            pushClip(screenRect(transform * getTransform(), getSize().x, extent + (float) peek * pitchY, CLIP_MARGIN_X));
        }
        RectangleShape::onDraw(transform, draw);
        if (gliding) {
            popClip();
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    ListView::ListView(const FloatRect &rect, float rowHeight, float spacing, Adapter *a)
            : RectangleShape(rect), adapter(a) {
        setFillColor(theme::none());
        visibleRows = std::max(1, (int) ((rect.height + spacing) / (rowHeight + spacing)));
        rowH = rowHeight;
        pitch = rowHeight + spacing;
        extent = (float) visibleRows * rowHeight + (float) (visibleRows - 1) * spacing;
        // one extra row: while gliding, a row enters as another leaves
        for (int i = 0; i <= visibleRows; i++) {
            C2DObject *row = adapter->createRow(rowWidth(rect.width), rowHeight);
            add(row);
            rows.push_back(row);
        }
        // the bar spans exactly the rows, not the leftover space below the last one
        bar = new ScrollBar(rect.width - ScrollBar::WIDTH, 0, extent);
        add(bar);
        binder.resize((int) rows.size());
        reload();
    }

    void ListView::reload() {
        int count = adapter->count();
        sel = count == 0 ? 0 : std::min(std::max(sel, 0), count - 1);
        layout(false);
    }

    void ListView::setSelected(int index) {
        int count = adapter->count();
        sel = count == 0 ? 0 : std::min(std::max(index, 0), count - 1);
        layout(false);
    }

    bool ListView::moveSelection(int delta) {
        int count = adapter->count();
        if (count == 0) {
            return false;
        }
        int target = std::min(std::max(sel + delta, 0), count - 1);
        if (target == sel) {
            return false;
        }
        sel = target;
        layout(true);
        return true;
    }

    void ListView::setFocused(bool f) {
        if (f != focus) {
            focus = f;
            bar->setActive(focus);
            layout(false);
        }
    }

    void ListView::layout(bool animate) {
        int count = adapter->count();
        // keep one row of context above/below the selection while scrolling
        first = scroll::firstVisible(sel, first, visibleRows, count, visibleRows >= 5 ? 1 : 0);
        float maxPos = (float) std::max(0, count - visibleRows);
        if (!animate || !g_smooth) {
            smooth.snap((float) first);
        } else {
            smooth.pos = std::min(std::max(smooth.pos, 0.0f), maxPos);
        }
        binder.invalidate();   // data, selection or focus changed: every shown row binds again
        place();
        bar->setRange(count, visibleRows, first);
    }

    void ListView::place() {
        int count = adapter->count();
        int base = (int) std::floor(smooth.pos);
        float frac = smooth.pos - (float) base;
        for (int i = 0; i <= visibleRows; i++) {
            int index = base + i;
            auto *row = rows[(size_t) i];
            float y = ((float) i - frac) * pitch;
            ((Transformable *) row)->setPosition(0, std::round(y));
            bool shown = scroll::slotShown(i, visibleRows, frac, pitch, rowH, extent);
            if (shown && index < count) {
                row->setVisibility(Visibility::Visible);
                if (binder.needsBind(i, index)) {   // shown for another item than it was bound to (scroll::SlotBinder)
                    adapter->bindRow(row, index, index == sel, focus && index == sel);
                }
            } else {
                row->setVisibility(Visibility::Hidden);
            }
        }
    }

    void ListView::onUpdate() {
        double now = clockNow();
        if (!smooth.settled((float) first)) {
            smooth.step((float) first, lastUpdate < 0 ? 1.0 / 60 : now - lastUpdate);
            place();
            g_scrollingUntil = now + 0.05;
        }
        lastUpdate = now;
        RectangleShape::onUpdate();
    }

    void ListView::onDraw(Transform &transform, bool draw) {
        bool gliding = draw && isVisible() && !smooth.settled((float) first);
        if (gliding) {
            pushClip(screenRect(transform * getTransform(), getSize().x, extent, CLIP_MARGIN_X));
        }
        RectangleShape::onDraw(transform, draw);
        if (gliding) {
            popClip();
        }
    }
}
