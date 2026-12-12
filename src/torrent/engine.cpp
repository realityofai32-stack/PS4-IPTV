// The libtorrent side of torrent/engine.h. Compiled like the library itself: ps4_net_compat.h forced in front and
// scripts/libtorrent-ps4/defines.txt (CMakeLists.txt, tests/torrent/build.sh).
//
// Threads: libtorrent's own (network, disk, hashing), the engine's alert pump (this file: alerts, progress, the
// deadline refresh, resume data) and the readers (mpv's stream thread calls Stream::read). Locks: Impl::m (the
// streams) before TStream::mu (one stream's state); TStream::fileMu only around the file read. libtorrent's handle
// calls are asynchronous (posted to its network thread) except status() / torrent_file(), which are only called on
// the pump thread or in open().
//
// Logs carry the first 8 digits of an info-hash, never tracker addresses (private trackers put the user's key in
// them), never file names.

#include "engine.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/error_code.hpp>
#include <libtorrent/fingerprint.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/posix_disk_io.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/write_resume_data.hpp>

#include "cache.h"
#include "stream_plan.h"
#include "../downloads/part_file.h"
#include "../platform/clock.h"
#include "../platform/fs.h"
#include "../platform/log.h"

namespace lt = libtorrent;

namespace torrent {

    namespace {
        const char *TAG = "torrent";
        const double RESUME_WAIT_SECONDS = 4;     // for resume data before a closed torrent is removed anyway
        const double SAVE_EVERY_SECONDS = 60;     // resume data of open torrents (a crash keeps most of the cache)

        std::string shortKey(const std::string &key) {
            return key.substr(0, 8);
        }

        int64_t nowMs() {
            return (int64_t) (clockx::monotonic() * 1000.0);
        }

        std::string withSlash(const std::string &dir) {
            return dir.empty() || dir.back() == '/' ? dir : dir + "/";
        }

        Error errorOf(const lt::error_code &ec) {
            if (ec == boost::system::errc::no_space_on_device || ec == boost::system::errc::file_too_large) {
                return Error::DiskFull;
            }
            return Error::Storage;
        }

        EngineConfig sane(EngineConfig c) {
            c.root = withSlash(c.root);
            c.cacheLimitBytes = std::max<int64_t>(64ll << 20, c.cacheLimitBytes);
            c.keepFreeBytes = std::max<int64_t>(64ll << 20, c.keepFreeBytes);
            c.uploadLimitKiB = std::max(0, c.uploadLimitKiB);
            c.downloadLimitKiB = std::max(0, c.downloadLimitKiB);
            c.maxConnections = std::max(8, std::min(c.maxConnections, 200));
            return c;
        }

        lt::settings_pack settingsFor(const EngineConfig &c) {
            lt::settings_pack p;
            lt::alert_category_t mask = lt::alert_category::error | lt::alert_category::status
                                        | lt::alert_category::storage | lt::alert_category::piece_progress;
            if (c.debug) {
                mask |= lt::alert_category::connect | lt::alert_category::peer | lt::alert_category::tracker
                        | lt::alert_category::dht | lt::alert_category::dht_operation | lt::alert_category::dht_log;
            }
            p.set_int(lt::settings_pack::alert_mask, mask);
            std::string port = std::to_string(c.listenPort);
            p.set_str(lt::settings_pack::listen_interfaces,
                      c.isolated ? "127.0.0.1:" + port : "0.0.0.0:" + port + ",[::]:" + port);
            p.set_bool(lt::settings_pack::enable_upnp, false);     // no route enumeration on the console
            p.set_bool(lt::settings_pack::enable_natpmp, false);
            p.set_bool(lt::settings_pack::enable_lsd, false);      // multicast on the home network: not needed
            p.set_bool(lt::settings_pack::enable_ip_notifier, false);
            p.set_bool(lt::settings_pack::enable_dht, c.dht && !c.isolated);
            p.set_str(lt::settings_pack::dht_bootstrap_nodes,
                      "dht.libtorrent.org:25401,router.bittorrent.com:6881,router.utorrent.com:6881,"
                      "dht.transmissionbt.com:6881");
            p.set_int(lt::settings_pack::connections_limit, c.maxConnections);
            p.set_int(lt::settings_pack::upload_rate_limit, c.uploadLimitKiB * 1024);
            p.set_int(lt::settings_pack::download_rate_limit, c.downloadLimitKiB * 1024);
            p.set_int(lt::settings_pack::aio_threads, 2);
            p.set_int(lt::settings_pack::hashing_threads, 1);
            p.set_int(lt::settings_pack::file_pool_size, 8);
            p.set_int(lt::settings_pack::stop_tracker_timeout, 1);
            p.set_bool(lt::settings_pack::announce_to_all_trackers, true);
            p.set_bool(lt::settings_pack::announce_to_all_tiers, true);
            // a torrent that plays is "finished" whenever nothing is wanted right now (before the file is chosen,
            // all deadline pieces there, no background download): libtorrent would then close its connections to
            // seeds and only reconnect a minute later - playback would stall at the next seek
            p.set_bool(lt::settings_pack::close_redundant_connections, false);
            p.set_str(lt::settings_pack::user_agent, c.userAgent.empty() ? "V7 Player" : c.userAgent);
            p.set_str(lt::settings_pack::peer_fingerprint, lt::generate_fingerprint("V7", 1, 0, 0));
            if (c.isolated) {
                p.set_bool(lt::settings_pack::allow_multiple_connections_per_ip, true);
            }
            return p;
        }

        bool sameTorrent(const lt::add_torrent_params &a, const lt::add_torrent_params &b) {
            return (a.info_hashes.has_v1() && a.info_hashes.v1 == b.info_hashes.v1)
                   || (a.info_hashes.has_v2() && a.info_hashes.v2 == b.info_hashes.v2);
        }
    }

    // ---------------------------------------------------------------------------------------------------------------

    class TStream : public Stream {
    public:
        TStream(int id, std::weak_ptr<Engine::Impl> owner, lt::torrent_handle h, std::string key, std::string saveDir,
                Want want, EngineConfig cfg, bool wholeFile)
                : handle(std::move(h)), key(std::move(key)), saveDir(std::move(saveDir)), streamId(id),
                  owner(std::move(owner)), want(std::move(want)), cfg(std::move(cfg)), wholeFile(wholeFile) {
            prog.phase = Phase::Starting;
            startedMs = nowMs();
            lastPeerMs = startedMs;
        }

        ~TStream() override {
            if (fd >= 0) {
                ::close(fd);
            }
        }

        // --- Stream ---
        Progress progress() const override {
            std::lock_guard<std::mutex> l(mu);
            Progress p = prog;
            p.secondsWithoutPeers = p.peers > 0 ? 0 : (double) (nowMs() - lastPeerMs) / 1000.0;
            return p;
        }

        int id() const override { return streamId; }

        std::string filePath() const override {
            std::lock_guard<std::mutex> l(mu);
            return meta ? filePath_ : "";
        }

