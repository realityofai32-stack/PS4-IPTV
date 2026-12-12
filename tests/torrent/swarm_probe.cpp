// NG27-FIX1: V7's torrent engine (src/torrent/engine.h) against a REAL swarm on the internet, on a PC. For openly
// licensed content only (docs/ng27fix1/TORRENT-AUDIT.md lists what was used). What the player does, without the
// player: open the magnet link, wait for the details from peers and the start of the chosen file (the player's
// "Ready"), then play it as mpv reads (no decoding: a playhead at the film's average bitrate, a 30 s read-ahead,
// 1 s buffered before a frame) for 40 s from the start and 15 s after each of five jumps, counting the time to the
// first frame and the stalls; read the end (the container's index), list the subtitle files in the torrent, close,
// open it again from the cache, close, clear the cache. Nothing is uploaded beyond the upload limit (64 KiB/s) and
// the torrent stops when it closes.
//
//   swarm_probe "<magnet>" <work folder> [<time limit s, default 300>] [--no-dht] [--debug] [--download]
//               [--seconds <the film's length>]
//
// --download: a download instead (the Download Manager's way: OpenOptions.wholeFile in its own folder): stopped at
// about 40 %, opened again (it must go on from its resume data, not from 0), then run to the end; every piece is
// checked by libtorrent (SHA-1); finally discarded (its folder removed).

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "../../src/platform/fs.h"
#include "../../src/platform/log.h"
#include "../../src/torrent/engine.h"
#include "../../src/torrent/magnet.h"

namespace {
    double now() {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }

    const char *stateName(torrent::Phase s) {
        switch (s) {
            case torrent::Phase::Starting: return "starting";
            case torrent::Phase::Metadata: return "metadata";
            case torrent::Phase::Checking: return "checking";
            case torrent::Phase::Buffering: return "buffering";
            case torrent::Phase::Ready: return "ready";
            default: return "other";
        }
    }

    // reads n bytes from pos the way mpv does (pieces of 256 KiB); returns seconds, or -1
    double readSpan(torrent::Stream &s, int64_t pos, int64_t n, double limit, double *firstChunk = nullptr) {
        std::vector<char> buf(256 << 10);
        std::atomic<bool> cancel{false};
        double t0 = now();
        int64_t done = 0;
        std::thread watchdog([&]() {
            while (!cancel && now() - t0 < limit) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            cancel = true;
        });
        while (done < n) {
            int64_t r = s.read(pos + done, buf.data(), std::min<int64_t>((int64_t) buf.size(), n - done), &cancel);
            if (r <= 0) {
                break;
            }
            if (done == 0 && firstChunk != nullptr) {
                *firstChunk = now() - t0;
            }
            done += r;
        }
        bool ok = done >= n;
        cancel = true;
        watchdog.join();
        return ok ? now() - t0 : -1;
    }

    // up to n bytes at pos, giving up after `wait` seconds (0 then)
    int64_t readSome(torrent::Stream &s, int64_t pos, char *buf, int64_t n, double wait) {
        std::atomic<bool> cancel{false};
        std::atomic<bool> done{false};
        std::thread watchdog([&]() {
            double t0 = now();
            while (!done && now() - t0 < wait) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            cancel = true;
        });
        int64_t r = s.read(pos, buf, n, &cancel);
        done = true;
        watchdog.join();
        return r;
    }

    struct Play {
        double firstFrame = -1;   // seconds from the start / the jump to the first frame (1 s buffered)
        int stalls = 0;           // the playhead reached the end of what was read after the first frame
        double stalled = 0;       // seconds spent waiting in them
    };

