#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "stream_quality.h"

#include <initializer_list>
#include "../core/utf8.h"
#include "../player/tracks.h"

namespace {

    const char *const DOT = " \xC2\xB7 ";

    std::string lowerAscii(const std::string &s) {
        std::string out = s;
        for (char &c: out) {
            if (c >= 'A' && c <= 'Z') {
                c = (char) (c - 'A' + 'a');
            }
        }
        return out;
    }

    bool isDigit(char c) {
        return c >= '0' && c <= '9';
    }

    // the lower-case ASCII words of a text ("Movie.2019.1080p.WEB-DL.DDP5.1" -> movie 2019 1080p web dl ddp5 1)
    std::vector<std::string> words(const std::string &lower) {
        std::vector<std::string> out;
        std::string cur;
        for (char c: lower) {
            if ((c >= 'a' && c <= 'z') || isDigit(c)) {
                cur += c;
            } else if (!cur.empty()) {
                out.push_back(cur);
                cur.clear();
            }
        }
        if (!cur.empty()) {
            out.push_back(cur);
        }
        return out;
    }

    struct Text {
        std::string lower;
        std::vector<std::string> tokens;

        bool has(const char *token) const {
            return std::find(tokens.begin(), tokens.end(), token) != tokens.end();
        }

        bool startsAny(const char *prefix) const {
            size_t n = strlen(prefix);
            for (const auto &t: tokens) {
                if (t.compare(0, n, prefix) == 0) {
                    return true;
                }
            }
            return false;
        }

        bool contains(const char *part) const {
            return lower.find(part) != std::string::npos;
        }
    };

    // "5.1" / "7.1" / "2.0" as a channel layout: not part of a longer number and not a size ("5.1 GB")
    int channelLayout(const std::string &t) {
        static const struct {
            const char *text;
            int channels;
        } LAYOUTS[] = {{"7.1", 8}, {"5.1", 6}, {"2.0", 2}, {"1.0", 1}};
        for (const auto &l: LAYOUTS) {
            for (size_t at = t.find(l.text); at != std::string::npos; at = t.find(l.text, at + 1)) {
                bool before = at > 0 && (isDigit(t[at - 1]) || t[at - 1] == '.' || t[at - 1] == ',');
                size_t after = at + 3;
                if (before || (after < t.size() && isDigit(t[after]))) {
                    continue;
                }
                size_t k = after;
                while (k < t.size() && t[k] == ' ') {
                    k++;
                }
                bool size = t.compare(k, 2, "gb") == 0 || t.compare(k, 2, "mb") == 0 || t.compare(k, 2, "tb") == 0
                            || t.compare(k, 3, "gib") == 0 || t.compare(k, 3, "mib") == 0;
                if (!size) {
                    return l.channels;
                }
            }
        }
        return 0;
    }

    // the first "<number> GB|GiB|MB|MiB|TB" (decimal point or comma)
    int64_t sizeOf(const std::string &t) {
        for (size_t i = 0; i < t.size(); i++) {
            if (!isDigit(t[i]) || (i > 0 && (isDigit(t[i - 1]) || t[i - 1] == '.' || t[i - 1] == ','))) {
                continue;
            }
            size_t k = i;
            double whole = 0;
            while (k < t.size() && isDigit(t[k]) && k - i < 6) {
                whole = whole * 10 + (t[k] - '0');
                k++;
            }
            double frac = 0;
            double scale = 0.1;
            if (k + 1 < t.size() && (t[k] == '.' || t[k] == ',') && isDigit(t[k + 1])) {
                k++;
                while (k < t.size() && isDigit(t[k])) {
                    frac += (t[k] - '0') * scale;
                    scale /= 10;
                    k++;
                }
            }
            while (k < t.size() && t[k] == ' ') {
                k++;
            }
            double unit = 0;
            if (t.compare(k, 2, "tb") == 0 || t.compare(k, 3, "tib") == 0) {
                unit = 1024.0 * 1024 * 1024 * 1024;
            } else if (t.compare(k, 2, "gb") == 0 || t.compare(k, 3, "gib") == 0) {
                unit = 1024.0 * 1024 * 1024;
            } else if (t.compare(k, 2, "mb") == 0 || t.compare(k, 3, "mib") == 0) {
                unit = 1024.0 * 1024;
            }
            if (unit > 0) {
                double bytes = (whole + frac) * unit;
                return bytes < 9e15 ? (int64_t) bytes : 0;
            }
        }
        return 0;
    }

