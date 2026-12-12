// NG26: the subtitle style preview drawn by libass exactly the way mpv 0.34.1 draws a text subtitle (SRT, WebVTT,
// SubRip in MKV, mov_text ...) that FFmpeg converted to ASS:
//   - the track starts from FFmpeg 5.0's default ASS header (libavcodec/ass.c: PlayResX 384, PlayResY 288,
//     ScaledBorderAndShadow yes, style "Default");
//   - the style is mpv's override (sub/ass_mp.c mp_ass_set_style; sub/sd_ass.c configure_ass, the "converted" path)
//     built from the very --sub-* options playback receives (substyle::mpvOptions), with mpv's other defaults
//     (font size 55 at 720 lines, margins 25 / 22, bottom centre);
//   - the fonts are mpv's: <config>/subfont.ttf as the default font, <config>/fonts/ loaded into the library, the
//     same font provider.
// So the preview shows what playback shows, at any screen size (a 16:9 picture of w x h pixels).
//
// One libass library and renderer of its own (mpv's are inside libmpv); made when the preview is first shown, kept
// while its screen lives. Called on the UI thread only.

#ifndef PS4IPTV_PLAYER_SUBTITLE_RENDER_H
#define PS4IPTV_PLAYER_SUBTITLE_RENDER_H

#include <cstdint>
#include <string>
#include <vector>

#include "subtitle_style.h"

namespace subrender {

    // the drawn part of a w x h screen: RGBA (not premultiplied), (x, y) its place on that screen; empty if nothing
    struct Picture {
        int x = 0, y = 0, w = 0, h = 0;
        std::vector<uint8_t> rgba;

        bool empty() const { return w <= 0 || h <= 0; }
    };

    // what mpv's options say, read back from the "--sub-*" pairs (sub/osd.c defaults for the rest)
    struct Options {
        std::string font = "sans-serif";
        double fontSize = 55;
        uint32_t color = 0xFFFFFFFF, borderColor = 0x000000FF, shadowColor = 0xF0F0F080, backColor = 0;   // RGBA
        double borderSize = 3, shadowOffset = 0, spacing = 0, blur = 0;
        int marginX = 25, marginY = 22;
        int alignX = 0, alignY = 1;   // centre, bottom
        int subPos = 100;
        double subScale = 1;
    };

    // the options as mpv parses them (colours "#RRGGBB" / "#AARRGGBB")
    Options parse(const std::vector<std::pair<std::string, std::string>> &mpvOptions);

    class Renderer {
    public:
        // configDir: mpv's config folder (subfont.ttf, fonts/)
        explicit Renderer(const std::string &configDir);

        ~Renderer();

        Renderer(const Renderer &) = delete;

        Renderer &operator=(const Renderer &) = delete;

        bool ok() const { return library != nullptr && renderer != nullptr; }

        // text: one or more lines ("\n" between them), as a subtitle line shows them
        bool render(const substyle::Style &style, const std::string &text, int width, int height, Picture &out);

    private:
        std::string dir;
        void *library = nullptr;    // ASS_Library
        void *renderer = nullptr;   // ASS_Renderer
        std::string fontsFor;       // the family ass_set_fonts was last called with
    };
}

#endif // PS4IPTV_PLAYER_SUBTITLE_RENDER_H
