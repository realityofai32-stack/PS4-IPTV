// V7 Player design-system components, built on libcross2d shapes and ui::Label like ui/widgets.h:
//   BrandMark / Brand   the V7 monogram (vector, any size) and the horizontal "monogram + name" lockup
//   Chip                text tabs: filters and seasons (rest / selected / focused)
//   ProgressBar         thin rounded track + accent fill
//   IconButton          round navigation button with a vector icon (search, favorites, downloads, settings)
//   TopNav              Home's navigation bar: brand, primary sections, icon actions, clock
//   EmptyState          short title + one-line explanation (+ optional action hint), centred or left-aligned
//   AmbientLight        the short light along a framed poster's edges (images/ambient.h)
//   Backdrop            ambient artwork: an enlarged, darkened poster with eased fades into the background
//   fade()              an eased (smoothstep) gradient: no visible band where it starts or ends
//   RowFrame            a list row on the background: divider at rest, surface + accent edge when focused
//
// Texts are passed in already localized (the ui layer never looks up strings). Colours come from theme::.

#ifndef PS4IPTV_UI_COMPONENTS_H
#define PS4IPTV_UI_COMPONENTS_H

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "cross2d/c2d.h"
#include "brand_art.h"
#include "pictogram.h"
#include "image_fit.h"
#include "../images/ambient.h"
#include "text.h"
#include "theme.h"

namespace ui {

