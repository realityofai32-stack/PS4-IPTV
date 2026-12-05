#include <algorithm>
#include <cstdlib>

#include "settings_store.h"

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
#include "../ui/palette.h"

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

std::string SettingsStore::serialize() const {
    json::Value root = json::Value::makeObject();
    root.set("version", json::Value::makeInt(FORMAT_VERSION));
    root.set("streamFormat", json::Value::makeString(formatName(settings.streamFormat)));
    root.set("playbackStability", json::Value::makeString(stabilityKey(settings.stability)));
    root.set("retryOnStall", json::Value::makeBool(settings.retryOnStall));
    root.set("audioLanguage", json::Value::makeString(settings.audioLanguage));
    root.set("subtitleMode", json::Value::makeString(SUB_MODES[(int) settings.subtitleMode]));
    root.set("subtitleLanguage", json::Value::makeString(settings.subtitleLanguage));
    root.set("subtitleSize", json::Value::makeString(SUB_SIZES[settings.subtitleSize < 0 ? 0 : settings.subtitleSize > 2 ? 2
                                                                                        : settings.subtitleSize]));
    root.set("subtitlePosition", json::Value::makeString(SUB_POSITIONS[settings.subtitlePosition == 1 ? 1 : 0]));
    root.set("subtitleShadow", json::Value::makeBool(settings.subtitleShadow));
    root.set("resumeVod", json::Value::makeBool(settings.resumeVod));
    root.set("autoPlayNext", json::Value::makeBool(settings.autoPlayNextEpisode));
    root.set("autoPlayNextEpisode", json::Value::makeBool(settings.autoPlayNextEpisode));   // older builds
    root.set("nextEpisodeCardSeconds", json::Value::makeInt(clampNextCardSeconds(settings.nextCardSeconds)));
    root.set("showTechnicalInfo", json::Value::makeBool(settings.showTechnicalInfo));
    root.set("loadImages", json::Value::makeBool(settings.loadImages));
    root.set("smoothScrolling", json::Value::makeBool(settings.smoothScrolling));
    root.set("videoAspect", json::Value::makeString(display::aspectKey(settings.videoAspect)));
    root.set("videoCrop", json::Value::makeString(display::cropKey(settings.videoCrop)));
    root.set("zoom", json::Value::makeInt(display::clampZoom(settings.zoomPercent)));
    root.set("hlsQuality", json::Value::makeInt(std::min(std::max(settings.hlsQualityIndex, 0), 3)));
    root.set("imageBrightness", json::Value::makeInt(std::min(std::max(settings.imageBrightness, 0), 100)));
    root.set("imageContrast", json::Value::makeInt(std::min(std::max(settings.imageContrast, 0), 100)));
    root.set("imageSaturation", json::Value::makeInt(std::min(std::max(settings.imageSaturation, 0), 100)));
    root.set("imageGamma", json::Value::makeInt(std::min(std::max(settings.imageGamma, 0), 100)));
    root.set("imageHue", json::Value::makeInt(std::min(std::max(settings.imageHue, 0), 100)));
    root.set("imageControlsCustomized", json::Value::makeBool(settings.imageControlsCustomized));
    root.set("activeImageProfile", json::Value::makeInt(std::min(std::max(settings.activeImageProfile, 0), 2)));
    json::Value profiles = json::Value::makeArray();
    for (size_t i = 0; i < settings.imageProfiles.size() && i < 3; i++) {
        const ImageProfile &p = settings.imageProfiles[i];
        json::Value profile = json::Value::makeObject();
        profile.set("name", json::Value::makeString(p.name));
        profile.set("brightness", json::Value::makeInt(std::min(std::max(p.brightness, 0), 100)));
        profile.set("contrast", json::Value::makeInt(std::min(std::max(p.contrast, 0), 100)));
        profile.set("saturation", json::Value::makeInt(std::min(std::max(p.saturation, 0), 100)));
        profile.set("gamma", json::Value::makeInt(std::min(std::max(p.gamma, 0), 100)));
        profile.set("hue", json::Value::makeInt(std::min(std::max(p.hue, 0), 100)));
        profiles.push(std::move(profile));
    }
    root.set("imageProfiles", std::move(profiles));
    root.set("retryDownloads", json::Value::makeBool(settings.retryDownloads));
    root.set("resumeDownloadsOnStart", json::Value::makeBool(settings.resumeDownloadsOnStart));
    root.set("language", json::Value::makeString(settings.language == "tr" ? "tr" : settings.language == "es" ? "es" : "en"));
    root.set("keyboardLayout", json::Value::makeString(settings.keyboardLayout == "us" || settings.keyboardLayout == "tr"
                                                       ? settings.keyboardLayout : "auto"));
    int accent = palette::accentIndex(settings.accentColor.c_str());
    root.set("accentColor", json::Value::makeString(palette::ACCENTS[accent < 0 ? palette::DEFAULT_ACCENT : accent].key));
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
    std::string stab = root["playbackStability"].asString("balanced");
    s.stability = stab == "fast" ? StabilityPreset::Fast : stab == "max" ? StabilityPreset::MaxStability
                                                                          : StabilityPreset::Balanced;
    s.retryOnStall = root["retryOnStall"].asBool(s.retryOnStall);
    s.resumeVod = root["resumeVod"].asBool(s.resumeVod);
    s.audioLanguage = cleanCode(root["audioLanguage"].asString());
    s.subtitleMode = (tracks::SubtitleMode) indexOf(root["subtitleMode"].asString(), SUB_MODES, 3, 1);
    s.subtitleLanguage = cleanCode(root["subtitleLanguage"].asString());
    s.subtitleSize = indexOf(root["subtitleSize"].asString(), SUB_SIZES, 3, 1);
    s.subtitlePosition = indexOf(root["subtitlePosition"].asString(), SUB_POSITIONS, 2, 0);
    s.subtitleShadow = root["subtitleShadow"].asBool(false);
    s.autoPlayNextEpisode = root["autoPlayNext"].asBool(true);
    s.nextCardSeconds = clampNextCardSeconds((int) root["nextEpisodeCardSeconds"].asInt(45));
    s.showTechnicalInfo = root["showTechnicalInfo"].asBool(s.showTechnicalInfo);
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
    s.hlsQualityIndex = std::min(std::max((int) root["hlsQuality"].asInt(0), 0), 3);
    s.imageBrightness = std::min(std::max((int) root["imageBrightness"].asInt(50), 0), 100);
    s.imageContrast = std::min(std::max((int) root["imageContrast"].asInt(50), 0), 100);
    s.imageSaturation = std::min(std::max((int) root["imageSaturation"].asInt(50), 0), 100);
    s.imageGamma = std::min(std::max((int) root["imageGamma"].asInt(50), 0), 100);
    s.imageHue = std::min(std::max((int) root["imageHue"].asInt(50), 0), 100);
    s.imageControlsCustomized = root["imageControlsCustomized"].asBool(false);
    // Newer builds can store three display profiles; migrate old global controls into Samsung once.
    const bool hasSavedProfiles = root["imageProfiles"].isArray() && !root["imageProfiles"].items().empty();
    const auto &savedProfiles = root["imageProfiles"].items();
    // Before the active selector existed, profiles were only placeholders. Preserve any customized
    // global controls when migrating those files instead of replacing them with neutral profile defaults.
    if (!hasSavedProfiles || (!root.has("activeImageProfile") && s.imageControlsCustomized)) {
        s.imageProfiles[0].brightness = s.imageBrightness;
        s.imageProfiles[0].contrast = s.imageContrast;
        s.imageProfiles[0].saturation = s.imageSaturation;
        s.imageProfiles[0].gamma = s.imageGamma;
        s.imageProfiles[0].hue = s.imageHue;
    }
    for (size_t i = 0; i < savedProfiles.size() && i < s.imageProfiles.size(); i++) {
        const json::Value &v = savedProfiles[i];
        if (!v.isObject()) {
            continue;
        }
        ImageProfile &p = s.imageProfiles[i];
        std::string name = v["name"].asString(p.name);
        if (!name.empty() && name.size() <= 32 && name.find('/') == std::string::npos
            && name.find('\\') == std::string::npos) {
            p.name = name;
        }
        p.brightness = std::min(std::max((int) v["brightness"].asInt(50), 0), 100);
        p.contrast = std::min(std::max((int) v["contrast"].asInt(50), 0), 100);
        p.saturation = std::min(std::max((int) v["saturation"].asInt(50), 0), 100);
        p.gamma = std::min(std::max((int) v["gamma"].asInt(50), 0), 100);
        p.hue = std::min(std::max((int) v["hue"].asInt(50), 0), 100);
    }
    s.activeImageProfile = std::min(std::max((int) root["activeImageProfile"].asInt(0), 0), 2);
    if (hasSavedProfiles) {
        loadActiveImageProfile(s);
    }
    s.retryDownloads = root["retryDownloads"].asBool(s.retryDownloads);
    s.resumeDownloadsOnStart = root["resumeDownloadsOnStart"].asBool(s.resumeDownloadsOnStart);
    // the language is only honoured from files written since the Language setting exists (version 2)
    std::string lang = root["version"].asInt(1) >= 2 ? root["language"].asString("en") : "en";
    s.language = lang == "tr" ? "tr" : lang == "es" ? "es" : "en";
    std::string layout = root["keyboardLayout"].asString("auto");
    s.keyboardLayout = layout == "us" || layout == "tr" ? layout : "auto";
    // optional (added with V7 IPTV): missing or unknown -> the default accent
    int accent = palette::accentIndex(root["accentColor"].asString("").c_str());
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
