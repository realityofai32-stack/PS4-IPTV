#include <algorithm>
#include <cstdlib>

#include "settings_store.h"
#include "../player/audio_fx.h"

const std::vector<int> &nextCardChoices() {
    static const std::vector<int> choices = {15, 30, 45, 60, 90};
    return choices;
}

int clampNextCardSeconds(int seconds) {
    const std::vector<int> &c = nextCardChoices();
    if (seconds <= 0) {
        return 45;
    }
    int best = c.front();
    for (int v: c) {
        if (std::abs(v - seconds) < std::abs(best - seconds)) {
            best = v;
        }
    }
    return best;
}
#include "../core/json.h"
#include "../platform/fs.h"
#include "../player/enhance/presets.h"
#include "../ui/palette.h"

namespace {
    // the interface design the file was written with (1: the V7 design, design-references/)
    constexpr int UI_DESIGN = 2;   // 1: the V7 design (NG16, Coral); 2: V7 White the default (NG16-FIX1)
}

namespace {
    const int FORMAT_VERSION = 2;   // 2: language choice, display mode / zoom, downloads

    // language codes come back from the file: letters only, short
    std::string cleanCode(const std::string &code) {
        std::string out;
        for (char c: code) {
            if (c >= 'a' && c <= 'z') {
                out += c;
            } else if (c >= 'A' && c <= 'Z') {
                out += (char) (c - 'A' + 'a');
            }
        }
        return out.size() <= 8 ? out : "";
    }

    const char *SUB_MODES[] = {"off", "auto", "always"};
    const char *SUB_SIZES[] = {"small", "medium", "large"};
    const char *SUB_POSITIONS[] = {"bottom", "raised"};

    int indexOf(const std::string &value, const char *const *names, int n, int def) {
        for (int i = 0; i < n; i++) {
            if (value == names[i]) {
                return i;
            }
        }
        return def;
    }
}

SettingsStore::SettingsStore(std::string dataDir) : dir(std::move(dataDir)) {}

namespace {
    std::string sortSlot(const std::string &profileId, iptv::ContentType type) {
        return profileId + (type == iptv::ContentType::Series ? "/series" : "/movies");
    }
}

iptv::SortMode SettingsStore::sortMode(const std::string &profileId, iptv::ContentType type) const {
    auto it = settings.sortOrders.find(sortSlot(profileId, type));
    return it == settings.sortOrders.end() ? iptv::SortMode::Provider : iptv::sortModeFromKey(it->second);
}

void SettingsStore::setSortMode(const std::string &profileId, iptv::ContentType type, iptv::SortMode mode) {
    if (mode == iptv::SortMode::Provider) {
        settings.sortOrders.erase(sortSlot(profileId, type));
    } else {
        settings.sortOrders[sortSlot(profileId, type)] = iptv::sortModeKey(mode);
    }
}

const char *SettingsStore::formatName(StreamFormat f) {
    switch (f) {
        case StreamFormat::Ts:
            return "ts";
        case StreamFormat::Hls:
            return "hls";
        default:
            return "auto";
    }
}

const char *SettingsStore::sourcePreferenceKey(quality::Preference p) {
    return p == quality::Preference::Picture ? "picture" : p == quality::Preference::Light ? "light" : "balanced";
}

const char *SettingsStore::stabilityKey(StabilityPreset p) {
    switch (p) {
        case StabilityPreset::Fast:
            return "fast";
        case StabilityPreset::MaxStability:
            return "max";
        default:
            return "balanced";
    }
}

const std::vector<int> &torrentUploadChoices() {
    static const std::vector<int> v = {32, 64, 128, 256, 512, 1024, 0};
    return v;
}

const std::vector<int> &torrentCacheChoices() {
    static const std::vector<int> v = {2, 4, 8, 16, 32};
    return v;
}

namespace {
    int oneOf(const std::vector<int> &choices, int value, int fallback) {
        for (int c: choices) {
            if (c == value) {
                return value;
            }
        }
        return fallback;
    }
}

