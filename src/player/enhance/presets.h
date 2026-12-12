// The choices of Settings > Video > Picture Restoration and Motion smoothing (NG26-FIX2: Off, 50 FPS, 60 FPS; NG15:
// nothing else about the smoothing is a choice) and the player's Video enhancement menu.

#ifndef PS4IPTV_PLAYER_ENHANCE_PRESETS_H
#define PS4IPTV_PLAYER_ENHANCE_PRESETS_H

#include <string>

#include "pipeline.h"

namespace enhance {

    // NG18: one picture choice, Picture Restoration Off / On (restoration.h, restore.cl). NG7-NG17's Cinema, TV clean-up,
    // Crisp and Sports (processor filters) are gone; settings that held them are migrated (settings_store.cpp).
    enum class Picture {
        Original,      // nothing at all
        Restoration    // measured, automatic restoration on the graphics processor
    };

    constexpr int PICTURES = 2, SMOOTHS = 3;

    inline Picture clampPicture(int v) { return v < 0 || v >= PICTURES ? Picture::Original : (Picture) v; }

    inline Smooth clampSmooth(int v) { return v < 0 || v >= SMOOTHS ? Smooth::Off : (Smooth) v; }

    inline Settings make(Picture picture, Smooth smooth) {
        Settings s;
        s.smooth = smooth;
        s.restore = picture == Picture::Restoration;
        return s;
    }

    // localization keys: the setting's values Off / On
    inline const char *pictureKey(Picture p) {
        return p == Picture::Restoration ? "enhance.picture.on" : "enhance.picture.off";
    }

    inline const char *pictureDescKey(Picture p) {
        return p == Picture::Restoration ? "enhance.picture.on_desc" : "enhance.picture.off_desc";
    }

    inline const char *smoothKey(Smooth s) {
        return s == Smooth::Fixed60 ? "enhance.smooth.fixed60" : s == Smooth::Fixed50 ? "enhance.smooth.fixed50"
                                                                                      : "enhance.smooth.off";
    }

    // NG26-FIX2: settings.json's "motionTarget" ("off", "50", "60")
    inline const char *smoothId(Smooth s) {
        return s == Smooth::Fixed60 ? "60" : s == Smooth::Fixed50 ? "50" : "off";
    }

    inline bool smoothFromId(const std::string &id, Smooth &out) {
        for (Smooth s: {Smooth::Off, Smooth::Fixed50, Smooth::Fixed60}) {
            if (id == smoothId(s)) {
                out = s;
                return true;
            }
        }
        return false;
    }

    // NG15-NG26's "motionSmoothing" number: 0 Off, 1 60 FPS, 2 Match Screen (the default). Match Screen became 60 FPS
    // (on the console both made 59.94 pictures a second); an unknown number keeps `fallback`
    inline Smooth smoothFromLegacy(long long v, Smooth fallback) {
        return v == 0 ? Smooth::Off : v == 1 || v == 2 ? Smooth::Fixed60 : fallback;
    }

    // the number older builds read: 60 FPS as 1; 50 FPS, which they do not have, as their 60 FPS too
    inline int smoothLegacy(Smooth s) {
        return s == Smooth::Off ? 0 : 1;
    }
}

#endif // PS4IPTV_PLAYER_ENHANCE_PRESETS_H