    // the first number right before `unit` ("12.5 Mbps" -> 12.5); 0 when there is none
    double numberBefore(const std::string &t, const char *unit) {
        for (size_t at = t.find(unit); at != std::string::npos; at = t.find(unit, at + 1)) {
            size_t e = at;
            while (e > 0 && t[e - 1] == ' ') {
                e--;
            }
            size_t b = e;
            while (b > 0 && (isDigit(t[b - 1]) || t[b - 1] == '.' || t[b - 1] == ',')) {
                b--;
            }
            if (b < e && isDigit(t[b]) && e - b <= 8) {
                std::string n = t.substr(b, e - b);
                std::replace(n.begin(), n.end(), ',', '.');
                return strtod(n.c_str(), nullptr);
            }
        }
        return 0;
    }

    void addLanguage(std::vector<std::string> &langs, const std::string &code) {
        if (!code.empty() && std::find(langs.begin(), langs.end(), code) == langs.end() && langs.size() < 12) {
            langs.push_back(code);
        }
    }

    // flag emoji (two regional indicator symbols) -> the language most streams with that flag carry
    std::string flagLanguage(char a, char b) {
        static const struct {
            const char *country;
            const char *lang;
        } FLAGS[] = {{"tr", "tur"}, {"gb", "eng"}, {"us", "eng"}, {"de", "deu"}, {"fr", "fra"}, {"es", "spa"},
                     {"mx", "spa"}, {"it", "ita"}, {"pt", "por"}, {"br", "por"}, {"ru", "rus"}, {"nl", "nld"},
                     {"pl", "pol"}, {"jp", "jpn"}, {"kr", "kor"}, {"cn", "zho"}, {"tw", "zho"}, {"gr", "ell"},
                     {"il", "heb"}, {"sa", "ara"}, {"ae", "ara"}, {"eg", "ara"}, {"ir", "fas"}, {"hu", "hun"},
                     {"cz", "ces"}, {"ro", "ron"}, {"bg", "bul"}, {"ua", "ukr"}, {"hr", "hrv"}, {"rs", "srp"},
                     {"se", "swe"}, {"no", "nor"}, {"dk", "dan"}, {"fi", "fin"}, {"in", "hin"}, {"az", "aze"}};
        for (const auto &f: FLAGS) {
            if (f.country[0] == a && f.country[1] == b) {
                return f.lang;
            }
        }
        return "";
    }

    double fitScore(quality::Fit f) {
        switch (f) {
            case quality::Fit::Good:
                return 4;
            case quality::Fit::Demanding:
                return 3.5;
            case quality::Fit::Uncertain:
                return 1.5;
            case quality::Fit::Unlikely:
                return -2;
            default:
                return -20;
        }
    }

    std::string sizeText(int64_t bytes) {
        char buf[32];
        double gb = (double) bytes / (1024.0 * 1024 * 1024);
        if (gb >= 1) {
            snprintf(buf, sizeof(buf), gb >= 100 ? "%.0f GB" : "%.1f GB", gb);
        } else {
            snprintf(buf, sizeof(buf), "%.0f MB", (double) bytes / (1024.0 * 1024));
        }
        return buf;
    }

    std::string channelsText(int channels) {
        switch (channels) {
            case 8:
                return "7.1";
            case 6:
                return "5.1";
            case 2:
                return "2.0";
            case 1:
                return "1.0";
            default:
                return "";
        }
    }
}

namespace {
    // [RD+] / [AD+] / [TB+] ...: a short service code and "+" in brackets
    bool plusMark(const std::string &name) {
        for (size_t at = name.find("+]"); at != std::string::npos; at = name.find("+]", at + 1)) {
            size_t open = name.rfind('[', at);
            if (open == std::string::npos || at - open < 3 || at - open > 5) {   // 2 - 4 letters
                continue;
            }
            bool code = true;
            for (size_t k = open + 1; k < at; k++) {
                code &= (name[k] >= 'A' && name[k] <= 'Z') || (name[k] >= 'a' && name[k] <= 'z');
            }
            if (code) {
                return true;
            }
        }
        return false;
    }

