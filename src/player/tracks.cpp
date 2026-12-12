#include <algorithm>
#include <cstring>

#include "tracks.h"
#include "../i18n/i18n.h"

namespace tracks {

    namespace {
        struct Language {
            const char *code;       // ISO 639-2/T
            const char *aliases;    // space separated, lowercase (639-1, 639-2/B, English name)
            const char *name;       // native name, shown in every UI language (the UI font has the script)
            const char *key;        // else: localization key of the name in the UI language ("Japanese")
        };

        // The UI font (Inter) covers Latin, Greek and Cyrillic: those languages show their native name. Scripts it
        // cannot draw (and Arabic / Hebrew, which would also need shaping and right-to-left layout) show the
        // language's name in the UI language instead of empty boxes.
        const Language LANGUAGES[] = {
                {"tur", "tr tur turkish turkce t\xC3\xBCrk\xC3\xA7" "e", "T\xC3\xBCrk\xC3\xA7" "e", nullptr},
                {"eng", "en eng english \xC4\xB0ngilizce ingilizce", "English", nullptr},
                {"deu", "de deu ger german almanca deutsch", "Deutsch", nullptr},
                {"fra", "fr fra fre french frans\xC4\xB1zca français francais", "Fran\xC3\xA7" "ais", nullptr},
                {"spa", "es spa spanish \xC4\xB0spanyolca ispanyolca español", "Espa\xC3\xB1ol", nullptr},
                {"ita", "it ita italian \xC4\xB0talyanca italyanca italiano", "Italiano", nullptr},
                {"por", "pt por portuguese portekizce português", "Portugu\xC3\xAAs", nullptr},
                {"rus", "ru rus russian rus\xC3\xA7" "a", "\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9", nullptr},
                {"ara", "ar ara arabic arap\xC3\xA7" "a", nullptr, "lang.ara"},
                {"nld", "nl nld dut dutch hollandaca felemenkce nederlands", "Nederlands", nullptr},
                {"pol", "pl pol polish lehce polski", "Polski", nullptr},
                {"swe", "sv swe swedish", "Svenska", nullptr},
                {"nor", "no nor nob nb nno nn norwegian", "Norsk", nullptr},
                {"dan", "da dan danish", "Dansk", nullptr},
                {"fin", "fi fin finnish", "Suomi", nullptr},
                {"ell", "el ell gre greek yunanca", "\xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC", nullptr},
                {"jpn", "ja jpn japanese japonca 日本語", nullptr, "lang.jpn"},
                {"kor", "ko kor korean korece 한국어", nullptr, "lang.kor"},
                {"zho", "zh zho chi cmn yue chinese cince 中文", nullptr, "lang.zho"},
                {"hin", "hi hin hindi hintce", nullptr, "lang.hin"},
                {"hun", "hu hun hungarian", "Magyar", nullptr},
                {"ces", "cs ces cze czech", "\xC4\x8C" "e\xC5\xA1tina", nullptr},
                {"slk", "sk slk slo slovak", "Sloven\xC4\x8Dina", nullptr},
                {"ron", "ro ron rum mol romanian", "Rom\xC3\xA2n\xC4\x83", nullptr},
                {"bul", "bg bul bulgarian", "\xD0\x91\xD1\x8A\xD0\xBB\xD0\xB3\xD0\xB0\xD1\x80\xD1\x81\xD0\xBA\xD0\xB8", nullptr},
                {"ukr", "uk ukr ukrainian", "\xD0\xA3\xD0\xBA\xD1\x80\xD0\xB0\xD1\x97\xD0\xBD\xD1\x81\xD1\x8C\xD0\xBA\xD0\xB0", nullptr},
                {"hrv", "hr hrv croatian", "Hrvatski", nullptr},
                {"srp", "sr srp scc serbian", "Srpski", nullptr},
                {"bos", "bs bos bosnian", "Bosanski", nullptr},
                {"slv", "sl slv slovenian", "Sloven\xC5\xA1\xC4\x8Dina", nullptr},
                {"sqi", "sq sqi alb albanian", "Shqip", nullptr},
                {"mkd", "mk mkd mac macedonian", "\xD0\x9C\xD0\xB0\xD0\xBA\xD0\xB5\xD0\xB4\xD0\xBE\xD0\xBD\xD1\x81\xD0\xBA\xD0\xB8", nullptr},
                {"heb", "he heb iw hebrew ibranice", nullptr, "lang.heb"},
                {"fas", "fa fas per persian farsi farsca", nullptr, "lang.fas"},
                {"aze", "az aze azerbaijani", "Az\xC9\x99rbaycanca", nullptr},
                {"kur", "ku kur kmr ckb kurdish", "Kurd\xC3\xAE", nullptr},
                {"kat", "ka kat geo georgian", nullptr, "lang.kat"},
                {"hye", "hy hye arm armenian", nullptr, "lang.hye"},
                {"ind", "id ind indonesian", "Bahasa Indonesia", nullptr},
                {"msa", "ms msa may malay", "Bahasa Melayu", nullptr},
                {"tha", "th tha thai", nullptr, "lang.tha"},
                {"vie", "vi vie vietnamese", "Ti\xE1\xBA\xBFng Vi\xE1\xBB\x87t", nullptr},
                {"cat", "ca cat catalan", "Catal\xC3\xA0", nullptr},
                {"lit", "lt lit lithuanian", "Lietuvi\xC5\xB3", nullptr},
                {"lav", "lv lav latvian", "Latvie\xC5\xA1u", nullptr},
                {"est", "et est estonian", "Eesti", nullptr},
                {"isl", "is isl ice icelandic", "\xC3\x8Dslenska", nullptr},
                {"urd", "ur urd urdu", nullptr, "lang.urd"},
                {"ben", "bn ben bengali", nullptr, "lang.ben"},
                {"tam", "ta tam tamil", nullptr, "lang.tam"},
        };

