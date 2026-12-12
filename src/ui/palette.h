// The V7 Player colour palette: a neutral black / charcoal base (no navy cast), white and neutral-grey text, and one
// accent the user chooses from a curated set (Settings > Appearance > Accent color). The base never changes with
// the accent: only the accent tokens (and the barely tinted focus surfaces derived from it) do. Host-testable: tests/host/test_theme.cpp
// checks text contrast on every surface for every accent preset.
// Screens never use these values directly: they use the theme:: tokens (ui/theme.h).

#ifndef PS4IPTV_UI_PALETTE_H
#define PS4IPTV_UI_PALETTE_H

#include <cmath>
#include <cstdint>
#include <cstring>

namespace palette {

    struct Rgba {
        uint8_t r, g, b, a;
    };

    constexpr Rgba rgb(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return {r, g, b, a}; }

    // ---------------------------------------------------------------- surfaces (darkest to lightest)
    // V7 design (docs: design-references, approved 2026-12): one flat charcoal page (#0E0F12), quiet boxed controls a
    // few levels above it, hairlines between the bands. Every base step is neutral (a faint warm / cool cast at most).
    // NG22: the same steps on a near-black, obsidian page (#07080A): every base level a few steps darker, the
    // focused and raised ones least (they keep their contrast to what is around them); accents and text unchanged.
    constexpr Rgba BACKGROUND = rgb(7, 8, 10);               // the page, #07080A (NG22: obsidian; NG16-FIX1 #0E0F12)
    constexpr Rgba BACKGROUND_SECONDARY = rgb(4, 5, 7);       // bands, the bottom of long pages
    constexpr Rgba SURFACE = rgb(16, 17, 20);                // panels, boxed tabs at rest
    constexpr Rgba CARD = rgb(19, 20, 23);                   // tiles, cards
    constexpr Rgba SURFACE_ELEVATED = rgb(25, 26, 30);       // secondary buttons, chips, keys
    constexpr Rgba CARD_HOVER = rgb(43, 44, 50);             // focused card / field (with the accent ring)
    constexpr Rgba LOGO_TILE = rgb(50, 52, 58);              // behind channel logos (dark logos stay readable)
    constexpr Rgba DIVIDER = rgb(33, 34, 37);                // hairlines: under the navigation, above the hints
    constexpr Rgba DIVIDER_SOFT = rgb(22, 23, 26);           // 1 px separators between list rows on the background
    constexpr Rgba CONTROL_EDGE = rgb(31, 32, 37);           // the 1 px edge of a boxed control at rest
    constexpr Rgba PANEL = rgb(11, 12, 15, 246);             // side panels (Options, keyboard)
    constexpr Rgba GLASS = rgb(14, 16, 19, 238);             // popovers over video and pages: light glass, no blur
    // the raised neutral surface of a focused row / cell, before its faint accent tint (see Accent::focus)
    constexpr Rgba FOCUS_NEUTRAL = rgb(34, 34, 38);
    // the primary action: a warm off-white button with dark text (focused: the accent ring around it)
    constexpr Rgba LIGHT = rgb(230, 225, 222);
    constexpr Rgba LIGHT_FOCUS = rgb(242, 238, 235);

    // ---------------------------------------------------------------- text
    constexpr Rgba TEXT_STRONG = rgb(255, 255, 255);         // focused text, text on dark accents
    constexpr Rgba TEXT_PRIMARY = rgb(239, 238, 235);
    constexpr Rgba TEXT_SECONDARY = rgb(182, 186, 190);
    constexpr Rgba TEXT_MUTED = rgb(134, 138, 145);
    constexpr Rgba TEXT_ON_LIGHT = rgb(18, 18, 21);          // text on the light button and bright accents

