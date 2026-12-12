// Download queue and engine (host-testable: the transport, clocks and free-space query are injected).
//
// - one media transfer at a time, on one dedicated worker thread (startWorker), in queue order; the UI
//   thread only changes states and reads snapshots
// - a transfer writes temp/<file>.part; resume requests "Range: bytes=<part size>-" (+ If-Range) and the
//   response is checked by dl::planResponse: 206 at the offset is appended, a 200 is never appended (small
//   partials restart from 0, large ones wait for the user's confirmation), 416 for a complete file finishes it
// - media bytes go straight from each libcurl callback to write() on the .part file (no stdio buffer, no
//   flush per callback). The file is fsynced every syncEvery bytes or syncInterval seconds (whichever comes
//   first, only while data arrives) and that size is recorded (durableBytes) in the manifest: after a crash
//   the partial is cut back to it, so a resumed file never contains bytes that were not on the disk
// - complete: the size is checked against Content-Length / Content-Range, then the file is renamed into
//   movies/ or episodes/; only then is it Completed
// - network errors -> Waiting for network with bounded exponential backoff (when Retry downloads is on);
//   HTTP 403 / 5xx are retried a few times; 401 / 404 fail at once
// - free space is checked before a transfer (when the size is known), when the size becomes known, and every
//   SPACE_CHECK_EVERY bytes while writing; the safety margin is never used up
// - playback started: the active transfer is stopped and resumes (from the same byte) when playback ends
// - the manifest is written atomically after every state change and with each durable flush (never per
//   callback or progress update); credentials only live in memory (setProfiles) and the URL is built when a
//   transfer starts
// - no bandwidth cap: one connection at the speed the network and provider allow. The socket receive buffer
//   is enlarged (receiveBuffer): with the system default a single TCP connection is limited to
//   window / round-trip time, far below the line speed
// - transferStats(): measurements of the current / last transfer (Settings > Diagnostics), logged at its end

#ifndef PS4IPTV_DOWNLOADS_DOWNLOAD_MANAGER_H
#define PS4IPTV_DOWNLOADS_DOWNLOAD_MANAGER_H

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "download_model.h"
#include "transport.h"

namespace dl {

    // what the engine needs from a profile (in memory only, never written by the download manager)
    struct Credentials {
        std::string profileId;
        std::string name;
        std::string server;
        std::string username;
        std::string password;
    };

    // NG27: a torrent download's transfer (the app's torrent engine, injected: this module stays free of it). It runs
    // on the worker thread until the file is complete, `cancel` is set (pause, playback, cancel, exit) or it gives up;
    // complete, it leaves the finished file at partPath (renamed out of the torrent's folder, which is then removed).
    struct TorrentJob {
        Item item;
        std::string partPath;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::function<void(int64_t done, int64_t total, double bytesPerSecond)> progress;
    };

    struct TorrentResult {
        enum class End {
            Completed,
            Stopped,    // cancel was set: what was downloaded stays in the torrent's folder (resumed later)
            Retry,      // problem: NoPeers / Network / NoSpace (later, with backoff)
            Fail        // problem: TorrentInvalid / Storage / NoSpace
        };
        End end = End::Fail;
        Problem problem = Problem::None;
        int64_t done = 0;      // bytes of the file there
        int64_t total = -1;    // the file's size (-1 before the torrent's details are known)
    };

    struct ManagerConfig {
        std::string root;                                   // the downloads directory ("<data>/downloads/")
        Transport *transport = nullptr;
        std::function<double()> clock;                      // monotonic seconds
        std::function<int64_t()> wallClock;                 // unix time (createdAt / completedAt)
        std::function<int64_t(const std::string &)> freeSpace;   // bytes free at a path, -1 unknown
        // authenticated URL of a movie / episode (built only when its transfer starts)
        std::function<std::string(const Credentials &, Kind, const std::string &id, const std::string &ext)> buildUrl;
        RetryPolicy retry;
        int64_t syncEvery = 32ll * 1024 * 1024;
        double syncInterval = 15;                           // seconds: flush at least this often while data arrives
        int64_t spaceCheckEvery = 64ll * 1024 * 1024;
        int receiveBuffer = 1024 * 1024;                    // socket SO_RCVBUF per transfer (0 = system default)
        long transferBuffer = 256 * 1024;                   // libcurl CURLOPT_BUFFERSIZE
        bool probeLargeFiles = false;                       // PS4: check the >4 GiB support once
        // NG27: torrent downloads (Item::torrent); without these they fail (Storage)
        std::function<TorrentResult(const TorrentJob &)> torrentTransfer;
        std::function<void(const Item &)> torrentDiscard;   // cancelled / deleted: its torrent folder goes
    };

    struct Totals {
        int completed = 0;
        int active = 0;           // queued, downloading, waiting, paused, failed
        int64_t completedBytes = 0;
        int64_t partialBytes = 0;
    };

    // live numbers of the item being transferred
    struct LiveProgress {
        std::string key;
        int64_t bytes = 0;
        int64_t total = -1;
        double speed = 0;         // bytes/s (smoothed)
        double eta = -1;          // seconds (-1 unknown)
    };

    class DownloadManager {
    public:
        explicit DownloadManager(ManagerConfig config);

        ~DownloadManager();

