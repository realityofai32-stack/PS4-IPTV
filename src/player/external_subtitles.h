// External subtitles for the playing item: one candidate (a local file or an http(s) address) is read or downloaded,
// checked and converted to UTF-8 (subtitle_text.h), and handed to mpv as a file (Playback::addSubtitleFile).
//
// Runs on a job worker. Host-testable: the download is a function the caller passes in (the app uses network/http;
// tests use a fake), files go through platform/fs.
//
// Picture subtitles next to a local video (NG19: .sup, VobSub .idx with its .sub) are checked by their first bytes and
// reach mpv as they are.
// What reaches mpv: the original local file when it is already plain UTF-8 (nothing copied), else a UTF-8 copy in the
// subtitle cache (`<data>/cache/subtitles/`, at most MAX_CACHE_FILES files / MAX_CACHE_BYTES, oldest removed first;
// deleting the folder is always safe). Downloaded files always go through the cache. The cache file's name is a hash
// of the candidate's location, so the address (which can carry a token) is never written to disk or the log.

#ifndef PS4IPTV_PLAYER_EXTERNAL_SUBTITLES_H
#define PS4IPTV_PLAYER_EXTERNAL_SUBTITLES_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../network/jobs.h"

namespace extsubs {

    constexpr size_t MAX_CACHE_FILES = 64;
    constexpr int64_t MAX_CACHE_BYTES = 24ll * 1024 * 1024;

    enum class Origin {
        Sidecar,   // a file next to a local video (Local Media, a download)
        Server,    // a media server's subtitle for the item (Jellyfin / Emby external stream)
        Stream,    // listed with the stream itself (a Stremio stream's "subtitles")
        Addon,     // a subtitle provider's result for the title (a Stremio subtitles add-on)
        Rescued,   // NG25: a film's own track, collected from where the file stored it (subtitle_check.h)
        Drive      // NG25: a file picked on a USB drive in the player ("Load from USB")
    };

    // "file", "server", "stream", "add-on" (log lines)
    const char *originName(Origin origin);

    struct Candidate {
        Origin origin = Origin::Sidecar;
        std::string location;   // local path or http(s) address: may carry a token, never logged or shown
        std::string lang;       // what the source says (ISO 639 code or name), "" = unknown
        std::string label;      // provider / release text for the track title, "" = none (local file: its name)
        bool forced = false;
        bool sdh = false;
        std::string userAgent;  // for the download ("" = the app's)
    };

    struct Loaded {
        std::string path;           // the file mpv opens
        std::string lang;           // ISO 639-2/T: the source's, else guessed from the text, else ""
        std::string title;          // track title
        std::string charset;        // the file's character set ("Windows-1254"); "pictures" for picture subtitles
        std::string format;         // "SubRip" ... "PGS", "VobSub"
        bool converted = false;     // the text was converted (another charset, a byte-order mark, repaired bytes)
        bool languageGuessed = false;
        size_t bytes = 0;           // size as read / downloaded
    };

    // downloads an http(s) address (worker thread). Must cap the body at subtext::MAX_BYTES and honour `cancel`.
    using Fetch = std::function<bool(const std::string &url, const std::string &userAgent, std::string &body,
                                     std::string &error, const CancelToken &cancel)>;

    // reads / downloads, checks, converts and stores one candidate. false with a short technical error ("not a subtitle
    // file", "too large", the fetch error ...) that names no address or local path.
    bool load(const Candidate &candidate, const std::string &cacheDir, const Fetch &fetch, const CancelToken &cancel,
              Loaded &out, std::string &error);

    // the cache file name for a location: "<16 hex digits>.<ext>"
    std::string cacheName(const std::string &location, const std::string &extension);

    // keeps the cache folder within maxFiles / maxBytes, oldest files removed first. Only names cacheName() makes are
    // touched (plus their stray ".tmp" leftovers).
    void trimCache(const std::string &cacheDir, size_t maxFiles, int64_t maxBytes);

    // the track title: the candidate's label; else for a sidecar its file name; else ""
    std::string titleFor(const Candidate &candidate);

    // the languages whose subtitles are loaded first: one picked by hand in the player ("" or "off": none), Settings'
    // subtitle and audio languages, the UI language ("tr" / "en"), English; normalised, without repeats
    std::vector<std::string> languageOrder(const std::string &picked, const std::string &subtitleLanguage,
                                           const std::string &audioLanguage, const std::string &uiLanguage);

    // the candidates worth loading: those in one of `languages` (ISO 639 codes or names, best first) ahead of the
    // rest, the original order kept otherwise; at most `limit`
    std::vector<Candidate> preferred(std::vector<Candidate> candidates, const std::vector<std::string> &languages,
                                     size_t limit);
}

#endif // PS4IPTV_PLAYER_EXTERNAL_SUBTITLES_H
