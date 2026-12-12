#include "magnet.h"

#include "../core/url.h"

#include <algorithm>

namespace torrent {

    namespace {
        int hexValue(char c) {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F') {
                return c - 'A' + 10;
            }
            return -1;
        }

        bool allHex(const std::string &s) {
            for (char c: s) {
                if (hexValue(c) < 0) {
                    return false;
                }
            }
            return true;
        }

        std::string lowerHex(const std::string &s) {
            std::string out = s;
            for (char &c: out) {
                if (c >= 'A' && c <= 'F') {
                    c = (char) (c - 'A' + 'a');
                }
            }
            return out;
        }

        // RFC 4648 base32 (A-Z, 2-7), 32 characters = 20 bytes
        bool base32ToHex(const std::string &s, std::string &hex) {
            static const char *HEX = "0123456789abcdef";
            if (s.size() != 32) {
                return false;
            }
            std::string bytes;
            unsigned buffer = 0;
            int bits = 0;
            for (char c: s) {
                int v;
                if (c >= 'A' && c <= 'Z') {
                    v = c - 'A';
                } else if (c >= 'a' && c <= 'z') {
                    v = c - 'a';
                } else if (c >= '2' && c <= '7') {
                    v = c - '2' + 26;
                } else {
                    return false;
                }
                buffer = (buffer << 5) | (unsigned) v;
                bits += 5;
                if (bits >= 8) {
                    bits -= 8;
                    bytes += (char) ((buffer >> bits) & 0xff);
                }
            }
            if (bytes.size() != 20) {
                return false;
            }
            hex.clear();
            for (unsigned char b: bytes) {
                hex += HEX[b >> 4];
                hex += HEX[b & 15];
            }
            return true;
        }

