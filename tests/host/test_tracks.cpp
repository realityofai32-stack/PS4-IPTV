// Audio / subtitle tracks: language names (ISO 639 variants), labels and the selection policy, using the
// track layouts found in the provider's MKV files (Turkish default audio + English/Spanish, SRT subtitles
// in Turkish/English/German, none flagged default; English often has no language element).

#include "check.h"
#include "../../src/i18n/i18n.h"
#include "../../src/player/tracks.h"

using namespace tracks;

namespace {
    Track audio(int id, const char *lang, const char *title, bool def, int ch = 2, const char *codec = "ac3") {
        Track t;
        t.id = id;
        t.kind = Kind::Audio;
        t.lang = lang;
        t.title = title;
        t.isDefault = def;
        t.channels = ch;
        t.codec = codec;
        return t;
    }

    Track sub(int id, const char *lang, const char *title, bool def = false, bool forced = false) {
        Track t;
        t.id = id;
        t.kind = Kind::Subtitle;
        t.lang = lang;
        t.title = title;
        t.isDefault = def;
        t.forced = forced;
        t.codec = "subrip";
        return t;
    }

    // movie 96825 as probed: tur (default) + eng audio, tur/eng/ger SRT
    std::vector<Track> providerMovie() {
        return {audio(1, "tur", "T\xC3\xBCrk\xC3\xA7" "e", true), audio(2, "eng", "\xC4\xB0ngilizce", false),
                sub(1, "tur", "T\xC3\xBCrk\xC3\xA7" "e"), sub(2, "eng", "\xC4\xB0ngilizce"), sub(3, "ger", "Almanca")};
    }
}

TEST(track_language_names) {
    CHECK(normalizeLanguage("tr") == "tur" && normalizeLanguage("TUR") == "tur");
    Track fmp4;
    fmp4.lang = "tr-TR";
    CHECK(effectiveLanguage(fmp4) == normalizeLanguage("tr"));   // same comparison as the console verdict
    CHECK(normalizeLanguage("ger") == "deu" && normalizeLanguage("de") == "deu" && normalizeLanguage("deu") == "deu");
    CHECK(normalizeLanguage("fre") == "fra" && normalizeLanguage("fr") == "fra");
    CHECK(normalizeLanguage("en-US") == "eng" && normalizeLanguage("pt_BR") == "por");
    CHECK(normalizeLanguage("English") == "eng");
    CHECK(normalizeLanguage("und").empty() && normalizeLanguage("").empty() && normalizeLanguage(" ").empty());
    CHECK(normalizeLanguage("xyz") == "xyz");
    CHECK(languageName("tur") == "T\xC3\xBCrk\xC3\xA7" "e" && languageName("tr") == "T\xC3\xBCrk\xC3\xA7" "e");
    CHECK(languageName("eng") == "English" && languageName("ger") == "Deutsch");
    CHECK(languageName("fre") == "Fran\xC3\xA7" "ais" && languageName("es") == "Espa\xC3\xB1ol");
    CHECK(languageName("ara") == "Arabic");     // script not in the UI font: English name
    CHECK(languageName("xyz") == "XYZ" && languageName("").empty() && languageName("und").empty());
    CHECK(languageName("<b>bad</b>") == "BBADB");   // unknown values are sanitized
    for (const auto &code: commonLanguages()) {
        CHECK(!languageName(code).empty());
    }
}

TEST(track_labels_and_details) {
    std::vector<Track> t = providerMovie();
    CHECK(label(t[0], 1) == "T\xC3\xBCrk\xC3\xA7" "e");
    CHECK(label(t[1], 2) == "English");                 // language wins over the Turkish title "İngilizce"
    CHECK(details(t[0]) == "AC-3 \xC2\xB7 Stereo");
    CHECK(label(t[4], 3) == "Deutsch" && details(t[4]) == "SRT");
    Track noLang = audio(3, "", "", false, 6, "eac3");
    CHECK(label(noLang, 3) == "Track 3" && details(noLang) == "E-AC-3 \xC2\xB7 5.1");
    Track titled = audio(4, "", "Director's Commentary", false);
    CHECK(label(titled, 4) == "Director's Commentary (Commentary)");
    Track forced = sub(5, "eng", "Forced", false, true);
    CHECK(label(forced, 1) == "English (Forced)");
    Track pgs = sub(6, "fra", "");
    pgs.codec = "hdmv_pgs_subtitle";
    pgs.external = true;
    CHECK(details(pgs) == "PGS \xC2\xB7 image \xC2\xB7 external");
    CHECK(codecName("pcm_s16le") == "PCM" && codecName("weird") == "WEIRD" && channelsName(8) == "7.1");
}

