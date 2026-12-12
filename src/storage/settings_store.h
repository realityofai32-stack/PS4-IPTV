// Application settings persisted in <dataDir>/settings.json.

#ifndef PS4IPTV_STORAGE_SETTINGS_STORE_H
#define PS4IPTV_STORAGE_SETTINGS_STORE_H

#include <map>
#include <set>
#include <string>
#include <vector>

#include "../app/crash_guard.h"
#include "../iptv/sorting.h"
#include "../iptv/stream_quality.h"
#include "../player/display.h"
#include "../player/stability.h"
#include "../player/subtitle_style.h"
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

struct Settings {
    StreamFormat streamFormat = StreamFormat::Auto;
    // NG15: fixed (Balanced): buffering is no longer a choice. Older files' values are not taken over.
    StabilityPreset stability = StabilityPreset::Balanced;
    bool retryOnStall = true;
    // Settings > Playback > Preferred sources: which of an add-on title's streams plays (app/stream_choice.h)
    quality::Preference sourcePreference = quality::Preference::Balanced;
    // NG15: no longer choices. Hardware decoding (where the PS4's decoder takes the stream, else software), its extended
    // mode and drawing on the graphics processor are always used, unless a crash guard turned one off: then it stays
    // off for this build (guardBuild) and comes back with the next build.
    // NG16-FIX1: these three are what THIS start uses (App sets them from the guards below); written for older builds
    bool hwDecode = true;
    bool hwDecodeExtended = true;    // 5 to 8 reference frames, level 5.0 / 5.1 (needs hwDecode)
    bool gpuDrawing = true;
    std::string guardBuild;          // the build the guards belong to ("" = none recorded)
    // NG16-FIX1: the crash guards' state for guardBuild (app/crash_guard.h): hardware decoding, its extended mode,
    // drawing on the graphics processor, video processing. Another build's state is not taken over.
    crashguard::Feature hwGuard, extGuard, gpuGuard, fxGuard;
    // video processing (player/enhance/presets.h): Picture Restoration 0 Off, 1 On (NG18; stored as
    // "pictureRestoration"); Motion smoothing = enhance::Smooth: 0 Off, 1 50 FPS, 2 60 FPS (NG26-FIX2 default; stored as
    // "motionTarget" "off" / "50" / "60"). Files before NG26-FIX2 have only the number "motionSmoothing" (0 Off, 1 60 FPS,
    // 2 Match Screen): Match Screen becomes 60 FPS; that number is still written for older builds (50 FPS as their
    // 60 FPS). A crash during processing turns both off. Files of NG7-NG17 have "videoPicture" (0 Original, 1-4 Cinema, TV clean-up, Crisp, Sports): any of
    // the four becomes On, Original Off. It is no longer written (older builds then read Original).
    int pictureRestoration = 0;
    int motionSmoothing = 2;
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
    // NG21: Settings > Audio & subtitles (player/audio_fx.h). Off / 0 = the sound as before (no filter for stereo).
    bool dialogueEnhancement = false;
    bool nightMode = false;
    int audioDelayMs = 0;                         // one of audiofx::delayChoices(); positive = the sound later
    tracks::SubtitleMode subtitleMode = tracks::SubtitleMode::Auto;
    std::string subtitleLanguage;                 // "" = same as the audio preference
    // NG16-FIX1: the text subtitles' look (replaces subtitleSize / subtitlePosition / subtitleShadow, read once)
    substyle::Style subtitleStyle = substyle::defaults();
    // video geometry defaults (the Options panel changes only the current playback). Position is never a
    // default: every playback starts centred.
    display::Aspect videoAspect = display::Aspect::Source;
    display::Crop videoCrop = display::Crop::None;
    int zoomPercent = 100;
    // offline downloads
    bool retryDownloads = true;          // network loss: retry automatically with backoff
    bool resumeDownloadsOnStart = true;  // interrupted downloads continue when the app starts
    // NG27: torrents (Settings > Storage, Torrents rows; torrent/engine.h). Nothing is shared before the viewer has
    // read the notice about peer-to-peer sharing once (torrentsAllowed).
    bool torrentsAllowed = false;
    int torrentUploadKiB = 128;          // while a torrent plays: one of torrentUploadChoices(); 0 = no limit
    int torrentCacheGiB = 8;             // what played torrents may keep: one of torrentCacheChoices()
    bool torrentDht = true;              // find peers without trackers (never for private torrents)
    bool torrentKeepSharing = false;     // keep uploading a torrent after it stopped playing (until the app closes)
    // application UI language: "en" (default for every installation) or "tr". Never derived from the account,
    // provider or region. Files written before format version 2 had no language choice: they get English.
    std::string language = "en";
    // Settings > Appearance > Accent color: a palette::ACCENTS key. Files without it (written before V7 IPTV)
    // and unknown values get the default, V7 White; nothing else in the file changes meaning. The defaults of earlier
    // designs (V7 Blue without "uiDesign", V7 Coral with uiDesign 1) become V7 White once.
    std::string accentColor = "white";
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

// NG27: the choices of the torrent rows (the first value of each is used for anything else read from a file)
const std::vector<int> &torrentUploadChoices();   // KiB/s: 32, 64, 128, 256, 512, 1024, 0 (no limit)
const std::vector<int> &torrentCacheChoices();    // GiB: 2, 4, 8, 16, 32

class SettingsStore {

public:

    explicit SettingsStore(std::string dataDir);

    // NG15: the running build (BUILD_CHECKPOINT_ID): crash guards of another build do not count. Before load().
    void setBuild(std::string id) { build = std::move(id); }

    const std::string &currentBuild() const { return build; }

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

    static const char *sourcePreferenceKey(quality::Preference p);   // "balanced", "picture", "light"

private:

    std::string dir;
    std::string build;
    Settings settings;
};

#endif // PS4IPTV_STORAGE_SETTINGS_STORE_H