        int64_t size() const override {
            std::lock_guard<std::mutex> l(mu);
            return meta ? layout.fileSize : -1;
        }

        int64_t read(int64_t pos, char *buf, int64_t n, const std::atomic<bool> *cancel) override;

        void setBytesPerSecond(double bps) override {
            std::lock_guard<std::mutex> l(mu);
            if (bps > 0 && bps < 200e6) {
                bytesPerSecond = bps;
            }
        }

        void prefetch(int64_t pos) override {
            std::lock_guard<std::mutex> l(mu);
            notePosition(pos);
            replanLocked(true);
        }

        std::vector<std::string> subtitleFiles() const override {
            std::lock_guard<std::mutex> l(mu);
            std::vector<std::string> out;
            for (const auto &s: subtitles) {
                if (s.complete) {
                    out.push_back(s.path);
                }
            }
            return out;
        }

        void close() override;

        // --- the engine's side (pump thread) ---
        void onMetadata(const std::shared_ptr<const lt::torrent_info> &ti, const lt::typed_bitfield<lt::piece_index_t> &pieces,
                        int64_t freeBytes);

        void onPiece(int piece) {
            std::lock_guard<std::mutex> l(mu);
            if (piece >= 0 && (size_t) piece < have.size()) {
                if (!have[(size_t) piece] && piece >= firstPiece(layout) && piece <= lastPiece(layout)) {
                    int64_t b, e;
                    bytesOf(layout, piece, b, e);
                    prog.fileDone += e - b;
                }
                have[(size_t) piece] = 1;
                deadlines.erase(piece);
                updateSubtitlesLocked();
                updateReadyLocked();
            }
            cv.notify_all();
        }

        void onChecked(const lt::typed_bitfield<lt::piece_index_t> &pieces) {
            std::lock_guard<std::mutex> l(mu);
            if (meta) {
                for (size_t i = 0; i < have.size(); i++) {
                    have[i] |= (char) (pieces.size() > (int) i && pieces[lt::piece_index_t((int) i)] ? 1 : 0);
                }
                if (prog.phase == Phase::Checking) {
                    prog.phase = Phase::Buffering;
                }
                recountDoneLocked();
                updateSubtitlesLocked();
                updateReadyLocked();
                replanLocked(true);
            }
            cv.notify_all();
        }

        void onStatus(const lt::torrent_status &st) {
            std::lock_guard<std::mutex> l(mu);
            prog.peers = st.num_peers;
            prog.seeds = st.num_seeds;
            prog.swarmSeeds = st.num_complete;
            prog.swarmPeers = st.num_incomplete;
            prog.downBps = st.download_payload_rate;
            prog.upBps = st.upload_payload_rate;
            prog.uploaded = st.total_payload_upload;
            prog.downloaded = st.total_payload_download;
            if (st.num_peers > 0) {
                lastPeerMs = nowMs();
            }
            if (!meta && prog.phase != Phase::Failed) {
                prog.phase = Phase::Metadata;
            } else if (meta && prog.phase == Phase::Buffering
                       && (st.state == lt::torrent_status::checking_files
                           || st.state == lt::torrent_status::checking_resume_data)) {
                prog.phase = Phase::Checking;
            }
            if (meta) {
                recountDoneLocked();
            }
        }

        void recountDoneLocked() {
            int64_t done = 0;
            for (int p = firstPiece(layout); p <= lastPiece(layout); p++) {
                if (have[(size_t) p]) {
                    int64_t b, e;
                    bytesOf(layout, p, b, e);
                    done += e - b;
                }
            }
            prog.fileDone = done;
        }

        void fail(Error e, const std::string &detail) {
            std::lock_guard<std::mutex> l(mu);
            if (prog.error == Error::None) {
                prog.error = e;
                prog.detail = detail;
                prog.phase = Phase::Failed;
                LOG_W(TAG, "%s: %s", shortKey(key).c_str(), detail.c_str());
            }
            cv.notify_all();
        }

        // drops the background download when the drive fills (pump, every few seconds)
        void checkSpace(int64_t freeBytes) {
            std::lock_guard<std::mutex> l(mu);
            if (!meta || closed || freeBytes < 0) {
                return;
            }
            if (background && freeBytes < cfg.keepFreeBytes) {
                background = false;
                setRestPriorityLocked();
                LOG_I(TAG, "%s: drive nearly full, only what plays is downloaded", shortKey(key).c_str());
            }
            if (freeBytes < cfg.keepFreeBytes / 4 && prog.fileDone < layout.fileSize) {
                prog.error = Error::DiskFull;
                prog.detail = "free space below the reserve";
                prog.phase = Phase::Failed;
                cv.notify_all();
            }
        }

        void refresh() {
            std::lock_guard<std::mutex> l(mu);
            if ((held || waiting) && nowMs() - heldSinceMs > HOLD_MAX_MS) {
                waiting = false;
                holdLocked(false, "time limit");
                lastPlanMs = 0;
            }
            replanLocked(false);
        }

        bool isClosed() const {
            std::lock_guard<std::mutex> l(mu);
            return closed;
        }

        // the engine closes it (shutdown, another stream of the same torrent): no call back to the engine
        void detach() {
            std::lock_guard<std::mutex> l(mu);
            closed = true;
            owner.reset();
            cv.notify_all();
        }

        bool hasMeta() const {
            std::lock_guard<std::mutex> l(mu);
            return meta;
        }

        const lt::torrent_handle handle;   // never reassigned
        const std::string key;
        const std::string saveDir;

    private:
        struct Subtitle {
            int file;
            std::string path;
            int first, last;   // pieces
            bool complete;
        };

        void notePosition(int64_t pos) {
            if (!meta) {
                pendingPositions.push_front(pos);
                return;
            }
            // one reading position: after a jump the old window would only compete with the new one
            pos = std::max<int64_t>(0, std::min(pos, layout.fileSize - 1));
            positions.clear();
            positions.push_front(pos);
        }