std::string SettingsStore::serialize() const {
    json::Value root = json::Value::makeObject();
    root.set("version", json::Value::makeInt(FORMAT_VERSION));
    root.set("streamFormat", json::Value::makeString(formatName(settings.streamFormat)));
    root.set("playbackStability", json::Value::makeString(stabilityKey(settings.stability)));
    root.set("sourcePreference", json::Value::makeString(sourcePreferenceKey(settings.sourcePreference)));
    root.set("retryOnStall", json::Value::makeBool(settings.retryOnStall));
    // NG15: crash guards of this build only (guardBuild); written as before, so an older build reads them too
    root.set("hwDecode", json::Value::makeBool(settings.hwDecode));
    root.set("pictureRestoration", json::Value::makeBool(settings.pictureRestoration != 0));
    // NG26-FIX2: the target by name; the number of NG15-NG26 for older builds (50 FPS, which they lack, as 60 FPS)
    root.set("motionTarget", json::Value::makeString(enhance::smoothId(enhance::clampSmooth(settings.motionSmoothing))));
    root.set("motionSmoothing", json::Value::makeNumber(enhance::smoothLegacy(enhance::clampSmooth(settings.motionSmoothing))));
    root.set("hwDecodeExtended", json::Value::makeBool(settings.hwDecodeExtended));
    root.set("gpuDrawing", json::Value::makeBool(settings.gpuDrawing));
    root.set("guardBuild", json::Value::makeString(settings.guardBuild));
    {
        json::Value guards = json::Value::makeObject();
        auto put = [&](const char *key, const crashguard::Feature &f) {
            json::Value o = json::Value::makeObject();
            o.set("points", json::Value::makeInt(f.points));
            o.set("quiet", json::Value::makeInt(f.quiet));
            o.set("pausedStarts", json::Value::makeInt(f.pausedStarts));
            o.set("pauses", json::Value::makeInt(f.pauses));
            o.set("off", json::Value::makeBool(f.off));
            guards.set(key, std::move(o));
        };
        put("hwDecode", settings.hwGuard);
        put("hwDecodeExtended", settings.extGuard);
        put("gpuDrawing", settings.gpuGuard);
        put("videoProcessing", settings.fxGuard);
        root.set("guards", std::move(guards));
    }
    root.set("audioLanguage", json::Value::makeString(settings.audioLanguage));
    root.set("subtitleMode", json::Value::makeString(SUB_MODES[(int) settings.subtitleMode]));
    root.set("subtitleLanguage", json::Value::makeString(settings.subtitleLanguage));
    {
        json::Value style = json::Value::makeObject();
        const substyle::Style st = substyle::clamp(settings.subtitleStyle);
        for (int f = 0; f < substyle::FIELDS; f++) {
            style.set(substyle::storageKey((substyle::Field) f),
                      json::Value::makeString(substyle::storageValue((substyle::Field) f, st[(substyle::Field) f])));
        }
        root.set("subtitleStyle", std::move(style));
    }
    root.set("resumeVod", json::Value::makeBool(settings.resumeVod));
    root.set("autoPlayNext", json::Value::makeBool(settings.autoPlayNextEpisode));
    root.set("autoPlayNextEpisode", json::Value::makeBool(settings.autoPlayNextEpisode));   // older builds
    root.set("nextEpisodeCardSeconds", json::Value::makeInt(clampNextCardSeconds(settings.nextCardSeconds)));
    root.set("showTechnicalInfo", json::Value::makeBool(settings.showTechnicalInfo));
    root.set("dialogueEnhancement", json::Value::makeBool(settings.dialogueEnhancement));   // NG21
    root.set("nightMode", json::Value::makeBool(settings.nightMode));
    root.set("audioDelayMs", json::Value::makeInt(audiofx::clampDelay(settings.audioDelayMs)));
    root.set("loadImages", json::Value::makeBool(settings.loadImages));
    root.set("smoothScrolling", json::Value::makeBool(settings.smoothScrolling));
    root.set("videoAspect", json::Value::makeString(display::aspectKey(settings.videoAspect)));
    root.set("videoCrop", json::Value::makeString(display::cropKey(settings.videoCrop)));
    root.set("zoom", json::Value::makeInt(display::clampZoom(settings.zoomPercent)));
    root.set("retryDownloads", json::Value::makeBool(settings.retryDownloads));
    root.set("resumeDownloadsOnStart", json::Value::makeBool(settings.resumeDownloadsOnStart));
    root.set("torrentsAllowed", json::Value::makeBool(settings.torrentsAllowed));
    root.set("torrentUploadKiB", json::Value::makeInt(settings.torrentUploadKiB));
    root.set("torrentCacheGiB", json::Value::makeInt(settings.torrentCacheGiB));
    root.set("torrentDht", json::Value::makeBool(settings.torrentDht));
    root.set("torrentKeepSharing", json::Value::makeBool(settings.torrentKeepSharing));
    root.set("language", json::Value::makeString(settings.language == "tr" ? "tr" : "en"));
    root.set("keyboardLayout", json::Value::makeString(settings.keyboardLayout == "us" || settings.keyboardLayout == "tr"
                                                       ? settings.keyboardLayout : "auto"));
    int accent = palette::accentIndex(settings.accentColor.c_str());
    root.set("accentColor", json::Value::makeString(palette::ACCENTS[accent < 0 ? palette::DEFAULT_ACCENT : accent].key));
    root.set("uiDesign", json::Value::makeInt(UI_DESIGN));
    json::Value orders = json::Value::makeObject();
    for (const auto &o: settings.sortOrders) {
        orders.set(o.first, json::Value::makeString(o.second));
    }
    root.set("sortOrders", std::move(orders));
    json::Value order = json::Value::makeArray();
    for (const auto &f: settings.playlistOrder) {
        order.push(json::Value::makeString(f));
    }
    root.set("playlistOrder", std::move(order));
    json::Value hidden = json::Value::makeArray();
    for (const auto &f: settings.hiddenPlaylists) {
        hidden.push(json::Value::makeString(f));
    }
    root.set("hiddenPlaylists", std::move(hidden));
    return json::write(root);
}