        bool startsWithNoCase(const std::string &s, const char *prefix) {
            size_t n = std::char_traits<char>::length(prefix);
            if (s.size() < n) {
                return false;
            }
            for (size_t i = 0; i < n; i++) {
                char a = s[i];
                if (a >= 'A' && a <= 'Z') {
                    a = (char) (a - 'A' + 'a');
                }
                if (a != prefix[i]) {
                    return false;
                }
            }
            return true;
        }
    }

    std::string percentDecode(const std::string &s) {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size(); i++) {
            char c = s[i];
            if (c == '+') {
                out += ' ';
            } else if (c == '%' && i + 2 < s.size() && hexValue(s[i + 1]) >= 0 && hexValue(s[i + 2]) >= 0) {
                out += (char) (hexValue(s[i + 1]) * 16 + hexValue(s[i + 2]));
                i += 2;
            } else {
                out += c;
            }
        }
        return out;
    }

    bool parseInfoHash(const std::string &text, std::string &hex) {
        std::string t = url::trim(text);
        if (t.size() == 40 && allHex(t)) {
            hex = lowerHex(t);
            return true;
        }
        return base32ToHex(t, hex);
    }

    bool parseInfoHashV2(const std::string &text, std::string &hex) {
        std::string t = url::trim(text);
        if (t.size() == 68 && allHex(t) && t.compare(0, 4, "1220") == 0) {
            hex = lowerHex(t.substr(4));
            return true;
        }
        return false;
    }

    bool trackerAllowed(const std::string &u) {
        if (u.empty() || u.size() > MAX_TRACKER_LENGTH) {
            return false;
        }
        for (unsigned char c: u) {
            if (c <= ' ' || c == 0x7f) {
                return false;
            }
        }
        size_t schemeEnd;
        if (startsWithNoCase(u, "udp://")) {
            schemeEnd = 6;
        } else if (startsWithNoCase(u, "http://")) {
            schemeEnd = 7;
        } else if (startsWithNoCase(u, "https://")) {
            schemeEnd = 8;
        } else {
            return false;
        }
        return schemeEnd < u.size() && u[schemeEnd] != '/' && u[schemeEnd] != ':';
    }

    void addTracker(Ref &ref, const std::string &u) {
        if (!trackerAllowed(u) || ref.trackers.size() >= MAX_TRACKERS) {
            return;
        }
        for (const auto &t: ref.trackers) {
            if (t == u) {
                return;
            }
        }
        ref.trackers.push_back(u);
    }

    bool peerAllowed(const std::string &peer) {
        if (peer.empty() || peer.size() > 80) {
            return false;
        }
        for (char c: peer) {
            // an endpoint's characters only (libtorrent reads x.pe without decoding it)
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == ':'
                  || c == '-' || c == '[' || c == ']')) {
                return false;
            }
        }
        size_t colon = peer.rfind(':');
        if (colon == std::string::npos || colon == 0 || colon + 1 >= peer.size() || colon + 6 < peer.size()) {
            return false;
        }
        std::string host = peer.substr(0, colon);
        if (host[0] == '[' ? host.size() < 3 || host.back() != ']' : host.find(':') != std::string::npos) {
            return false;
        }
        long port = 0;
        for (size_t i = colon + 1; i < peer.size(); i++) {
            if (peer[i] < '0' || peer[i] > '9') {
                return false;
            }
            port = port * 10 + (peer[i] - '0');
        }
        return port >= 1 && port <= 65535;
    }

    bool isMagnet(const std::string &address) {
        return startsWithNoCase(address, "magnet:?");
    }

    bool parseMagnet(const std::string &uri, Ref &out) {
        if (!isMagnet(uri)) {
            return false;
        }
        Ref r;
        std::string query = uri.substr(8);
        size_t start = 0;
        while (start <= query.size()) {
            size_t end = query.find('&', start);
            if (end == std::string::npos) {
                end = query.size();
            }
            std::string part = query.substr(start, end - start);
            start = end + 1;
            size_t eq = part.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            std::string key = url::lower(part.substr(0, eq));
            std::string value = percentDecode(part.substr(eq + 1));
            // "xt.1", "tr.2" ...: numbered forms of the same keys
            size_t dot = key.find('.');
            if (dot != std::string::npos && key.compare(0, 2, "x.") != 0) {
                key = key.substr(0, dot);
            }
            if (key == "xt") {
                std::string hex;
                if (startsWithNoCase(value, "urn:btih:") && r.infoHash.empty() && parseInfoHash(value.substr(9), hex)) {
                    r.infoHash = hex;
                } else if (startsWithNoCase(value, "urn:btmh:") && r.infoHashV2.empty()
                           && parseInfoHashV2(value.substr(9), hex)) {
                    r.infoHashV2 = hex;
                }
            } else if (key == "dn" && r.name.empty()) {
                r.name = value.substr(0, 300);
            } else if (key == "tr") {
                addTracker(r, value);
            } else if (key == "x.pe") {
                if (peerAllowed(value) && r.peers.size() < MAX_PEERS
                    && std::find(r.peers.begin(), r.peers.end(), value) == r.peers.end()) {
                    r.peers.push_back(value);
                }
            } else if (key == "so" && r.fileIdx < 0) {
                // BEP 53: "0,2,4-7": the first index named is the file
                size_t i = 0;
                long n = 0;
                bool digits = false;
                while (i < value.size() && value[i] >= '0' && value[i] <= '9' && n < 1000000) {
                    n = n * 10 + (value[i] - '0');
                    digits = true;
                    i++;
                }
                if (digits) {
                    r.fileIdx = (int) n;
                }
            }
        }
        if (!r.valid()) {
            return false;
        }
        out = std::move(r);
        return true;
    }

    void addStremioSources(Ref &ref, const std::vector<std::string> &sources) {
        for (const auto &s: sources) {
            if (startsWithNoCase(s, "tracker:")) {
                addTracker(ref, url::trim(s.substr(8)));
            }
            // "dht:<hash>": DHT is used whenever the torrent allows it (never for a private one)
        }
    }

    std::string canonicalMagnet(const Ref &ref, bool withTrackers) {
        if (!ref.valid()) {
            return "";
        }
        std::string out = "magnet:?";
        bool first = true;
        auto add = [&out, &first](const std::string &key, const std::string &value) {
            out += (first ? "" : "&") + key + "=" + value;
            first = false;
        };
        if (!ref.infoHash.empty()) {
            add("xt", "urn:btih:" + ref.infoHash);
        }
        if (!ref.infoHashV2.empty()) {
            add("xt", "urn:btmh:1220" + ref.infoHashV2);
        }
        if (ref.fileIdx >= 0) {
            add("so", std::to_string(ref.fileIdx));
        }
        for (size_t i = 0; withTrackers && i < ref.trackers.size(); i++) {
            add("tr", url::encode(ref.trackers[i]));
        }
        for (size_t i = 0; withTrackers && i < ref.peers.size(); i++) {
            add("x.pe", ref.peers[i]);   // as it is: libtorrent does not decode x.pe (peerAllowed: no '&', '%')
        }
        return out;
    }

    std::string torrentKey(const Ref &ref) {
        return !ref.infoHash.empty() ? ref.infoHash : ref.infoHashV2;
    }

    std::string key(const Ref &ref) {
        return torrentKey(ref) + "/" + std::to_string(ref.fileIdx);
    }
}