TEST(track_audio_policy) {
    std::vector<Track> t = providerMovie();
    CHECK_EQ(chooseAudio(t, ""), 1);        // Auto: the file's default (Turkish)
    CHECK_EQ(chooseAudio(t, "eng"), 2);
    CHECK_EQ(chooseAudio(t, "en"), 2);      // any ISO variant
    CHECK_EQ(chooseAudio(t, "tur"), 1);
    CHECK_EQ(chooseAudio(t, "deu"), 1);     // not available: default
    // never a commentary track unless it is the only one
    std::vector<Track> c = {audio(1, "eng", "Commentary", true), audio(2, "eng", "", false), audio(3, "tur", "", false)};
    CHECK_EQ(chooseAudio(c, "eng"), 2);
    CHECK_EQ(chooseAudio(c, ""), 2);        // default is commentary: first normal track
    CHECK_EQ(chooseAudio({audio(4, "eng", "Commentary", false)}, ""), 4);
    // two tracks in the preferred language: the default one
    std::vector<Track> two = {audio(1, "tur", "", false), audio(2, "tur", "", true)};
    CHECK_EQ(chooseAudio(two, "tur"), 2);
    CHECK_EQ(chooseAudio({}, "tur"), -1);
    CHECK_EQ(chooseAudio({sub(1, "tur", "")}, "tur"), -1);
}

TEST(track_subtitle_policy) {
    std::vector<Track> t = providerMovie();
    // Off: never
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Off, "tur", "eng"), 0);
    // Auto: Turkish audio with Turkish subtitle preference -> no subtitles
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Auto, "tur", "tur"), 0);
    // Auto: English audio, Turkish preference -> Turkish subtitles
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Auto, "tur", "eng"), 1);
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Auto, "tr", "en"), 1);
    // Auto without any preference: only what the file asks for (nothing here)
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Auto, "", "eng"), 0);
    // On when available
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Always, "deu", "tur"), 3);
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Always, "", "tur"), 1);
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Always, "spa", "tur"), 1);   // not available: first
    // forced / default flags
    std::vector<Track> f = {sub(1, "eng", "", false, true), sub(2, "eng", ""), sub(3, "tur", "", true)};
    CHECK_EQ(chooseSubtitle(f, SubtitleMode::Auto, "", "eng"), 1);         // forced parts of the audio language
    CHECK_EQ(chooseSubtitle(f, SubtitleMode::Auto, "eng", "tur"), 2);      // full track preferred over forced
    CHECK_EQ(chooseSubtitle(f, SubtitleMode::Always, "", "tur"), 3);       // the default one
    std::vector<Track> d = {sub(1, "fra", ""), sub(2, "spa", "", true)};
    CHECK_EQ(chooseSubtitle(d, SubtitleMode::Auto, "", "eng"), 2);
    CHECK_EQ(chooseSubtitle({}, SubtitleMode::Always, "tur", "eng"), 0);
    // selected()
    t[1].selected = true;
    CHECK(selected(t, Kind::Audio) && selected(t, Kind::Audio)->id == 2);
    CHECK(selected(t, Kind::Subtitle) == nullptr);
}

#include "../../src/player/subtitle_style.h"

namespace {
    std::string opt(const std::vector<std::pair<std::string, std::string>> &o, const char *name) {
        for (const auto &p: o) {
            if (p.first == name) {
                return p.second;
            }
        }
        return "<missing>";
    }
}