        // the pieces the player needs next, with deadlines; pieces no longer needed lose theirs
        void replanLocked(bool force) {
            if (!meta || closed || prog.phase == Phase::Failed) {
                return;
            }
            int64_t now = nowMs();
            if (!force && now - lastPlanMs < 400) {
                return;
            }
            lastPlanMs = now;
            std::vector<int64_t> at(positions.begin(), positions.end());
            if (at.empty()) {
                at.push_back(0);
            }
            auto hasFn = [this](int p) { return p >= 0 && (size_t) p < have.size() && have[(size_t) p] != 0; };
            std::vector<Deadline> d = plan(layout, at, bytesPerSecond, hasFn, settingsLocked(), true);
            std::map<int, int64_t> next;
            try {
                // a jump (none of the new pieces had a deadline): every deadline goes first. libtorrent cancels the
                // requests already sent for other pieces only when its time-critical list goes from empty to not
                // empty: without this the new position waits behind seconds of queued requests for the old one.
                bool fresh = !d.empty();
                for (const auto &x: d) {
                    fresh &= deadlines.count(x.piece) == 0;
                }
                // NG27-FIX1: the player waits at a new place (moved further than what it needs to go on, and that
                // is not there): the background download waits too, and the window is only that part (`held`)
                int64_t pos0 = at.front();
                bool moved = lastPlanPos >= 0
                             && std::llabs(pos0 - lastPlanPos) > readyBytes(layout, pos0, bytesPerSecond);
                lastPlanPos = pos0;
                if (fresh && moved && readiness(layout, pos0, bytesPerSecond, hasFn) < 1 && !wholeFile) {
                    waiting = true;
                    heldSinceMs = nowMs();
                    holdLocked(true, "jump");
                    d = plan(layout, at, bytesPerSecond, hasFn, settingsLocked(), true);   // the waiting window
                }
                if (fresh && !deadlines.empty()) {
                    handle.clear_piece_deadlines();
                    for (const auto &old: deadlines) {
                        if (!hasFn(old.first)) {
                            handle.piece_priority(lt::piece_index_t(old.first), restPriority(old.first));
                        }
                    }
                    deadlines.clear();
                }
                for (const auto &x: d) {
                    int64_t absolute = now + x.ms;
                    auto it = deadlines.find(x.piece);
                    if (it == deadlines.end() || absolute + 1000 < it->second) {
                        handle.set_piece_deadline(lt::piece_index_t(x.piece), x.ms);
                        next[x.piece] = absolute;
                    } else {
                        next[x.piece] = it->second;
                    }
                }
                for (const auto &old: deadlines) {
                    if (next.count(old.first) == 0 && !hasFn(old.first)) {
                        handle.reset_piece_deadline(lt::piece_index_t(old.first));
                        handle.piece_priority(lt::piece_index_t(old.first), restPriority(old.first));
                    }
                }
            } catch (const std::exception &e) {
                LOG_W(TAG, "%s: deadlines: %s", shortKey(key).c_str(), e.what());
            }
            deadlines.swap(next);
        }

        lt::download_priority_t restPriority(int piece) const {
            for (const auto &s: subtitles) {
                if (piece >= s.first && piece <= s.last) {
                    return lt::top_priority;
                }
            }
            return background && !held ? (wholeFile ? lt::default_priority : lt::low_priority) : lt::dont_download;
        }

        static constexpr int64_t HOLD_MAX_MS = 30000;

        // NG27-FIX1: while the player waits (`waiting`), the deadlines cover what it needs to go on (readyBytes:
        // 4 s of the film, 1-24 MiB) and two pieces more. A deadline also makes a piece top priority for libtorrent's normal
        // picker, which asks for all of them in rarest-first order: with the full 20 s window a jump's first piece
        // competed with up to 32 others (measured: first bytes 6-13 s after a seek with 1 MiB pieces). The two
        // pieces more: the hold ends when the readyBytes are there, and something must still be wanted then - a
        // torrent with nothing wanted tells its peers it is not interested, they choke it, and the full window
        // then waited for new unchokes (measured: no piece for 4 s after Ready).
        PlanSettings settingsLocked() const {
            PlanSettings s = planSettings;
            if (waiting) {
                s.aheadSeconds = 4;
                s.minAheadBytes = 1ll << 20;
                s.maxAheadBytes = 24ll << 20;
                s.extraPieces = 2;
            }
            return s;
        }

        // holds / releases the background download (see `held`); nothing to do when there is none
        void holdLocked(bool on, const char *why) {
            if (!meta || !background || wholeFile || held == on) {
                return;
            }
            held = on;
            prog.backgroundHeld = on;
            if (on) {
                heldSinceMs = nowMs();
            }
            setRestPriorityLocked();
            if (!on) {
                lastPlanMs = 0;   // the full window at the next refresh (half a second at most)
            }
            LOG_V(TAG, "%s: background download %s (%s)", shortKey(key).c_str(), on ? "held" : "resumed", why);
        }

        // the chosen file's pieces outside the deadlines: low priority (background) or none
        void setRestPriorityLocked() {
            std::vector<std::pair<lt::piece_index_t, lt::download_priority_t>> prios;
            for (int p = firstPiece(layout); p <= lastPiece(layout); p++) {
                if (!have[(size_t) p] && deadlines.count(p) == 0) {
                    prios.emplace_back(lt::piece_index_t(p), restPriority(p));
                }
            }
            try {
                handle.prioritize_pieces(prios);
            } catch (const std::exception &e) {
                LOG_W(TAG, "%s: priorities: %s", shortKey(key).c_str(), e.what());
            }
        }

        void updateSubtitlesLocked() {
            for (auto &s: subtitles) {
                if (!s.complete) {
                    bool all = true;
                    for (int p = s.first; p <= s.last && all; p++) {
                        all = have[(size_t) p] != 0;
                    }
                    s.complete = all;
                }
            }
        }

        void updateReadyLocked() {
            if (!meta || prog.phase == Phase::Failed) {
                return;
            }
            auto hasFn = [this](int p) { return have[(size_t) p] != 0; };
            int64_t from = positions.empty() ? 0 : positions.front();
            prog.startReady = readiness(layout, from, bytesPerSecond, hasFn);
            bool tail = true;
            int tailStart = pieceAt(layout, std::max<int64_t>(0, layout.fileSize - planSettings.tailBytes));
            for (int p = tailStart; p <= lastPiece(layout) && tail; p++) {
                tail = have[(size_t) p] != 0;
            }
            // NG28: what is still missing before Ready, in whole pieces (the player judges a start too slow by it)
            prog.readyMissing = readyMissing(layout, from, bytesPerSecond, planSettings.tailBytes,
                                             tail || prog.phase == Phase::Ready, hasFn);
            if (prog.phase == Phase::Buffering && prog.startReady >= 1 && tail) {
                prog.phase = Phase::Ready;
                LOG_I(TAG, "%s: ready after %.1f s", shortKey(key).c_str(), (double) (nowMs() - startedMs) / 1000.0);
            }
            if (waiting && prog.phase == Phase::Ready && prog.startReady >= 1) {
                waiting = false;      // the player can go on: the full window now, while the connections are still
                replanLocked(true);   // interested (the background download still waits, see below)
            }
            // the background download goes on once half the full window is there: it competed with the window's
            // pieces right after a jump (measured: stalls after the first frame when it went on at once); the
            // window's other half keeps the connections interested
            if (held && !waiting && prog.phase == Phase::Ready) {
                double rate = bytesPerSecond > 0 ? bytesPerSecond : planSettings.fallbackBytesPerSecond;
                int64_t ahead = std::max(planSettings.minAheadBytes,
                                         std::min((int64_t) (rate * planSettings.aheadSeconds), planSettings.maxAheadBytes));
                ahead = std::min(ahead, (int64_t) MAX_DEADLINES * layout.pieceLength);
                ahead = std::min(ahead, layout.fileSize - from);
                if (contiguousFrom(layout, from, hasFn) >= ahead / 2) {
                    holdLocked(false, "buffered");
                }
            }
        }

        const int streamId;
        std::weak_ptr<Engine::Impl> owner;
        const Want want;
        const EngineConfig cfg;

