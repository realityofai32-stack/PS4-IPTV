// NG16-FIX1: how text subtitles look (host-testable): ten attributes (font, size, text colour and opacity, background
// colour and opacity, edge and its thickness, shadow, vertical position), five presets, Reset, the settings.json form
// and the mpv options that draw them.
//
// mpv 0.34.1 draws text subtitles (SubRip, WebVTT, mov_text...) with libass in the style these options describe. A
// subtitle in ASS / SSA brings its own styles: mpv keeps them (sub-ass-override=yes) and applies only the size
// (sub-scale) and the position (sub-pos). Picture subtitles (PGS, DVD, DVB) are images: they keep their own look.
//
// Fonts: libass on the PS4 has no font provider, only the default font (<config-dir>/subfont.ttf, V7 Subtitles) and the
// fonts mpv loads from <config-dir>/fonts/ (subtitle_font.cpp copies the three extra faces there). A family missing
// there falls back to the default font.

#ifndef PS4IPTV_PLAYER_SUBTITLE_STYLE_H
#define PS4IPTV_PLAYER_SUBTITLE_STYLE_H

#include <array>
#include <string>
#include <utility>
#include <vector>

namespace substyle {

    enum Field {
        Font,
        Size,
        Color,
        Opacity,
        Background,
        BackgroundOpacity,
        Edge,
        EdgeSize,
        Shadow,
        Position,
        FIELDS
    };

    struct Style {
        std::array<int, FIELDS> v{};

        int operator[](Field f) const { return v[(size_t) f]; }

        int &operator[](Field f) { return v[(size_t) f]; }

        bool operator==(const Style &o) const { return v == o.v; }

        bool operator!=(const Style &o) const { return v != o.v; }
    };

    // the V7 look (as before NG16-FIX1): V7 Sans, medium, white, black outline, no shadow, no background, bottom
    Style defaults();

    int count(Field f);                          // how many values the field has
    const char *fieldKey(Field f);               // i18n key of the field's name ("subtitle.font")
    const char *optionKey(Field f, int value);   // i18n key of a value ("subtitle.color.yellow")
    const char *storageKey(Field f);             // settings.json name ("font")
    const char *storageValue(Field f, int value);   // settings.json value ("standard", "yellow", "75")
    int fromStorage(Field f, const std::string &value, int fallback);

    Style clamp(Style s);

    // presets: 0 Default ... PRESETS - 1
    constexpr int PRESETS = 5;
    Style preset(int i);
    const char *presetKey(int i);
    int presetOf(const Style &s);                // the preset the style equals, -1 = custom

    // the UI's view of a value: RGB of a colour field value, opacity 0..255 of an opacity field value
    unsigned rgb(int colorValue);                // 0xRRGGBB
    int alpha(Field opacityField, int value);
    float scale(int sizeValue);                  // sub-scale
    int positionPercent(int positionValue);      // sub-pos (100 = bottom)
    float edgeWidth(const Style &s);             // sub-border-size (0 = none), mpv units (720p scale)
    bool softEdge(const Style &s);
    int shadowOffset(const Style &s);            // sub-shadow-offset, 0 = none (and with a background: 0)
    bool hasBackground(const Style &s);
    const char *fontFamily(int fontValue);       // "" = the default font (V7 Subtitles)

    // the mpv options for this style (all of them, every time: a change never leaves a stale value)
    std::vector<std::pair<std::string, std::string>> mpvOptions(const Style &s);

    // what a subtitle track's codec allows: All (text), SizeAndPosition (ASS / SSA), None (pictures)
    enum class Override {
        All,
        SizeAndPosition,
        None
    };

    Override overrideFor(const std::string &codec);
}

#endif // PS4IPTV_PLAYER_SUBTITLE_STYLE_H