        std::string lower(const std::string &s) {
            std::string out;
            for (char c: s) {
                out += (char) ((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
            }
            return out;
        }

        // lower case including the Turkish capitals ("TÜRKÇE", "İNGİLİZCE"), which have two bytes each
        std::string fold(const std::string &s) {
            static const struct {
                const char *upper;
                const char *lower;
            } LETTERS[] = {{"\xC4\xB0", "i"}, {"\xC3\x9C", "\xC3\xBC"}, {"\xC3\x87", "\xC3\xA7"},
                           {"\xC3\x96", "\xC3\xB6"}, {"\xC5\x9E", "\xC5\x9F"}, {"\xC4\x9E", "\xC4\x9F"}};
            std::string out = lower(s);
            for (const auto &l: LETTERS) {
                for (size_t at = out.find(l.upper); at != std::string::npos; at = out.find(l.upper, at)) {
                    out.replace(at, 2, l.lower);
                }
            }
            return out;
        }

        std::string trim(const std::string &s) {
            size_t b = s.find_first_not_of(" \t");
            if (b == std::string::npos) {
                return "";
            }
            return s.substr(b, s.find_last_not_of(" \t") - b + 1);
        }

        const Language *find(const std::string &code) {
            std::string c = fold(trim(code));
            // "en-US", "pt_BR": the primary subtag decides
            size_t sep = c.find_first_of("-_");
            if (sep != std::string::npos && sep > 0) {
                c = c.substr(0, sep);
            }
            if (c.empty()) {
                return nullptr;
            }
            for (const auto &l: LANGUAGES) {
                if (c == l.code) {
                    return &l;
                }
                const char *a = l.aliases;
                while (*a) {
                    const char *end = strchr(a, ' ');
                    size_t n = end ? (size_t) (end - a) : strlen(a);
                    if (c.size() == n && c.compare(0, n, a, n) == 0) {
                        return &l;
                    }
                    a += n;
                    while (*a == ' ') {
                        a++;
                    }
                }
            }
            return nullptr;
        }

        bool contains(const std::string &haystack, const char *needle) {
            return lower(haystack).find(needle) != std::string::npos;
        }
    }

    std::string normalizeLanguage(const std::string &code) {
        std::string c = lower(trim(code));
        if (c.empty() || c == "und" || c == "mul" || c == "zxx" || c == "mis" || c == "unknown") {
            return "";
        }
        const Language *l = find(c);
        return l ? l->code : c;
    }

    bool isKnownLanguage(const std::string &code) {
        std::string c = lower(trim(code));
        if (c.empty() || c == "und" || c == "mul" || c == "zxx" || c == "mis" || c == "unknown") {
            return false;
        }
        return find(c) != nullptr;
    }

    std::string languageName(const std::string &code) {
        std::string c = normalizeLanguage(code);
        if (c.empty()) {
            return "";
        }
        const Language *l = find(c);
        if (l) {
            return l->name ? l->name : i18n::tr(l->key);
        }
        std::string up;
        for (char ch: c) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-') {
                up += (char) ((ch >= 'a' && ch <= 'z') ? ch - 'a' + 'A' : ch);
            }
        }
        return up.substr(0, 12);
    }