        mutable std::mutex mu;
        std::condition_variable cv;
        Progress prog;
        bool meta = false;
        bool closed = false;
        bool background = true;
        // NG27-FIX1: the background download waits while the player does (from the metadata, and after a jump, until
        // the position is ready and half the window after it is there; HOLD_MAX_MS at most). Measured on real swarms: with the
        // rest of the file at low priority every peer's request queue was full of background blocks, and a jump's
        // first piece waited behind them (first bytes 7-24 s after a seek at 1.6 MB/s); libtorrent re-requests a
        // late time-critical block elsewhere only after the average piece time. The deadline pieces keep V7
        // interested in its peers, so nothing is choked meanwhile.
        bool held = false;
        bool waiting = false;       // the player waits: only its part has deadlines (settingsLocked)
        int64_t heldSinceMs = 0;
        Layout layout;
        std::string filePath_;
        const bool wholeFile;   // a download: every piece of the file
        std::vector<char> have;
        std::vector<Subtitle> subtitles;
        std::deque<int64_t> positions;          // most recent first
        std::deque<int64_t> pendingPositions;   // asked for before the metadata
        std::map<int, int64_t> deadlines;       // piece -> absolute ms given to libtorrent
        double bytesPerSecond = 0;
        PlanSettings planSettings;
        int64_t lastPlanMs = 0;
        int64_t lastPlanPos = -1;   // the reading position the deadlines were last planned for
        int64_t startedMs = 0;
        int64_t lastPeerMs = 0;

        std::mutex fileMu;
        int fd = -1;   // the chosen file, opened at the first read
    };

    // ---------------------------------------------------------------------------------------------------------------

    struct Engine::Impl : std::enable_shared_from_this<Engine::Impl> {
        explicit Impl(EngineConfig c) : cfg(sane(std::move(c))) {}

        mutable std::mutex m;
        EngineConfig cfg;
        std::unique_ptr<lt::session> ses;
        std::thread pump;
        std::atomic<bool> stopping{false};
        bool failedToStart = false;
        std::map<int, std::shared_ptr<TStream>> streams;
        int nextId = 1;
        struct Closing {
            lt::torrent_handle handle;
            std::string key;
            double since;
            bool remove;   // false: kept sharing
        };
        std::vector<Closing> closing;            // resume data asked for, then removed
        std::condition_variable closingCv;
        std::set<std::string> active;            // torrents in the session (never evicted)
        std::map<std::string, std::string> roots;   // NG27: torrents in the session outside the cache (downloads)

        std::string rootForLocked(const std::string &key) const {
            auto it = roots.find(key);
            return it == roots.end() ? cfg.root : it->second;
        }

        std::string rootFor(const std::string &key) {
            std::lock_guard<std::mutex> l(m);
            return rootForLocked(key);
        }

        void forgetLocked(const std::string &key) {
            active.erase(key);
            roots.erase(key);
        }
        double lastSave = 0;
        double lastSpace = 0;
        // NG27-FIX1: libtorrent asks the DHT about a new torrent at once only when the DHT is already running; a
        // torrent added while it starts (the first open() starts the session) would wait for the regular timer,
        // dht_announce_interval / torrents = up to 15 minutes (measured: a magnet link without trackers found no
        // peer in 240 s). When the DHT comes up (at start, or turned on in Settings), every torrent is announced.
        bool dhtUp = false;
        double lastDhtCheck = 0;

        bool startLocked(std::string &error) {
            if (ses) {
                return true;
            }
            if (failedToStart) {
                error = "engine";
                return false;
            }
            std::string err;
            if (!fs::ensureDir(cfg.root, &err)) {
                error = "storage";
                LOG_E(TAG, "cannot create the engine folder: %s", err.c_str());
                failedToStart = true;
                return false;
            }
            try {
                lt::session_params params;
                std::string state;
                if (!cfg.isolated && fs::readFile(cfg.root + "session.dat", state, 4 << 20)) {
                    try {
                        params = lt::read_session_params(lt::span<char const>(state.data(), (long) state.size()),
                                                         lt::session::save_dht_state);
                    } catch (const std::exception &) {
                        params = lt::session_params();
                    }
                }
                params.settings = settingsFor(cfg);
                params.disk_io_constructor = lt::posix_disk_io_constructor;
                ses.reset(new lt::session(std::move(params)));
            } catch (const std::exception &e) {
                LOG_E(TAG, "the engine did not start: %s", e.what());
                error = "engine";
                failedToStart = true;
                return false;
            }
            stopping = false;
            pump = std::thread([this] { pumpLoop(); });
            LOG_I(TAG, "engine started (DHT %s, %d connections, upload %d KiB/s)", cfg.dht && !cfg.isolated ? "on" : "off",
                  cfg.maxConnections, cfg.uploadLimitKiB);
            return true;
        }

        std::shared_ptr<TStream> byHandle(const lt::torrent_handle &h) {
            std::lock_guard<std::mutex> l(m);
            for (auto &s: streams) {
                if (s.second->handle == h) {
                    return s.second;
                }
            }
            return nullptr;
        }

        void pumpLoop() {
            double lastUpdate = 0;
            while (!stopping) {
                ses->wait_for_alert(lt::milliseconds(200));
                std::vector<lt::alert *> alerts;
                ses->pop_alerts(&alerts);
                for (lt::alert *a: alerts) {
                    // tests and engineering runs only (the app never sets debug); NG27-FIX1: never the network's
                    // public address (external_ip_alert), even there
                    if (cfg.debug && a->type() != lt::external_ip_alert::alert_type) {
                        LOG_I(TAG, "[lt] %s", a->message().c_str());
                    }
                    try {
                        handleAlert(a);
                    } catch (const std::exception &e) {
                        LOG_W(TAG, "alert %s: %s", a->what(), e.what());
                    }
                }
                double now = clockx::monotonic();
                try {
                    periodic(now, lastUpdate);
                } catch (const std::exception &e) {
                    LOG_W(TAG, "pump: %s", e.what());
                }
            }
        }

        void periodic(double now, double &lastUpdate) {
            {
                if (now - lastUpdate >= 0.5) {
                    lastUpdate = now;
                    ses->post_torrent_updates();
                    std::vector<std::shared_ptr<TStream>> list;
                    {
                        std::lock_guard<std::mutex> l(m);
                        for (auto &s: streams) {
                            list.push_back(s.second);
                        }
                    }
                    for (auto &s: list) {
                        s->refresh();
                    }
                    if (now - lastSpace >= 5) {
                        lastSpace = now;
                        int64_t free = dl::freeSpace(cfg.root);
                        for (auto &s: list) {
                            s->checkSpace(free);
                        }
                    }
                    if (now - lastSave >= SAVE_EVERY_SECONDS) {
                        lastSave = now;
                        for (auto &s: list) {
                            try {
                                if (s->hasMeta() && s->handle.need_save_resume_data()) {
                                    s->handle.save_resume_data(lt::torrent_handle::save_info_dict);
                                }
                            } catch (const std::exception &e) {
                                LOG_W(TAG, "%s: resume data: %s", shortKey(s->key).c_str(), e.what());
                            }
                        }
                    }
                    removeOverdue(now);
                }
                if (now - lastDhtCheck >= 1) {
                    lastDhtCheck = now;
                    bool up = ses->is_dht_running();
                    if (up && !dhtUp) {
                        // libtorrent skips private, paused and DHT-disabled torrents itself (should_announce_dht)
                        int n = 0;
                        for (const lt::torrent_handle &t: ses->get_torrents()) {
                            t.force_dht_announce();
                            n++;
                        }
                        LOG_I(TAG, "DHT running: %d torrent(s) announced", n);
                    }
                    dhtUp = up;
                }
            }
        }

