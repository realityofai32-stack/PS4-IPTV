// What a stream's provider says about it (host-testable, no platform calls): resolution, HDR, codec, bit depth,
// audio, size, source and languages read from a Stremio stream's name / description / file name ("1080p",
// "HEVC 10bit", "DDP5.1 Atmos", "💾 2.1 GB", "🇹🇷", "WEB-DL"). These are ADVERTISED values: the source can be wrong,
// so they are only used to rank streams and are shown as such. What the player measured once a stream played
// (Verified) is kept apart.
//
// Token rules were written for this project after reading the token classes of the MIT-licensed parse-torrent-title
// family (clement-escolano/parse-torrent-title, MunifTanjim/go-ptt); no code was copied.

#ifndef PS4IPTV_IPTV_STREAM_QUALITY_H
#define PS4IPTV_IPTV_STREAM_QUALITY_H

#include <cstdint>
#include <string>
#include <vector>

namespace quality {

    struct Advertised {
        int height = 0;                    // 2160, 1440, 1080, 720, 576, 480, 360 (0 = not said)
        bool hdr = false;                  // HDR10 / generic HDR
        bool hdr10plus = false;
        bool dolbyVision = false;
        bool hlg = false;
        int bitDepth = 0;                  // 10 for "10bit" / "Hi10P", 0 = not said
        std::string videoCodec;            // "H.264", "HEVC", "AV1", "VP9", "MPEG-2", "MPEG-4" or ""
        std::string audioCodec;            // "TrueHD", "DTS-HD", "DTS:X", "DTS", "DD+", "DD", "AAC", "Opus", "FLAC", "MP3"
        bool atmos = false;
        int audioChannels = 0;             // 2, 6 (5.1), 8 (7.1); 0 = not said
        int64_t sizeBytes = 0;             // "2.1 GB" (0 = not said)
        double mbps = 0;                   // "12.5 Mbps", "8500 kbps" (0 = not said)
        double fps = 0;                    // "60fps", "23.976 fps" (0 = not said)
        std::string source;                // "Remux", "BluRay", "WEB-DL", "WEBRip", "WEB", "HDTV", "DVD" or ""
        bool lowQuality = false;           // CAM / TS / TC / screener
        std::vector<std::string> languages;   // ISO 639-2/T from flags and names ("tur", "eng"); "mul" for multi audio
        bool dubbed = false;               // "dublaj" / "dubbed"
        // subtitles the stream says it carries: "TR Altyazılı" / "Türkçe Altyazı" (Turkish subtitles, not a Turkish
        // audio track), "Turkish subs", "ESub"
        std::vector<std::string> subtitleLanguages;
        // NG21: a debrid add-on's cache mark in the stream's name. 1 = cached (plays at once: "[RD+]", "[RD⚡]",
        // "Instant"), -1 = not cached (the service has to download it first; opening it plays the add-on's short
        // "downloading" clip or fails: "[RD download]", "[RD⬇]", "[RD⏳]", "Not Ready"), 0 = not said
        int cache = 0;
        // NG27: a torrent's seeders as its add-on states them ("👤 154", "👥 12", "Seeders: 8"); -1 = not said
        int seeders = -1;
    };

    // reads what the texts say; empty texts are fine
    Advertised parse(const std::string &name, const std::string &description, const std::string &filename);

    // How well the console's player can be expected to handle it, from the advertised values only. NG21: calibrated
    // on what the console measured (NG20-FIX2 Validation, software decoding of 1080p at 9 - 20 Mbit/s: HEVC 8-bit
    // 62 pictures/s, HEVC 10-bit 56, VP9 76, H.264 143; HDR10 / HLG / P3 colours converted on the graphics processor):
    // the pictures a second a file needs (frame rate x size against 1080p) against what software decoding delivers.
    enum class Fit {
        Good,          // H.264 8-bit up to 1080p (the PS4's hardware decoder), MPEG-2 / MPEG-4, or nothing said
        Demanding,     // software decoding with room to spare (HEVC / VP9 / 10-bit up to 1080p at film rates, HDR
                       // included: its colours are converted on the graphics processor)
        Uncertain,     // software decoding near its limit (1080p HEVC at 50 / 60 fps, 1440p)
        Unlikely,      // beyond it (4K), or Dolby Vision without an HDR10 base (profile 5: wrong colours here)
        Unsupported    // AV1 (no decoder in this build)
    };

    // pictures a second software decoding can be expected to deliver against those the file needs (2 = twice as many;
    // 0 = not a software case: hardware H.264, or nothing said)
    double softwareHeadroom(const Advertised &a);

