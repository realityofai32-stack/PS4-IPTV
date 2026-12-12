#include "subtitle_style.h"

#include <cstdio>

namespace substyle {

    namespace {
        struct Value {
            const char *key;      // settings.json
            const char *label;    // i18n
        };

        // the CEA-608 caption colours (as Prime Video and TV caption menus offer them)
        const Value COLORS[] = {{"white", "subtitle.color.white"}, {"yellow", "subtitle.color.yellow"},
                                {"cyan", "subtitle.color.cyan"}, {"green", "subtitle.color.green"},
                                {"magenta", "subtitle.color.magenta"}, {"red", "subtitle.color.red"},
                                {"blue", "subtitle.color.blue"}, {"black", "subtitle.color.black"}};
        const unsigned COLOR_RGB[] = {0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000};
        const int BLACK = 7;

        const Value FONTS[] = {{"standard", "subtitle.font.standard"}, {"light", "subtitle.font.light"},
                               {"classic", "subtitle.font.classic"}, {"serif", "subtitle.font.serif"}};
        const char *const FAMILIES[] = {"", "Inter", "DejaVu Sans", "Instrument Serif"};

        const Value SIZES[] = {{"xsmall", "subtitle.size.xsmall"}, {"small", "subtitle.size.small"},
                               {"medium", "subtitle.size.medium"}, {"large", "subtitle.size.large"},
                               {"xlarge", "subtitle.size.xlarge"}};
        const float SCALES[] = {0.65f, 0.8f, 1.0f, 1.3f, 1.6f};   // small / medium / large as before NG16-FIX1

        const Value OPACITIES[] = {{"100", "subtitle.opacity.100"}, {"75", "subtitle.opacity.75"},
                                   {"50", "subtitle.opacity.50"}, {"25", "subtitle.opacity.25"}};
        const int OPACITY_ALPHA[] = {255, 191, 128, 64};

        const Value BG_OPACITIES[] = {{"0", "subtitle.background.off"}, {"25", "subtitle.opacity.25"},
                                      {"50", "subtitle.opacity.50"}, {"75", "subtitle.opacity.75"},
                                      {"100", "subtitle.opacity.100"}};
        const int BG_ALPHA[] = {0, 64, 128, 191, 255};

        const Value EDGES[] = {{"none", "subtitle.edge.none"}, {"outline", "subtitle.edge.outline"},
                               {"soft", "subtitle.edge.soft"}};
        const Value EDGE_SIZES[] = {{"thin", "subtitle.edge_size.thin"}, {"medium", "subtitle.edge_size.medium"},
                                    {"thick", "subtitle.edge_size.thick"}};
        const float EDGE_WIDTHS[] = {1.5f, 3.0f, 4.5f};           // mpv's default outline is 3

        const Value SHADOWS[] = {{"off", "subtitle.shadow.off"}, {"on", "subtitle.shadow.on"},
                                 {"strong", "subtitle.shadow.strong"}};

        const Value POSITIONS[] = {{"bottom", "subtitle.position.bottom"}, {"low", "subtitle.position.low"},
                                   {"raised", "subtitle.position.raised"}, {"high", "subtitle.position.high"}};
        const int POSITION_PERCENT[] = {100, 94, 88, 78};          // bottom / raised as before NG16-FIX1

        struct FieldInfo {
            const char *key;       // settings.json
            const char *label;     // i18n
            const Value *values;
            int count;
        };

        const FieldInfo FIELD_INFO[FIELDS] = {
                {"font", "subtitle.font", FONTS, 4},
                {"size", "subtitle.size", SIZES, 5},
                {"color", "subtitle.text_color", COLORS, 8},
                {"opacity", "subtitle.text_opacity", OPACITIES, 4},
                {"background", "subtitle.background", COLORS, 8},
                {"backgroundOpacity", "subtitle.background_opacity", BG_OPACITIES, 5},
                {"edge", "subtitle.edge", EDGES, 3},
                {"edgeSize", "subtitle.edge_size", EDGE_SIZES, 3},
                {"shadow", "subtitle.shadow", SHADOWS, 3},
                {"position", "subtitle.position", POSITIONS, 4},
        };

        const char *const PRESET_KEYS[PRESETS] = {"subtitle.preset.default", "subtitle.preset.boxed",
                                                  "subtitle.preset.yellow", "subtitle.preset.large",
                                                  "subtitle.preset.cinema"};

        int clampValue(Field f, int v) {
            const int n = FIELD_INFO[f].count;
            return v < 0 ? 0 : v >= n ? n - 1 : v;
        }

        std::string hex(int a, unsigned rgb) {
            char b[16];
            snprintf(b, sizeof(b), "#%02X%06X", (unsigned) a & 0xFFu, rgb & 0xFFFFFFu);
            return b;
        }
    }

    Style defaults() {
        Style s;
        s[Font] = 0;
        s[Size] = 2;
        s[Color] = 0;
        s[Opacity] = 0;
        s[Background] = BLACK;
        s[BackgroundOpacity] = 0;
        s[Edge] = 1;
        s[EdgeSize] = 1;
        s[Shadow] = 0;
        s[Position] = 0;
        return s;
    }

    int count(Field f) {
        return f >= 0 && f < FIELDS ? FIELD_INFO[f].count : 0;
    }

    const char *fieldKey(Field f) {
        return FIELD_INFO[f].label;
    }

    const char *optionKey(Field f, int value) {
        return FIELD_INFO[f].values[clampValue(f, value)].label;
    }

    const char *storageKey(Field f) {
        return FIELD_INFO[f].key;
    }