    // ---------------------------------------------------------------- accent presets
    // One accent colours the small things: focus rings and edges, selected tabs' underlines and icons, progress,
    // toggles, markers, eyebrows. Backgrounds, large surfaces, posters, video, text bodies and error states never take
    // it. The two derived surfaces stay neutral: focus ~ FOCUS_NEUTRAL + 4.5 % accent, muted ~ (36, 35, 39) + 6 %
    // accent (tests/host/test_theme.cpp keeps them within a few levels of the neutral base).
    struct Accent {
        const char *key;        // settings.json value
        const char *nameKey;    // localization key of its name
        Rgba accent;            // rings, edges, fills of small controls, progress
        Rgba text;              // the accent as text (eyebrows, links, brand)
        Rgba muted;             // selected tab / chip, focused secondary button: neutral, faintly tinted
        Rgba focus;             // focused list row / cell: raised neutral, faintly tinted (the accent ring marks it)
        Rgba onAccent;          // captions on an accent fill (large semibold text only)
        Rgba glow;              // brand artwork only (the V7 monogram's top, the loading screen's light): the
                                // brightest tone of the accent, never used for text or controls
    };

    constexpr Rgba W = TEXT_STRONG;
    constexpr Rgba D = TEXT_ON_LIGHT;

    constexpr Accent ACCENTS[] = {
            // NG16-FIX1: V7 White, the default: silver rings and bars, white focus, on the same dark page
            {"white", "appearance.accent.white", rgb(226, 229, 234), rgb(208, 214, 224), rgb(47, 47, 51), rgb(43, 43, 47), D, rgb(255, 255, 255)},
            {"coral", "appearance.accent.coral", rgb(233, 137, 133), rgb(241, 140, 132), rgb(44, 35, 38), rgb(40, 32, 35), D, rgb(255, 178, 168)},
            {"blue", "appearance.accent.blue", rgb(84, 152, 255), rgb(132, 186, 255), rgb(39, 42, 52), rgb(36, 39, 48), D, rgb(64, 222, 255)},
            {"cyan", "appearance.accent.cyan", rgb(0, 190, 228), rgb(104, 218, 242), rgb(34, 44, 50), rgb(32, 41, 47), D, rgb(150, 246, 255)},
            {"teal", "appearance.accent.teal", rgb(18, 186, 156), rgb(96, 222, 196), rgb(35, 44, 46), rgb(33, 41, 43), D, rgb(140, 250, 232)},
            {"green", "appearance.accent.green", rgb(58, 196, 108), rgb(126, 226, 156), rgb(37, 45, 43), rgb(35, 41, 41), D, rgb(150, 255, 150)},
            {"purple", "appearance.accent.purple", rgb(160, 120, 255), rgb(196, 172, 255), rgb(43, 40, 52), rgb(40, 38, 48), D, rgb(228, 170, 255)},
            {"magenta", "appearance.accent.magenta", rgb(232, 90, 170), rgb(255, 150, 210), rgb(48, 38, 47), rgb(43, 37, 44), D, rgb(255, 158, 232)},
            {"red", "appearance.accent.red", rgb(240, 84, 84), rgb(255, 140, 138), rgb(48, 38, 42), rgb(43, 36, 40), D, rgb(255, 140, 146)},
            {"orange", "appearance.accent.orange", rgb(255, 146, 52), rgb(255, 184, 112), rgb(49, 42, 40), rgb(44, 39, 39), D, rgb(255, 218, 110)}};

    constexpr int ACCENT_COUNT = (int) (sizeof(ACCENTS) / sizeof(ACCENTS[0]));
    constexpr int DEFAULT_ACCENT = 0;            // V7 White (NG16-FIX1)
    constexpr int CORAL_ACCENT = 1;              // V7 Coral: NG16's default (settings migration, uiDesign 1)
    constexpr int PREVIOUS_DEFAULT_ACCENT = 2;   // V7 Blue: the default before the V7 design (settings migration)

    // index of a settings key, -1 when unknown
    inline int accentIndex(const char *key) {
        for (int i = 0; i < ACCENT_COUNT; i++) {
            if (key && std::strcmp(ACCENTS[i].key, key) == 0) {
                return i;
            }
        }
        return -1;
    }

