// The BitTorrent engine (libtorrent-rasterbar 2.0.16, docs/ng27/TORRENT-ENGINE.md) behind an interface of the app's
// own: nothing outside engine.cpp includes libtorrent (its header-only Asio code has to be compiled with the console's
// network constants, scripts/libtorrent-ps4/ps4_net_compat.h).
//
// Life of a torrent stream:
//   open()        adds the torrent (from the cache's resume data when it was played before: no new check, no
//                 metadata wait), returns a Stream at once; the engine starts only on the first open()
//   preparing     metadata from peers (magnet links), the file chosen (file_pick.h), the start and the file's ends
//                 asked for with deadlines (stream_plan.h); Stream::progress() says how far
//   ready         the start is there: the player opens "v7t://<id>" (mpv_bridge.h) and reads with Stream::read(),
//                 which waits for missing pieces; every read moves the deadline window
//   close()       stops the torrent (no more uploading unless the user chose to keep sharing), keeps what was
//                 downloaded in the cache (resume data written), within the cache's size limit (cache.h)
//
// Everything is thread-safe. read() blocks (it is called on mpv's reading thread) and returns when the data is there,
// when the stream is closed or its cancel flag set, or on an error.

#ifndef PS4IPTV_TORRENT_ENGINE_H
#define PS4IPTV_TORRENT_ENGINE_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "file_pick.h"
#include "magnet.h"

namespace torrent {

    struct EngineConfig {
        std::string root;                       // the engine's folder ("<data>/torrents/"): cache, resume data, DHT state
        int64_t cacheLimitBytes = 8ll << 30;    // what played torrents may keep (oldest removed first)
        int64_t keepFreeBytes = 2ll << 30;      // never fill the drive below this
        int uploadLimitKiB = 128;               // while watching; 0 = no limit
        int downloadLimitKiB = 0;               // 0 = no limit
        int maxConnections = 60;
        bool dht = true;                        // never used for private torrents (BEP 27)
        bool keepSharing = false;               // false: a torrent stops uploading when it is closed
        std::string userAgent;                  // to trackers ("V7 Player/1.0.0")
        // tests: peers given in magnet links (x.pe) only; no DHT bootstrap, no LSD
        bool isolated = false;
        int listenPort = 0;                     // 0: one the system chooses
        bool debug = false;                     // every libtorrent message in the log (tests, engineering builds)
    };

    enum class Phase {
        Starting,      // added, nothing known yet
        Metadata,      // asking peers for the torrent's details (magnet link)
        Checking,      // checking what the cache already has
        Buffering,     // downloading the start
        Ready,         // the start is there (playing, or ready to)
        Failed
    };

    enum class Error {
        None,
        NoVideo,            // nothing in the torrent can play
        EpisodeMissing,     // the episode is not in this torrent
        DiskFull,           // the cache cannot hold more
        Storage,            // the cache could not be written / read
        BadTorrent,         // invalid metadata
        Engine,             // the engine could not start (network)
        Closed
    };

    struct Progress {
        Phase phase = Phase::Starting;
        Error error = Error::None;
        std::string detail;            // for the log: libtorrent's message (never shown as it is)
        std::string name;              // the torrent's name ("" until the metadata)
        std::string fileName;          // the chosen file ("" until the metadata)
        int fileIndex = -1;
        int64_t fileSize = 0;
        int64_t fileDone = 0;          // bytes of the file there
        double startReady = 0;         // 0..1: the start (or the position last read) before playback can go on
        int peers = 0;                 // connected
        int seeds = 0;                 // connected peers that have everything
        int swarmSeeds = -1;           // what the trackers said (-1 = not known)
        int swarmPeers = -1;
        int64_t downBps = 0;
        int64_t upBps = 0;
        int64_t uploaded = 0;          // this session, in bytes
        int64_t downloaded = 0;
        bool isPrivate = false;
        double secondsWithoutPeers = 0;
        bool backgroundHeld = false;   // NG27-FIX1: the rest of the file waits while the player does (engine.cpp)
        int64_t readyMissing = -1;     // NG28: bytes of whole pieces still missing before Ready (-1: not known yet)
    };

    // NG27: how a torrent is opened. The default: a stream in the engine's cache (oldest played removed first).
    // A download (downloads/download_manager.h): its own folder outside the cache (never evicted) and the whole file,
    // whatever the cache limit, as long as the drive keeps its reserve.
    struct OpenOptions {
        std::string root;          // "" = the engine's cache; else <root>/<hash>/{resume.dat, data/} (torrent/cache.h)
        bool wholeFile = false;    // every piece of the chosen file, not only what playback asks for
    };

    class Engine;

    class Stream {
    public:
        virtual ~Stream() = default;

        virtual Progress progress() const = 0;

        // the identity of the stream: "v7t://<id>" is what the player opens
        virtual int id() const = 0;

        // the file's size (-1 until it is known)
        virtual int64_t size() const = 0;

        // up to n bytes from `pos`: waits for the pieces. Returns the bytes read, 0 at the end of the file, -1 when
        // closed / cancelled, -2 on an error (progress().error).
        virtual int64_t read(int64_t pos, char *buf, int64_t n, const std::atomic<bool> *cancel) = 0;

        // the film's average bitrate (bytes a second) once known: the deadline window grows with it
        virtual void setBytesPerSecond(double bps) = 0;

        // where playback will start / jumped to (file position): its pieces come first, before any read
        virtual void prefetch(int64_t pos) = 0;

        // the subtitle files that came with the video and are complete: absolute paths (the player adds them)
        virtual std::vector<std::string> subtitleFiles() const = 0;

        // the chosen file on the drive ("" until the metadata); complete when progress().fileDone == fileSize
        virtual std::string filePath() const = 0;

        // stops the torrent; reads return -1
        virtual void close() = 0;
    };

    class Engine {
    public:
        explicit Engine(EngineConfig config);

        ~Engine();

        Engine(const Engine &) = delete;

        Engine &operator=(const Engine &) = delete;

        // a stream of `want`'s file in the torrent `ref` (see the top of this file); nullptr only when the engine
        // cannot start (error says why)
        std::shared_ptr<Stream> open(const Ref &ref, const Want &want, std::string &error,
                                     const OpenOptions &options = OpenOptions());

        // NG27: a finished download: the torrent leaves the session at once (no resume data, no more sharing) and its
        // folder under `root` is deleted, except what the caller moved out of it before
        void discard(const Ref &ref, const std::string &root);

        // the stream with this id while it is open (the player's "v7t://<id>")
        std::shared_ptr<Stream> find(int id);

        // new limits (upload, download, connections, DHT, sharing); the cache limit applies at the next open
        void configure(const EngineConfig &config);

        EngineConfig config() const;

        // bytes the cache holds (all torrents, open or not) and removes the closed ones
        int64_t cacheBytes() const;

        void clearCache();

        // closes every stream and stops the engine (waits a few seconds at most for trackers / resume data)
        void shutdown();

        bool running() const;

        struct Impl;

    private:
        std::shared_ptr<Impl> impl;   // streams keep a weak reference
    };
}

#endif // PS4IPTV_TORRENT_ENGINE_H