    const char *storageValue(Field f, int value) {
        return FIELD_INFO[f].values[clampValue(f, value)].key;
    }

    int fromStorage(Field f, const std::string &value, int fallback) {
        for (int i = 0; i < FIELD_INFO[f].count; i++) {
            if (value == FIELD_INFO[f].values[i].key) {
                return i;
            }
        }
        return fallback;
    }

    Style clamp(Style s) {
        for (int f = 0; f < FIELDS; f++) {
            s[(Field) f] = clampValue((Field) f, s[(Field) f]);
        }
        return s;
    }

    Style preset(int i) {
        Style s = defaults();
        switch (i) {
            case 1:   // Boxed: white on a dark box (Prime Video's classic caption look)
                s[BackgroundOpacity] = 3;
                s[Edge] = 0;
                break;
            case 2:   // High contrast: yellow, a thick outline and a shadow
                s[Color] = 1;
                s[EdgeSize] = 2;
                s[Shadow] = 1;
                break;
            case 3:   // Large: a size up, a thicker outline, a little higher
                s[Size] = 3;
                s[EdgeSize] = 2;
                s[Position] = 1;
                break;
            case 4:   // Cinema: serif, a soft edge and a soft shadow
                s[Font] = 3;
                s[Size] = 3;
                s[Edge] = 2;
                s[Shadow] = 1;
                break;
            default:
                break;
        }
        return s;
    }

    const char *presetKey(int i) {
        return PRESET_KEYS[i < 0 ? 0 : i >= PRESETS ? PRESETS - 1 : i];
    }

    int presetOf(const Style &s) {
        for (int i = 0; i < PRESETS; i++) {
            if (preset(i) == clamp(s)) {
                return i;
            }
        }
        return -1;
    }

    unsigned rgb(int colorValue) {
        return COLOR_RGB[colorValue < 0 ? 0 : colorValue > BLACK ? BLACK : colorValue];
    }

    int alpha(Field opacityField, int value) {
        return opacityField == BackgroundOpacity ? BG_ALPHA[clampValue(BackgroundOpacity, value)]
                                                 : OPACITY_ALPHA[clampValue(Opacity, value)];
    }

    float scale(int sizeValue) {
        return SCALES[clampValue(Size, sizeValue)];
    }

    int positionPercent(int positionValue) {
        return POSITION_PERCENT[clampValue(Position, positionValue)];
    }

    float edgeWidth(const Style &s) {
        return s[Edge] == 0 ? 0.0f : EDGE_WIDTHS[clampValue(EdgeSize, s[EdgeSize])];
    }

    bool softEdge(const Style &s) {
        return s[Edge] == 2;
    }

    bool hasBackground(const Style &s) {
        return s[BackgroundOpacity] > 0;
    }

    int shadowOffset(const Style &s) {
        if (hasBackground(s)) {
            return 0;   // libass draws no shadow with a box (BorderStyle 4): the offset is the box's padding there
        }
        return s[Shadow] == 0 ? 0 : s[Shadow] == 1 ? 2 : 4;
    }

    const char *fontFamily(int fontValue) {
        return FAMILIES[clampValue(Font, fontValue)];
    }

    std::vector<std::pair<std::string, std::string>> mpvOptions(const Style &in) {
        const Style s = clamp(in);
        const int textA = alpha(Opacity, s[Opacity]);
        // a black text gets a white edge (a black one would vanish into it)
        const unsigned edgeRgb = rgb(s[Color]) == 0x000000 ? 0xFFFFFF : 0x000000;
        const std::string family = fontFamily(s[Font]);
        char scaleText[16], border[16];
        snprintf(scaleText, sizeof(scaleText), "%.2f", scale(s[Size]));
        snprintf(border, sizeof(border), "%.1f", edgeWidth(s));
        std::vector<std::pair<std::string, std::string>> o = {
                {"sub-font", family.empty() ? "sans-serif" : family},   // mpv's default: libass then uses subfont.ttf
                {"sub-scale", scaleText},
                {"sub-pos", std::to_string(positionPercent(s[Position]))},
                {"sub-color", hex(textA, rgb(s[Color]))},
                {"sub-border-color", hex(textA, edgeRgb)},
                {"sub-border-size", border},
                {"sub-blur", softEdge(s) ? "1.5" : "0"},
        };
        if (hasBackground(s)) {
            // mpv: a back colour with alpha > 0 = libass BorderStyle 4, an opaque box padded by the shadow offset
            o.push_back({"sub-back-color", hex(alpha(BackgroundOpacity, s[BackgroundOpacity]), rgb(s[Background]))});
            o.push_back({"sub-shadow-offset", "6"});
            o.push_back({"sub-shadow-color", "#80F0F0F0"});
        } else {
            const int offset = shadowOffset(s);
            o.push_back({"sub-back-color", "#00000000"});
            o.push_back({"sub-shadow-offset", std::to_string(offset)});
            // the shadow follows the text's opacity; "#80F0F0F0" is mpv's default (no shadow drawn at offset 0)
            o.push_back({"sub-shadow-color", offset == 0 ? "#80F0F0F0" : hex(s[Shadow] == 1 ? textA * 3 / 4 : textA * 7 / 8,
                                                                               0x000000)});
        }
        return o;
    }

    Override overrideFor(const std::string &codec) {
        if (codec == "ass" || codec == "ssa") {
            return Override::SizeAndPosition;
        }
        if (codec == "hdmv_pgs_subtitle" || codec == "dvd_subtitle" || codec == "dvb_subtitle" || codec == "xsub"
            || codec == "dvb_teletext") {
            return Override::None;
        }
        return Override::All;
    }
}
