#include <algorithm>
#include <cstdlib>
#include <map>

#include "stream_facts.h"

namespace streamfacts {

    namespace {
        std::string lower(std::string s) {
            for (char &c: s) {
                if (c >= 'A' && c <= 'Z') {
                    c = (char) (c - 'A' + 'a');
                }
            }
            return s;
        }

        std::string trimmed(const std::string &s) {
            size_t b = s.find_first_not_of(" \t\r\n");
            return b == std::string::npos ? "" : s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
        }

        // an attribute list (RFC 8216 4.2): NAME=value,NAME="quoted, value"
        std::map<std::string, std::string> attributes(const std::string &text) {
            std::map<std::string, std::string> out;
            size_t i = 0;
            while (i < text.size() && out.size() < 32) {
                size_t eq = text.find('=', i);
                if (eq == std::string::npos) {
                    break;
                }
                std::string name = trimmed(text.substr(i, eq - i));
                size_t end;
                std::string value;
                if (eq + 1 < text.size() && text[eq + 1] == '"') {
                    size_t close = text.find('"', eq + 2);
                    if (close == std::string::npos) {
                        break;
                    }
                    value = text.substr(eq + 2, close - eq - 2);
                    end = text.find(',', close);
                } else {
                    end = text.find(',', eq);
                    value = trimmed(text.substr(eq + 1, end == std::string::npos ? end : end - eq - 1));
                }
                out[name] = value;
                if (end == std::string::npos) {
                    break;
                }
                i = end + 1;
            }
            return out;
        }

        int64_t positive(const std::string &s) {
            long long n = strtoll(s.c_str(), nullptr, 10);
            return n > 0 && n < 10000000000LL ? (int64_t) n : 0;
        }

        void addOnce(std::vector<std::string> &list, const std::string &value) {
            if (!value.empty() && list.size() < 32 && std::find(list.begin(), list.end(), value) == list.end()) {
                list.push_back(value);
            }
        }

        bool has(const std::string &text, const char *part) {
            return text.find(part) != std::string::npos;
        }
    }

    bool headerAllowed(const std::string &name, const std::string &value) {
        if (name.empty() || name.size() > 64 || value.size() > MAX_HEADER_VALUE) {
            return false;
        }
        for (unsigned char c: name) {
            bool token = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
            if (!token) {
                return false;
            }
        }
        for (unsigned char c: value) {
            if (c < 0x20 || c == 0x7F) {
                return false;   // a line break would add a header of its own
            }
        }
        std::string n = lower(name);
        for (const char *own: {"host", "range", "connection", "content-length", "transfer-encoding", "upgrade", "te",
                               "trailer", "keep-alive", "proxy-authorization", "proxy-connection", "expect",
                               "accept-encoding", "icy-metadata"}) {
            if (n == own) {
                return false;
            }
        }
        return true;
    }

    bool parseHls(const std::string &body, HlsMaster &out) {
        out = HlsMaster();
        size_t start = body.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
        if (body.compare(start, 7, "#EXTM3U") != 0) {
            return false;
        }
        const std::string INF = "#EXT-X-STREAM-INF:";
        const std::string MEDIA = "#EXT-X-MEDIA:";
        size_t at = start;
        while (at < body.size()) {
            size_t end = body.find('\n', at);
            std::string line = trimmed(body.substr(at, end == std::string::npos ? end : end - at));
            at = end == std::string::npos ? body.size() : end + 1;
            if (line.compare(0, INF.size(), INF) == 0 && out.variants.size() < 64) {
                std::map<std::string, std::string> a = attributes(line.substr(INF.size()));
                HlsVariant v;
                v.bandwidth = positive(a["BANDWIDTH"]);
                v.average = positive(a["AVERAGE-BANDWIDTH"]);
                std::string res = lower(a["RESOLUTION"]);
                size_t x = res.find('x');
                if (x != std::string::npos) {
                    int64_t w = positive(res.substr(0, x));
                    int64_t h = positive(res.substr(x + 1));
                    if (w > 0 && w <= 16384 && h > 0 && h <= 16384) {
                        v.width = (int) w;
                        v.height = (int) h;
                    }
                }
                double fps = strtod(a["FRAME-RATE"].c_str(), nullptr);
                v.fps = fps > 0 && fps < 1000 ? fps : 0;
                v.codecs = lower(a["CODECS"]);
                v.range = a["VIDEO-RANGE"];
                if (v.bandwidth > 0) {
                    out.variants.push_back(std::move(v));
                }
            } else if (line.compare(0, MEDIA.size(), MEDIA) == 0) {
                std::map<std::string, std::string> a = attributes(line.substr(MEDIA.size()));
                if (a["TYPE"] == "AUDIO") {
                    addOnce(out.audioLanguages, a["LANGUAGE"]);
                } else if (a["TYPE"] == "SUBTITLES") {
                    addOnce(out.subtitleLanguages, a["LANGUAGE"]);
                }
            }
        }
        return !out.variants.empty();
    }

