// MD5 and SHA-256 digests as upper-case hex (Stalker / MAG portal device identifiers derived from the MAC).
// Not used for anything security related.

#ifndef PS4IPTV_CORE_HASH_H
#define PS4IPTV_CORE_HASH_H

#include <cstddef>
#include <cstdint>
#include <string>

namespace hash {

    std::string md5Hex(const std::string &data);

    std::string sha256Hex(const std::string &data);

    // NG27: the OpenSubtitles movie hash ("moviehash", Stremio behaviorHints.videoHash): the file's size plus the
    // 64-bit little-endian words of its first and last 64 KiB, as 16 lower-case hex digits. `head` / `tail`: those
    // bytes (a file under 64 KiB: the whole file as both); "" when they do not have that size.
    constexpr size_t OSDB_CHUNK = 65536;
    std::string openSubtitlesHash(int64_t fileSize, const std::string &head, const std::string &tail);

    // NG18-FIX3: SHA-256 over data that comes in parts (a file read in chunks: no copy of it in memory)
    class Sha256 {
    public:
        Sha256();
        void update(const void *data, size_t n);
        std::string hex();   // upper-case hex, as sha256Hex(); once, at the end
    private:
        uint32_t h[8];
        uint8_t block[64]{};
        size_t used = 0;
        uint64_t total = 0;
    };
}

#endif // PS4IPTV_CORE_HASH_H