    const std::vector<std::string> &commonLanguages() {
        static const std::vector<std::string> list = {"tur", "eng", "deu", "fra", "spa", "ita", "por", "rus", "ara",
                                                      "nld", "pol", "jpn", "kor", "zho", "ell", "swe", "dan", "nor",
                                                      "fin", "hun", "ces", "ron", "bul", "ukr", "hrv", "srp", "bos",
                                                      "sqi", "aze", "kur", "fas", "heb", "hin"};
        return list;
    }

    std::string effectiveLanguage(const Track &t) {
        std::string lang = normalizeLanguage(t.lang);
        if (!lang.empty()) {
            return lang;
        }
        // untagged track named after its language ("İngilizce", "English"): use the name
        const Language *l = find(t.title);
        if (l) {
            return l->code;
        }
        // ... or with words around it ("Türkçe Dublaj", "TÜRKÇE 5.1"): only a full language name counts (a code like
        // "de" is a word in other languages), and only when the title names one language - otherwise it stays unknown
        const std::string title = fold(t.title);
        const Language *found = nullptr;
        size_t at = 0;
        while (at < title.size()) {
            auto inWord = [](unsigned char c) { return (c >= 'a' && c <= 'z') || c >= 0x80; };
            size_t end = at;
            while (end < title.size() && inWord((unsigned char) title[end])) {
                end++;
            }
            if (end - at >= 5) {
                const Language *named = find(title.substr(at, end - at));
                if (named != nullptr) {
                    if (found != nullptr && found != named) {
                        return "";
                    }
                    found = named;
                }
            }
            at = end + 1;
        }
        return found ? found->code : "";
    }

    bool isCommentary(const Track &t) {
        return contains(t.title, "comment") || contains(t.title, "kommentar") || contains(t.title, "yorum")
               || contains(t.title, "comentario") || contains(t.title, "commento");
    }