    // playback as mpv does it, without decoding: the playhead moves at the film's average bitrate once 1 s is
    // buffered; the reader stays at most 30 s ahead (the demuxer cache); a stall lasts until 1 s is buffered again
    Play play(torrent::Stream &s, int64_t from, double seconds, double bps) {
        Play out;
        std::vector<char> buf(256 << 10);
        int64_t readPos = from;
        double playhead = (double) from;
        bool playing = false;
        bool started = false;
        double t0 = now();
        double last = t0;
        double stallSince = 0;
        int64_t end = s.size();
        while (now() - t0 < seconds && playhead < (double) end) {
            double t = now();
            if (playing) {
                playhead += (t - last) * bps;
                if (playhead >= (double) readPos && readPos < end) {
                    playhead = (double) readPos;
                    playing = false;
                    out.stalls++;
                    stallSince = t;
                }
            }
            last = t;
            if (!playing && ((double) readPos - playhead >= bps || readPos >= end)) {
                playing = true;
                if (!started) {
                    started = true;
                    out.firstFrame = t - t0;
                } else {
                    out.stalled += t - stallSince;
                }
            }
            if ((double) readPos < playhead + 30 * bps && readPos < end) {
                int64_t r = readSome(s, readPos, buf.data(), (int64_t) buf.size(), 0.1);
                if (r > 0) {
                    readPos += r;
                } else if (r < 0 && r != -1) {
                    break;
                }
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
        if (!playing && started) {
            out.stalled += now() - stallSince;
        }
        return out;
    }
}

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: swarm_probe \"<magnet>\" <work folder> [<time limit s>] [--no-dht]\n");
        return 2;
    }
    std::string magnet = argv[1];
    std::string work = argv[2];
    double limit = argc > 3 && argv[3][0] != '-' ? std::atof(argv[3]) : 300;
    bool dht = true;
    bool debug = false;
    bool download = false;
    double filmSeconds = 0;   // --seconds N: the film's length (its average bitrate = size / N)
    for (int i = 3; i < argc; i++) {
        if (std::string(argv[i]) == "--seconds" && i + 1 < argc) {
            filmSeconds = std::atof(argv[i + 1]);
        }
        download |= std::string(argv[i]) == "--download";
        dht &= std::string(argv[i]) != "--no-dht";
        debug |= std::string(argv[i]) == "--debug";   // every libtorrent message in <work>/logs/log.txt
    }
    fs::ensureDir(work);
    diag::init(fs::join(work, "logs"));
    torrent::Ref ref;
    if (!torrent::parseMagnet(magnet, ref)) {
        std::fprintf(stderr, "not a magnet link\n");
        return 2;
    }
    std::printf("info-hash %.8s..., %zu trackers, DHT %s\n", ref.infoHash.c_str(), ref.trackers.size(), dht ? "on" : "off");
    torrent::EngineConfig cfg;
    cfg.root = fs::join(work, "torrents/");
    cfg.uploadLimitKiB = 64;
    cfg.dht = dht;
    cfg.userAgent = "V7 Player/1.0.0";
    cfg.debug = debug;
    torrent::Engine engine(cfg);
    std::string error;
    double t0 = now();
    if (download) {
        torrent::OpenOptions o;
        o.root = fs::join(work, "downloads/");
        o.wholeFile = true;
        auto d = engine.open(ref, torrent::Want(), error, o);
        if (!d) {
            std::printf("RESULT engine-start-failed %s\n", error.c_str());
            return 1;
        }
        bool stopped = false;
        double stoppedAt = 0;
        int64_t doneAtStop = 0;
        int lastPct = -1;
        while (now() - t0 < limit) {
            torrent::Progress p = d->progress();
            if (p.error != torrent::Error::None) {
                std::printf("RESULT download-failed error=%d detail=%s\n", (int) p.error, p.detail.c_str());
                return 1;
            }
            int pct = p.fileSize > 0 ? (int) (p.fileDone * 100 / p.fileSize) : 0;
            if (pct / 10 != lastPct / 10) {
                lastPct = pct;
                std::printf("  %5.1f s %3d %% of %.1f MB, peers %d, down %.0f KiB/s, held %d\n", now() - t0, pct,
                            (double) p.fileSize / 1e6, p.peers, (double) p.downBps / 1024.0, (int) p.backgroundHeld);
                std::fflush(stdout);
            }
            if (!stopped && pct >= 40) {
                // the app closed mid-download: resume data written; then opened again
                doneAtStop = p.fileDone;
                d->close();
                d.reset();
                std::this_thread::sleep_for(std::chrono::seconds(2));
                stoppedAt = now();
                d = engine.open(ref, torrent::Want(), error, o);
                if (!d) {
                    std::printf("RESULT reopen-failed %s\n", error.c_str());
                    return 1;
                }
                stopped = true;
                // what it has again once its resume data is read (no re-download from 0)
                for (int i = 0; i < 100; i++) {
                    torrent::Progress q = d->progress();
                    if (q.fileSize > 0 && q.fileDone > 0) {
                        std::printf("  stopped at %.1f MB, opened again: %.1f MB there after %.2f s\n",
                                    (double) doneAtStop / 1e6, (double) q.fileDone / 1e6, now() - stoppedAt);
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                continue;
            }
            if (p.fileSize > 0 && p.fileDone == p.fileSize) {
                std::string path = d->filePath();
                int64_t onDisk = fs::fileSize(path);
                std::printf("complete after %.1f s (%.1f MB at %.2f MB/s on average), %lld bytes on the drive\n",
                            now() - t0, (double) p.fileSize / 1e6, (double) p.fileSize / 1e6 / (now() - t0),
                            (long long) onDisk);
                d->close();
                engine.discard(ref, o.root);
                bool gone = !fs::exists(path);
                engine.shutdown();
                std::printf("RESULT %s download resumed=%d size=%d folder-removed=%d\n",
                            stopped && onDisk == p.fileSize && gone ? "ok" : "partial", (int) stopped,
                            (int) (onDisk == p.fileSize), (int) gone);
                return stopped && onDisk == p.fileSize && gone ? 0 : 1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        std::printf("RESULT download-not-complete after %.0f s\n", now() - t0);
        engine.shutdown();
        return 1;
    }
    std::shared_ptr<torrent::Stream> s = engine.open(ref, torrent::Want(), error);
    if (!s) {
        std::printf("RESULT engine-start-failed %s\n", error.c_str());
        return 1;
    }
    double metadataAt = -1;
    double readyAt = -1;
    torrent::Progress p;
    int lastPrint = -1;
    while (now() - t0 < limit) {
        p = s->progress();
        if (metadataAt < 0 && !p.fileName.empty()) {
            metadataAt = now() - t0;
            std::printf("details after %.1f s: \"%s\", chosen file \"%s\", %.1f MB\n", metadataAt, p.name.c_str(),
                        p.fileName.c_str(), (double) s->size() / 1e6);
        }
        if (p.phase == torrent::Phase::Ready) {
            readyAt = now() - t0;
            break;
        }
        if (p.error != torrent::Error::None) {
            break;
        }
        int sec = (int) (now() - t0);
        if (sec % 5 == 0 && sec != lastPrint) {
            lastPrint = sec;
            std::printf("  %3d s %-9s peers %d (seeds %d, swarm seeds %d) down %.0f KiB/s start %.0f %%\n", sec,
                        stateName(p.phase), p.peers, p.seeds, p.swarmSeeds, (double) p.downBps / 1024.0, p.startReady * 100);
            std::fflush(stdout);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    if (readyAt < 0) {
        std::printf("RESULT not-ready state=%s error=%d peers=%d detail=%s after %.0f s\n", stateName(p.phase), (int) p.error, p.peers,
                    p.detail.c_str(), now() - t0);
        s->close();
        engine.shutdown();
        return 1;
    }
    std::printf("ready after %.1f s (details %.1f s), peers %d, down %.0f KiB/s\n", readyAt, metadataAt, p.peers,
                (double) p.downBps / 1024.0);
    int64_t size = s->size();
    double bps = filmSeconds > 0 ? (double) size / filmSeconds : 1.25e6;
    s->setBytesPerSecond(bps);   // what the player tells the engine once it knows the duration
    std::printf("film bitrate %.2f MB/s\n", bps / 1e6);
    Play st = play(*s, 0, 40, bps);
    std::printf("playing from the start for 40 s: first frame after %.2f s, %d stall(s), %.1f s stalled\n",
                st.firstFrame, st.stalls, st.stalled);
    double first = st.firstFrame;
    // jumps to five places the start did not reach; 15 s of playback after each
    double seek = 0;
    std::string seekList;
    int seekStalls = 0;
    double seekStalled = 0;
    for (int pct: {60, 30, 85, 45, 72}) {
        int64_t at = size * pct / 100;
        s->prefetch(at);
        Play j = play(*s, at, 15, bps);
        std::printf("jump to %d %%: first frame after %.2f s, then %d stall(s), %.1f s stalled (peers %d)\n", pct,
                    j.firstFrame, j.stalls, j.stalled, s->progress().peers);
        char b[16];
        std::snprintf(b, sizeof(b), "%.1f", j.firstFrame);
        seekList += (seekList.empty() ? "" : ",") + std::string(b);
        seekStalls += j.stalls;
        seekStalled += j.stalled;
        if (j.firstFrame < 0) {
            seek = -1;
            break;
        }
        seek = std::max(seek, j.firstFrame);
    }
    double tail = readSpan(*s, std::max<int64_t>(0, size - (1 << 20)), std::min<int64_t>(1 << 20, size), 120);
    std::printf("last MiB read in %.2f s\n", tail);
    // subtitle files inside the torrent are complete only once downloaded (they are small: a few seconds)
    std::vector<std::string> subs;
    for (int i = 0; i < 50 && subs.empty(); i++) {
        subs = s->subtitleFiles();
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    std::printf("file index %d; %zu subtitle file(s) in the torrent", s->progress().fileIndex, subs.size());
    for (const auto &f: subs) {
        std::printf(" [%s]", f.substr(f.find_last_of('/') + 1).c_str());
    }
    std::printf("\n");
    p = s->progress();
    std::printf("downloaded %.1f MB of %.1f MB, uploaded %.2f MB, peers %d\n", (double) p.fileDone / 1e6,
                (double) size / 1e6, (double) p.uploaded / 1e6, p.peers);
    s->close();
    // watched again a little later: from the cache (resume data, no new check, no metadata wait)
    std::this_thread::sleep_for(std::chrono::seconds(3));
    double r0 = now();
    s = engine.open(ref, torrent::Want(), error);
    double again = -1;
    while (s && now() - r0 < 60) {
        if (s->progress().phase == torrent::Phase::Ready) {
            again = now() - r0;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    std::printf("opened again from the cache: ready after %.2f s (%.1f MB there)\n", again,
                s ? (double) s->progress().fileDone / 1e6 : 0.0);
    if (s) {
        s->close();
    }
    int64_t cached = engine.cacheBytes();
    // closing is asynchronous (resume data written, then the torrent leaves the session); Clear keeps a torrent that
    // is still in the session, so it is asked again until the close has finished
    double closedAt = now();
    int64_t after = cached;
    while (now() - closedAt < 20) {
        engine.clearCache();
        after = engine.cacheBytes();
        if (after == 0) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    std::printf("cache %.1f MB after closing, %lld bytes after clearing (%.2f s after the close)\n",
                (double) cached / 1e6, (long long) after, now() - closedAt);
    engine.shutdown();
    bool ok = first >= 0 && seek >= 0 && tail >= 0 && after == 0 && again >= 0 && again < 5;
    std::printf("RESULT %s ready=%.1fs start: frame %.2fs stalls %d (%.1fs) | jumps: frames %s s, stalls %d (%.1fs) | "
                "tail=%.2fs\n", ok ? "ok" : "partial", readyAt, first, st.stalls, st.stalled, seekList.c_str(),
                seekStalls, seekStalled, tail);
    diag::flush();
    return ok ? 0 : 1;
}
