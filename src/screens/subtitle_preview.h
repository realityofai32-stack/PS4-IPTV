// NG26: the live preview of the subtitle style (Settings > Subtitles), drawn by libass the way playback draws it
// (player/subtitle_render.h: mpv 0.34.1's own path for text subtitles, the same fonts and options):
//   - a small 16:9 screen with the sample lines where and as large as they appear on the TV, relative to the picture;
//   - under it, "Actual size": the first line at the pixel size a 1080p TV shows it (a 1920 x 1080 picture, cut to
//     the panel's width around the text).
// NG16-FIX1's imitation with the UI's own text renderer (a guess of the outline, shadow and box) is gone.

#ifndef PS4IPTV_SCREENS_SUBTITLE_PREVIEW_H
#define PS4IPTV_SCREENS_SUBTITLE_PREVIEW_H

#include <memory>
#include <string>

#include "cross2d/c2d.h"
#include "../player/subtitle_render.h"
#include "../player/subtitle_style.h"
#include "../ui/text.h"

namespace screens {

    class SubtitlePreview : public c2d::RectangleShape {
    public:
        // width: the panel's; the height follows (height(width))
        SubtitlePreview(float x, float y, float width, const std::string &mpvConfigDir);

        static float height(float width);

        void show(const substyle::Style &style, const std::string &sample);

    private:
        struct Layer {
            c2d::RectangleShape *shape = nullptr;
            std::shared_ptr<c2d::Texture> texture;
        };

        // shows the part (cx, cy, cw, ch) of a picture at (x, y) of the layer's parent
        static void place(Layer &layer, const subrender::Picture &p, int cx, int cy, int cw, int ch, float x, float y);

        float w, screenH, stripY, stripH;
        std::string configDir;
        std::unique_ptr<subrender::Renderer> renderer;
        c2d::RectangleShape *screen = nullptr;
        c2d::RectangleShape *strip = nullptr;
        ui::Label *actualLabel = nullptr;
        ui::Label *unavailable = nullptr;
        Layer small, actual;
        substyle::Style shown;
        std::string shownText;
        bool drawn = false;
    };
}

#endif // PS4IPTV_SCREENS_SUBTITLE_PREVIEW_H
