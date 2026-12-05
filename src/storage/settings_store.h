// Application settings persisted in <dataDir>/settings.json.

#ifndef PS4IPTV_STORAGE_SETTINGS_STORE_H
#define PS4IPTV_STORAGE_SETTINGS_STORE_H

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../iptv/sorting.h"
#include "../player/display.h"
#include "../player/stability.h"
#include "../player/tracks.h"

// Live stream format (see stability::planFormats)
enum class StreamFormat {
    Auto,   // TS first (or what worked last this session), the other format once
    Ts,     // Prefer TS: TS first, HLS once if TS cannot be opened
    Hls     // Prefer HLS: HLS first, TS once if HLS cannot be opened
};

// the choices of Settings > Playback > Show the Next Episode card (seconds before the end), shortest first
const std::vector<int> &nextCardChoices();

// a stored / chosen value -> one of nextCardChoices() (the nearest; 45 when it is not a number of seconds)
int clampNextCardSeconds(int seconds);

// Saved image calibration for a physical display. Values use the same 0-100 scale as playback controls.
struct ImageProfile {
    std::string name;
    int brightness = 50;
    int contrast = 50;
    int saturation = 50;
    int gamma = 50;
    int hue = 50;
};

struct Settings {
    StreamFormat streamFormat = StreamFormat::Auto;
    StabilityPreset stability = StabilityPreset::Balanced;
    bool retryOnStall = true;
    bool resumeVod = true;
    // Settings > Playback > Auto-play next episode: the Next Episode card's 7 s countdown (app/auto_next.h).
    // Stored as "autoPlayNext"; files without it get ON - including v0.2.0 files, whose "autoPlayNextEpisode"
    // (a different, opt-in feature that defaulted to off) is only written for older builds and never read.
    bool autoPlayNextEpisode = true;
    // Settings > Playback > Show the Next Episode card: seconds before the end of an episode (one of
    // nextCardChoices(), default 45). Stored as "nextEpisodeCardSeconds"; older builds ignore it.
    int nextCardSeconds = 45;
    bool showTechnicalInfo = false;
    bool loadImages = true;
    // lists and grids glide to their new position (off: they jump row by row, as before Checkpoint 3.2)
    bool smoothScrolling = true;
    // movies / episodes
    std::string audioLanguage;                    // ISO 639-2 code, "" = Auto (the file's default track)
    tracks::SubtitleMode subtitleMode = tracks::SubtitleMode::Auto;
    std::string subtitleLanguage;                 // "" = same as the audio preference
    int subtitleSize = 1;                         // 0 small, 1 medium, 2 large
    int subtitlePosition = 0;                     // 0 bottom, 1 raised
    bool subtitleShadow = false;
    // video geometry defaults (the Options panel changes only the current playback). Position is never a
    // default: every playback starts centred.
    display::Aspect videoAspect = display::Aspect::Source;
    display::Crop videoCrop = display::Crop::None;
    int zoomPercent = 100;
    // HLS policy shared by live TV, movies and series; 0=max, 1=min, 2<=2 Mbps, 3<=5 Mbps.
    int hlsQualityIndex = 0;
    // Image controls use a user-facing 0–100 scale; 50 is neutral for each control.
    int imageBrightness = 50;
    int imageContrast = 50;
    int imageSaturation = 50;
    int imageGamma = 50;
    int imageHue = 50;
    // Becomes true after the user changes an individual control; lets presets remain defaults until then.
    bool imageControlsCustomized = false;
    // Three independently named display calibrations; current playback controls remain backward compatible.
    int activeImageProfile = 0; // index into imageProfiles (0..2)
    std::vector<ImageProfile> imageProfiles = {
        {"Samsung", 50, 50, 50, 50, 50},
        {"Dispositivo 2", 50, 50, 50, 50, 50},
        {"Dispositivo 3", 50, 50, 50, 50, 50}
    };
    // offline downloads
    bool retryDownloads = true;          // network loss: retry automatically with backoff
    bool resumeDownloadsOnStart = true;  // interrupted downloads continue when the app starts
    // application UI language: "en" (default for every installation), "tr" or "es". Never derived from the account,
    // provider or region. Files written before format version 2 had no language choice: they get English.
    std::string language = "en";
    // Settings > Appearance > Accent color: a palette::ACCENTS key. Files without it (written before V7 IPTV)
    // and unknown values get the default, V7 Blue; nothing else in the file changes meaning.
    std::string accentColor = "blue";
    // Settings > Language > Keyboard layout of a physical USB / Bluetooth keyboard: "auto" (Turkish Q when the UI
    // is Turkish, else US), "us" or "tr". Files without it get "auto".
    std::string keyboardLayout = "auto";
    // Movies / Series grid order, per profile: "<profileId>/movies" -> sort key ("az", "added_desc"...)
    std::map<std::string, std::string> sortOrders;
    // My Playlists (media/user_playlists.h): their order (file names; the Live TV groups follow it) and the ones not
    // shown as Live TV groups. Files not listed come after the listed ones and are shown.
    std::vector<std::string> playlistOrder;
    std::set<std::string> hiddenPlaylists;

