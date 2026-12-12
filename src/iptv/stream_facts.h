// Facts about a stream that do not depend on what its source claims (host-testable: no networking, no mpv):
//
//   request headers   a Stremio stream's behaviorHints.proxyHeaders.request (documented in the add-on SDK). Only
//                     headers that can be sent unchanged are accepted; one that cannot makes the stream unsupported
//                     (it is never played without a header it asks for). Values are secrets: never logged.
//   HLS               an adaptive stream's master playlist lists its variants (RFC 8216 EXT-X-STREAM-INF). mpv plays
//                     the highest-bitrate variant (hls-bitrate=max): that can be a 4K or HEVC one this console
//                     cannot play, so variantLimit() picks the best variant it can.
//   check             what a server answered to a small request (Source menu): reachable, refused, gone, total size
//
// What the user sees keeps four levels apart (Trust): measured while playing here, checked with the server, claimed
// by the source, unknown.

#ifndef PS4IPTV_IPTV_STREAM_FACTS_H
#define PS4IPTV_IPTV_STREAM_FACTS_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace streamfacts {

    enum class Trust {
        Unknown,
        Claimed,     // the source says so
        Checked,     // the server's answer or the HLS playlist says so
        Measured     // the player measured it while this stream played
    };

    using Headers = std::vector<std::pair<std::string, std::string>>;

    constexpr size_t MAX_HEADERS = 12;
    constexpr size_t MAX_HEADER_VALUE = 4096;

    // a header that can be sent with the stream's requests: a valid name, a value without control characters, and
    // not one the player or the connection sets itself (Host, Range, Connection, Content-Length ...)
    bool headerAllowed(const std::string &name, const std::string &value);

    struct HlsVariant {
        int64_t bandwidth = 0;       // BANDWIDTH: peak bits/s (required)
        int64_t average = 0;         // AVERAGE-BANDWIDTH (0 = not given)
        int width = 0, height = 0;   // RESOLUTION (0 = not given)
        double fps = 0;              // FRAME-RATE
        std::string codecs;          // CODECS, lower case
        std::string range;           // VIDEO-RANGE: "SDR", "PQ", "HLG" or ""
    };

    struct HlsMaster {
        std::vector<HlsVariant> variants;
        std::vector<std::string> audioLanguages;      // EXT-X-MEDIA TYPE=AUDIO LANGUAGE, each once
        std::vector<std::string> subtitleLanguages;   // TYPE=SUBTITLES
    };

    // false: not a master playlist (a media playlist has no variants to choose from)
    bool parseHls(const std::string &body, HlsMaster &out);

    // how this console can be expected to play a variant: 2 H.264 SDR up to 1080p, 1 another or unknown codec up to
    // 1080p (NG21: HDR10 / HLG and HEVC Main 10 at up to 30 pictures a second included), 0 not playable here (above
    // 1080p, 10-bit / HDR above 30 a second, Dolby Vision, AV1) or without a picture
    int variantFit(const HlsVariant &v);

    // index of the best variant (-1 = none is playable): the best fit, then the highest bitrate the network carries
    // (limitMbps, 0 = no limit known; when every one is above it, the lowest)
    int bestVariant(const HlsMaster &master, double limitMbps);

    // mpv's "hls-bitrate" for the best variant (its bandwidth: mpv takes the highest one at or below the value);
    // 0 = leave mpv's own choice
    int64_t variantLimit(const HlsMaster &master, double limitMbps);

    // the address names an HLS playlist (path ending in .m3u8)
    bool looksLikeHls(const std::string &url);

    struct Check {
        enum class State {
            Unknown,       // not asked, or no clear answer
            Available,     // the server answered with media
            Refused,       // HTTP 401 / 403
            Gone           // HTTP 404 / 410
        };
        State state = State::Unknown;
        int64_t size = 0;            // total bytes (Content-Range), 0 = unknown
        bool hls = false;
        HlsMaster master;            // hls: its variants
    };

    // a check from a server's answer to "Range: bytes=0-..." (or a playlist request)
    Check checkOf(long status, const std::string &contentType, int64_t totalSize, const std::string &body);
}

#endif // PS4IPTV_IPTV_STREAM_FACTS_H
