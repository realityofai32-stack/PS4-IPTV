#include <algorithm>
#include <cstring>
#include <type_traits>
#include <cmath>

#include "components.h"
#include "focus_colors.h"
#include "icon_shapes.h"
#include "splash.h"

using namespace c2d;

namespace ui {

    ////////////////////////////////////////////////////////////////////////////////////////////////

    BrandMark::BrandMark(float h) : RectangleShape(FloatRect(0, 0, std::round(h * ASPECT), h)) {
        setFillColor(theme::none());
        auto *shape = new MeshShape();
        brandart::Mesh mesh;
        // soft edges a little under a pixel wide: crisp at header size, no stair-steps on the slanted strokes
        brandart::addMonogram(mesh, 0, 0, h, brandart::colorsOf(theme::accentPreset()), 0.9f);
        shape->set(mesh);
        add(shape);
    }

    Brand::Brand(const std::string &name, float markHeight, unsigned textSize)
            : RectangleShape(FloatRect(0, 0, 1, markHeight)) {
        setFillColor(theme::none());
        auto *mark = new BrandMark(markHeight);
        add(mark);
        float x = mark->getSize().x + std::round(markHeight * 0.32f);
        auto *l = new Label(name, textSize, Weight::SemiBold, theme::textStrong());
        l->setPosition(x, Label::centerOffset(textSize, markHeight));
        add(l);
        setSize(x + l->width(), markHeight);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    Chip::Chip(const std::string &text, float x, float y, float w, float h)
            : RectangleShape(FloatRect(x, y, std::max(w, h), h)), fixedWidth(w) {
        setCornersRadius(theme::RADIUS_BUTTON);
        setCornerPointCount(8);
        caption = new Label(text, theme::LABEL, Weight::SemiBold, theme::textSecondary());
        underline = new RectangleShape(FloatRect(0, 0, 1, UNDERLINE_H));
        underline->setFillColor(theme::accent());
        add(underline);
        add(caption);
        layout();
        setState(false, false);
    }

    void Chip::layout() {
        const float pad = PAD;
        float h = getSize().y;
        caption->setMaxWidth(0);
        float w = fixedWidth > 0 ? fixedWidth : std::round(caption->width() + 2 * pad);
        setSize(w, h);
        caption->setMaxWidth(w - 24);
        float line = std::min(caption->width(), w - 2 * pad);
        underline->setSize(line, UNDERLINE_H);
        underline->setPosition(std::round((w - line) / 2), h - UNDERLINE_H);
        caption->setAlign(Align::Center, w);
        caption->setPosition(0, Label::centerOffset(theme::LABEL, h));
    }

    void Chip::setText(const std::string &text) {
        if (text != caption->getText()) {
            caption->setText(text);
            layout();
        }
    }

    void Chip::setState(bool sel, bool foc) {
        selected = sel;
        focused = foc;
        focus::Look l = focus::look(focus::Role::Chip, focused, selected);   // ui/focus_style.h
        underline->setVisibility(l.edge == focus::Edge::Underline ? Visibility::Visible : Visibility::Hidden);
        setFillColor(focus::color(l.fill));
        setOutlineThickness(focus::ringWidth(l));
        setOutlineColor(focus::ringColor(l));
        caption->setColor(focus::color(l.text));
        caption->setWeight(selected || focused ? Weight::SemiBold : Weight::Regular);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    ProgressBar::ProgressBar(const FloatRect &rect, bool onImage) : RectangleShape(rect) {
        float r = rect.height / 2;
        setCornersRadius(r);
        setCornerPointCount(6);
        setFillColor(onImage ? theme::progressTrackOnImage() : theme::progressTrack());
        fill = new RectangleShape(FloatRect(0, 0, rect.height, rect.height));
        fill->setCornersRadius(r);
        fill->setCornerPointCount(6);
        fill->setFillColor(theme::accent());
        add(fill);
        setFraction(0);
    }

    void ProgressBar::setFraction(float f) {
        float w = getSize().x;
        float h = getSize().y;
        fill->setVisibility(f > 0.0005f ? Visibility::Visible : Visibility::Hidden);
        fill->setSize(std::max(h, std::round(w * std::min(1.0f, std::max(0.0f, f)))), h);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    namespace {
        Pict pictOf(Icon icon) {
            switch (icon) {
                case Icon::Search:
                    return Pict::Search;
                case Icon::Favorites:
                    return Pict::Star;
                case Icon::Downloads:
                    return Pict::Download;
                default:
                    return Pict::Settings;
            }
        }
    }

    IconButton::IconButton(Icon icon, float s) : RectangleShape(FloatRect(0, 0, s, s)) {
        setCornersRadius(theme::RADIUS_BUTTON);
        setCornerPointCount(8);
        const float g = std::round(s * 0.52f);
        glyph = new Pictogram(pictOf(icon), g, theme::textSecondary());
        glyph->setPosition(std::round((s - g) / 2), std::round((s - g) / 2));
        add(glyph);
        badge = new CircleShape(s * 0.17f);
        badge->setPointCount(20);
        badge->setPosition(s * 0.62f, -s * 0.04f);
        badge->setOutlineColor(theme::background());
        badge->setOutlineThickness(3);
        add(badge);
        badgeText = new Label("", (unsigned) std::round(s * 0.23f), Weight::SemiBold, theme::onAccent());
        badgeText->setAlign(Align::Center, s * 0.34f);
        badgeText->setPosition(0, Label::centerOffset((unsigned) std::round(s * 0.23f), s * 0.34f));
        badge->add(badgeText);
        setBadge(0);
        setFocused(false);
    }

    void IconButton::setFocused(bool f) {
        focused = f;
        refresh();
    }

    void IconButton::setCurrent(bool c) {
        current = c;
        refresh();
    }

    void IconButton::refresh() {
        // at rest only the icon; the page it opens is shown: an accent icon; focused: a tinted box and the ring
        focus::Look l = focus::look(focus::Role::Icon, focused);
        setFillColor(focus::color(l.fill));
        setOutlineThickness(focus::ringWidth(l));
        setOutlineColor(focus::ringColor(l));
        glyph->setColor(current && !focused ? theme::accent() : focused ? theme::textStrong() : theme::textSecondary());
        badge->setFillColor(theme::accent());
    }

    void IconButton::setBadge(int count) {
        badge->setVisibility(count > 0 ? Visibility::Visible : Visibility::Hidden);
        badgeText->setText(count > 9 ? "9+" : std::to_string(count));
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    // one item of the navigation: [icon] caption. Sections are boxed (a quiet box at rest; the section of the page:
    // tinted, strong, an accent icon and underline); Search is unboxed at rest. Focused: the tinted box and the ring.
    class NavTab : public RectangleShape {
    public:
        // padX: the side padding (< 0: the layout's; TopNav narrows it when long section names would not fit)
        NavTab(const std::string &text, Pict pict, float h, bool boxed, float padX = -1)
                : RectangleShape(FloatRect(0, 0, 1, h)) {
            using namespace layout::home;
            setCornersRadius(std::round(h / 2));   // a pill when focused
            setCornerPointCount(12);
            caption = new Label(text, theme::NAV_TEXT, Weight::SemiBold, theme::textSecondary());
            const float capW = caption->width();   // measured at the widest weight: no width jump on focus
            const float pad = padX >= 0 ? padX : boxed ? TAB_PAD : TAB_PAD - 4;
            const float iconW = pict == Pict::None ? 0 : NAV_ICON + NAV_ICON_GAP;
            const float w = std::round(pad + iconW + capW + pad + (boxed && padX < 0 ? TAB_PAD_EXTRA : 0));
            setSize(w, h);
            if (pict != Pict::None) {
                icon = new Pictogram(pict, NAV_ICON, theme::textSecondary());
                icon->setPosition(pad, std::round((h - NAV_ICON) / 2));
                add(icon);
            }
            caption->setPosition(pad + iconW, Label::centerOffset(theme::NAV_TEXT, h));
            add(caption);
            underline = new RectangleShape(FloatRect(pad, h - 6, w - 2 * pad, 2.5f));
            underline->setCornersRadius(1.25f);
            underline->setCornerPointCount(4);
            add(underline);
            setState(false, false);
        }

        void setState(bool current, bool focused) {
            const focus::Look l = focus::look(focus::Role::NavTab, focused, current);
            setFillColor(focus::color(l.fill));
            setOutlineThickness(0);   // NG16-FIX1: a soft tint, no ring (no button look)
            caption->setWeight(current || focused ? Weight::SemiBold : Weight::Regular);
            caption->setColor(focus::color(l.text));
            if (icon) {
                icon->setColor(current ? theme::accent() : focus::color(l.text));
            }
            underline->setFillColor(theme::accent());
            underline->setVisibility(l.edge == focus::Edge::Underline ? Visibility::Visible : Visibility::Hidden);
        }

        float width() const { return getSize().x; }

    private:
        Label *caption;
        Pictogram *icon = nullptr;
        RectangleShape *underline;
    };

    // NG28-FIX1: the active source in the navigation: [round mark with the initials] name; compact: the mark alone.
    // At rest quiet like the tabs; focused (Home only) the tabs' soft tint and an accent edge on the mark.
    class SourceChip : public RectangleShape {
    public:
        SourceChip(const std::string &name, const std::string &initials, float h)
                : RectangleShape(FloatRect(0, 0, h, h)) {
            setCornersRadius(std::round(h / 2));
            setCornerPointCount(12);
            const float d = MARK;
            mark = new CircleShape(d / 2);
            mark->setPointCount(32);
            mark->setPosition(std::round((h - d) / 2), std::round((h - d) / 2));
            add(mark);
            const unsigned ts = initials.size() > 2 ? 14 : 15;   // two letters (or one wide UTF-8 letter pair)
            letters = new Label(initials, ts, Weight::SemiBold, theme::textStrong());
            letters->setAlign(Align::Center, d);
            letters->setPosition(0, Label::centerOffset(ts, d));
            mark->add(letters);
            caption = new Label(name, NAME_SIZE, Weight::SemiBold, theme::textSecondary());
            caption->setPosition(std::round((h - d) / 2) + d + GAP, Label::centerOffset(NAME_SIZE, h));
            add(caption);
            nameW = name.empty() ? 0 : caption->width();
            setCompact(name.empty());
            setState(false);
        }

        void setCompact(bool c) {
            compact = c || nameW <= 0;
            const float h = getSize().y;
            const float side = std::round((h - MARK) / 2);
            setSize(compact ? h : std::round(side + MARK + GAP + nameW + PAD_RIGHT), h);
            caption->setVisibility(compact ? Visibility::Hidden : Visibility::Visible);
        }

        bool isCompact() const { return compact; }

        void setState(bool focused) {
            const focus::Look l = focus::look(focus::Role::NavTab, focused, false);
            setFillColor(focus::color(l.fill));
            setOutlineThickness(0);
            mark->setFillColor(theme::accentMuted());
            mark->setOutlineThickness(focused ? theme::FOCUS_RING : theme::EDGE);
            mark->setOutlineColor(focused ? theme::accent() : theme::divider());
            caption->setColor(focused ? theme::textStrong() : theme::textSecondary());
        }

        float width() const { return getSize().x; }

        static constexpr float MARK = 36;
        static constexpr unsigned NAME_SIZE = 20;
        static constexpr float GAP = 10;
        static constexpr float PAD_RIGHT = 16;

    private:
        CircleShape *mark;
        Label *letters;
        Label *caption;
        float nameW = 0;
        bool compact = false;
    };

    namespace {
        struct NavSource {
            std::string name, initials;
        };

        NavSource &navSource() {
            static NavSource s;
            return s;
        }

        std::vector<TopNav *> &allNavs() {
            static std::vector<TopNav *> navs;
            return navs;
        }
    }

    TopNav::~TopNav() {
        auto &v = allNavs();
        v.erase(std::remove(v.begin(), v.end(), this), v.end());
    }

    void TopNav::setSource(const std::string &name, const std::string &initials) {
        navSource() = {name, initials};
    }

    void TopNav::setClocks(const std::string &text) {
        for (TopNav *n: allNavs()) {
            n->setClock(text);
        }
    }

    TopNav::TopNav(const std::vector<NavSection> &sections, const std::string &searchText)
            : RectangleShape(FloatRect(theme::SAFE_X, layout::home::NAV_Y, theme::CONTENT_W, layout::home::NAV_H)) {
        using namespace layout::home;
        allNavs().push_back(this);
        setFillColor(theme::none());
        const float h = getSize().y;
        // the V7 symbol alone (no product name), a short rule, then the sections
        auto *mark = new BrandMark(BRAND_MARK_H);
        mark->setPosition(0, std::round((h - BRAND_MARK_H) / 2));
        add(mark);
        float x = mark->getSize().x + BRAND_RULE_GAP;
        auto *rule = new RectangleShape(FloatRect(x, std::round(h * 0.28f), 1, std::round(h * 0.44f)));
        rule->setFillColor(theme::divider());
        add(rule);
        x += 1 + BRAND_RULE_GAP;
        clock = new Label("", theme::NAV_CLOCK, Weight::SemiBold, theme::textPrimary());
        clock->setAlign(Align::Right, getSize().x);
        clock->setPosition(0, Label::centerOffset(theme::NAV_CLOCK, h));
        add(clock);
        // the actions right-aligned before the clock: Search (with its name), a short rule, three icons, the source
        const Icon icons[] = {Icon::Favorites, Icon::Downloads, Icon::Settings};
        for (Icon i: icons) {
            auto *b = new IconButton(i, ICON);
            add(b);
            buttons.push_back(b);
        }
        auto *rule2 = new RectangleShape(FloatRect(0, std::round(h * 0.28f), 1, std::round(h * 0.44f)));
        rule2->setFillColor(theme::divider());
        add(rule2);
        search = new NavTab(searchText, Pict::Search, TAB_H, false);
        add(search);
        if (!navSource().initials.empty()) {
            chip = new SourceChip(navSource().name, navSource().initials, TAB_H);
            add(chip);
        }
        auto placeActions = [&]() {
            float right = getSize().x - CLOCK_W;
            if (chip) {
                chip->setPosition(std::round(right - chip->width() + 8), std::round((h - TAB_H) / 2));
                right = chip->getPosition().x - ICON_GAP;
            }
            float ix = right - 3 * ICON - 2 * ICON_GAP;
            for (IconButton *b: buttons) {
                b->setPosition(ix, std::round((h - ICON) / 2));
                ix += ICON + ICON_GAP;
            }
            const float ruleX = buttons.front()->getPosition().x - ACTIONS_RULE_GAP;
            rule2->setPosition(ruleX, rule2->getPosition().y);
            search->setPosition(ruleX - ACTIONS_RULE_GAP + 8 - search->width(), std::round((h - TAB_H) / 2));
            return search->getPosition().x - 16 - x;
        };
        float room = placeActions();
        if (chip && !chip->isCompact()) {
            // the source's name only when the sections keep their own padding: else the round mark alone
            float total = TAB_GAP * (float) std::max(0, (int) sections.size() - 1);
            for (const NavSection &sct: sections) {
                NavTab probe(sct.text, sct.icon, TAB_H, true);
                total += probe.width();
            }
            if (total > room) {
                chip->setCompact(true);
                room = placeActions();
            }
        }
        // the sections between the rule and Search; longer names (Turkish) narrow the tabs' padding and gaps so
        // they never reach Search
        float pad = -1;
        float gap = TAB_GAP;
        for (int attempt = 0; attempt < 2; attempt++) {
            std::vector<NavTab *> tabs;
            float total = 0;
            for (const NavSection &sct: sections) {
                tabs.push_back(new NavTab(sct.text, sct.icon, TAB_H, true, pad));
                total += tabs.back()->width();
            }
            total += gap * (float) std::max(0, (int) sections.size() - 1);
            if (total <= room || attempt == 1 || sections.empty()) {
                float tx = x;
                for (NavTab *tab: tabs) {
                    tab->setPosition(tx, std::round((h - TAB_H) / 2));
                    add(tab);
                    pills.push_back(tab);
                    tx += tab->width() + gap;
                }
                break;
            }
            for (NavTab *tab: tabs) {
                delete tab;
            }
            // shrink the padding by what does not fit (never under 10 px a side), the gaps to 6 px
            const float n = (float) sections.size();
            gap = 6;
            const float over = total - room - (TAB_GAP - gap) * (n - 1) + n * TAB_PAD_EXTRA;
            pad = std::max(10.0f, std::floor(TAB_PAD - over / (2 * n)));
        }
        // the hairline under the navigation
        auto *hair = new RectangleShape(FloatRect(0, HAIRLINE_Y - NAV_Y, getSize().x, 1));
        hair->setFillColor(theme::divider());
        add(hair);
        iconCaption = new Label("", theme::NAV_CAPTION, Weight::SemiBold, theme::textSecondary());
        iconCaption->setVisibility(Visibility::Hidden);
        add(iconCaption);
        setFocus(-1);
    }

    int TopNav::itemCount() const {
        return (int) pills.size() + 1 + (int) buttons.size() + (chip ? 1 : 0);
    }

    void TopNav::setFocus(int index) {
        focus = index;
        const int n = (int) pills.size();
        for (int i = 0; i < n; i++) {
            pills[(size_t) i]->setState(i == current, i == focus);
        }
        search->setState(current == n, focus == n);
        for (int i = 0; i < (int) buttons.size(); i++) {
            buttons[(size_t) i]->setFocused(i + n + 1 == focus);
            buttons[(size_t) i]->setCurrent(i + n + 1 == current);
        }
        if (chip) {
            chip->setState(focus == sourceIndex());
        }
        iconCaption->setVisibility(focus > n ? Visibility::Visible : Visibility::Hidden);
    }

    void TopNav::setCurrent(int item) {
        current = item;
        setFocus(focus);
    }

    void TopNav::setClock(const std::string &text) {
        clock->setText(text);
    }

    const std::string &TopNav::clockText() const {
        return clock->getText();
    }

    void TopNav::setBadge(int icon, int count) {
        // icon: 0 Search (no badge), 1 Favorites, 2 Downloads, 3 Settings
        int i = icon - 1;
        if (i >= 0 && i < (int) buttons.size()) {
            buttons[(size_t) i]->setBadge(count);
        }
    }

    void TopNav::setIconCaption(const std::string &text) {
        if (chip && focus == sourceIndex()) {
            // under the source chip, its right edge at most at the navigation's
            iconCaption->setText(text);
            const float w = iconCaption->width();
            float x = chip->getPosition().x + (chip->width() - w) / 2;
            x = std::min(x, getSize().x - w);
            iconCaption->setPosition(std::round(x), std::round(chip->getPosition().y + layout::home::TAB_H + 2));
            return;
        }
        int i = focus - (int) pills.size() - 1;
        if (i < 0 || i >= (int) buttons.size()) {
            return;
        }
        iconCaption->setText(text);
        // under the focused icon, between the bar and the hairline
        const float w = iconCaption->width();
        const IconButton *b = buttons[(size_t) i];
        float x = b->getPosition().x + (layout::home::ICON - w) / 2;
        x = std::min(x, getSize().x - w);
        iconCaption->setPosition(std::round(x), std::round(b->getPosition().y + layout::home::ICON + 4));
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    RectangleShape *fade(C2DObject *parent, const FloatRect &rect, const Color &color, Edge solid) {
        auto *box = new RectangleShape(rect);
        box->setFillColor(theme::none());
        for (int i = 0; i < 4; i++) {
            box->add(new GradientRectangle(FloatRect(0, 0, 1, 1)));
        }
        refade(box, rect, color, solid);
        if (parent) {
            parent->add(box);
        }
        return box;
    }

    void refade(RectangleShape *box, const FloatRect &rect, const Color &color, Edge solid) {
        box->setPosition(rect.left, rect.top);
        box->setSize(rect.width, rect.height);
        // smoothstep at 0, 1/4, 1/2, 3/4, 1 (u = 0 at the transparent edge, 1 at the solid edge)
        const float steps[5] = {0.0f, 0.15625f, 0.5f, 0.84375f, 1.0f};
        const bool vertical = solid == Edge::Top || solid == Edge::Bottom;
        const float len = vertical ? rect.height : rect.width;
        int i = 0;
        for (C2DObject *child: box->getChilds()) {
            auto *g = dynamic_cast<GradientRectangle *>(child);
            if (!g || i >= 4) {
                continue;
            }
            // segment i runs from the transparent side towards the solid side
            float a0 = steps[i];
            float a1 = steps[i + 1];
            float from = len * (float) i / 4;
            float to = len * (float) (i + 1) / 4;
            bool reversed = solid == Edge::Top || solid == Edge::Left;   // solid side at the origin
            float start = reversed ? len - to : from;
            float size = to - from;
            FloatRect r = vertical ? FloatRect(0, start, rect.width, size) : FloatRect(start, 0, size, rect.height);
            g->setPosition(r.left, r.top);
            g->setSize(r.width, r.height);
            Color c0 = theme::withAlpha(color, (uint8_t) std::lround((float) color.a * (reversed ? a1 : a0)));
            Color c1 = theme::withAlpha(color, (uint8_t) std::lround((float) color.a * (reversed ? a0 : a1)));
            // libcross2d decides blending from vertex0 only. An opaque first
            // endpoint must not disable blending for the translucent remainder.
            if (c0.a == 255 && c1.a < 255) c0.a = 254;
            g->setColor(c0, c1, vertical ? GradientRectangle::Down : GradientRectangle::Right);
            i++;
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    RowFrame::RowFrame(float w, float h, float dividerInset) : RectangleShape(FloatRect(0, 0, w, h)) {
        setCornersRadius(theme::RADIUS);
        setCornerPointCount(8);
        if (dividerInset >= 0) {
            line = new RectangleShape(FloatRect(dividerInset, h - 1, w - dividerInset, 1));
            line->setFillColor(theme::dividerSoft());
            add(line);
        }
        const float inset = std::round(h * 0.22f);
        edge = new RectangleShape(FloatRect(0, inset, layout::ROW_EDGE_W, h - 2 * inset));
        edge->setCornersRadius(layout::ROW_EDGE_W / 2);
        edge->setCornerPointCount(4);
        add(edge);
        setState(false, false);
    }

    void RowFrame::setState(bool focused, bool selected) {
        // focused: the tinted surface and the accent edge; selected (the open item of an unfocused list): a quiet edge
        focus::Look l = focus::look(focus::Role::Row, focused, selected);
        setFillColor(focus::color(l.fill));
        // the focused row: its tinted surface inside a soft accent ring (the left edge marks it strongest)
        setOutlineThickness(l.ring ? theme::FOCUS_RING : 0);
        setOutlineColor(theme::withAlpha(theme::accent(), 150));
        edge->setFillColor(focus::color(l.edge));
        edge->setVisibility(l.edge != focus::Edge::None ? Visibility::Visible : Visibility::Hidden);
        if (line) {
            line->setVisibility(focused || !divider ? Visibility::Hidden : Visibility::Visible);
        }
    }

    void RowFrame::setDivider(bool shown) {
        divider = shown;
        if (line) {
            line->setVisibility(divider && getFillColor().a == 0 ? Visibility::Visible : Visibility::Hidden);
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    EmptyState::EmptyState(const FloatRect &rect, bool leftAligned) : RectangleShape(rect), left(leftAligned) {
        setFillColor(theme::none());
        const float pad = left ? 0 : 40;
        title = new Label("", theme::HEADING, Weight::SemiBold, theme::textPrimary());
        title->setMaxWidth(rect.width - pad);
        add(title);
        message = new Label("", theme::BODY, Weight::Regular, theme::textSecondary());
        message->setMaxWidth(std::min(rect.width - pad, 1100.0f));
        message->setMaxLines(4);
        add(message);
        action = new Label("", theme::LABEL, Weight::SemiBold, theme::accentText());
        action->setMaxWidth(rect.width - pad);
        add(action);
        if (!left) {
            title->setAlign(Align::Center, rect.width);
            message->setAlign(Align::Center, rect.width);
            action->setAlign(Align::Center, rect.width);
        }
        setVisibility(Visibility::Hidden);
    }

    void EmptyState::set(const std::string &t, const std::string &m, const std::string &a) {
        if (t.empty()) {
            setVisibility(Visibility::Hidden);
            return;
        }
        title->setText(t);
        message->setText(m);
        action->setText(a);
        float h = title->height() + (m.empty() ? 0 : 16 + message->height()) + (a.empty() ? 0 : 24 + action->height());
        float y = left ? 0 : std::round(std::max(0.0f, (getSize().y - h) / 2));
        title->setPosition(0, y);
        y += title->height() + 16;
        message->setPosition(0, y);
        y += m.empty() ? 0 : message->height() + 24;
        action->setPosition(0, y);
        setVisibility(Visibility::Visible);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    AmbientLight::AmbientLight() : RectangleShape(FloatRect(0, 0, 1, 1)) {
        setFillColor(theme::none());
        setVisibility(Visibility::Hidden);
    }

    void AmbientLight::show(const FloatRect &art, float radius, const images::EdgeColors &edges) {
        namespace A = images::ambient;
        const int w = (int) std::lround(art.width), h = (int) std::lround(art.height);
        const int r = (int) std::lround(radius);
        static_assert(std::is_trivially_copyable<images::EdgeColors>::value);   // compared byte by byte
        if (w != shownW || h != shownH || r != shownRadius || memcmp(&shown, &edges, sizeof(edges)) != 0) {
            shown = edges;
            shownW = w;
            shownH = h;
            shownRadius = r;
            drawable = false;
            const int tw = w + 2 * A::MARGIN, th = h + 2 * A::MARGIN;
            if (w > 0 && h > 0 && tw <= 2048 && th <= 2048) {
                auto *tex = new C2DTexture(Vector2f((float) tw, (float) th), Texture::Format::RGBA8);
                void *pixels = nullptr;
                int pitch = 0;
                if (tex->available && tex->lock(nullptr, &pixels, &pitch) == 0 && pixels != nullptr) {
                    drawable = A::edgeLight(edges, w, h, r, (uint8_t *) pixels, pitch);
                    tex->unlock();
                    free(tex->pixels);   // never locked again (as images/image_loader.cpp)
                    tex->pixels = nullptr;
                }
                std::shared_ptr<Texture> next(tex);
                if (drawable) {
                    setTexture(next.get(), true);
                    setTextureRect(IntRect(0, 0, tw, th));
                    texture = next;   // the old one goes after the shape has the new one
                }
            }
        }
        if (!drawable) {
            hide();
            return;
        }
        setFillColor(theme::untinted());
        setSize((float) (w + 2 * A::MARGIN), (float) (h + 2 * A::MARGIN));
        // whole pixels: the texture is drawn 1:1
        setPosition(std::round(art.left) - A::MARGIN, std::round(art.top) - A::MARGIN);
        setVisibility(Visibility::Visible);
    }

    void AmbientLight::hide() {
        setVisibility(Visibility::Hidden);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////////

    Backdrop::Backdrop(const FloatRect &rect, float fadeLeft, float fadeBottom, float fadeTop) : RectangleShape(rect) {
        setFillColor(theme::none());
        // the colour field (Poster art with PosterStyle::washLength): solid behind the poster, fading out to its left
        washField = new RectangleShape(FloatRect(0, 0, 1, 1));
        washField->setFillColor(theme::background());
        washField->setVisibility(Visibility::Hidden);
        add(washField);
        washFade = fade(this, FloatRect(0, 0, 1, rect.height), theme::background(), Edge::Right);
        washFade->setVisibility(Visibility::Hidden);
        image = new RectangleShape(FloatRect(0, 0, rect.width, rect.height));
        image->setFillColor(theme::backdropTint());   // texture modulation: the artwork itself is dimmed
        image->setVisibility(Visibility::Hidden);
        add(image);
        shade = new RectangleShape(FloatRect(0, 0, rect.width, rect.height));
        shade->setFillColor(theme::backdropShade());
        shade->setVisibility(Visibility::Hidden);
        add(shade);
        // a poster's left edge melts into the page (or its colour field): no rectangle, no split
        posterFade = fade(this, FloatRect(0, 0, std::round(rect.height * 0.42f), rect.height), theme::background(),
                          Edge::Left);
        posterFade->setVisibility(Visibility::Hidden);
        posterBottom = fade(this, FloatRect(0, 0, 1, 1), theme::background(), Edge::Bottom);
        posterBottom->setVisibility(Visibility::Hidden);
        // every edge that is not a screen edge dissolves into the page: no frame, no band
        if (fadeLeft > 0) {
            fade(this, FloatRect(0, 0, fadeLeft, rect.height), theme::background(), Edge::Left);
        }
        if (fadeBottom > 0) {
            fade(this, FloatRect(0, rect.height - fadeBottom, rect.width, fadeBottom), theme::background(), Edge::Bottom);
        }
        if (fadeTop > 0) {
            fade(this, FloatRect(0, 0, rect.width, fadeTop), theme::withAlpha(theme::background(), 200), Edge::Top);
        }
    }

    void Backdrop::setLevel(uint8_t tint, uint8_t shadeAlpha) {
        image->setFillColor(Color(tint, tint, (uint8_t) std::min(255, tint + 2), 255));
        shade->setFillColor(theme::withAlpha(theme::backdropShade(), shadeAlpha));
    }

    void Backdrop::setPlain() {
        hide();
        washed = false;   // the next set() lays its own field out again
    }

    void Backdrop::setAnchor(float a) {
        anchor = std::min(1.0f, std::max(0.0f, a));
        recrop = true;   // the next set() crops again (the texture stays referenced meanwhile)
    }

    void Backdrop::setPosterStyle(const PosterStyle &s) {
        style = s;
        recrop = true;
    }

    void Backdrop::hide() {
        image->setVisibility(Visibility::Hidden);
        shade->setVisibility(Visibility::Hidden);
        posterFade->setVisibility(Visibility::Hidden);
        posterBottom->setVisibility(Visibility::Hidden);
        washField->setVisibility(Visibility::Hidden);
        washFade->setVisibility(Visibility::Hidden);
        info = Shown();
    }

    FloatRect Backdrop::artRect() const {
        if (!image->isVisible()) {
            return {};
        }
        return {image->getPosition().x, image->getPosition().y, image->getSize().x, image->getSize().y};
    }

    void Backdrop::set(const std::shared_ptr<Texture> &texture, const Vector2i &size, Art art, const fit::Rgb *average) {
        if (texture == nullptr || size.x <= 0 || size.y <= 0) {
            hide();   // `shown` stays referenced by the hidden shape until something else is shown
            return;
        }
        const bool wantWash = art == Art::Poster && style.washLength > 0 && average != nullptr;
        if (texture == shown && art == info.art && !recrop && image->isVisible() && wantWash == washed) {
            return;
        }
        const float bw = getSize().x;
        const float bh = getSize().y;
        fit::Placement p;
        Shown s;
        s.art = art;
        if (art == Art::Landscape) {
            fit::Options o;
            o.anchorY = anchor;
            p = fit::place(fit::Mode::Cover, (float) size.x, (float) size.y, bw, bh, o);
            if (p.valid) {
                s.scale = bh / p.src.h;
                s.drawn = {-p.src.x * s.scale, -p.src.y * s.scale, (float) size.x * s.scale, (float) size.y * s.scale};
            }
        } else {
            fit::PosterArt spec;
            spec.height = bh * style.heightScale;
            spec.maxUpscale = style.maxUpscale;
            spec.maxWidth = style.maxWidth;
            spec.minHeight = style.minHeight;
            spec.rightBleed = style.rightBleed;
            spec.anchorY = style.anchorY >= 0 ? style.anchorY : anchor;
            fit::PosterArtPlacement pa = fit::posterArt((float) size.x, (float) size.y, bw, bh, spec);
            p = pa.placement;
            s.drawn = pa.drawn;
            s.scale = pa.scale;
            s.limited = pa.limited;
        }
        if (!p.valid) {
            hide();
            return;
        }
        image->setTexture(texture.get(), true);
        shown = texture;   // the previous texture is released only now
        recrop = false;
        const fit::Rect d = fit::pixelSnap(p.dst);
        s.visible = true;
        s.inBox = d;
        info = s;
        image->setTextureRect(texelRect(p.src));
        image->setSize(d.w, d.h);
        image->setPosition(d.x, d.y);
        shade->setSize(d.w, d.h);
        shade->setPosition(d.x, d.y);
        image->setVisibility(Visibility::Visible);
        shade->setVisibility(Visibility::Visible);

        washed = wantWash;
        if (washed) {
            // the poster's own average colour as drawn, dimmed: the field it dissolves into (ui/image_fit.h)
            const Color tint = theme::backdropTint();
            const Color sh = theme::backdropShade();
            const Color page = theme::background();
            fit::Rgb w = fit::ambientWash(*average, {(float) tint.r, (float) tint.g, (float) tint.b},
                                          {(float) sh.r, (float) sh.g, (float) sh.b}, (float) sh.a / 255,
                                          {(float) page.r, (float) page.g, (float) page.b},
                                          WASH_LEVEL, WASH_DESATURATE, WASH_MAX);
            washColor = Color((uint8_t) std::lround(w.r), (uint8_t) std::lround(w.g), (uint8_t) std::lround(w.b));
        }
        const Color edgeColor = washed ? washColor : theme::background();
        if (art == Art::Poster) {
            // left fade: v3 width (0.42 x the box height, full box height) unless the style sizes it to the poster
            float fadeW = style.leftFade > 0 ? std::round(d.w * style.leftFade) : std::round(bh * 0.42f);
            refade(posterFade, FloatRect(d.x, 0, fadeW, bh), edgeColor, Edge::Left);
            posterFade->setVisibility(Visibility::Visible);
            float bottomH = style.bottomFade > 0 ? std::round(d.h * style.bottomFade) : 0;
            if (bottomH > 0) {
                refade(posterBottom, FloatRect(d.x, d.y + d.h - bottomH, bw - d.x, bottomH), edgeColor, Edge::Bottom);
            }
            posterBottom->setVisibility(bottomH > 0 ? Visibility::Visible : Visibility::Hidden);
        } else {
            posterFade->setVisibility(Visibility::Hidden);
            posterBottom->setVisibility(Visibility::Hidden);
        }
        if (washed) {
            washField->setFillColor(washColor);
            washField->setPosition(d.x, 0);
            washField->setSize(bw - d.x, bh);
            float x0 = std::max(style.washMinX, d.x - style.washLength);
            refade(washFade, FloatRect(x0, 0, std::max(1.0f, d.x - x0), bh), washColor, Edge::Right);
        }
        washField->setVisibility(washed ? Visibility::Visible : Visibility::Hidden);
        washFade->setVisibility(washed ? Visibility::Visible : Visibility::Hidden);
    }
}