    // ---------------------------------------------------------------- states
    constexpr Rgba SUCCESS = rgb(64, 200, 130);
    constexpr Rgba WARNING = rgb(244, 182, 66);
    constexpr Rgba DANGER = rgb(248, 112, 116);
    constexpr Rgba SUCCESS_SURFACE = rgb(20, 72, 52);        // success toast
    constexpr Rgba DANGER_SURFACE = rgb(104, 30, 40);        // error toast

    // ---------------------------------------------------------------- overlays
    constexpr Rgba OVERLAY = rgb(4, 5, 7, 228);             // playback HUD bars over video (neutral black)
    constexpr Rgba OVERLAY_PANEL = rgb(8, 9, 11, 236);     // playback panels / badges over video
    constexpr Rgba SCRIM = rgb(0, 0, 0, 190);                // behind modal dialogs
    constexpr Rgba VIDEO_BACKGROUND = rgb(0, 0, 0);
    // NG16-FIX1: the subtitle preview's still "video" (Settings > Subtitles): a dusk sky over a dark ground
    constexpr Rgba PREVIEW_SCENE = rgb(36, 48, 62);
    constexpr Rgba PREVIEW_SKY = rgb(104, 128, 148);
    constexpr Rgba PREVIEW_GROUND = rgb(14, 18, 24);
    constexpr Rgba PROGRESS_TRACK = rgb(255, 255, 255, 52);
    constexpr Rgba PROGRESS_TRACK_ON_IMAGE = rgb(0, 0, 0, 170);
    constexpr Rgba SCROLL_TRACK = rgb(255, 255, 255, 10);
    constexpr Rgba SCROLL_THUMB = rgb(255, 255, 255, 120);
    constexpr Rgba SCROLL_THUMB_IDLE = rgb(255, 255, 255, 44);
    constexpr Rgba SWITCH_OFF = rgb(60, 65, 74);
    constexpr Rgba SWITCH_KNOB_OFF = rgb(192, 197, 206);
    // backdrop artwork is drawn under these: it stays a dark, quiet presence behind the text (neutral: the
    // artwork's own colours are kept, only darker)
    constexpr Rgba BACKDROP_TINT = rgb(150, 150, 152);      // texture modulation: dims the image itself
    constexpr Rgba BACKDROP_SHADE = rgb(7, 8, 10, 160);       // uniform shade over the whole image
    // texture modulation of artwork that is not focused (posters, cards): the focused one is drawn at 100 %
    constexpr Rgba ARTWORK_DIM = rgb(206, 209, 216);

    // DualShock symbol colours (the shapes are drawn, the UI font has no PlayStation glyphs)
    constexpr Rgba PAD_CROSS = rgb(125, 170, 240);
    constexpr Rgba PAD_CIRCLE = rgb(240, 110, 120);
    constexpr Rgba PAD_SQUARE = rgb(230, 140, 220);
    constexpr Rgba PAD_TRIANGLE = rgb(80, 210, 180);

    // initials tiles of channels / titles without artwork: dark, desaturated (35 % towards neutral), distinguishable
    constexpr Rgba MONOGRAM[8] = {rgb(43, 58, 85), rgb(67, 52, 85), rgb(37, 73, 72), rgb(82, 61, 46),
                                  rgb(79, 47, 59), rgb(49, 67, 50), rgb(58, 60, 81), rgb(39, 66, 88)};

    // ---------------------------------------------------------------- contrast (WCAG 2.x)
    // `fg` composited over an opaque `bg`
    inline Rgba over(Rgba fg, Rgba bg) {
        double a = fg.a / 255.0;
        auto mix = [a](uint8_t f, uint8_t b) { return (uint8_t) std::lround(f * a + b * (1 - a)); };
        return rgb(mix(fg.r, bg.r), mix(fg.g, bg.g), mix(fg.b, bg.b));
    }

    inline double luminance(Rgba c) {
        auto lin = [](uint8_t v) {
            double s = v / 255.0;
            return s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
    }

    inline double contrast(Rgba a, Rgba b) {
        double la = luminance(a);
        double lb = luminance(b);
        return (std::fmax(la, lb) + 0.05) / (std::fmin(la, lb) + 0.05);
    }
}

#endif // PS4IPTV_UI_PALETTE_H