        void handleAlert(lt::alert *a) {
            if (auto *x = lt::alert_cast<lt::piece_finished_alert>(a)) {
                if (auto s = byHandle(x->handle)) {
                    s->onPiece(static_cast<int>(x->piece_index));
                }
            } else if (auto *x = lt::alert_cast<lt::metadata_received_alert>(a)) {
                if (auto s = byHandle(x->handle)) {
                    metadata(s);
                }
            } else if (auto *x = lt::alert_cast<lt::torrent_checked_alert>(a)) {
                if (auto s = byHandle(x->handle)) {
                    if (!s->hasMeta()) {
                        metadata(s);   // added with resume data: the metadata came with it
                    }
                    s->onChecked(x->handle.status(lt::torrent_handle::query_pieces).pieces);
                }
            } else if (auto *x = lt::alert_cast<lt::state_update_alert>(a)) {
                for (const auto &st: x->status) {
                    if (auto s = byHandle(st.handle)) {
                        s->onStatus(st);
                    }
                }
            } else if (auto *x = lt::alert_cast<lt::file_error_alert>(a)) {
                if (auto s = byHandle(x->handle)) {
                    s->fail(errorOf(x->error), std::string("file: ") + x->error.message());
                }
            } else if (auto *x = lt::alert_cast<lt::torrent_error_alert>(a)) {
                if (auto s = byHandle(x->handle)) {
                    s->fail(errorOf(x->error), std::string("torrent: ") + x->error.message());
                }
            } else if (auto *x = lt::alert_cast<lt::metadata_failed_alert>(a)) {
                if (auto s = byHandle(x->handle)) {
                    s->fail(Error::BadTorrent, "metadata: " + x->error.message());
                }
            } else if (auto *x = lt::alert_cast<lt::save_resume_data_alert>(a)) {
                std::string key = keyOf(x->handle);
                std::vector<char> buf = lt::write_resume_data_buf(x->params);
                std::string file = key.empty() ? "" : cache::resumeFile(rootFor(key), key);
                std::string err;
                if (!file.empty() && !fs::writeFileAtomic(file, std::string(buf.begin(), buf.end()), &err)) {
                    LOG_W(TAG, "%s: resume data not written: %s", shortKey(key).c_str(), err.c_str());
                }
                finishClosing(x->handle);
            } else if (auto *x = lt::alert_cast<lt::save_resume_data_failed_alert>(a)) {
                if (x->error != lt::errors::resume_data_not_modified) {
                    LOG_V(TAG, "resume data: %s", x->error.message().c_str());
                }
                finishClosing(x->handle);
            } else if (auto *x = lt::alert_cast<lt::listen_failed_alert>(a)) {
                if (x->op == lt::operation_t::enum_if || x->op == lt::operation_t::enum_route) {
                    // expected on the console (no interface / route enumeration): listening uses the unspecified
                    // addresses instead, and UPnP / NAT-PMP stay off
                    LOG_V(TAG, "%s: %s", lt::operation_name(x->op), x->error.message().c_str());
                } else {
                    LOG_W(TAG, "no incoming connections on a %s address (%s): %s", x->address.is_v6() ? "IPv6" : "IPv4",
                          lt::operation_name(x->op), x->error.message().c_str());
                }
            } else if (auto *x = lt::alert_cast<lt::listen_succeeded_alert>(a)) {
                LOG_I(TAG, "listening on a %s address, port %d (%s)", x->address.is_v6() ? "IPv6" : "IPv4", x->port,
                      x->socket_type == lt::socket_type_t::utp ? "uTP" : "TCP");
            } else if (auto *x = lt::alert_cast<lt::fastresume_rejected_alert>(a)) {
                LOG_I(TAG, "resume data not used: %s", x->error.message().c_str());
            }
        }

        std::string keyOf(const lt::torrent_handle &h) {
            std::lock_guard<std::mutex> l(m);
            for (const auto &c: closing) {
                if (c.handle == h) {
                    return c.key;
                }
            }
            for (const auto &s: streams) {
                if (s.second->handle == h) {
                    return s.second->key;
                }
            }
            return "";
        }

        void metadata(const std::shared_ptr<TStream> &s) {
            std::shared_ptr<const lt::torrent_info> ti = s->handle.torrent_file();
            if (!ti || !ti->is_valid()) {
                return;
            }
            lt::torrent_status st = s->handle.status(lt::torrent_handle::query_pieces);
            // room for the file: the oldest cached torrents go first
            int64_t fileBytes = 0;
            for (lt::file_index_t i: ti->files().file_range()) {
                fileBytes = std::max(fileBytes, ti->files().file_size(i));
            }
            if (rootFor(s->key) == cfg.root) {
                evict(std::min(fileBytes, cfg.cacheLimitBytes));
            }
            s->onMetadata(ti, st.pieces, dl::freeSpace(cfg.root));
        }

        // makes the cache fit its limit with `need` bytes more (never an open torrent)
        void evict(int64_t need) {
            std::set<std::string> keep;
            {
                std::lock_guard<std::mutex> l(m);
                keep = active;
            }
            std::vector<cache::Entry> entries = cache::list(cfg.root);
            for (const auto &k: cache::evictionOrder(entries, cfg.cacheLimitBytes, need, keep)) {
                bool removed = cache::removeTree(cfg.root, k);
                LOG_I(TAG, "cache: %s %s", shortKey(k).c_str(), removed ? "removed (played longest ago)" : "NOT removed");
            }
        }

        void finishClosing(const lt::torrent_handle &h) {
            std::lock_guard<std::mutex> l(m);
            for (size_t i = 0; i < closing.size(); i++) {
                if (closing[i].handle == h) {
                    if (closing[i].remove) {
                        ses->remove_torrent(h);
                        forgetLocked(closing[i].key);
                    }
                    closing.erase(closing.begin() + (long) i);
                    closingCv.notify_all();
                    return;
                }
            }
        }

        void removeOverdue(double now) {
            std::lock_guard<std::mutex> l(m);
            for (size_t i = 0; i < closing.size();) {
                if (now - closing[i].since > RESUME_WAIT_SECONDS) {
                    LOG_W(TAG, "%s: no resume data in time", shortKey(closing[i].key).c_str());
                    if (closing[i].remove) {
                        ses->remove_torrent(closing[i].handle);
                        forgetLocked(closing[i].key);
                    }
                    closing.erase(closing.begin() + (long) i);
                    closingCv.notify_all();
                } else {
                    i++;
                }
            }
        }