    Fit ps4Fit(const Advertised &a);

    // "1080p · HEVC · HDR10 · DD+ 5.1 Atmos · 2.1 GB · WEB-DL" (what is known, in this order; "" when nothing)
    std::string summary(const Advertised &a);

    // The stream to play when the user did not pick one: the best fit for the console, then the preferred audio
    // language (and a dub in it), then 1080p over lower and unknown resolutions, then the source's quality, then the
    // add-on's own order. Returns an index into `list` (0 when it is empty).
    size_t chooseAuto(const std::vector<Advertised> &list, const std::string &preferredLanguage);

    // Every stream in the order chooseAuto prefers them (the first is chooseAuto's choice); the next ones are the
    // automatic fallbacks when a stream cannot be opened. subtitleLanguage ("" = none): a stream that carries
    // subtitles in it (advertised, or `attached[i]`: the languages of the subtitle files listed with stream i) ranks
    // above one that does not, below the preferred audio language: for "original audio + Turkish subtitles" a
    // stream with Turkish subtitles wins, for "Turkish audio" a Turkish dub stays first.
    std::vector<size_t> rankAuto(const std::vector<Advertised> &list, const std::string &preferredLanguage,
                                 const std::string &subtitleLanguage = "",
                                 const std::vector<std::vector<std::string>> *attached = nullptr);

    // What the user prefers when several streams could play (Settings > Playback > Preferred sources). The audio and
    // subtitle languages always count; the preference decides how much next to the picture.
    enum class Preference {
        Balanced,    // your languages first, then the picture
        Picture,     // the best picture this console can play first, then your languages
        Light        // lighter streams first (up to about 6 Mbit/s): for a slow connection
    };

    // everything the order looks at besides what the streams say; every list may be shorter than the streams
    struct RankOptions {
        std::string audioLanguage;
        std::string subtitleLanguage;
        std::vector<std::vector<std::string>> attached;   // languages of the subtitle files listed with a stream
        std::vector<double> mbps;                         // estimated average bitrate (estimateMbps), 0 = unknown
        std::vector<double> penalties;                    // an unreliable source, a stream the server said is gone ...
        double limitMbps = 0;                             // what the network could not sustain lately (0 = unknown)
        Preference preference = Preference::Balanced;
    };

    std::vector<size_t> rank(const std::vector<Advertised> &list, const RankOptions &options);

    // The average bitrate in Mbit/s: size / runtime when both are known, else the one the stream names. 0 = unknown.
    // sizeBytes: the file's size (0 = use the advertised one); a value no film has (a whole season's size) is unknown.
    double estimateMbps(const Advertised &a, int64_t sizeBytes, double runtimeSeconds);

    // The picture detail a stream can really deliver, as an equivalent height up to 1080 lines. Resolution alone says
    // little: the bits have to fill the pixels. detail = min(pixels, H.264-equivalent bits per frame / 0.12 bits per
    // pixel), at 24 frames per second; HEVC counts 1.6 times, AV1 twice, MPEG-2 half. A 2160p file at 2.3 Mbit/s
    // delivers less than a 1080p one at 10. 0 = unknown (no resolution or no bitrate).
    double deliveredHeight(const Advertised &a, double mbps);

    // what the player measured once the stream played (mpv video-params / audio-params)
    struct Verified {
        int width = 0;
        int height = 0;
        std::string videoCodec;    // mpv's codec name ("h264", "hevc")
        int bitDepth = 0;          // from the pixel format ("yuv420p10" -> 10; 8 otherwise)
        std::string transfer;      // mpv gamma: "pq" (HDR10 / DV), "hlg", "bt.1886" ...
        std::string audioCodec;
        int audioChannels = 0;
    };

    // bit depth of an mpv / FFmpeg pixel format name ("yuv420p" 8, "yuv420p10" / "p010" 10, "yuv420p12" 12)
    int bitDepthOf(const std::string &pixelFormat);

    // a measured codec by its usual name, whether mpv reports it short ("h264") or long ("H.264 / AVC / MPEG-4 part 10")
    std::string codecLabel(const std::string &mpvCodec);

    // "1920×1080 · HEVC · 10-bit · HDR (PQ) · E-AC-3 5.1"
    std::string summary(const Verified &v);

    // a stream's identity across re-resolves (addresses can change and expire): name, description and file name
    std::string streamKey(const std::string &name, const std::string &description, const std::string &filename);
}

#endif // PS4IPTV_IPTV_STREAM_QUALITY_H