    // a fit:: source rectangle as the texture rectangle of a shape: edges rounded to whole texels, never empty
    inline c2d::IntRect texelRect(const fit::Rect &src) {
        int x0 = (int) std::lround(src.x);
        int y0 = (int) std::lround(src.y);
        int x1 = (int) std::lround(src.x + src.w);
        int y1 = (int) std::lround(src.y + src.h);
        return {x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0)};
    }

    // The V7 monogram (V7 Player): the same geometry and accent gradient as the loading screen and the package icon
    // (ui/brand_art.h), with soft edges; `height` is the drawn height, the width is height * ASPECT.
    class BrandMark : public c2d::RectangleShape {
    public:
        static constexpr float ASPECT = brandart::ASPECT;   // width / height

        explicit BrandMark(float height);
    };

    // [symbol] V7 Player: the symbol and the product name on one baseline
    class Brand : public c2d::RectangleShape {
    public:
        Brand(const std::string &name, float markHeight, unsigned textSize);
    };

    class Chip : public c2d::RectangleShape {
    public:
        static constexpr float PAD = 22;   // beside the text: a row of tabs starts this far left of the margin

        // width 0 = fit the text (+ padding)
        Chip(const std::string &text, float x, float y, float width = 0, float height = theme::CHIP_H);

        void setText(const std::string &text);

        // selected: the current tab / season / filter; focused: the controller is on it
        void setState(bool selected, bool focused);

        float width() const { return getSize().x; }

    private:
        void layout();

        static constexpr float UNDERLINE_H = 3;

        Label *caption;
        c2d::RectangleShape *underline;   // under the selected one at rest
        float fixedWidth;
        bool selected = false;
        bool focused = false;
    };

    class ProgressBar : public c2d::RectangleShape {
    public:
        // onImage: a darker track that stays visible over artwork
        ProgressBar(const c2d::FloatRect &rect, bool onImage = false);

        // 0..1; values above 0 always show a sliver (the item has been started)
        void setFraction(float fraction);

    private:
        c2d::RectangleShape *fill;
    };

    enum class Icon {
        Search,
        Favorites,
        Downloads,
        Settings
    };

    class IconButton : public c2d::RectangleShape {
    public:
        IconButton(Icon icon, float size);

        void setFocused(bool focused);

        // the page it opens is the one shown (an accent icon)
        void setCurrent(bool current);

        // small accent badge with a number (0 hides it), e.g. downloads in progress
        void setBadge(int count);

    private:
        void refresh();

        Pictogram *glyph;
        c2d::CircleShape *badge;
        Label *badgeText;
        bool focused = false;
        bool current = false;
    };

    // The navigation of the V7 design, on Home and on every page of a section:
    //   [V7] | [Home] [Live TV] [Movies] [Series] [Local Media] ....... (Search) | (star) (download) (gear)  22:14
    // Sections are boxed tabs with a line icon; the section of the page is tinted with an accent icon and underline.
    // Items: the sections, then Search, Favorites, Downloads, Settings (setFocus / setCurrent index them in that
    // order). A hairline runs under it (layout::home::HAIRLINE_Y). Pages other than Home show it without focus.
    class NavTab;
    class SourceChip;

    struct NavSection {
        std::string text;
        Pict icon;
    };

    class TopNav : public c2d::RectangleShape {
    public:
        TopNav(const std::vector<NavSection> &sections, const std::string &searchText);

        int itemCount() const;

        int sectionCount() const { return (int) pills.size(); }

        // index < sectionCount(): a section, then Search, Favorites, Downloads, Settings, the source chip (when there
        // is one: hasSource()); -1 = nothing focused
        void setFocus(int index);

        // NG28-FIX1: the active source, right of the icons: [round mark with its initials] name. Only Home focuses it
        // (it opens the source selector). Long section names (Turkish) leave the round mark alone.
        bool hasSource() const { return chip != nullptr; }

        int sourceIndex() const { return hasSource() ? (int) pills.size() + 1 + (int) buttons.size() : -1; }

        // every navigation built from now on shows this source (empty name: none); texts already short
        static void setSource(const std::string &name, const std::string &initials);

        // the item the page belongs to (drawn as selected while the focus is elsewhere; -1: none)
        void setCurrent(int item);

        void setClock(const std::string &text);

        // icon: 0 Search, 1 Favorites, 2 Downloads, 3 Settings
        void setBadge(int icon, int count);

        // the focused icon's name, shown under it ("Downloads")
        void setIconCaption(const std::string &text);

        const std::string &clockText() const;

        ~TopNav() override;

        // every navigation on screen shows this time (the app calls it about once a second)
        static void setClocks(const std::string &text);

    private:
        std::vector<NavTab *> pills;
        NavTab *search;
        std::vector<IconButton *> buttons;
        SourceChip *chip = nullptr;
        Label *clock;
        Label *iconCaption;
        int focus = -1;
        int current = 0;
    };

    // The edge of a fade that carries the full colour; the alpha eases to 0 towards the opposite edge.
    enum class Edge {
        Top,
        Bottom,
        Left,
        Right
    };

    // Four gradient segments following smoothstep: the slope is flat at both ends, so the fade has no visible
    // start or end line over artwork or video (a single linear ramp shows a band at both ends on the TV).
    c2d::RectangleShape *fade(c2d::C2DObject *parent, const c2d::FloatRect &rect, const c2d::Color &color,
                              Edge solid);

    // moves / resizes / recolours a fade() in place (its four segments follow)
    void refade(c2d::RectangleShape *fade, const c2d::FloatRect &rect, const c2d::Color &color, Edge solid);

    // A list row drawn on the background instead of a filled slab. Rest: a 1 px divider at the bottom (optional).
    // Selected (the open item of a list that does not have the focus): a 4 px accent edge. Focused: the
    // accent-tinted surface and the edge. Children (texts, tiles) are added by the owner.
    class RowFrame : public c2d::RectangleShape {
    public:
        // dividerInset: where the divider starts (it ends at the row's right edge); < 0 = no divider
        RowFrame(float width, float height, float dividerInset = 0);

        void setState(bool focused, bool selected = false);

        // rows that hold their own focusable cells (the accent palette) draw no divider
        void setDivider(bool shown);

    private:
        c2d::RectangleShape *edge;
        c2d::RectangleShape *line = nullptr;
        bool divider = true;
    };

    class EmptyState : public c2d::RectangleShape {
    public:
        // leftAligned: texts start at the box's left edge and the block sits at its top (search instructions)
        explicit EmptyState(const c2d::FloatRect &rect, bool leftAligned = false);

        // an empty title hides the whole state
        void set(const std::string &title, const std::string &message, const std::string &action = "");

    private:
        Label *title;
        Label *message;
        Label *action;
        bool left;
    };

    // A very faint light behind a poster in the poster's own colour (images/ambient.h): a soft ellipse, strongest behind
    // the poster and gone long before the text. It has no edges, and its strength is limited (much more so for pale
    // posters), so it never reads as haze or fog.
    class AmbientLight : public c2d::RectangleShape {
    public:
        AmbientLight();

        // art: where the poster is drawn (the same parent's coordinates), radius: its corners. Draws its picture again
        // only when the poster's colours or size changed. Includes the poster's soft shadow: no separate one.
        void show(const c2d::FloatRect &art, float radius, const images::EdgeColors &edges);

        void hide();

    private:
        std::shared_ptr<c2d::Texture> texture;
        images::EdgeColors shown;
        int shownW = 0, shownH = 0, shownRadius = -1;
        bool drawable = false;
    };

    // Ambient artwork behind a hero or a detail page: one layer that dissolves into the page, never a framed
    // picture. The artwork is dimmed by texture modulation, shaded, then faded into the background on every edge
    // that is not a screen edge, with eased gradients (no band where a fade starts or ends). Placement comes from
    // ui/image_fit.h:
    //   Landscape  a real backdrop / fanart: cover-cropped to the box (aspect kept, anchored above the centre)
    //   Poster     no landscape art: the portrait poster keeps its ratio, sits against the right edge (bleeding
    //              past it, cropped by the box) and dissolves into the page on its left - never stretched.
    //              PosterStyle sets its size limits (Home: never enlarged past a quality limit, v3.1) and an
    //              optional colour field: the poster's own average colour, dimmed, filling the box behind and
    //              right of the poster and fading out to its left, so a smaller poster still reads as one layer.
    // Without an image nothing is drawn: the plain page.
    class Backdrop : public c2d::RectangleShape {
    public:
        enum class Art {
            Landscape,
            Poster
        };

        static constexpr float POSTER_HEIGHT = 1.1f;   // the poster's height / the box height
        static constexpr float POSTER_BLEED = 40;      // px of the poster beyond the box's right edge
        // the colour field: 70 % of the way from the page to the poster's drawn average, 35 % desaturated, <= 34
        static constexpr float WASH_LEVEL = 0.7f;
        static constexpr float WASH_DESATURATE = 0.35f;
        static constexpr float WASH_MAX = 34;

        // Poster art (the defaults are the detail pages' v3 treatment)
        struct PosterStyle {
            float heightScale = POSTER_HEIGHT;   // wanted height / the box height
            float maxUpscale = 0;                // drawn / texture at most (0 = no limit)
            float maxWidth = 0;                  // px (0 = no limit)
            float minHeight = 0;                 // a smaller poster is not drawn (px)
            float rightBleed = POSTER_BLEED;     // px beyond the box's right edge
            float leftFade = 0;                  // left fade width / visible poster width (0 = 0.42 x box height)
            float bottomFade = 0;                // a fade at the poster's bottom edge, x its drawn height (0 = none)
            float washLength = 0;                // the colour field's fade left of the poster, px (0 = no field)
            float washMinX = 0;                  // the field never reaches left of this (box coordinates)
            float anchorY = -1;                  // vertical placement, 0 = top (< 0: setAnchor's value)
        };

        // what the last set() drew, for the log (scale: drawn / texture, 0 without artwork)
        struct Shown {
            bool visible = false;
            Art art = Art::Landscape;
            fit::Rect drawn;            // the whole image as placed (may extend past the box)
            fit::Rect inBox;            // the part inside the box (what is drawn)
            float scale = 0;
            bool limited = false;       // the poster was kept smaller than wanted (quality limit)
        };

        // fadeLeft / fadeBottom / fadeTop: width / height of the eased fades into the background colour
        Backdrop(const c2d::FloatRect &rect, float fadeLeft, float fadeBottom, float fadeTop = 0);

        void setPosterStyle(const PosterStyle &style);

        // average: the image's mean colour (Poster art with a colour field; nullptr = no field)
        void set(const std::shared_ptr<c2d::Texture> &texture, const c2d::Vector2i &imageSize, Art art,
                 const fit::Rgb *average = nullptr);

        const Shown &shownArt() const { return info; }

        // which part of a taller image is kept: 0 = its top .. 1 = its bottom (default 0.3: above the centre)
        void setAnchor(float anchorY);

        // how strongly the artwork is dimmed: texture modulation (255 = untouched) and the uniform shade's alpha.
        // Default: theme::backdropTint() / backdropShade() (~24 %, detail pages). The Home hero's real backdrop is drawn
        // brighter (layout::home::HERO_BACKDROP_TINT / _SHADE); its left fade keeps the text readable.
        void setLevel(uint8_t tint, uint8_t shadeAlpha);

        // nothing at all - no artwork, tint or glow: the clean page behind the Home hero's framed poster
        void setPlain();

        // the area the artwork covers (box coordinates; empty without artwork): for tests and layout checks
        c2d::FloatRect artRect() const;

    private:
        void hide();

        c2d::RectangleShape *image;
        c2d::RectangleShape *shade;
        c2d::RectangleShape *posterFade;   // dissolves the poster's left edge into the page (Poster art only)
        c2d::RectangleShape *posterBottom; // dissolves a short poster's bottom edge (PosterStyle::bottomFade)
        c2d::RectangleShape *washField;    // the colour field behind / right of the poster
        c2d::RectangleShape *washFade;     // ... fading out to its left
        PosterStyle style;
        Shown info;
        float anchor = 0.3f;
        bool recrop = false;
        bool washed = false;
        c2d::Color washColor;
        std::shared_ptr<c2d::Texture> shown;
    };
}

#endif // PS4IPTV_UI_COMPONENTS_H