        // a stream closed: its torrent stops (resume data first) unless another stream uses it
        void release(int id) {
            std::lock_guard<std::mutex> l(m);
            auto it = streams.find(id);
            if (it == streams.end()) {
                return;
            }
            std::shared_ptr<TStream> s = it->second;
            streams.erase(it);
            for (const auto &o: streams) {
                if (o.second->handle == s->handle) {
                    return;
                }
            }
            closeTorrentLocked(s->handle, s->key, !cfg.keepSharing);
        }

        void closeTorrentLocked(const lt::torrent_handle &h, const std::string &key, bool remove) {
            try {
                h.clear_piece_deadlines();
                if (!h.torrent_file()) {
                    if (remove) {
                        ses->remove_torrent(h);   // nothing worth keeping yet
                        forgetLocked(key);
                    }
                    return;
                }
                h.save_resume_data(lt::torrent_handle::save_info_dict | lt::torrent_handle::flush_disk_cache);
                closing.push_back({h, key, clockx::monotonic(), remove});
                if (rootForLocked(key) == cfg.root) {
                    cache::touch(cfg.root, key);
                }
            } catch (const std::exception &e) {
                LOG_W(TAG, "%s: close: %s", shortKey(key).c_str(), e.what());
            }
        }

        void shutdown() {
            std::vector<std::shared_ptr<TStream>> list;
            {
                std::unique_lock<std::mutex> l(m);
                if (!ses) {
                    return;
                }
                for (auto &s: streams) {
                    list.push_back(s.second);
                }
                streams.clear();
                std::set<lt::torrent_handle> done;
                for (auto &s: list) {
                    s->detach();
                    if (done.insert(s->handle).second) {
                        closeTorrentLocked(s->handle, s->key, true);
                    }
                }
                // torrents kept sharing: their resume data too
                for (const lt::torrent_handle &h: ses->get_torrents()) {
                    bool known = done.count(h) > 0;
                    for (const auto &c: closing) {
                        known |= c.handle == h;
                    }
                    if (!known) {
                        std::string key;
                        if (h.torrent_file()) {
                            auto hashes = h.info_hashes();
                            key = cache::isKey(toHex(hashes)) ? toHex(hashes) : "";
                        }
                        closeTorrentLocked(h, key, true);
                    }
                }
                // short waits against the app's clock: libc++'s predicate waits measure steady_clock, which is the
                // process's CPU time on the console (platform/clock.h), and would stretch this wait at exit
                const double until = clockx::monotonic() + RESUME_WAIT_SECONDS;
                while (!closing.empty() && clockx::monotonic() < until) {
                    closingCv.wait_for(l, std::chrono::milliseconds(50));
                }
                closing.clear();
            }
            stopping = true;
            if (pump.joinable()) {
                pump.join();
            }
            std::unique_ptr<lt::session> s;
            bool saveState;
            std::string root;
            {
                std::lock_guard<std::mutex> l(m);
                s.swap(ses);
                active.clear();
                roots.clear();
                saveState = !cfg.isolated;
                root = cfg.root;
            }
            try {
                if (saveState) {
                    std::vector<char> state = lt::write_session_params_buf(s->session_state(lt::session::save_dht_state),
                                                                            lt::session::save_dht_state);
                    fs::writeFileAtomic(root + "session.dat", std::string(state.begin(), state.end()));
                }
                lt::session_proxy proxy = s->abort();
                s.reset();
                // proxy's destructor waits for the network thread (trackers told within stop_tracker_timeout)
            } catch (const std::exception &e) {
                LOG_W(TAG, "shutdown: %s", e.what());
                s.reset();
            }
            LOG_I(TAG, "engine stopped");
        }

        static std::string toHex(const lt::info_hash_t &h) {
            static const char *HEX = "0123456789abcdef";
            std::string out;
            if (h.has_v1()) {
                for (char c: h.v1) {
                    out += HEX[((unsigned char) c) >> 4];
                    out += HEX[((unsigned char) c) & 15];
                }
            } else {
                for (char c: h.v2) {
                    out += HEX[((unsigned char) c) >> 4];
                    out += HEX[((unsigned char) c) & 15];
                }
            }
            return out;
        }
    };

    // ---------------------------------------------------------------------------------------------------------------