TEST(subtitle_style_options) {
    using namespace substyle;
    // the default = the look before NG16-FIX1 (mpv defaults: sans-serif -> subfont.ttf, outline 3, no shadow / box)
    auto d = mpvOptions(defaults());
    CHECK(opt(d, "sub-font") == "sans-serif" && opt(d, "sub-scale") == "1.00" && opt(d, "sub-pos") == "100");
    CHECK(opt(d, "sub-color") == "#FFFFFFFF" && opt(d, "sub-border-color") == "#FF000000");
    CHECK(opt(d, "sub-border-size") == "3.0" && opt(d, "sub-blur") == "0" && opt(d, "sub-shadow-offset") == "0");
    CHECK(opt(d, "sub-back-color") == "#00000000" && opt(d, "sub-shadow-color") == "#80F0F0F0");
    CHECK(presetOf(defaults()) == 0);
    // every option every time (a change never leaves a stale value behind)
    for (int p = 0; p < PRESETS; p++) {
        CHECK(mpvOptions(preset(p)).size() == d.size());
        CHECK(presetOf(preset(p)) == p);
    }
    Style s = defaults();
    s[Color] = 1;
    s[Opacity] = 1;
    s[Size] = 4;
    s[Position] = 2;
    s[Font] = 2;
    s[Edge] = 2;
    s[EdgeSize] = 2;
    s[Shadow] = 2;
    auto o = mpvOptions(s);
    CHECK(opt(o, "sub-color") == "#BFFFFF00" && opt(o, "sub-border-color") == "#BF000000");
    CHECK(opt(o, "sub-scale") == "1.60" && opt(o, "sub-pos") == "88" && opt(o, "sub-font") == "DejaVu Sans");
    CHECK(opt(o, "sub-border-size") == "4.5" && opt(o, "sub-blur") == "1.5" && opt(o, "sub-shadow-offset") == "4");
    CHECK(presetOf(s) == -1);
    // a box: libass BorderStyle 4 (back colour alpha > 0), padded by the shadow offset, no shadow
    s = preset(1);
    o = mpvOptions(s);
    CHECK(hasBackground(s) && opt(o, "sub-back-color") == "#BF000000" && opt(o, "sub-shadow-offset") == "6");
    CHECK(opt(o, "sub-border-size") == "0.0");
    // black text: a white edge
    s = defaults();
    s[Color] = 7;
    CHECK(opt(mpvOptions(s), "sub-border-color") == "#FFFFFFFF");
    // out of range values are clamped, never an index past a table
    s[Size] = 99;
    s[Font] = -3;
    CHECK(opt(mpvOptions(s), "sub-scale") == "1.60" && opt(mpvOptions(s), "sub-font") == "sans-serif");
    // what a codec allows
    CHECK(overrideFor("subrip") == Override::All && overrideFor("webvtt") == Override::All);
    CHECK(overrideFor("ass") == Override::SizeAndPosition && overrideFor("hdmv_pgs_subtitle") == Override::None);
    // names: every value has its keys
    for (int f = 0; f < FIELDS; f++) {
        for (int v = 0; v < count((Field) f); v++) {
            CHECK(fromStorage((Field) f, storageValue((Field) f, v), -1) == v);
            CHECK(optionKey((Field) f, v)[0] != 0);
        }
    }
}

TEST(track_untagged_language_from_title) {
    // the provider's English tracks often carry no language element, only the Turkish title
    std::vector<Track> t = {audio(1, "tur", "T\xC3\xBCrk\xC3\xA7" "e", true), audio(2, "", "\xC4\xB0ngilizce", false),
                            sub(1, "", "T\xC3\xBCrk\xC3\xA7" "e"), sub(2, "", "Almanca")};
    CHECK(effectiveLanguage(t[1]) == "eng" && effectiveLanguage(t[3]) == "deu");
    CHECK(label(t[1], 2) == "English" && label(t[3], 2) == "Deutsch");
    CHECK_EQ(chooseAudio(t, "eng"), 2);
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Auto, "tur", "eng"), 1);
    Track odd = audio(3, "", "Main track", false);
    CHECK(effectiveLanguage(odd).empty() && label(odd, 3) == "Main track");
}

#include "../../src/storage/settings_store.h"

TEST(settings_language_and_subtitle_roundtrip) {
    SettingsStore s("unused");
    CHECK(s.get().audioLanguage.empty() && s.get().subtitleMode == SubtitleMode::Auto);
    CHECK(s.get().subtitleStyle == substyle::defaults());
    s.get().audioLanguage = "eng";
    s.get().subtitleMode = SubtitleMode::Always;
    s.get().subtitleLanguage = "tur";
    s.get().subtitleStyle = substyle::preset(4);
    s.get().subtitleStyle[substyle::Background] = 2;
    SettingsStore t("unused");
    std::string err;
    CHECK(t.deserialize(s.serialize(), &err));
    CHECK(t.get().audioLanguage == "eng" && t.get().subtitleMode == SubtitleMode::Always);
    CHECK(t.get().subtitleLanguage == "tur" && t.get().subtitleStyle == s.get().subtitleStyle);
    // settings from before NG16-FIX1: the three old choices keep their look
    CHECK(t.deserialize(R"({"version":1,"subtitleSize":"large","subtitlePosition":"raised","subtitleShadow":true})", &err));
    CHECK(t.get().subtitleStyle[substyle::Size] == 3 && substyle::scale(3) == 1.3f);
    CHECK(substyle::positionPercent(t.get().subtitleStyle[substyle::Position]) == 88);
    CHECK(t.get().subtitleStyle[substyle::Shadow] == 1 && t.get().subtitleStyle[substyle::Font] == 0);
    CHECK(t.deserialize(R"({"version":1,"subtitleSize":"small"})", &err));
    CHECK(substyle::scale(t.get().subtitleStyle[substyle::Size]) == 0.8f && t.get().subtitleStyle[substyle::Shadow] == 0);
    // odd values: defaults, never crashes or bad indices
    CHECK(t.deserialize(R"({"version":1,"subtitleMode":"sometimes","subtitleStyle":{"size":"huge","color":7},"audioLanguage":"<x>"})", &err));
    CHECK(t.get().subtitleMode == SubtitleMode::Auto && t.get().subtitleStyle == substyle::defaults());
    CHECK(t.get().audioLanguage == "x");
    CHECK(t.deserialize(R"({"audioLanguage":"abcdefghijk"})", &err) && t.get().audioLanguage.empty());
}