    int variantFit(const HlsVariant &v) {
        // the long side: a portrait or an ultra-wide picture counts by its size, not by its height
        if (v.width > 1920 || v.height > 1088) {
            return 0;
        }
        // NG21: HDR10 / HLG up to 1080p plays since NG20 (colours converted on the graphics processor; software HEVC
        // 10-bit: 56 pictures/s on the console), at film and TV rates up to 30 a second
        const bool hdr = v.range == "PQ" || v.range == "HLG";
        if (hdr && v.fps > 30.5) {
            return 0;
        }
        if (v.codecs.empty()) {
            return 1;
        }
        // RFC 6381: avc1.PPCCLL; profiles 6E / 7A / F4 (High 10, 4:2:2, 4:4:4) are not 8-bit 4:2:0
        size_t avc = v.codecs.find("avc1.");
        if (avc == std::string::npos) {
            avc = v.codecs.find("avc3.");
        }
        if (avc != std::string::npos) {
            std::string profile = v.codecs.substr(avc + 5, 2);
            return profile == "6e" || profile == "7a" || profile == "f4" ? 0 : 2;
        }
        if (has(v.codecs, "av01") || has(v.codecs, "dvh1") || has(v.codecs, "dvhe")) {
            return 0;   // AV1, Dolby Vision
        }
        if ((has(v.codecs, "hvc1.2") || has(v.codecs, "hev1.2")) && v.fps > 30.5) {
            return 0;   // HEVC Main 10 above 30 a second: beyond software decoding here
        }
        if (hdr) {
            return 1;
        }
        bool video = has(v.codecs, "hvc1") || has(v.codecs, "hev1") || has(v.codecs, "vp09") || has(v.codecs, "mp4v");
        return video || v.width > 0 ? 1 : 0;   // only audio codecs: an audio-only variant
    }

    int bestVariant(const HlsMaster &master, double limitMbps) {
        int best = -1;
        int bestFit = 0;
        bool bestInside = false;
        for (size_t i = 0; i < master.variants.size(); i++) {
            const HlsVariant &v = master.variants[i];
            int fit = variantFit(v);
            if (fit == 0) {
                continue;
            }
            bool inside = limitMbps <= 0 || (double) v.bandwidth <= limitMbps * 1e6;
            bool better = best < 0 || fit > bestFit
                          || (fit == bestFit && inside != bestInside && inside)
                          || (fit == bestFit && inside == bestInside
                              && (inside ? v.bandwidth > master.variants[(size_t) best].bandwidth
                                         : v.bandwidth < master.variants[(size_t) best].bandwidth));
            if (better) {
                best = (int) i;
                bestFit = fit;
                bestInside = inside;
            }
        }
        return best;
    }

    int64_t variantLimit(const HlsMaster &master, double limitMbps) {
        int best = bestVariant(master, limitMbps);
        return best < 0 ? 0 : master.variants[(size_t) best].bandwidth;
    }

    bool looksLikeHls(const std::string &url) {
        std::string path = lower(url.substr(0, url.find_first_of("?#")));
        return path.size() > 5 && path.compare(path.size() - 5, 5, ".m3u8") == 0;
    }

    Check checkOf(long status, const std::string &contentType, int64_t totalSize, const std::string &body) {
        Check c;
        if (status == 401 || status == 403) {
            c.state = Check::State::Refused;
            return c;
        }
        if (status == 404 || status == 410) {
            c.state = Check::State::Gone;
            return c;
        }
        if (status != 200 && status != 206) {
            return c;
        }
        std::string type = lower(contentType);
        bool playlist = body.compare(0, 7, "#EXTM3U") == 0 || body.compare(0, 10, "\xEF\xBB\xBF#EXTM3U") == 0;
        if (!playlist && (has(type, "text/html") || has(type, "application/json"))) {
            return c;   // a page or an error message answered with 200: nothing is known about the stream
        }
        c.state = Check::State::Available;
        c.hls = playlist;
        if (playlist) {
            parseHls(body, c.master);
        } else {
            c.size = totalSize;
        }
        return c;
    }
}