    void TStream::onMetadata(const std::shared_ptr<const lt::torrent_info> &ti,
                             const lt::typed_bitfield<lt::piece_index_t> &pieces, int64_t freeBytes) {
        std::lock_guard<std::mutex> l(mu);
        if (meta || closed) {
            return;
        }
        const lt::file_storage &fsto = ti->files();
        std::vector<FileEntry> files;
        files.reserve((size_t) fsto.num_files());
        for (lt::file_index_t i: fsto.file_range()) {
            files.push_back({fsto.file_path(i), fsto.file_size(i), fsto.pad_file_at(i)});
        }
        prog.name = ti->name();
        prog.isPrivate = ti->priv();
        Choice c = choose(files, want);
        std::vector<lt::download_priority_t> prios(files.size(), lt::dont_download);
        if (c.index < 0) {
            prog.error = c.reason == Choice::Reason::EpisodeMissing ? Error::EpisodeMissing : Error::NoVideo;
            prog.detail = c.reason == Choice::Reason::EpisodeMissing ? "episode not in the torrent" : "no video file";
            prog.phase = Phase::Failed;
            LOG_W(TAG, "%s: %s (%zu files)", shortKey(key).c_str(), prog.detail.c_str(), files.size());
            try {
                handle.prioritize_files(prios);
            } catch (const std::exception &) {
            }
            cv.notify_all();
            return;
        }
        lt::file_index_t fi(c.index);
        layout.fileOffset = fsto.file_offset(fi);
        layout.fileSize = fsto.file_size(fi);
        layout.pieceLength = fsto.piece_length();
        layout.numPieces = fsto.num_pieces();
        if (!layout.valid()) {
            prog.error = Error::BadTorrent;
            prog.detail = "empty file";
            prog.phase = Phase::Failed;
            cv.notify_all();
            return;
        }
        filePath_ = withSlash(saveDir) + files[(size_t) c.index].path;
        prog.fileIndex = c.index;
        size_t slash = files[(size_t) c.index].path.find_last_of('/');
        prog.fileName = slash == std::string::npos ? files[(size_t) c.index].path
                                                   : files[(size_t) c.index].path.substr(slash + 1);
        prog.fileSize = layout.fileSize;
        have.assign((size_t) layout.numPieces, 0);
        for (int p = 0; p < layout.numPieces && p < pieces.size(); p++) {
            have[(size_t) p] = pieces[lt::piece_index_t(p)] ? 1 : 0;
        }
        recountDoneLocked();
        // >= 1: its data goes to the file itself, not a part file; a download's file at the default priority
        prios[(size_t) c.index] = wholeFile ? lt::default_priority : lt::low_priority;
        for (int si: subtitlesFor(files, c.index)) {
            if (files[(size_t) si].size <= (4 << 20)) {
                prios[(size_t) si] = lt::top_priority;
                Subtitle s;
                s.file = si;
                s.path = withSlash(saveDir) + files[(size_t) si].path;
                s.first = static_cast<int>(fsto.map_file(lt::file_index_t(si), 0, 0).piece);
                s.last = static_cast<int>(fsto.map_file(lt::file_index_t(si),
                                                        std::max<int64_t>(0, files[(size_t) si].size - 1), 0).piece);
                s.complete = false;
                subtitles.push_back(s);
            }
        }
        // the whole file in the background only when it fits in the cache and on the drive
        int64_t missing = layout.fileSize;
        for (int p = firstPiece(layout); p <= lastPiece(layout); p++) {
            if (have[(size_t) p]) {
                int64_t b, e;
                bytesOf(layout, p, b, e);
                missing -= e - b;
            }
        }
        background = (wholeFile || layout.fileSize <= cfg.cacheLimitBytes)
                     && (freeBytes < 0 || freeBytes - missing > cfg.keepFreeBytes);
        if (wholeFile && !background) {
            prog.error = Error::DiskFull;   // a download that cannot fit: said at once, nothing written
            prog.detail = "the file does not fit on the drive";
            prog.phase = Phase::Failed;
            LOG_W(TAG, "%s: download of %lld MB does not fit (%lld MB free)", shortKey(key).c_str(),
                  (long long) (missing >> 20), (long long) (freeBytes >> 20));
            cv.notify_all();
            return;
        }
        meta = true;
        prog.phase = Phase::Buffering;
        held = background && !wholeFile;   // until the first Ready (see `held`); a download never waits
        waiting = !wholeFile;
        prog.backgroundHeld = held;
        heldSinceMs = nowMs();
        for (int64_t p: pendingPositions) {
            notePosition(p);
        }
        pendingPositions.clear();
        try {
            handle.prioritize_files(prios);
            if (!background || held) {
                setRestPriorityLocked();
            }
        } catch (const std::exception &e) {
            LOG_W(TAG, "%s: priorities: %s", shortKey(key).c_str(), e.what());
        }
        LOG_I(TAG, "%s: file %d of %zu (%s), %lld MB, piece %lld KiB, %s, background %s", shortKey(key).c_str(),
              c.index + 1, files.size(), c.reason == Choice::Reason::SourceIndex ? "the source's" :
                                         c.reason == Choice::Reason::SourceName ? "by name" :
                                         c.reason == Choice::Reason::Episode ? "the episode" : "the largest video",
              (long long) (layout.fileSize >> 20), (long long) (layout.pieceLength >> 10),
              prog.isPrivate ? "private" : "public", background ? "on" : "off");
        updateSubtitlesLocked();
        updateReadyLocked();
        replanLocked(true);
        cv.notify_all();
    }

    int64_t TStream::read(int64_t pos, char *buf, int64_t n, const std::atomic<bool> *cancel) {
        if (n <= 0 || pos < 0) {
            return 0;
        }
        int64_t avail = 0;
        std::string path;
        {
            std::unique_lock<std::mutex> l(mu);
            while (true) {
                if (closed || (cancel != nullptr && cancel->load())) {
                    return -1;
                }
                if (prog.phase == Phase::Failed) {
                    return -2;
                }
                if (meta) {
                    if (pos >= layout.fileSize) {
                        return 0;
                    }
                    auto hasFn = [this](int p) { return have[(size_t) p] != 0; };
                    avail = contiguousFrom(layout, pos, hasFn);
                    if (avail > 0) {
                        bool far = positions.empty() || std::llabs(positions.front() - pos) > layout.pieceLength;
                        notePosition(pos);
                        replanLocked(far);
                        if (held || waiting) {
                            updateReadyLocked();   // a jump to what is already there: the hold ends at once
                        }
                        break;
                    }
                    bool moved = positions.empty() || positions.front() != pos;
                    notePosition(pos);
                    if (moved) {
                        updateReadyLocked();
                    }
                    replanLocked(moved);
                } else if (pendingPositions.empty() || pendingPositions.front() != pos) {
                    pendingPositions.push_front(pos);
                }
                cv.wait_for(l, std::chrono::milliseconds(100));
            }
            path = filePath_;
        }
        // unbuffered reads (pread): a buffered FILE* reads ahead past the bytes asked for, and a piece that was not
        // there then (zeros) would later be served from its buffer - files of multi-file torrents do not start on a
        // block boundary, so a piece's end rarely is one
        std::lock_guard<std::mutex> f(fileMu);
        if (fd < 0) {
            fd = ::open(path.c_str(), O_RDONLY);
            if (fd < 0) {
                fail(Error::Storage, std::string("open for reading: ") + std::strerror(errno));
                return -2;
            }
        }
        int64_t count = std::min(n, avail);
        int64_t got = 0;
        errno = 0;
        while (got < count) {
            ssize_t r = ::pread(fd, buf + got, (size_t) (count - got), (off_t) (pos + got));
            if (r < 0 && errno == EINTR) {
                continue;
            }
            if (r <= 0) {
                break;
            }
            got += r;
        }
        if (got == 0) {
            fail(Error::Storage, std::string("read: ") + (errno != 0 ? std::strerror(errno) : "end of file"));
            return -2;
        }
        return got;
    }

    void TStream::close() {
        std::shared_ptr<Engine::Impl> e;
        {
            std::lock_guard<std::mutex> l(mu);
            if (closed) {
                return;
            }
            closed = true;
            e = owner.lock();
            owner.reset();
            cv.notify_all();
        }
        if (e) {
            e->release(streamId);
        }
    }

    // ---------------------------------------------------------------------------------------------------------------

    Engine::Engine(EngineConfig config) : impl(std::make_shared<Impl>(std::move(config))) {}

    Engine::~Engine() {
        shutdown();
    }

