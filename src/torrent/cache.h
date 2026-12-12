// What played torrents leave on the drive (host-testable, POSIX file calls only). Each torrent has a folder of its
// own below the engine's root, named after its info-hash:
//
//   <root>/<40 or 64 hex digits>/resume.dat   libtorrent's resume data (pieces there, the torrent's metadata)
//   <root>/<hash>/used                        when it was last played (its time), written by touch()
//   <root>/<hash>/data/...                    the torrent's files (only the pieces that were downloaded: sparse)
//
// The cache has a size limit: before a torrent opens, the folders played longest ago are removed until the others
// and the new one fit (evictionOrder). A folder in use is never removed. Sizes count the blocks a file really takes
// (st_blocks), not its length: a 20 GB film of which 2 GB were watched takes about 2 GB.
//
// Nothing outside the root is ever touched: removeTree() refuses any other path, does not follow symbolic links and
// only removes folders whose names are hashes.

#ifndef PS4IPTV_TORRENT_CACHE_H
#define PS4IPTV_TORRENT_CACHE_H

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace torrent {
    namespace cache {

        struct Entry {
            std::string key;        // the folder's name (the info-hash)
            int64_t bytes = 0;
            int64_t lastUsed = 0;   // seconds (the "used" file's time; the folder's when there is none)
        };

        // 40 or 64 lower-case hex digits
        bool isKey(const std::string &name);

        // "<root>/<key>" (root with or without a trailing '/'); "" when key is not a hash
        std::string dirFor(const std::string &root, const std::string &key);

        // "<root>/<key>/data"
        std::string dataDir(const std::string &root, const std::string &key);

        std::string resumeFile(const std::string &root, const std::string &key);

        // every torrent folder below root with its size
        std::vector<Entry> list(const std::string &root);

        // bytes the files below `path` take (not following links)
        int64_t treeBytes(const std::string &path);

        // marks the folder as used now
        void touch(const std::string &root, const std::string &key);

        // removes "<root>/<key>" and everything in it; false when key is not a hash, the folder is not there or
        // something could not be removed
        bool removeTree(const std::string &root, const std::string &key);

        // The folders to remove, oldest first, so that what stays plus `need` bytes fit in `limit`. `keep`: folders
        // in use (never removed). Returns as many as it takes; when even removing all of them is not enough, all of
        // them (the caller then checks the space itself).
        std::vector<std::string> evictionOrder(const std::vector<Entry> &entries, int64_t limit, int64_t need,
                                               const std::set<std::string> &keep);
    }
}

#endif // PS4IPTV_TORRENT_CACHE_H