bool SettingsStore::deserialize(const std::string &text, std::string *error) {
    json::Value root;
    std::string err;
    if (!json::parse(text, root, &err) || !root.isObject()) {
        if (error) {
            *error = "settings.json is corrupt: " + err;
        }
        return false;
    }
    Settings s;  // unknown/missing keys keep defaults
    std::string fmt = root["streamFormat"].asString("auto");
    s.streamFormat = fmt == "ts" ? StreamFormat::Ts : fmt == "hls" ? StreamFormat::Hls : StreamFormat::Auto;
    std::string pref = root["sourcePreference"].asString("balanced");
    s.sourcePreference = pref == "picture" ? quality::Preference::Picture
                         : pref == "light" ? quality::Preference::Light : quality::Preference::Balanced;
    s.stability = StabilityPreset::Balanced;   // NG15: fixed; "playbackStability" of older files is not taken over
    s.retryOnStall = root["retryOnStall"].asBool(s.retryOnStall);
    // NG15: what a crash guard of THIS build turned off stays off; everything else is on (older builds' user choices
    // of these technical switches are not taken over)
    // NG16-FIX1: the guards' state (app/crash_guard.h) of this build; hwDecode / gpuDrawing / hwDecodeExtended are
    // decided again at every start from it (App), so a value written by an earlier build never holds a feature off
    if (root["guardBuild"].asString("\x01") == build) {
        s.guardBuild = build;
        auto get = [&](const char *key, crashguard::Feature &f) {
            const json::Value &o = root["guards"][key];
            auto clampInt = [](int64_t v, int hi) { return (int) (v < 0 ? 0 : v > hi ? hi : v); };
            f.points = clampInt(o["points"].asInt(0), 99);
            f.quiet = clampInt(o["quiet"].asInt(0), 99);
            f.pausedStarts = clampInt(o["pausedStarts"].asInt(0), crashguard::PAUSED_STARTS);
            f.pauses = clampInt(o["pauses"].asInt(0), crashguard::MAX_PAUSES);
            f.off = o["off"].asBool(false);
        };
        get("hwDecode", s.hwGuard);
        get("hwDecodeExtended", s.extGuard);
        get("gpuDrawing", s.gpuGuard);
        get("videoProcessing", s.fxGuard);
    }
    if (root.has("pictureRestoration")) {
        s.pictureRestoration = root["pictureRestoration"].asBool(false) ? 1 : 0;
    } else {
        // NG18 migration: Cinema, TV clean-up, Crisp and Sports were all a wish for a better picture
        const int64_t old = root["videoPicture"].asInt(0);
        s.pictureRestoration = old >= 1 && old <= 4 ? 1 : 0;
    }
    {
        // NG26-FIX2: "motionTarget" when this or a later build wrote it, else NG15-NG26's number (Match Screen -> 60 FPS)
        enhance::Smooth target = enhance::clampSmooth(s.motionSmoothing);
        if (!root.has("motionTarget") || !enhance::smoothFromId(root["motionTarget"].asString(), target)) {
            if (root.has("motionSmoothing")) {
                target = enhance::smoothFromLegacy(root["motionSmoothing"].asInt(-1), target);
            }
        }
        s.motionSmoothing = (int) target;
    }
    s.resumeVod = root["resumeVod"].asBool(s.resumeVod);
    s.audioLanguage = cleanCode(root["audioLanguage"].asString());
    s.subtitleMode = (tracks::SubtitleMode) indexOf(root["subtitleMode"].asString(), SUB_MODES, 3, 1);
    s.subtitleLanguage = cleanCode(root["subtitleLanguage"].asString());
    s.subtitleStyle = substyle::defaults();
    if (root["subtitleStyle"].isObject()) {
        const json::Value &st = root["subtitleStyle"];
        for (int f = 0; f < substyle::FIELDS; f++) {
            const auto field = (substyle::Field) f;
            s.subtitleStyle[field] = substyle::fromStorage(field, st[substyle::storageKey(field)].asString(),
                                                           s.subtitleStyle[field]);
        }
    } else {
        // settings from before NG16-FIX1: small / medium / large, bottom / raised, shadow on / off keep their look
        s.subtitleStyle[substyle::Size] = 1 + indexOf(root["subtitleSize"].asString(), SUB_SIZES, 3, 1);
        s.subtitleStyle[substyle::Position] = indexOf(root["subtitlePosition"].asString(), SUB_POSITIONS, 2, 0) == 1 ? 2 : 0;
        s.subtitleStyle[substyle::Shadow] = root["subtitleShadow"].asBool(false) ? 1 : 0;
    }
    s.autoPlayNextEpisode = root["autoPlayNext"].asBool(true);
    s.nextCardSeconds = clampNextCardSeconds((int) root["nextEpisodeCardSeconds"].asInt(45));
    s.showTechnicalInfo = root["showTechnicalInfo"].asBool(s.showTechnicalInfo);
    s.dialogueEnhancement = root["dialogueEnhancement"].asBool(false);
    s.nightMode = root["nightMode"].asBool(false);
    s.audioDelayMs = audiofx::clampDelay((int) root["audioDelayMs"].asInt(0));
    s.loadImages = root["loadImages"].asBool(s.loadImages);
    s.smoothScrolling = root["smoothScrolling"].asBool(s.smoothScrolling);
    if (root["videoAspect"].isString() || root["videoCrop"].isString()) {
        s.videoAspect = display::aspectFromKey(root["videoAspect"].asString("source"));
        s.videoCrop = display::cropFromKey(root["videoCrop"].asString("none"));
    } else {
        // written before Aspect Ratio and Crop were separate: the old display mode's meaning
        display::migrateDisplayMode(root["displayMode"].asString("auto"), s.videoAspect, s.videoCrop);
    }
    s.zoomPercent = display::clampZoom((int) root["zoom"].asInt(100));
    s.retryDownloads = root["retryDownloads"].asBool(s.retryDownloads);
    s.resumeDownloadsOnStart = root["resumeDownloadsOnStart"].asBool(s.resumeDownloadsOnStart);
    s.torrentsAllowed = root["torrentsAllowed"].asBool(false);
    s.torrentUploadKiB = oneOf(torrentUploadChoices(), (int) root["torrentUploadKiB"].asInt(128), 128);
    s.torrentCacheGiB = oneOf(torrentCacheChoices(), (int) root["torrentCacheGiB"].asInt(8), 8);
    s.torrentDht = root["torrentDht"].asBool(true);
    s.torrentKeepSharing = root["torrentKeepSharing"].asBool(false);
    // the language is only honoured from files written since the Language setting exists (version 2)
    std::string lang = root["version"].asInt(1) >= 2 ? root["language"].asString("en") : "en";
    s.language = lang == "tr" ? "tr" : "en";
    std::string layout = root["keyboardLayout"].asString("auto");
    s.keyboardLayout = layout == "us" || layout == "tr" ? layout : "auto";
    // optional (added with V7 IPTV): missing or unknown -> the default accent
    int accent = palette::accentIndex(root["accentColor"].asString("").c_str());
    // the defaults of earlier designs become today's, V7 White, once: V7 Blue of files written before the V7 design (no
    // uiDesign), V7 Coral of NG16's (uiDesign 1, where Coral was the default). A colour the user picked (anything
    // else) stays; Blue or Coral picked after the update stays.
    const int64_t design = root["uiDesign"].asInt(0);
    if ((accent == palette::PREVIOUS_DEFAULT_ACCENT && design < 1) || (accent == palette::CORAL_ACCENT && design < 2)) {
        accent = palette::DEFAULT_ACCENT;
    }
    s.accentColor = palette::ACCENTS[accent < 0 ? palette::DEFAULT_ACCENT : accent].key;
    for (const auto &o: root["sortOrders"].members()) {
        std::string key = o.second.asString();
        if (o.first.size() <= 80 && iptv::sortModeFromKey(key) != iptv::SortMode::Provider) {
            s.sortOrders[o.first] = key;
        }
    }
    // file names only (a playlist folder entry): never a path
    auto plainName = [](const std::string &f) {
        return !f.empty() && f.size() <= 200 && f.find('/') == std::string::npos && f.find('\\') == std::string::npos
               && f[0] != '.';
    };
    for (const auto &f: root["playlistOrder"].items()) {
        std::string name = f.asString();
        if (plainName(name) && s.playlistOrder.size() < 500
            && std::find(s.playlistOrder.begin(), s.playlistOrder.end(), name) == s.playlistOrder.end()) {
            s.playlistOrder.push_back(name);
        }
    }
    for (const auto &f: root["hiddenPlaylists"].items()) {
        std::string name = f.asString();
        if (plainName(name) && s.hiddenPlaylists.size() < 500) {
            s.hiddenPlaylists.insert(name);
        }
    }
    settings = s;
    return true;
}

