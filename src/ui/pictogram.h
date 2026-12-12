// Line icons of the V7 design (design-references/): navigation sections, buttons, the player's controls. One stroke
// language everywhere: rounded strokes on a 24-unit grid, scaled to the drawn size, in one colour (setColor follows the
// control's state). Built from libcross2d shapes (strokes are thin rounded rectangles, fills convex shapes): no
// textures, no fonts.

#ifndef PS4IPTV_UI_PICTOGRAM_H
#define PS4IPTV_UI_PICTOGRAM_H

#include <vector>

#include "cross2d/c2d.h"

namespace ui {

    enum class Pict {
        None,
        Home,
        LiveTv,
        Movies,
        Series,
        Folder,
        Discover,
        Search,
        Star,
        StarFilled,
        Download,
        Settings,
        Play,
        Pause,
        Check,
        ChevronRight,
        Replay10,
        Forward10,
        Audio,
        Subtitles,
        Picture,
        Plus,
        Trash,
        User,
        Restart,
        Info
    };

    class Pictogram : public c2d::RectangleShape {
    public:
        // size: the drawn box (square); stroke: the line width in px (0 = size / 13)
        Pictogram(Pict kind, float size, c2d::Color color, float stroke = 0);

        void setColor(const c2d::Color &color);

        Pict kind() const { return what; }

    private:
        void line(float x0, float y0, float x1, float y1);

        void polyline(const std::vector<c2d::Vector2f> &points, bool closed = false);

        void arc(float cx, float cy, float r, float fromDeg, float toDeg, int segments);

        void filled(const std::vector<c2d::Vector2f> &points);

        void ring(float cx, float cy, float r);

        void text(const char *s, float cx, float cy, float height);

        c2d::Vector2f at(float x, float y) const { return {x * unit, y * unit}; }

        Pict what;
        float unit;
        float stroke;
        std::vector<c2d::Shape *> fills;     // coloured by their fill
        std::vector<c2d::Shape *> outlines;  // coloured by their outline
        std::vector<c2d::C2DObject *> texts;
    };
}

#endif // PS4IPTV_UI_PICTOGRAM_H