    // the geometry every playback starts with (centred)
    display::Geometry defaultGeometry() const {
        display::Geometry g;
        g.aspect = videoAspect;
        g.crop = videoCrop;
        g.zoom = display::clampZoom(zoomPercent);
        return g;
    }
};

// Copy the currently active playback controls into its independent display profile.
inline void storeActiveImageProfile(Settings &s) {
    if (s.imageProfiles.size() < 3) {
        const char *defaults[] = {"Samsung", "Dispositivo 2", "Dispositivo 3"};
        while (s.imageProfiles.size() < 3) {
            s.imageProfiles.push_back({defaults[s.imageProfiles.size()], 50, 50, 50, 50, 50});
        }
    }
    s.activeImageProfile = std::min(std::max(s.activeImageProfile, 0), 2);
    ImageProfile &p = s.imageProfiles[(size_t) s.activeImageProfile];
    p.brightness = std::min(std::max(s.imageBrightness, 0), 100);
    p.contrast = std::min(std::max(s.imageContrast, 0), 100);
    p.saturation = std::min(std::max(s.imageSaturation, 0), 100);
    p.gamma = std::min(std::max(s.imageGamma, 0), 100);
    p.hue = std::min(std::max(s.imageHue, 0), 100);
}

// Load one saved display profile into the controls shared by Live TV and VOD.
inline void loadActiveImageProfile(Settings &s) {
    s.activeImageProfile = std::min(std::max(s.activeImageProfile, 0), 2);
    if (s.imageProfiles.size() <= (size_t) s.activeImageProfile) {
        return;
    }
    const ImageProfile &p = s.imageProfiles[(size_t) s.activeImageProfile];
    s.imageBrightness = p.brightness;
    s.imageContrast = p.contrast;
    s.imageSaturation = p.saturation;
    s.imageGamma = p.gamma;
    s.imageHue = p.hue;
    s.imageControlsCustomized = true;
}

class SettingsStore {

public:

    explicit SettingsStore(std::string dataDir);

    bool load(std::string *warning = nullptr);

    bool save(std::string *error = nullptr);

    Settings &get() { return settings; }

    const Settings &get() const { return settings; }

    std::string serialize() const;

    bool deserialize(const std::string &text, std::string *error);

    // grid order of Movies (ContentType::Movie) or Series for a profile (Provider order when never chosen)
    iptv::SortMode sortMode(const std::string &profileId, iptv::ContentType type) const;

    void setSortMode(const std::string &profileId, iptv::ContentType type, iptv::SortMode mode);

    static const char *formatName(StreamFormat f);

    static const char *stabilityKey(StabilityPreset p);

private:

    std::string dir;
    Settings settings;
};

#endif // PS4IPTV_STORAGE_SETTINGS_STORE_H