    std::shared_ptr<Stream> Engine::open(const Ref &ref, const Want &want, std::string &error,
                                         const OpenOptions &options) {
        if (!ref.valid()) {
            error = "bad torrent";
            return nullptr;
        }
        std::string key = torrentKey(ref);
        std::shared_ptr<TStream> previous;
        lt::torrent_handle h;
        {
            std::lock_guard<std::mutex> l(impl->m);
            if (!impl->startLocked(error)) {
                return nullptr;
            }
            for (auto &s: impl->streams) {
                if (s.second->key == key) {
                    previous = s.second;
                }
            }
            if (previous) {
                impl->streams.erase(previous->id());
                h = previous->handle;
            }
            // closed a moment ago (its resume data on the way) or kept sharing: taken over, not removed
            for (auto &c: impl->closing) {
                if (c.key == key) {
                    c.remove = false;
                    h = c.handle;
                }
            }
            if (!h.is_valid()) {
                for (const lt::torrent_handle &t: impl->ses->get_torrents()) {
                    if (Impl::toHex(t.info_hashes()) == key) {
                        h = t;
                    }
                }
            }
            impl->active.insert(key);
        }
        // where its data is: a download's folder; a stream of a torrent being downloaded uses the download's data
        std::string root, oldRoot;
        {
            std::lock_guard<std::mutex> l(impl->m);
            oldRoot = h.is_valid() ? impl->rootForLocked(key) : "";
            root = !options.root.empty() ? options.root : !oldRoot.empty() ? oldRoot : impl->cfg.root;
            if (root != impl->cfg.root) {
                impl->roots[key] = root;
            } else {
                impl->roots.erase(key);
            }
        }
        std::string saveDir = cache::dataDir(root, key);
        if (h.is_valid() && !oldRoot.empty() && oldRoot != root) {
            // played from the cache, now downloaded: what is there moves along (a rename on the same drive)
            try {
                fs::ensureDir(cache::dirFor(root, key));
                h.move_storage(saveDir, lt::move_flags_t::always_replace_files);
                fs::removeFile(cache::resumeFile(oldRoot, key));
                LOG_I(TAG, "%s: moved to the download's folder", shortKey(key).c_str());
            } catch (const std::exception &e) {
                LOG_W(TAG, "%s: move: %s", shortKey(key).c_str(), e.what());
            }
        }
        if (previous) {
            previous->detach();   // the same torrent: another file of it (the next episode of a season pack)
        }
        if (h.is_valid()) {
            try {
                h.clear_piece_deadlines();
                for (const auto &t: ref.trackers) {
                    h.add_tracker(lt::announce_entry(t));
                }
            } catch (const std::exception &) {
            }
        } else {
            if (root == impl->cfg.root) {
                impl->evict(0);
                cache::touch(impl->cfg.root, key);
            }
            fs::ensureDir(cache::dirFor(root, key));
            fs::ensureDir(saveDir);
            lt::error_code ec;
            lt::add_torrent_params fromLink = lt::parse_magnet_uri(canonicalMagnet(ref, true), ec);
            if (ec) {
                error = "bad torrent";
                std::lock_guard<std::mutex> l(impl->m);
                impl->forgetLocked(key);
                return nullptr;
            }
            lt::add_torrent_params atp = fromLink;
            std::string resume;
            if (fs::readFile(cache::resumeFile(root, key), resume, 64 << 20)) {
                lt::error_code rec;
                lt::add_torrent_params r = lt::read_resume_data(lt::span<char const>(resume.data(), (long) resume.size()),
                                                                rec);
                if (!rec && sameTorrent(r, fromLink)) {
                    atp = std::move(r);
                    for (const auto &t: fromLink.trackers) {
                        if (std::find(atp.trackers.begin(), atp.trackers.end(), t) == atp.trackers.end()) {
                            atp.trackers.push_back(t);
                        }
                    }
                    atp.peers = fromLink.peers;
                } else {
                    LOG_I(TAG, "%s: resume data not usable", shortKey(key).c_str());
                }
            }
            atp.save_path = saveDir;
            atp.flags |= lt::torrent_flags::default_dont_download;
            atp.flags &= ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused);
            h = impl->ses->add_torrent(std::move(atp), ec);
            if (ec) {
                error = "engine";
                LOG_W(TAG, "%s: not added: %s", shortKey(key).c_str(), ec.message().c_str());
                std::lock_guard<std::mutex> l(impl->m);
                impl->forgetLocked(key);
                return nullptr;
            }
        }
        std::shared_ptr<TStream> s;
        {
            std::lock_guard<std::mutex> l(impl->m);
            int id = impl->nextId++;
            // a stream of a torrent in a download's folder downloads the whole file too (it is that download)
            s = std::make_shared<TStream>(id, impl, h, key, saveDir, want, impl->cfg,
                                          options.wholeFile || root != impl->cfg.root);
            impl->streams[id] = s;
        }
        LOG_I(TAG, "%s: opened (%zu trackers, %zu peers given)%s", shortKey(key).c_str(), ref.trackers.size(),
              ref.peers.size(), previous ? ", same torrent" : "");
        try {
            if (h.torrent_file()) {
                impl->metadata(s);   // known already (resume data, or the same torrent)
                s->onChecked(h.status(lt::torrent_handle::query_pieces).pieces);
            }
        } catch (const std::exception &e) {
            s->fail(Error::Engine, std::string("open: ") + e.what());
        }
        return s;
    }

    void Engine::discard(const Ref &ref, const std::string &root) {
        if (!ref.valid() || root.empty() || root == impl->cfg.root) {
            return;
        }
        std::string key = torrentKey(ref);
        {
            std::lock_guard<std::mutex> l(impl->m);
            if (impl->ses) {
                bool inUse = false;
                for (const auto &s: impl->streams) {
                    inUse |= s.second->key == key;
                }
                if (!inUse) {
                    for (size_t i = 0; i < impl->closing.size();) {
                        if (impl->closing[i].key == key) {
                            impl->closing.erase(impl->closing.begin() + (long) i);
                        } else {
                            i++;
                        }
                    }
                    for (const lt::torrent_handle &t: impl->ses->get_torrents()) {
                        if (Impl::toHex(t.info_hashes()) == key) {
                            try {
                                impl->ses->remove_torrent(t);
                            } catch (const std::exception &) {
                            }
                        }
                    }
                    impl->forgetLocked(key);
                    impl->closingCv.notify_all();
                }
            }
        }
        bool removed = cache::removeTree(root, key);
        LOG_I(TAG, "%s: download folder %s", shortKey(key).c_str(), removed ? "removed" : "NOT removed");
    }

    std::shared_ptr<Stream> Engine::find(int id) {
        std::lock_guard<std::mutex> l(impl->m);
        auto it = impl->streams.find(id);
        return it == impl->streams.end() ? nullptr : it->second;
    }

    void Engine::configure(const EngineConfig &config) {
        std::lock_guard<std::mutex> l(impl->m);
        EngineConfig c = sane(config);
        c.root = impl->cfg.root;   // never moves while running
        impl->cfg = c;
        if (impl->ses) {
            impl->ses->apply_settings(settingsFor(c));
        }
    }

    EngineConfig Engine::config() const {
        std::lock_guard<std::mutex> l(impl->m);
        return impl->cfg;
    }

    int64_t Engine::cacheBytes() const {
        int64_t total = 0;
        for (const auto &e: cache::list(impl->cfg.root)) {
            total += e.bytes;
        }
        return total;
    }

    void Engine::clearCache() {
        std::set<std::string> keep;
        {
            std::lock_guard<std::mutex> l(impl->m);
            keep = impl->active;
        }
        for (const auto &e: cache::list(impl->cfg.root)) {
            if (keep.count(e.key) == 0) {
                cache::removeTree(impl->cfg.root, e.key);
            }
        }
    }

    void Engine::shutdown() {
        impl->shutdown();
    }

    bool Engine::running() const {
        std::lock_guard<std::mutex> l(impl->m);
        return impl->ses != nullptr;
    }
}
