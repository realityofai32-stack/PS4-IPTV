// NG25: V7 Player Lite and V7 Player Premium, one codebase (docs/ng25/EDITIONS.md).
//
// The edition is chosen when the package is built (CMake V7_EDITION=lite|premium -> V7_EDITION_PREMIUM=0|1); there is
// no licence check, account or online activation. Both editions are the same program, with the same core (IPTV,
// Stremio, Local Media, hardware decoding, subtitles, HDR tone mapping, colour, deinterlacing, source choice,
// downloads, themes and every stability guard); Premium adds the four features below. Lite runs them Off - the
// configuration the console Validation measured as the baseline - and never shows their controls.
//
// Settings are never rewritten by an edition: Lite reads a Premium choice from settings.json and leaves it there
// (effective() turns it off for this run), so a viewer who installs Premium later finds the choices they made, and
// both editions can share /data/PS4IPTV/.

#ifndef PS4IPTV_APP_EDITION_H
#define PS4IPTV_APP_EDITION_H

#ifndef V7_EDITION_PREMIUM
#define V7_EDITION_PREMIUM 1   // host tests and the PC preview: every feature (CMake always sets it for the console)
#endif

// "V7-EDITION:lite" / "V7-EDITION:premium": the startup log line names it, the release verifier finds it in the package
extern "C" const char v7_edition_tag[];

namespace edition {

    enum class Kind {
        Lite,
        Premium
    };

    enum class Feature {
        MotionSmoothing,       // motion interpolation (50 FPS / 60 FPS), on the graphics processor
        PictureRestoration,    // GPU picture restoration (and the processing chain it opens)
        DialogueEnhancement,
        NightMode
    };

    constexpr Kind CURRENT = V7_EDITION_PREMIUM ? Kind::Premium : Kind::Lite;

    constexpr bool allows(Kind kind, Feature) { return kind == Kind::Premium; }

    constexpr bool has(Feature f) { return allows(CURRENT, f); }

    // "Lite" / "Premium": the edition's name (a proper name, the same in every language)
    const char *name(Kind kind);

    inline const char *name() { return name(CURRENT); }

    // what this run uses of the saved settings: the saved value where the edition has the feature, else Off
    struct Effective {
        int picture = 0;       // Settings::pictureRestoration
        int smooth = 0;        // Settings::motionSmoothing
        bool dialogue = false;
        bool night = false;
    };

    Effective effective(Kind kind, int picture, int smooth, bool dialogue, bool night);

    inline Effective effective(int picture, int smooth, bool dialogue, bool night) {
        return effective(CURRENT, picture, smooth, dialogue, night);
    }
}

#endif // PS4IPTV_APP_EDITION_H
