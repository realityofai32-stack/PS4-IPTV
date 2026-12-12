// NG25: see edition.h.

#include "edition.h"

namespace edition {

    const char *name(Kind kind) {
        return kind == Kind::Premium ? "Premium" : "Lite";   // i18n-exempt: edition names
    }

    Effective effective(Kind kind, int picture, int smooth, bool dialogue, bool night) {
        Effective e;
        e.picture = allows(kind, Feature::PictureRestoration) ? picture : 0;
        e.smooth = allows(kind, Feature::MotionSmoothing) ? smooth : 0;
        e.dialogue = allows(kind, Feature::DialogueEnhancement) && dialogue;
        e.night = allows(kind, Feature::NightMode) && night;
        return e;
    }
}

// the edition, readable in the executable (tests/v7-ng25/verify_release.py checks it in every release package)
#if V7_EDITION_PREMIUM
extern "C" const char v7_edition_tag[] = "V7-EDITION:premium";
#else
extern "C" const char v7_edition_tag[] = "V7-EDITION:lite";
#endif