bool SettingsStore::load(std::string *warning) {
    std::string path = fs::join(dir, "settings.json");
    if (!fs::exists(path) && !fs::exists(path + ".bak")) {
        return true;
    }
    std::string text, err;
    if (fs::readFile(path, text, 256 * 1024, &err) && deserialize(text, &err)) {
        return true;
    }
    std::string first = err;
    // the file that could not be read is kept as it is before any save replaces it (fs::keepDamagedCopy)
    std::string kept = fs::keepDamagedCopy(path);
    std::string note = kept.empty() ? "" : "; kept as " + kept.substr(kept.find_last_of("/\\") + 1);
    if (fs::readFile(path + ".bak", text, 256 * 1024, &err) && deserialize(text, &err)) {
        if (warning) {
            *warning = "settings.json unreadable (" + first + "), restored the previous copy" + note;
        }
        return true;
    }
    std::string keptBak = fs::keepDamagedCopy(path + ".bak");
    if (!keptBak.empty()) {
        note += "; previous copy kept as " + keptBak.substr(keptBak.find_last_of("/\\") + 1);
    }
    if (warning) {
        *warning = "settings reset to defaults: " + first + note;
    }
    settings = Settings();
    return false;
}

bool SettingsStore::save(std::string *error) {
    if (!fs::ensureDir(dir, error)) {
        return false;
    }
    return fs::writeFileAtomic(fs::join(dir, "settings.json"), serialize(), error);
}
