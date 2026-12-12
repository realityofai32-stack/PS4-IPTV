// What identifies a torrent to play (host-testable, no engine code): the info-hash, the file in it, where to find
// peers. Read from magnet links (BEP 9 / BEP 53) and from Stremio streams ({infoHash, fileIdx, sources}).
//
// A torrent source is carried through the app as an address of its own, its canonical magnet link without trackers
// (canonicalMagnet(ref, false)): "magnet:?xt=urn:btih:<40 hex>&so=<file>". Two add-ons naming the same file of the
// same torrent give the same address, so the source lists keep it once and "tried" / "playing" work as for any
// address; their tracker lists travel with the source (sources::StreamOption::trackers) and are joined.
//
// Private torrents (BEP 27) are respected by the engine itself (no DHT / PEX for them); nothing here adds trackers
// that the source did not name.

#ifndef PS4IPTV_TORRENT_MAGNET_H
#define PS4IPTV_TORRENT_MAGNET_H

#include <string>
#include <vector>

namespace torrent {

    constexpr size_t MAX_TRACKERS = 40;          // kept per torrent (Torrentio sends ~25)
    constexpr size_t MAX_TRACKER_LENGTH = 300;

    struct Ref {
        std::string infoHash;                    // v1 (btih): 40 lower-case hex digits; "" when only a v2 hash is known
        std::string infoHashV2;                  // v2 (btmh, BEP 52): 64 lower-case hex digits; "" when none
        int fileIdx = -1;                        // the file to play (the source's index); -1 = choose one
        std::vector<std::string> trackers;       // http(s):// and udp:// announce addresses, in the source's order
        std::vector<std::string> peers;          // x.pe= "host:port" / "[v6]:port" (BEP 9): peers to ask directly
        std::string name;                        // dn= / the source's title (shown while the details load)
        std::string filename;                    // behaviorHints.filename: helps finding the file

        bool valid() const { return !infoHash.empty() || !infoHashV2.empty(); }
    };

    // "0123...abcd" (40 hex digits, any case) or the 32-character base32 form -> 40 lower-case hex digits; false
    // when it is neither
    bool parseInfoHash(const std::string &text, std::string &hex);

    // "1220" + 64 hex digits (a multihash of SHA-256, BEP 52's btmh) -> 64 lower-case hex digits
    bool parseInfoHashV2(const std::string &text, std::string &hex);

    // an announce address worth giving the engine: http, https or udp, a host, no spaces or control characters
    bool trackerAllowed(const std::string &url);

    // adds an allowed tracker once (MAX_TRACKERS at most)
    void addTracker(Ref &ref, const std::string &url);

    constexpr size_t MAX_PEERS = 20;

    // "host:port" / "[v6 address]:port" with a port 1..65535, only the characters of an address. The engine
    // (libtorrent) connects to IP addresses only: a peer given by host name is kept but not used.
    bool peerAllowed(const std::string &peer);

    // magnet:?xt=urn:btih:...&dn=...&tr=...&x.pe=host:port&so=N ("so" = BEP 53's select-only: its first index is the file). Hashes
    // in hex or base32, xt=urn:btmh:1220... (v2), percent-encoding and '+' for spaces. false: not a magnet link or no
    // hash in it.
    bool parseMagnet(const std::string &uri, Ref &out);

    bool isMagnet(const std::string &address);

    // Stremio's "sources" entries: "tracker:udp://host:port/announce" adds a tracker, "dht:<hash>" says DHT may be
    // used (it is used anyway when the torrent allows it), anything else is ignored
    void addStremioSources(Ref &ref, const std::vector<std::string> &sources);

    // the address a torrent source is known by in the app (see the top of this file), with its trackers (tr=) only
    // when asked. Empty when !ref.valid().
    std::string canonicalMagnet(const Ref &ref, bool withTrackers = false);

    // the identity of a torrent's file: "<hash>/<fileIdx>" (v1 hash, else the v2 hash)
    std::string key(const Ref &ref);

    // the identity of the torrent alone: the v1 hash, else the v2 hash
    std::string torrentKey(const Ref &ref);

    // %XX and '+' decoded (invalid escapes are kept as they are)
    std::string percentDecode(const std::string &s);
}

#endif // PS4IPTV_TORRENT_MAGNET_H