// NG19: a DVB broadcast whose Turkish subtitles are teletext (no decoder on the console) and English ones pictures
TEST(track_subtitles_without_decoder_are_never_chosen) {
    std::vector<Track> t = {audio(1, "tur", "", true, 2, "mp2")};
    Track ttx = sub(1, "tur", "", true);
    ttx.codec = "dvb_teletext";
    Track dvb = sub(2, "eng", "");
    dvb.codec = "dvb_subtitle";
    t.push_back(ttx);
    t.push_back(dvb);
    CHECK(!canShowSubtitle("dvb_teletext") && !canShowSubtitle("ARIB_CAPTION") && !canShowSubtitle("ttml")
          && !canShowSubtitle("hdmv_text_subtitle"));
    CHECK(canShowSubtitle("dvb_subtitle") && canShowSubtitle("hdmv_pgs_subtitle") && canShowSubtitle("subrip")
          && canShowSubtitle("sami") && canShowSubtitle("something_new"));
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Always, "tur", "tur"), 2);   // not the teletext, though Turkish + default
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Auto, "tur", "eng"), 0);     // default teletext: nothing
    CHECK_EQ(chooseSubtitle(t, SubtitleMode::Auto, "eng", "tur"), 2);
    CHECK(details(ttx).find("Teletext") == 0 && details(ttx).find(i18n::tr("track.unsupported")) != std::string::npos);
    CHECK(details(dvb).find(i18n::tr("track.unsupported")) == std::string::npos);
    std::vector<Track> onlyTeletext = {audio(1, "deu", "", true), ttx};
    CHECK_EQ(chooseSubtitle(onlyTeletext, SubtitleMode::Always, "", "deu"), 0);
}

// NG22: a text track that is not UTF-8 is read in the code page of its language (mpv's sd_ass.c, sd_ass-v7.patch)
TEST(track_subtitle_codepage_and_text_codecs) {
    CHECK_EQ(subtitleCodepage("tur", false), 1254);
    CHECK_EQ(subtitleCodepage("tr", false), 1254);
    CHECK_EQ(subtitleCodepage("Turkish", false), 1254);
    CHECK_EQ(subtitleCodepage("rus", true), 1251);
    CHECK_EQ(subtitleCodepage("uk", false), 1251);
    CHECK_EQ(subtitleCodepage("pol", true), 1250);
    CHECK_EQ(subtitleCodepage("hun", false), 1250);
    CHECK_EQ(subtitleCodepage("srp", false), 1250);   // Serbian subtitles in this code page are Latin
    CHECK_EQ(subtitleCodepage("gre", false), 1253);
    CHECK_EQ(subtitleCodepage("eng", true), 1252);    // a known language keeps its own
    CHECK_EQ(subtitleCodepage("fre", true), 1252);
    CHECK_EQ(subtitleCodepage("", true), 1254);       // untagged: the UI language's
    CHECK_EQ(subtitleCodepage("und", false), 1252);
    CHECK_EQ(subtitleCodepage("xyz", true), 1254);
    CHECK(isTextSubtitle("subrip") && isTextSubtitle("ASS") && isTextSubtitle("webvtt") && isTextSubtitle("mov_text")
          && isTextSubtitle("sami"));
    CHECK(!isTextSubtitle("hdmv_pgs_subtitle") && !isTextSubtitle("dvd_subtitle") && !isTextSubtitle("dvb_subtitle")
          && !isTextSubtitle(""));
}
