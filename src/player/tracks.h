// Audio / subtitle tracks (host-testable): readable names, labels and the automatic selection policy.
// The player reads mpv's track-list (id, type, lang, title, codec, demux-channel-count, default, forced,
// external, selected) into Track and switches with mpv's aid / sid properties - no decoder-level work.

#ifndef PS4IPTV_PLAYER_TRACKS_H
#define PS4IPTV_PLAYER_TRACKS_H

#include <string>
#include <utility>
#include <vector>

namespace tracks {

    enum class Kind {
        Audio,
        Subtitle
    };

    struct Track {
        int id = 0;                 // mpv track id (per type, from 1)
        int srcId = 0;              // NG25: mpv's src-id, the track's number in the file (Matroska TrackNumber); 0 = none
        Kind kind = Kind::Audio;
        std::string lang;           // as in the file: "tur", "en", "ger", "" ...
        std::string title;          // track name, often a language name in some language ("İngilizce")
        std::string codec;          // mpv codec name: "ac3", "subrip", "hdmv_pgs_subtitle" ...
        int channels = 0;
        bool isDefault = false;
        bool forced = false;
        bool external = false;
        bool selected = false;
    };

    // ISO 639-1 / 639-2B / 639-2T codes (and a few English names) -> canonical 639-2/T ("tr" -> "tur",
    // "ger" -> "deu"). "" for undetermined; unknown codes come back lowercased.
    std::string normalizeLanguage(const std::string &code);

    // "Türkçe", "English", "Deutsch" ...; unknown codes uppercased ("XYZ"); "" for "".
    std::string languageName(const std::string &code);

    // a language code or name this table knows ("tr", "tur", "turkish", "Türkçe", "pt-BR"); false for "", "und" and
    // anything else (an external subtitle's file name tag "tr" is a language, "1080p" is not)
    bool isKnownLanguage(const std::string &code);

    // languages offered in Settings (canonical codes), in display order
    const std::vector<std::string> &commonLanguages();

    // the track's language: its tag, or - for untagged tracks - a language name used as the title
    // (the provider's files name untagged English tracks "İngilizce")
    std::string effectiveLanguage(const Track &t);

    bool isCommentary(const Track &t);

    // NG21: an audio description track (narration for blind and partially sighted viewers): its title says so
    // ("Audio Description", "Sesli Betimleme", "English AD") or its language is "qad". Never chosen automatically.
    bool isDescription(const Track &t);

    // menu label: language name (or the track title, or "Track N"), with "Commentary" / "Forced" notes
    std::string label(const Track &t, int ordinal);

    // secondary line: "AC-3 · Stereo", "SubRip", "PGS (image)"
    std::string details(const Track &t);

    std::string codecName(const std::string &codec);

    // NG19: a subtitle codec the console's FFmpeg 5.0 can decode. False for DVB teletext (libzvbi), ARIB captions,
    // Blu-ray text subtitles and TTML, which have no decoder there: such tracks are never chosen automatically and
    // their menu line says "not supported". Unknown names count as showable (mpv says so when it cannot).
    bool canShowSubtitle(const std::string &codec);

    std::string channelsName(int channels);

    // NG22: a subtitle codec mpv draws from text through libass (SubRip, ASS, WebVTT, mov_text ...), not pictures
    bool isTextSubtitle(const std::string &codec);

    // NG22: the Windows code page a text subtitle that is not UTF-8 was most likely written in, from the track's
    // language (Turkish 1254, Cyrillic 1251, Central European 1250, Greek 1253, other 1252); a track without a known
    // language takes the UI language's (Turkish 1254, English 1252). mpv's sd_ass.c reads such a line in it
    // (scripts/mpv-ps4/sd_ass-v7.patch); lines in UTF-8 are never changed.
    int subtitleCodepage(const std::string &trackLang, bool turkishUi);

    // Audio policy: 1. preferred language (not commentary or audio description; the file's default first)  2. the track marked
    // default  3. the first track. Between equally good tracks the one mpv selected (Track::selected) wins: in HLS it
    // belongs to the variant that plays. preferredLang "" = Auto (the file's default). Returns a track id,
    // -1 when there is no audio track.
    int chooseAudio(const std::vector<Track> &tracks, const std::string &preferredLang);

    enum class SubtitleMode {
        Off,       // never automatically
        Auto,      // when the audio is not in your subtitle language, or the file marks a track default/forced
        Always     // "On when available": your language, else default, else the first track
    };

    // Returns a subtitle track id, or 0 for none. subtitleLang "" = no language preference. Tracks that cannot be
    // shown (canShowSubtitle) are never chosen.
    int chooseSubtitle(const std::vector<Track> &tracks, SubtitleMode mode, const std::string &subtitleLang,
                       const std::string &audioLang);

    // the selected track of a kind (nullptr when none)
    const Track *selected(const std::vector<Track> &tracks, Kind kind);

    // the subtitle appearance: player/subtitle_style.h (NG16-FIX1)
}

#endif // PS4IPTV_PLAYER_TRACKS_H