        // Reads the manifest, recovers interrupted transfers (autoResume: they are queued again, else
        // paused), cuts partials back to their durable size, removes orphan .part files.
        bool load(bool autoResume, std::string *warning);

        void startWorker();

        void stopWorker();

        // one scheduling iteration on the calling thread (the worker loop; unit tests call it directly).
        // Returns true when it started a transfer or changed an item.
        bool step();

        // ------------------------------------------------------------------ settings / environment
        void setAutoRetry(bool enabled);

        void setProfiles(const std::vector<Credentials> &profiles);

        // video playback started / ended: the active transfer pauses meanwhile (stability first)
        void setPlaybackActive(bool active);

        bool playbackActive() const;

        // ------------------------------------------------------------------ queries (any thread)
        std::vector<Item> items() const;

        bool get(const std::string &key, Item &out) const;

        // the completed download of a movie / episode, if any
        bool findCompleted(const std::string &profileId, Kind kind, const std::string &contentId, Item &out) const;

        // a download in any state
        bool find(const std::string &profileId, Kind kind, const std::string &contentId, Item &out) const;

        bool hasCompletedEpisodes(const std::string &profileId, const std::string &seriesId) const;

        LiveProgress live() const;

        // measurements of the transfer in progress, or of the last one (title empty: none yet)
        TransferStats transferStats() const;

        Totals totals() const;

        int64_t freeBytes() const;

        // changes whenever an item or the live progress changes
        unsigned generation() const { return gen.load(); }

        std::string completedPath(const Item &item) const;

        std::string partPath(const Item &item) const;

        const std::string &root() const { return cfg.root; }

        // ------------------------------------------------------------------ actions (UI thread)
        enum class Enqueue {
            Added,
            Exists,         // already queued / downloading / paused (unchanged)
            Resumed,        // was failed or paused: queued again
            Completed,      // already downloaded
            NoProfile,
            NoSpace
        };

        // item: kind, profileId, contentId, title, extension, poster, series fields. The rest is filled in.
        Enqueue enqueue(Item item);

        void pause(const std::string &key);

        // Paused / Failed / Waiting -> Queued (attempts reset)
        void resume(const std::string &key);

        // the server cannot resume: discard the partial and download again from 0
        void confirmRestart(const std::string &key);

        // stops the transfer, deletes the partial file and forgets the item (never touches progress /
        // favorites / history). A download that is completed, or completes before the transfer could stop, is kept:
        // only remove() deletes finished media.
        void cancel(const std::string &key);

        // The same for several downloads: one step under the lock (nothing of the selection starts in between) and
        // one manifest write. What changed meanwhile is respected: each item's state now decides, not the state it
        // had when it was selected. Keys that are gone are ignored.
        struct Batch {
            int changed = 0;
            int completed = 0;        // finished meanwhile (or before): left alone
            int restartNeeded = 0;    // resumeAll: would have to start from 0, the user decides per item
        };

        Batch cancelAll(const std::vector<std::string> &keys);

        Batch pauseAll(const std::vector<std::string> &keys);    // queued, downloading and waiting ones

        Batch resumeAll(const std::vector<std::string> &keys);   // paused, failed and waiting ones are queued again

        // deletes a download in any state: media file, partial file and manifest entry
        bool remove(const std::string &key, std::string *error = nullptr);

        int removeAllCompleted();

        int removePartials();

        // app exit: the active transfer stops where it is (saved as interrupted, resumed next start)
        void shutdown();

    private:
        // why the active transfer is asked to stop, weakest first: a later, weaker request never replaces a stronger
        // one that is still waiting for the transfer to stop (a video starting must not undo a cancel or a pause)
        enum class StopReason {
            None,
            Suspend,      // a video plays: queued again
            Shutdown,     // app exit: recovered at the next start
            Pause,
            Cancel,       // forgotten, unless it completed first
            Remove        // deleted even if it completed first
        };

        void requestStopLocked(StopReason reason);

        bool resumeLocked(Item &item);   // false: nothing to resume (or only with the user's confirmation)

        struct Active;

        Item *findLocked(const std::string &key);

        const Item *findLocked(const std::string &key) const;

        void persist();

        void touch();

        void runTransfer(Item work, const Credentials &creds);

        bool pickNext(Item &work, Credentials &creds);

        void deleteFiles(const Item &item, bool media);

        static void *threadMain(void *self);

        void workerLoop();

        ManagerConfig cfg;
        mutable std::mutex m;
        std::mutex saveMutex;
        std::condition_variable cv;
        std::vector<Item> list;
        std::vector<Credentials> creds;
        bool autoRetry = true;
        bool suspended = false;
        bool stopping = false;
        int64_t nextOrder = 1;
        int largeFiles = 0;                 // 0 unknown, 1 supported, -1 not supported
        // the transfer in progress
        std::string activeKey;
        StopReason stopReason = StopReason::None;
        std::shared_ptr<std::atomic<bool>> activeCancel;
        LiveProgress liveProgress;
        TransferStats lastStats;
        std::atomic<int> manifestWrites{0};
        std::atomic<unsigned> gen{1};
        void *thread = nullptr;
    };
}

#endif // PS4IPTV_DOWNLOADS_DOWNLOAD_MANAGER_H