    bool isDescription(const Track &t) {
        // narration of the picture for blind and partially sighted viewers (an extra track in many films)
        if (t.kind != Kind::Audio) {
            return false;
        }
        const std::string title = fold(t.title);
        for (const char *part: {"audio description", "audio-description", "audiodescription", "audiodeskription",
                                "audio described", "descriptive", "described video", "visually impaired",
                                "sesli betimleme", "betimlemeli", "audiodescripci", "audiodescrizione",
                                "audiodescri\xC3\xA7\xC3\xA3o", "audiodescripcao"}) {
            if (title.find(part) != std::string::npos) {
                return true;
            }
        }
        // "AD" as a word of its own ("English AD", "[AD]"), never inside one ("ADVENTURE")
        const std::string raw = t.title;
        for (size_t at = raw.find("AD"); at != std::string::npos; at = raw.find("AD", at + 1)) {
            auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (unsigned char) c >= 0x80; };
            if ((at == 0 || !letter(raw[at - 1])) && (at + 2 >= raw.size() || !letter(raw[at + 2]))) {
                return true;
            }
        }
        return normalizeLanguage(t.lang) == "qad";   // the pseudo-language some services tag it with
    }

    std::string codecName(const std::string &codec) {
        static const struct {
            const char *codec;
            const char *name;
        } names[] = {{"ac3", "AC-3"}, {"eac3", "E-AC-3"}, {"aac", "AAC"}, {"aac_latm", "AAC"}, {"dts", "DTS"},
                     {"truehd", "Dolby TrueHD"}, {"mp3", "MP3"}, {"mp2", "MP2"}, {"opus", "Opus"},
                     {"vorbis", "Vorbis"}, {"flac", "FLAC"}, {"subrip", "SRT"}, {"srt", "SRT"}, {"ass", "ASS"},
                     {"ssa", "SSA"}, {"webvtt", "WebVTT"}, {"mov_text", "Text"}, {"text", "Text"},
                     {"hdmv_pgs_subtitle", "PGS"}, {"dvd_subtitle", "VobSub"}, {"dvb_subtitle", "DVB"},
                     {"dvb_teletext", "Teletext"}, {"sami", "SAMI"}, {"subviewer", "SubViewer"},
                     {"mpl2", "MPL2"}, {"vplayer", "VPlayer"}, {"microdvd", "MicroDVD"},
                     {"arib_caption", "ARIB"}, {"hdmv_text_subtitle", "Blu-ray text"}, {"ttml", "TTML"},
                     {"eia_608", "CEA-608"}};
        std::string c = lower(codec);
        if (c.compare(0, 4, "pcm_") == 0) {
            return "PCM";
        }
        for (const auto &n: names) {
            if (c == n.codec) {
                return n.name;
            }
        }
        std::string up;
        for (char ch: c) {
            up += (char) ((ch >= 'a' && ch <= 'z') ? ch - 'a' + 'A' : ch);
        }
        return up;
    }

    bool canShowSubtitle(const std::string &codec) {
        const std::string c = lower(codec);
        return c != "dvb_teletext" && c != "arib_caption" && c != "hdmv_text_subtitle" && c != "ttml";
    }

    bool isTextSubtitle(const std::string &codec) {
        const std::string c = lower(codec);
        return c == "subrip" || c == "srt" || c == "ass" || c == "ssa" || c == "webvtt" || c == "mov_text"
               || c == "text" || c == "microdvd" || c == "subviewer" || c == "subviewer1" || c == "sami"
               || c == "realtext" || c == "mpl2" || c == "vplayer" || c == "pjs" || c == "jacosub"
               || c == "stl" || c == "eia_608";
    }

    int subtitleCodepage(const std::string &trackLang, bool turkishUi) {
        const std::string l = normalizeLanguage(trackLang);
        static const char *const CYRILLIC[] = {"rus", "ukr", "bel", "bul", "mkd", "kaz", "kir", "tat", "mon"};
        static const char *const CENTRAL[] = {"pol", "ces", "slk", "hun", "slv", "hrv", "srp", "bos", "ron", "sqi"};
        if (l == "tur" || l == "aze") {
            return 1254;
        }
        for (const char *c: CYRILLIC) {
            if (l == c) {
                return 1251;
            }
        }
        for (const char *c: CENTRAL) {
            if (l == c) {
                return 1250;
            }
        }
        if (l == "ell") {
            return 1253;
        }
        if (l.empty() || !isKnownLanguage(l)) {
            return turkishUi ? 1254 : 1252;
        }
        return 1252;
    }

    std::string channelsName(int channels) {
        switch (channels) {
            case 0:
                return "";
            case 1:
                return i18n::tr("track.mono");
            case 2:
                return i18n::tr("track.stereo");
            case 6:
                return "5.1";
            case 8:
                return "7.1";
            default:
                return i18n::tr("track.channels", {std::to_string(channels)});
        }
    }

    std::string label(const Track &t, int ordinal) {
        std::string name = languageName(effectiveLanguage(t));
        if (name.empty()) {
            name = trim(t.title);
        }
        if (name.empty()) {
            name = i18n::tr("track.number", {std::to_string(ordinal)});
        }
        if (isCommentary(t)) {
            name = i18n::tr("track.commentary", {name});
        } else if (isDescription(t)) {
            name = i18n::tr("track.description", {name});
        } else if (t.forced) {
            name = i18n::tr("track.forced", {name});
        }
        return name;
    }

    std::string details(const Track &t) {
        std::string d = codecName(t.codec);
        auto add = [&d](const std::string &part) {
            if (!part.empty()) {
                d += (d.empty() ? "" : " \xC2\xB7 ") + part;
            }
        };
        if (t.kind == Kind::Audio) {
            add(channelsName(t.channels));
        } else {
            std::string c = lower(t.codec);
            if (c == "hdmv_pgs_subtitle" || c == "dvd_subtitle" || c == "dvb_subtitle") {
                add(i18n::tr("track.image"));
            }
            if (!canShowSubtitle(c)) {
                add(i18n::tr("track.unsupported"));
            }
        }
        if (t.external) {
            add(i18n::tr("track.external"));
            // where it came from ("Movie.tr.srt", an add-on's release name), unless the label already shows that
            // text or it only names a language
            std::string title = trim(t.title);
            if (!title.empty() && !languageName(effectiveLanguage(t)).empty() && find(title) == nullptr) {
                size_t cut = std::min(title.size(), (size_t) 80);
                while (cut > 0 && cut < title.size() && ((unsigned char) title[cut] & 0xC0) == 0x80) {
                    cut--;   // never inside a UTF-8 sequence
                }
                add(title.substr(0, cut));
            }
        }
        return d;
    }

    int chooseAudio(const std::vector<Track> &list, const std::string &preferredLang) {
        std::vector<const Track *> audio;
        for (const auto &t: list) {
            if (t.kind == Kind::Audio && !isCommentary(t) && !isDescription(t)) {
                audio.push_back(&t);
            }
        }
        if (audio.empty()) {
            for (const auto &t: list) {
                if (t.kind == Kind::Audio) {
                    audio.push_back(&t);   // only commentary / description tracks: still play something
                }
            }
        }
        if (audio.empty()) {
            return -1;
        }
        // the better of two equally suitable tracks: the file's default, then the one mpv selected, then the earlier.
        // mpv's selection matters for HLS: every variant can bring its own copy of the sound, and mpv selects the
        // copy that belongs to the picture it plays (another variant's sound loses sync and ends the stream early)
        auto better = [](const Track *a, const Track *b) {
            return b == nullptr || (a->isDefault != b->isDefault ? a->isDefault : a->selected && !b->selected);
        };
        std::string pref = normalizeLanguage(preferredLang);
        const Track *match = nullptr;
        const Track *best = nullptr;
        for (const Track *t: audio) {
            if (!pref.empty() && effectiveLanguage(*t) == pref && better(t, match)) {
                match = t;
            }
            if (better(t, best)) {
                best = t;
            }
        }
        return (match ? match : best)->id;
    }

    int chooseSubtitle(const std::vector<Track> &list, SubtitleMode mode, const std::string &subtitleLang,
                       const std::string &audioLang) {
        std::vector<const Track *> subs;
        for (const auto &t: list) {
            if (t.kind == Kind::Subtitle && canShowSubtitle(t.codec)) {
                subs.push_back(&t);
            }
        }
        if (subs.empty() || mode == SubtitleMode::Off) {
            return 0;
        }
        std::string pref = normalizeLanguage(subtitleLang);
        std::string audio = normalizeLanguage(audioLang);
        // a full (not forced-only, not commentary) track in a language
        auto inLanguage = [&subs](const std::string &lang) -> const Track * {
            const Track *best = nullptr;
            for (const Track *t: subs) {
                if (effectiveLanguage(*t) != lang || isCommentary(*t)) {
                    continue;
                }
                if (best == nullptr || (best->forced && !t->forced) || (t->isDefault && !best->isDefault
                                                                       && t->forced == best->forced)) {
                    best = t;
                }
            }
            return best;
        };
        if (mode == SubtitleMode::Always) {
            if (!pref.empty()) {
                if (const Track *t = inLanguage(pref)) {
                    return t->id;
                }
            }
            for (const Track *t: subs) {
                if (t->isDefault) {
                    return t->id;
                }
            }
            for (const Track *t: subs) {
                if (!t->forced && !isCommentary(*t)) {
                    return t->id;
                }
            }
            return subs[0]->id;
        }
        // Auto: subtitles in your language when the audio is in another one
        if (!pref.empty() && audio != pref) {
            if (const Track *t = inLanguage(pref)) {
                return t->id;
            }
        }
        // otherwise only what the file asks for: forced parts in the audio language, or a default track
        for (const Track *t: subs) {
            if (t->forced && (audio.empty() || effectiveLanguage(*t) == audio || effectiveLanguage(*t).empty())) {
                return t->id;
            }
        }
        for (const Track *t: subs) {
            if (t->isDefault) {
                return t->id;
            }
        }
        return 0;
    }

    const Track *selected(const std::vector<Track> &list, Kind kind) {
        for (const auto &t: list) {
            if (t.kind == kind && t.selected) {
                return &t;
            }
        }
        return nullptr;
    }
}