    int cacheMark(const std::string &name, const std::string &description) {
        const std::string n = lowerAscii(name);
        const std::string d = lowerAscii(description);
        // not cached: "[RD download]" (Torrentio, AIOStreams), "⬇" (Comet), "⏳" (MediaFusion / AIOStreams),
        // "Not Ready" (AIOStreams' prism)
        if (n.find(" download]") != std::string::npos || n.find("\xE2\xAC\x87") != std::string::npos
            || n.find("\xE2\x8F\xB3") != std::string::npos || n.find("not ready") != std::string::npos
            || d.find("not ready") != std::string::npos) {
            return -1;
        }
        // cached: "[RD+]", "⚡" (Comet, MediaFusion, AIOStreams), "Instant" (AIOStreams' torbox)
        if (plusMark(name) || n.find("\xE2\x9A\xA1") != std::string::npos || n.find("instant") != std::string::npos) {
            return 1;
        }
        return 0;
    }
}

namespace quality {

    namespace {
        // the number after one of `marks` (spaces and ':' between them), -1 when none
        int numberAfterMark(const std::string &text, std::initializer_list<const char *> marks) {
            for (const char *mark: marks) {
                std::string m = mark;
                size_t at = text.find(m);
                while (at != std::string::npos) {
                    size_t i = at + m.size();
                    while (i < text.size() && (text[i] == ' ' || text[i] == ':' || text[i] == '\xEF'
                                               || text[i] == '\xB8' || text[i] == '\x8F')) {
                        i++;   // also U+FE0F (a variation selector some add-ons put after the emoji)
                    }
                    long n = 0;
                    size_t start = i;
                    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && n < 10000000) {
                        n = n * 10 + (text[i] - '0');
                        i++;
                    }
                    if (i > start) {
                        return (int) n;
                    }
                    at = text.find(m, at + m.size());
                }
            }
            return -1;
        }
    }

    Advertised parse(const std::string &name, const std::string &description, const std::string &filename) {
        Advertised a;
        Text t;
        t.lower = lowerAscii(name + "\n" + description + "\n" + filename);
        t.tokens = words(t.lower);

        // resolution: the highest one named
        if (t.has("2160p") || t.has("4k") || t.has("uhd") || t.has("3840x2160") || t.has("4096x2160")) {
            a.height = 2160;
        } else if (t.has("1440p") || t.has("2560x1440")) {
            a.height = 1440;
        } else if (t.has("1080p") || t.has("1080i") || t.has("fhd") || t.has("1920x1080")) {
            a.height = 1080;
        } else if (t.has("720p") || t.has("1280x720")) {
            a.height = 720;
        } else if (t.has("576p") || t.has("576i")) {
            a.height = 576;
        } else if (t.has("480p") || t.has("480i")) {
            a.height = 480;
        } else if (t.has("360p")) {
            a.height = 360;
        } else if (t.has("288p") || t.has("240p")) {
            a.height = t.has("288p") ? 288 : 240;
        }

        a.hdr10plus = t.contains("hdr10+") || t.has("hdr10plus");
        a.hdr = a.hdr10plus || t.has("hdr10") || t.has("hdr");
        a.dolbyVision = t.has("dv") || t.has("dovi") || t.has("dolbyvision") || t.contains("dolby vision");
        a.hlg = t.has("hlg");

        if (t.has("av1")) {
            a.videoCodec = "AV1";
        } else if (t.has("x265") || t.has("h265") || t.contains("h.265") || t.has("hevc")) {
            a.videoCodec = "HEVC";
        } else if (t.has("x264") || t.has("h264") || t.contains("h.264") || t.has("avc")) {
            a.videoCodec = "H.264";
        } else if (t.has("vp9")) {
            a.videoCodec = "VP9";
        } else if (t.has("mpeg2") || t.contains("mpeg-2")) {
            a.videoCodec = "MPEG-2";
        } else if (t.has("xvid") || t.has("divx")) {
            a.videoCodec = "MPEG-4";
        }

        if (t.has("12bit") || t.contains("12-bit") || t.contains("12 bit")) {
            a.bitDepth = 12;
        } else if (t.has("10bit") || t.contains("10-bit") || t.contains("10 bit") || t.has("hi10") || t.has("hi10p")) {
            a.bitDepth = 10;
        } else if (t.has("8bit") || t.contains("8-bit")) {
            a.bitDepth = 8;
        }

        if (t.has("truehd")) {
            a.audioCodec = "TrueHD";
        } else if (t.contains("dts:x") || t.has("dtsx")) {
            a.audioCodec = "DTS:X";
        } else if (t.contains("dts-hd") || t.has("dtshd")) {
            a.audioCodec = "DTS-HD";
        } else if (t.has("dts")) {
            a.audioCodec = "DTS";
        } else if (t.startsAny("ddp") || t.contains("dd+") || t.has("eac3") || t.contains("e-ac-3") || t.contains("e-ac3")) {
            a.audioCodec = "DD+";
        } else if (t.has("dd") || t.startsAny("dd2") || t.startsAny("dd5") || t.startsAny("dd7") || t.has("ac3")
                   || t.contains("dolby digital")) {
            a.audioCodec = "DD";
        } else if (t.startsAny("aac")) {
            a.audioCodec = "AAC";
        } else if (t.has("opus")) {
            a.audioCodec = "Opus";
        } else if (t.has("flac")) {
            a.audioCodec = "FLAC";
        } else if (t.has("mp3")) {
            a.audioCodec = "MP3";
        }
        a.atmos = t.has("atmos");
        a.audioChannels = channelLayout(t.lower);
        if (a.audioChannels == 0) {
            a.audioChannels = t.has("8ch") ? 8 : t.has("6ch") ? 6 : t.has("2ch") ? 2 : 0;
        }

        a.sizeBytes = sizeOf(t.lower);
        a.seeders = numberAfterMark(t.lower, {"\xF0\x9F\x91\xA4", "\xF0\x9F\x91\xA5", "seeders", "seeds"});
        for (const char *unit: {"mbps", "mb/s", "mbit/s"}) {
            a.mbps = a.mbps > 0 ? a.mbps : numberBefore(t.lower, unit);
        }
        for (const char *unit: {"kbps", "kb/s", "kbit/s"}) {
            a.mbps = a.mbps > 0 ? a.mbps : numberBefore(t.lower, unit) / 1000;
        }
        a.mbps = a.mbps >= 0.8 && a.mbps <= 150 ? a.mbps : 0;   // less is an audio track's bitrate
        a.fps = numberBefore(t.lower, "fps");
        a.fps = a.fps >= 10 && a.fps <= 240 ? a.fps : 0;

        if (t.has("remux") || t.has("bdremux")) {
            a.source = "Remux";
        } else if (t.has("bluray") || t.contains("blu-ray") || t.has("bdrip") || t.has("brrip")) {
            a.source = "BluRay";
        } else if (t.has("webdl") || t.contains("web-dl") || t.contains("web dl")) {
            a.source = "WEB-DL";
        } else if (t.has("webrip")) {
            a.source = "WEBRip";
        } else if (t.has("web")) {
            a.source = "WEB";
        } else if (t.has("hdtv")) {
            a.source = "HDTV";
        } else if (t.has("dvdrip") || t.has("dvd")) {
            a.source = "DVD";
        }
        for (const char *low: {"cam", "camrip", "hdcam", "ts", "hdts", "telesync", "tc", "telecine", "scr", "screener",
                               "dvdscr"}) {
            a.lowQuality |= t.has(low);
        }

        // languages: flag emoji, language names, a few unambiguous three-letter codes
        std::u32string u = utf8::decode(name + " " + description);
        for (size_t i = 0; i + 1 < u.size(); i++) {
            if (u[i] >= 0x1F1E6 && u[i] <= 0x1F1FF && u[i + 1] >= 0x1F1E6 && u[i + 1] <= 0x1F1FF) {
                addLanguage(a.languages, flagLanguage((char) ('a' + (u[i] - 0x1F1E6)), (char) ('a' + (u[i + 1] - 0x1F1E6))));
                i++;
            }
        }
        static const struct {
            const char *word;
            const char *lang;
        } NAMES[] = {{"turkish", "tur"}, {"turkce", "tur"}, {"tur", "tur"}, {"english", "eng"}, {"eng", "eng"},
                     {"german", "deu"}, {"ger", "deu"}, {"french", "fra"}, {"fre", "fra"}, {"spanish", "spa"},
                     {"spa", "spa"}, {"italian", "ita"}, {"ita", "ita"}, {"russian", "rus"}, {"rus", "rus"},
                     {"arabic", "ara"}, {"multi", "mul"}, {"dual", "mul"}};
        for (const auto &n: NAMES) {
            if (t.has(n.word)) {
                addLanguage(a.languages, n.lang);
            }
        }
        if (t.contains("t\xC3\xBCrk\xC3\xA7" "e") || t.contains("t\xC3\x9Crk\xC3\x87" "e")) {   // "türkçe", "TÜRKÇE"
            addLanguage(a.languages, "tur");
        }
        if (t.has("tr") && (t.has("dual") || t.has("multi"))) {
            addLanguage(a.languages, "tur");   // "Dual TR-EN": next to a dual / multi audio word "tr" is the audio
        }
        if (t.contains("dublaj")) {   // also "dublajlı" (its last letter ends the ASCII word before it)
            a.dubbed = true;
            addLanguage(a.languages, "tur");   // a Turkish word: a Turkish dub
        }
        a.dubbed |= t.has("dubbed") || t.has("dub");
        // "Altyazı" / "Altyazılı" / "ALTYAZILI" (the Turkish letters split the ASCII words: matched in the text) means
        // Turkish SUBTITLES: without a dub word the Turkish found above is the subtitles' language, not the audio's
        if (t.contains("altyaz")) {
            addLanguage(a.subtitleLanguages, "tur");
            if (!t.contains("dubla")) {
                a.languages.erase(std::remove(a.languages.begin(), a.languages.end(), "tur"), a.languages.end());
            }
        }
        static const struct {
            const char *word;
            const char *lang;
        } SUBS[] = {{"esub", "eng"}, {"esubs", "eng"}, {"engsub", "eng"}, {"engsubs", "eng"}, {"trsub", "tur"},
                    {"trsubs", "tur"}};
        for (const auto &n: SUBS) {
            if (t.has(n.word)) {
                addLanguage(a.subtitleLanguages, n.lang);
            }
        }
        // "Turkish subs" / "TR sub" / "subtitles: Turkish": a language word right before or after a subtitle word
        for (size_t i = 0; i < t.tokens.size(); i++) {
            const std::string &w = t.tokens[i];
            if (w != "sub" && w != "subs" && w != "subtitle" && w != "subtitles" && w != "subbed") {
                continue;
            }
            for (size_t k: {i - 1, i + 1}) {
                if (k >= t.tokens.size()) {
                    continue;   // (i - 1 wraps around at 0)
                }
                const std::string &l = t.tokens[k];
                const char *code = l == "tr" || l == "tur" || l == "turkish" ? "tur"
                                   : l == "en" || l == "eng" || l == "english" ? "eng" : nullptr;
                if (code != nullptr) {
                    addLanguage(a.subtitleLanguages, code);
                    if (strcmp(code, "tur") == 0 && !a.dubbed) {
                        a.languages.erase(std::remove(a.languages.begin(), a.languages.end(), "tur"),
                                          a.languages.end());
                    }
                }
            }
        }
        // NG21: a debrid add-on's cache mark, in the stream's name (where Torrentio, Comet, MediaFusion and AIOStreams
        // put it; checked against their formatters)
        a.cache = cacheMark(name, description);
        return a;
    }

    double softwareHeadroom(const Advertised &a) {
        const bool tenBit = a.bitDepth >= 10 || a.hdr || a.hlg || a.dolbyVision;
        std::string codec = a.videoCodec;
        if (codec.empty() && tenBit) {
            codec = "HEVC";   // HDR / 10-bit without a codec name: in practice HEVC
        }
        // pictures a second at 1080p, measured on the console (NG20-FIX2 Validation "software")
        double capacity;
        if (codec == "HEVC") {
            capacity = tenBit ? 56 : 62;
        } else if (codec == "VP9") {
            capacity = tenBit ? 60 : 76;
        } else if (codec == "H.264" && (tenBit || a.height > 1080)) {
            capacity = tenBit ? 75 : 143;   // High 10 / above the hardware's size: software (play-high10 passed)
        } else {
            return 0;   // the hardware decoder, MPEG-2 / MPEG-4, or nothing known
        }
        const double height = a.height > 0 ? a.height : 1080;
        const double fps = a.fps > 0 ? a.fps : 24;   // films unless said otherwise
        const double need = fps * (height * height) / (1080.0 * 1080.0);
        return capacity / need;
    }

    Fit ps4Fit(const Advertised &a) {
        if (a.videoCodec == "AV1") {
            return Fit::Unsupported;
        }
        if (a.height >= 2160) {
            return Fit::Unlikely;
        }
        // Dolby Vision alone is profile 5 (no HDR10 base layer): mpv 0.34 cannot reshape it, its colours come out
        // green and purple. With an HDR10 / HLG base ("DV HDR10", profiles 7 and 8) the base layer plays as HDR.
        if (a.dolbyVision && !a.hdr && !a.hlg) {
            return Fit::Unlikely;
        }
        const double headroom = softwareHeadroom(a);
        if (headroom <= 0) {
            return Fit::Good;
        }
        // 2x: room for the sound, the picture processing and a hard scene; below 0.85 it cannot keep up
        return headroom >= 2 ? Fit::Demanding : headroom >= 0.85 ? Fit::Uncertain : Fit::Unlikely;
    }

    std::string summary(const Advertised &a) {
        std::vector<std::string> parts;
        if (a.height > 0) {
            parts.push_back(a.height >= 2160 ? "4K" : std::to_string(a.height) + "p");
        }
        if (!a.videoCodec.empty()) {
            parts.push_back(a.videoCodec);
        }
        if (a.bitDepth >= 10) {
            parts.push_back(std::to_string(a.bitDepth) + "-bit");
        }
        std::string hdr = a.dolbyVision ? "DV" : "";
        std::string hdrBase = a.hdr10plus ? "HDR10+" : a.hdr ? "HDR10" : a.hlg ? "HLG" : "";
        if (!hdrBase.empty()) {
            hdr += (hdr.empty() ? "" : "/") + hdrBase;
        }
        if (!hdr.empty()) {
            parts.push_back(hdr);
        }
        std::string audio = a.audioCodec;
        std::string ch = channelsText(a.audioChannels);
        if (!ch.empty()) {
            audio += (audio.empty() ? "" : " ") + ch;
        }
        if (a.atmos) {
            audio += (audio.empty() ? "" : " ") + std::string("Atmos");
        }
        if (!audio.empty()) {
            parts.push_back(audio);
        }
        if (a.sizeBytes > 0) {
            parts.push_back(sizeText(a.sizeBytes));
        }
        if (!a.source.empty()) {
            parts.push_back(a.source);
        }
        std::string out;
        for (const auto &p: parts) {
            out += (out.empty() ? "" : DOT) + p;
        }
        return out;
    }

    namespace {
        // how many H.264 bits one bit of the codec is worth (rough, for comparing streams only)
        double codecFactor(const std::string &codec) {
            return codec == "HEVC" ? 1.6 : codec == "AV1" ? 2.0 : codec == "VP9" ? 1.4 : codec == "MPEG-4" ? 0.7
                   : codec == "MPEG-2" ? 0.5 : 1.0;
        }

        // points for a resolution: the fixed steps of the order when no bitrate is known
        double heightPoints(int height) {
            return height == 1080 ? 6 : height == 720 ? 5 : height == 0 ? 4 : height == 1440 ? 2 : height > 1440 ? 0
                   : height >= 576 ? 2 : height >= 480 ? 1.5 : height >= 360 ? 1 : 0.5;
        }

        // the same scale for a delivered height (between two steps: in proportion)
        double deliveredPoints(double height) {
            static const double H[] = {0, 360, 480, 576, 720, 1080};
            static const double P[] = {0, 1, 1.5, 2, 5, 6};
            for (int i = 1; i < 6; i++) {
                if (height <= H[i]) {
                    return P[i - 1] + (P[i] - P[i - 1]) * (height - H[i - 1]) / (H[i] - H[i - 1]);
                }
            }
            return P[5];
        }
    }

    double estimateMbps(const Advertised &a, int64_t sizeBytes, double runtimeSeconds) {
        int64_t size = sizeBytes > 0 ? sizeBytes : a.sizeBytes;
        if (size > 0 && runtimeSeconds >= 60) {
            double mbps = (double) size * 8 / runtimeSeconds / 1e6;
            if (mbps >= 0.05 && mbps <= 150) {
                return mbps;
            }
        }
        return a.mbps;
    }

    double deliveredHeight(const Advertised &a, double mbps) {
        if (mbps <= 0 || a.height <= 0) {
            return 0;
        }
        double pixels = (double) a.height * a.height * 16 / 9;
        double filled = mbps * codecFactor(a.videoCodec) * 1e6 / (24 * 0.12);
        return std::min(1080.0, std::sqrt(std::min(pixels, filled) * 9 / 16));
    }

    std::vector<size_t> rank(const std::vector<Advertised> &list, const RankOptions &o) {
        const std::string pref = tracks::normalizeLanguage(o.audioLanguage);
        const std::string subPref = tracks::normalizeLanguage(o.subtitleLanguage);
        const double languageWeight = o.preference == Preference::Picture ? 0.4 : 1;
        const double pictureWeight = o.preference == Preference::Picture ? 1.5 : 1;
        std::vector<double> scores(list.size());
        for (size_t i = 0; i < list.size(); i++) {
            const Advertised &a = list[i];
            const double mbps = i < o.mbps.size() ? o.mbps[i] : 0;
            double score = fitScore(ps4Fit(a)) * 10;
            bool lang = !pref.empty() && std::find(a.languages.begin(), a.languages.end(), pref) != a.languages.end();
            // the preferred language outweighs H.264 over HEVC, never an uncertain 10-bit / HDR picture
            score += (lang ? (a.dubbed ? 9 : 8) : 0) * languageWeight;
            // subtitles in the preferred subtitle language: below the audio language, above the resolution
            bool subs = !subPref.empty() && (std::find(a.subtitleLanguages.begin(), a.subtitleLanguages.end(), subPref)
                                             != a.subtitleLanguages.end());
            if (!subs && !subPref.empty() && i < o.attached.size()) {
                for (const auto &l: o.attached[i]) {
                    subs |= tracks::normalizeLanguage(l) == subPref;
                }
            }
            score += (subs ? 3 : 0) * languageWeight;
            double picture = heightPoints(a.height);
            double delivered = deliveredHeight(a, mbps);
            if (delivered > 0) {
                // too few bits for its pixels counts as the picture it delivers; a full 1080p with bits to spare
                // counts a little more (up to 2 points, at about 24 Mbit/s)
                double points = deliveredPoints(delivered);
                picture = a.height > 1080 ? std::min(picture, points) : points;
                double rich = mbps * codecFactor(a.videoCodec) / 6;
                if (a.height == 1080 && rich > 1) {
                    picture += std::min(2.0, std::log2(rich));
                }
            }
            score += picture * pictureWeight;
            score += a.lowQuality ? -10 : a.source == "Remux" || a.source == "BluRay" || a.source == "WEB-DL" ? 1
                     : a.source == "WEBRip" ? 0.7 : a.source == "WEB" ? 0.6 : a.source.empty() ? 0.5 : 0.3;
            if (o.preference == Preference::Light && mbps > 6) {
                score -= std::min(8.0, (mbps - 6) * 0.8);
            }
            if (a.cache < 0) {
                score -= 40;   // NG21: not cached: the service downloads it first (below every playable stream)
            }
            if (o.limitMbps > 0 && mbps > o.limitMbps * 0.85) {
                score -= 12;   // the connection stalled at less than this lately
            }
            score -= i < o.penalties.size() ? o.penalties[i] : 0;
            score -= (double) i * 0.01;   // the add-on's own order breaks ties
            scores[i] = score;
        }
        std::vector<size_t> order(list.size());
        for (size_t i = 0; i < order.size(); i++) {
            order[i] = i;
        }
        std::stable_sort(order.begin(), order.end(), [&scores](size_t x, size_t y) { return scores[x] > scores[y]; });
        return order;
    }

    std::vector<size_t> rankAuto(const std::vector<Advertised> &list, const std::string &preferredLanguage,
                                 const std::string &subtitleLanguage,
                                 const std::vector<std::vector<std::string>> *attached) {
        RankOptions o;
        o.audioLanguage = preferredLanguage;
        o.subtitleLanguage = subtitleLanguage;
        if (attached != nullptr) {
            o.attached = *attached;
        }
        return rank(list, o);
    }

    size_t chooseAuto(const std::vector<Advertised> &list, const std::string &preferredLanguage) {
        std::vector<size_t> order = rankAuto(list, preferredLanguage);
        return order.empty() ? 0 : order[0];
    }

    int bitDepthOf(const std::string &pixelFormat) {
        std::string f = lowerAscii(pixelFormat);
        if (f.find("p010") != std::string::npos || f.find("p210") != std::string::npos) {
            return 10;
        }
        size_t p = f.rfind('p');
        while (p != std::string::npos) {
            size_t k = p + 1;
            int v = 0;
            while (k < f.size() && isDigit(f[k]) && v < 100) {
                v = v * 10 + (f[k] - '0');
                k++;
            }
            if (k > p + 1 && (v == 9 || v == 10 || v == 12 || v == 14 || v == 16)) {
                return v;
            }
            p = p == 0 ? std::string::npos : f.rfind('p', p - 1);
        }
        return f.empty() ? 0 : 8;
    }

    std::string codecLabel(const std::string &mpvCodec) {
        const std::string c = lowerAscii(mpvCodec);
        auto has = [&c](const char *part) { return c.find(part) != std::string::npos; };
        return has("h264") || has("h.264") ? "H.264" : has("hevc") || has("h.265") ? "HEVC" : has("av1") ? "AV1"
               : has("vp9") ? "VP9" : has("mpeg2") || has("mpeg-2") ? "MPEG-2" : mpvCodec;
    }

    std::string summary(const Verified &v) {
        std::vector<std::string> parts;
        if (v.width > 0 && v.height > 0) {
            parts.push_back(std::to_string(v.width) + "\xC3\x97" + std::to_string(v.height));
        }
        if (!v.videoCodec.empty()) {
            parts.push_back(codecLabel(v.videoCodec));
        }
        if (v.bitDepth > 8) {
            parts.push_back(std::to_string(v.bitDepth) + "-bit");
        }
        if (v.transfer == "pq") {
            parts.push_back("HDR (PQ)");
        } else if (v.transfer == "hlg") {
            parts.push_back("HLG");
        }
        if (!v.audioCodec.empty()) {
            std::string ch = channelsText(v.audioChannels);
            parts.push_back(tracks::codecName(v.audioCodec) + (ch.empty() ? "" : " " + ch));
        }
        std::string out;
        for (const auto &p: parts) {
            out += (out.empty() ? "" : DOT) + p;
        }
        return out;
    }

    std::string streamKey(const std::string &name, const std::string &description, const std::string &filename) {
        uint64_t h = 1469598103934665603ull;   // FNV-1a 64
        for (const std::string *s: {&name, &description, &filename}) {
            for (unsigned char c: *s) {
                h ^= c;
                h *= 1099511628211ull;
            }
            h ^= 0xFF;
            h *= 1099511628211ull;
        }
        char buf[17];
        snprintf(buf, sizeof(buf), "%016llx", (unsigned long long) h);
        return buf;
    }
}
