// NG27: the torrent engine (src/torrent/engine.h) against controlled swarms on this PC. Seeders are libtorrent
// sessions in the same process, listening on 127.0.0.1 only, serving files generated here (deterministic bytes): no
// third-party content, no internet, no DHT. Real TCP / uTP connections over the loopback interface.
//
// What is checked: every byte read equals the generated file (piece verification included, against a peer that
// sends corrupted pieces); a far position arrives long before a sequential download would reach it (deadlines);
// the episode of a season pack (v1+v2 hybrid torrent with pad files); a torrent without a video / without the
// episode; the cache: resume without any peer, after the engine restarts too, and the size limit; a seeder that
// leaves and another that connects in; cancellation, close and shutdown while a read waits.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <utime.h>

#include <libtorrent/create_torrent.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/ip_filter.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/bencode.hpp>
#include <libtorrent/write_resume_data.hpp>

#include "../host/check.h"
#include "../../src/platform/fs.h"
#include "../../src/platform/log.h"
#include "../../src/torrent/cache.h"
#include "../../src/app/torrent_download.h"
#include "../../src/torrent/engine.h"

namespace lt = libtorrent;

namespace {

    // the engine's log: $V7_TORRENT_LOG_DIR (default build/torrent-tests/log). Started by the first test, ended
    // through atexit (registered after the log's own statics exist, so it runs before they are destroyed)
    void logOnce() {
        static bool started = false;
        if (!started) {
            started = true;
            const char *d = std::getenv("V7_TORRENT_LOG_DIR");
            diag::init(d != nullptr && *d ? d : "build/torrent-tests/log");
            std::atexit([] { diag::shutdown(); });
        }
    }

    // a read that waits longer than this fails the test instead of hanging it
    const double READ_LIMIT_SECONDS = 60;

    // ----- generated content -------------------------------------------------------------------------------------

    uint64_t mix(uint64_t x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    }

    unsigned char byteAt(uint64_t seed, int64_t offset) {
        uint64_t word = mix(seed * 1000003ull + (uint64_t) (offset / 8));
        return (unsigned char) (word >> ((offset % 8) * 8));
    }

    void fill(std::vector<char> &buf, uint64_t seed, int64_t offset) {
        for (size_t i = 0; i < buf.size(); i++) {
            buf[i] = (char) byteAt(seed, offset + (int64_t) i);
        }
    }

    void mkdirs(const std::string &path) {
        for (size_t i = 1; i <= path.size(); i++) {
            if (i == path.size() || path[i] == '/') {
                mkdir(path.substr(0, i).c_str(), 0755);
            }
        }
    }

    void writeGenerated(const std::string &path, uint64_t seed, int64_t size) {
        mkdirs(path.substr(0, path.find_last_of('/')));
        FILE *f = std::fopen(path.c_str(), "wb");
        std::vector<char> buf(1 << 20);
        for (int64_t at = 0; at < size; at += (int64_t) buf.size()) {
            buf.resize((size_t) std::min<int64_t>(1 << 20, size - at));
            fill(buf, seed, at);
            std::fwrite(buf.data(), 1, buf.size(), f);
            buf.resize(1 << 20);
        }
        std::fclose(f);
    }

    std::string tempRoot() {
        const char *t = std::getenv("TMPDIR");
        std::string tmpl = std::string(t != nullptr && *t ? t : "/tmp") + "/v7-torrent-XXXXXX";
        std::vector<char> b(tmpl.begin(), tmpl.end());
        b.push_back(0);
        char *d = mkdtemp(b.data());
        return d == nullptr ? "" : std::string(d) + "/";
    }

    void removeAll(const std::string &path) {
        if (path.size() > 12 && path.find("/v7-torrent-") != std::string::npos) {
            std::string cmd = "rm -rf '" + path + "'";
            if (std::system(cmd.c_str()) != 0) {
                std::printf("  (could not remove %s)\n", path.c_str());
            }
        }
    }

    int freePort() {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s, (sockaddr *) &a, sizeof a);
        socklen_t n = sizeof a;
        getsockname(s, (sockaddr *) &a, &n);
        int port = ntohs(a.sin_port);
        ::close(s);
        return port;
    }

    double now() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // libtorrent puts peers on local networks (loopback included) in an unlimited class: every address goes to the
    // global class here, so a seeder's upload limit really holds on 127.0.0.1
    void limitLocalPeers(lt::session &ses) {
        lt::ip_filter f;
        f.add_rule(lt::make_address("0.0.0.0"), lt::make_address("255.255.255.255"),
                   1u << static_cast<std::uint32_t>(lt::session::global_peer_class_id));
        f.add_rule(lt::make_address("::"), lt::make_address("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff"),
                   1u << static_cast<std::uint32_t>(lt::session::global_peer_class_id));
        ses.set_peer_class_filter(f);
    }

    // ----- torrents and seeders ----------------------------------------------------------------------------------

    struct GenFile {
        std::string path;   // below the torrent's folder (or the file's name for a single-file torrent)
        int64_t size;
        uint64_t seed;
    };

    struct Made {
        std::shared_ptr<lt::torrent_info> ti;
        std::string contentParent;   // save_path for seeders
        std::string hash;            // v1 hex
    };

    Made makeTorrent(const std::string &dir, const std::string &name, const std::vector<GenFile> &files, int pieceSize,
                     bool v1Only, bool priv) {
        Made m;
        m.contentParent = dir + "seed-" + name;
        bool single = files.size() == 1 && files[0].path == name;
        for (const auto &f: files) {
            writeGenerated(m.contentParent + "/" + (single ? f.path : name + "/" + f.path), f.seed, f.size);
        }
        lt::file_storage fsto;
        lt::add_files(fsto, m.contentParent + "/" + name);
        lt::create_torrent t(fsto, pieceSize, v1Only ? lt::create_torrent::v1_only : lt::create_flags_t{});
        if (priv) {
            t.set_priv(true);
        }
        lt::set_piece_hashes(t, m.contentParent);
        std::vector<char> buf;
        lt::bencode(std::back_inserter(buf), t.generate());
        m.ti = std::make_shared<lt::torrent_info>(buf, lt::from_span);
        static const char *HEX = "0123456789abcdef";
        lt::sha1_hash h = m.ti->info_hashes().v1;
        for (char c: h) {
            m.hash += HEX[((unsigned char) c) >> 4];
            m.hash += HEX[((unsigned char) c) & 15];
        }
        return m;
    }

    struct Seeder {
        std::unique_ptr<lt::session> ses;
        lt::torrent_handle h;

        Seeder(const Made &m, int uploadLimit = 0, const std::string &contentParent = "") {
            lt::settings_pack p;
            p.set_str(lt::settings_pack::listen_interfaces, "127.0.0.1:0");
            p.set_bool(lt::settings_pack::enable_dht, false);
            p.set_bool(lt::settings_pack::enable_lsd, false);
            p.set_bool(lt::settings_pack::enable_upnp, false);
            p.set_bool(lt::settings_pack::enable_natpmp, false);
            p.set_bool(lt::settings_pack::allow_multiple_connections_per_ip, true);
            p.set_int(lt::settings_pack::upload_rate_limit, uploadLimit);
            p.set_int(lt::settings_pack::alert_mask, 0);
            ses.reset(new lt::session(p));
            limitLocalPeers(*ses);
            lt::add_torrent_params atp;
            atp.ti = std::make_shared<lt::torrent_info>(*m.ti);
            atp.save_path = contentParent.empty() ? m.contentParent : contentParent;
            atp.flags |= lt::torrent_flags::seed_mode;
            atp.flags &= ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused);
            h = ses->add_torrent(atp);
        }

        int port() const {
            for (int i = 0; i < 100 && ses->listen_port() == 0; i++) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return ses->listen_port();
        }

        void connectTo(int port) {
            h.connect_peer(lt::tcp::endpoint(lt::make_address("127.0.0.1"), (unsigned short) port));
        }
    };

    torrent::Ref refFor(const Made &m, const std::vector<int> &ports) {
        torrent::Ref r;
        r.infoHash = m.hash;
        for (int p: ports) {
            r.peers.push_back("127.0.0.1:" + std::to_string(p));
        }
        return r;
    }

    torrent::EngineConfig configFor(const std::string &root) {
        logOnce();
        torrent::EngineConfig c;
        c.root = root + "engine/";
        c.isolated = true;
        c.userAgent = "V7 Player test";
        c.cacheLimitBytes = 1ll << 30;
        c.keepFreeBytes = 64ll << 20;
        c.debug = std::getenv("V7_TORRENT_DEBUG") != nullptr;
        return c;
    }

    template<typename F>
    bool waitFor(F pred, double seconds) {
        double until = now() + seconds;
        while (now() < until) {
            if (pred()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return pred();
    }

    bool ready(const std::shared_ptr<torrent::Stream> &s, double seconds) {
        if (std::getenv("V7_TORRENT_TRACE") != nullptr) {
            std::thread([s] {
                for (int i = 0; i < 20; i++) {
                    torrent::Progress p = s->progress();
                    std::printf("  [trace] phase %d peers %d seeds %d down %lld done %lld\n", (int) p.phase, p.peers,
                                p.seeds, (long long) p.downBps, (long long) p.fileDone);
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                }
            }).detach();
        }
        return waitFor([&s] {
            torrent::Phase p = s->progress().phase;
            return p == torrent::Phase::Ready || p == torrent::Phase::Failed;
        }, seconds) && s->progress().phase == torrent::Phase::Ready;
    }

    // reads [from, from + count) and compares with the generated bytes; false at the first difference / error
    bool readEquals(const std::shared_ptr<torrent::Stream> &s, uint64_t seed, int64_t from, int64_t count,
                    int64_t chunk = 64 * 1024) {
        std::vector<char> buf((size_t) chunk);
        std::vector<char> expected;
        int64_t pos = from;
        std::atomic<bool> cancel{false};
        std::atomic<bool> finished{false};
        std::thread watchdog([&cancel, &finished] {
            double until = now() + READ_LIMIT_SECONDS;
            while (!finished && now() < until) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            cancel = !finished;
        });
        struct Join {
            std::thread &t;
            std::atomic<bool> &f;
            ~Join() {
                f = true;
                t.join();
            }
        } join{watchdog, finished};
        while (pos < from + count) {
            int64_t n = s->read(pos, buf.data(), std::min<int64_t>(chunk, from + count - pos), &cancel);
            if (n <= 0) {
                torrent::Progress p = s->progress();
                std::printf("  read at %lld returned %lld%s (phase %d, peers %d, done %lld)\n", (long long) pos,
                            (long long) n, cancel ? " after the time limit" : "", (int) p.phase, p.peers,
                            (long long) p.fileDone);
                return false;
            }
            expected.resize((size_t) n);
            fill(expected, seed, pos);
            if (std::memcmp(expected.data(), buf.data(), (size_t) n) != 0) {
                std::printf("  data differs in [%lld, %lld)\n", (long long) pos, (long long) (pos + n));
                return false;
            }
            pos += n;
        }
        return true;
    }
}

TEST(engine_streams_a_file) {
    std::string root = tempRoot();
    const int64_t SIZE = 24ll << 20;
    Made m = makeTorrent(root, "Generated.Film.2026.1080p.mkv", {{"Generated.Film.2026.1080p.mkv", SIZE, 11}},
                         256 * 1024, true, false);
    Seeder seed(m);
    torrent::Engine engine(configFor(root));
    std::string error;
    std::printf("  seeder port %d\n", seed.port());
    auto s = engine.open(refFor(m, {seed.port()}), torrent::Want(), error);
    CHECK(s != nullptr);
    if (s == nullptr) {
        return;
    }
    CHECK(engine.find(s->id()) == s);
    CHECK(ready(s, 30));
    torrent::Progress p = s->progress();
    CHECK_EQ(p.fileName, std::string("Generated.Film.2026.1080p.mkv"));
    CHECK_EQ(p.fileSize, SIZE);
    CHECK_EQ(s->size(), SIZE);
    CHECK(!p.isPrivate);
    CHECK(p.error == torrent::Error::None);
    CHECK(readEquals(s, 11, 0, SIZE, 100000));       // odd chunk size: reads cross piece edges
    CHECK(readEquals(s, 11, SIZE - 5000, 5000));
    std::vector<char> b(16);
    CHECK_EQ(s->read(SIZE, b.data(), 16, nullptr), (int64_t) 0);   // the end
    CHECK(waitFor([&s] { return s->progress().fileDone == (24ll << 20); }, 10));
    s->close();
    CHECK(engine.find(s->id()) == nullptr);
    CHECK_EQ(s->read(0, b.data(), 16, nullptr), (int64_t) -1);
    engine.shutdown();
    removeAll(root);
}

TEST(engine_far_position_first) {
    // a seeder at 1.5 MiB/s: a sequential download would need ~27 s to reach 40 MiB; deadlines get it at once
    std::string root = tempRoot();
    const int64_t SIZE = 64ll << 20;
    Made m = makeTorrent(root, "Slow.mp4", {{"Slow.mp4", SIZE, 21}}, 512 * 1024, true, false);
    Seeder seed(m, 1536 * 1024);
    torrent::Engine engine(configFor(root));
    std::string error;
    auto s = engine.open(refFor(m, {seed.port()}), torrent::Want(), error);
    CHECK(s != nullptr);
    if (s == nullptr) {
        return;
    }
    double t0 = now();
    CHECK(ready(s, 30));   // the start and the file's ends, as the player needs them before it starts
    double start = now() - t0;
    t0 = now();
    s->prefetch(40ll << 20);   // the player jumps far ahead
    CHECK(readEquals(s, 21, 40ll << 20, 1 << 20));
    double far = now() - t0;
    t0 = now();
    CHECK(readEquals(s, 21, 10ll << 20, 1 << 20));   // and back
    double back = now() - t0;
    std::printf("  ready after %.1f s; 1 MiB at 40 MiB after %.1f s, at 10 MiB after %.1f s more "
                "(1 MiB takes 0.7 s at this rate; a sequential download would reach 40 MiB after ~27 s)\n",
                start, far, back);
    // the rate a limited seeder reaches ramps up over the first seconds (libtorrent's request pipeline), so the
    // bound is generous - and still far below what a sequential download would need
    CHECK(far < 6);
    CHECK(back < 6);
    s->close();
    engine.shutdown();
    removeAll(root);
}

TEST(engine_background_waits_for_the_player) {
    // NG27-FIX1: the rest of the file is not downloaded while the player waits (from the details to Ready, after a
    // jump until the new position is ready), then it is - and a download never waits
    std::string root = tempRoot();
    const int64_t SIZE = 32ll << 20;
    Made m = makeTorrent(root, "Held.mkv", {{"Held.mkv", SIZE, 31}}, 256 * 1024, true, false);
    Seeder seed(m, 2 * 1024 * 1024);
    torrent::Engine engine(configFor(root));
    std::string error;
    auto s = engine.open(refFor(m, {seed.port()}), torrent::Want(), error);
    CHECK(s != nullptr);
    if (s == nullptr) {
        return;
    }
    CHECK(waitFor([&s] { return !s->progress().fileName.empty(); }, 20));
    torrent::Progress p = s->progress();
    CHECK(p.phase == torrent::Phase::Ready || p.backgroundHeld);   // held from the details on (unless Ready already)
    CHECK(ready(s, 30));
    CHECK(waitFor([&s] { return !s->progress().backgroundHeld; }, 10));   // released after Ready (half the window there)
    // a jump to a place that is not there yet: held, then released once it is ready
    int64_t far = 26ll << 20;   // before the file's end (there for Ready), beyond the start window
    bool sawHeld = false;
    if (s->progress().fileDone < SIZE) {
        s->prefetch(far);
        sawHeld = s->progress().backgroundHeld || s->progress().fileDone == SIZE;
        CHECK(readEquals(s, 31, far, 1 << 20));
        CHECK(waitFor([&s] { return !s->progress().backgroundHeld; }, 10));
    } else {
        sawHeld = true;   // the seeder was faster than the test: nothing left to hold
    }
    CHECK(sawHeld);
    // and the whole file still arrives in the background
    CHECK(waitFor([&s] { return s->progress().fileDone == (32ll << 20); }, 40));
    CHECK(!s->progress().backgroundHeld);
    s->close();
    // a download: never held
    std::string dl = root + "dl/";
    torrent::OpenOptions o;
    o.root = dl;
    o.wholeFile = true;
    auto d = engine.open(refFor(m, {seed.port()}), torrent::Want(), error, o);
    CHECK(d != nullptr);
    if (d != nullptr) {
        bool everHeld = false;
        CHECK(waitFor([&d, &everHeld] {
            everHeld |= d->progress().backgroundHeld;
            return d->progress().fileDone == (32ll << 20);
        }, 40));
        CHECK(!everHeld);
        d->close();
    }
    engine.shutdown();
    removeAll(root);
}

TEST(engine_season_pack) {
    std::string root = tempRoot();
    // a hybrid (v1 + v2) torrent: its files are piece-aligned with pad files between them
    Made m = makeTorrent(root, "Show.S01.1080p", {
            {"Show.S01E01.1080p.mkv", 6ll << 20, 31},
            {"Show.S01E02.1080p.mkv", 7ll << 20, 32},
            {"Show.S01E03.1080p.mkv", 5ll << 20, 33},
            {"Subs/Show.S01E02.1080p/2_English.srt", 40000, 34},
            {"Show.S01E01.sample.mkv", 1ll << 20, 35},
    }, 256 * 1024, false, false);
    Seeder seed(m);
    torrent::Engine engine(configFor(root));
    torrent::Want w;
    w.season = 1;
    w.episode = 2;
    std::string error;
    auto s = engine.open(refFor(m, {seed.port()}), w, error);
    CHECK(s != nullptr);
    if (s == nullptr) {
        return;
    }
    CHECK(ready(s, 30));
    CHECK_EQ(s->progress().fileName, std::string("Show.S01E02.1080p.mkv"));
    CHECK(readEquals(s, 32, 0, 7ll << 20));
    CHECK(waitFor([&s] { return s->subtitleFiles().size() == 1; }, 10));
    if (s->subtitleFiles().size() == 1) {
        std::ifstream in(s->subtitleFiles()[0], std::ios::binary);
        std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<char> expected(40000);
        fill(expected, 34, 0);
        CHECK(data.size() == 40000 && std::memcmp(data.data(), expected.data(), 40000) == 0);
    }
    // the other episodes were not downloaded
    std::string data = torrent::cache::dataDir(root + "engine/", m.hash) + "/Show.S01.1080p/";
    struct stat st{};
    CHECK(stat((data + "Show.S01E03.1080p.mkv").c_str(), &st) != 0 || st.st_blocks * 512 < (1 << 20));
    CHECK(stat((data + "Show.S01E01.1080p.mkv").c_str(), &st) != 0 || st.st_blocks * 512 < (1 << 20));
    s->close();

    // the same torrent, another episode: chosen in the same torrent, read from the same swarm
    w.episode = 3;
    auto s3 = engine.open(refFor(m, {seed.port()}), w, error);
    CHECK(s3 != nullptr);
    if (s3 != nullptr) {
        CHECK(ready(s3, 30));
        CHECK_EQ(s3->progress().fileName, std::string("Show.S01E03.1080p.mkv"));
        CHECK(readEquals(s3, 33, 0, 5ll << 20));
        // an episode the torrent does not have: an error, never another episode
        w.episode = 9;
        auto s9 = engine.open(refFor(m, {seed.port()}), w, error);
        CHECK(s9 != nullptr);
        if (s9 != nullptr) {
            CHECK(waitFor([&s9] { return s9->progress().phase == torrent::Phase::Failed; }, 15));
            CHECK(s9->progress().error == torrent::Error::EpisodeMissing);
            std::vector<char> b(16);
            CHECK_EQ(s9->read(0, b.data(), 16, nullptr), (int64_t) -2);
            s9->close();
        }
        // the earlier stream of this torrent was replaced (one file of a torrent plays at a time)
        CHECK_EQ(s3->read(0, std::vector<char>(16).data(), 16, nullptr), (int64_t) -1);
    }
    engine.shutdown();
    removeAll(root);
}

TEST(engine_no_video_and_private) {
    std::string root = tempRoot();
    Made music = makeTorrent(root, "Album", {{"01.flac", 3ll << 20, 41}, {"cover.jpg", 200000, 42}}, 256 * 1024, true,
                             false);
    Made priv = makeTorrent(root, "Private.Film.mkv", {{"Private.Film.mkv", 4ll << 20, 43}}, 256 * 1024, true, true);
    Seeder a(music);
    Seeder b(priv);
    torrent::Engine engine(configFor(root));
    std::string error;
    auto s = engine.open(refFor(music, {a.port()}), torrent::Want(), error);
    CHECK(s != nullptr);
    if (s != nullptr) {
        CHECK(waitFor([&s] { return s->progress().phase == torrent::Phase::Failed; }, 15));
        CHECK(s->progress().error == torrent::Error::NoVideo);
        s->close();
    }
    // a private torrent from a magnet link: peers never send the metadata of a private torrent (libtorrent's
    // ut_metadata refuses, BEP 27's intent): it stays in "Metadata" with its peer connected
    auto p = engine.open(refFor(priv, {b.port()}), torrent::Want(), error);
    CHECK(p != nullptr);
    if (p != nullptr) {
        CHECK(waitFor([&p] { return p->progress().peers > 0; }, 10));
        std::this_thread::sleep_for(std::chrono::seconds(3));
        CHECK(p->progress().phase == torrent::Phase::Metadata);
        p->close();
    }
    engine.shutdown();
    // ... and once its metadata is known (the cache's resume data carries it): it plays, as a private torrent
    {
        lt::add_torrent_params atp;
        atp.ti = std::make_shared<lt::torrent_info>(*priv.ti);
        atp.info_hashes = priv.ti->info_hashes();   // what the engine's own resume data carries
        atp.save_path = torrent::cache::dataDir(root + "engine/", priv.hash);
        std::vector<char> buf = lt::write_resume_data_buf(atp);
        std::FILE *f = std::fopen(torrent::cache::resumeFile(root + "engine/", priv.hash).c_str(), "wb");
        CHECK(f != nullptr);
        if (f != nullptr) {
            std::fwrite(buf.data(), 1, buf.size(), f);
            std::fclose(f);
        }
    }
    torrent::Engine again(configFor(root));
    p = again.open(refFor(priv, {b.port()}), torrent::Want(), error);
    CHECK(p != nullptr);
    if (p != nullptr) {
        CHECK(ready(p, 30));
        CHECK(p->progress().isPrivate);
        CHECK(readEquals(p, 43, 0, 4ll << 20));
        p->close();
    }
    again.shutdown();
    // an address that is not a torrent
    CHECK(engine.open(torrent::Ref(), torrent::Want(), error) == nullptr);
    engine.shutdown();
    removeAll(root);
}

TEST(engine_corrupt_peer) {
    // one seeder serves corrupted pieces (seed mode: it does not check its own data); every byte read must still
    // be right: libtorrent verifies each piece, bans the peer that sent bad data and asks the good one
    std::string root = tempRoot();
    const int64_t SIZE = 12ll << 20;
    Made m = makeTorrent(root, "Checked.mkv", {{"Checked.mkv", SIZE, 51}}, 256 * 1024, true, false);
    std::string badParent = root + "bad";
    writeGenerated(badParent + "/Checked.mkv", 51, SIZE);
    {
        FILE *f = std::fopen((badParent + "/Checked.mkv").c_str(), "r+b");
        for (int64_t at = 300000; at < SIZE; at += 1 << 20) {
            fseeko(f, at, SEEK_SET);
            std::fputc(0x5a, f);
            std::fputc(0xa5, f);
        }
        std::fclose(f);
    }
    Seeder bad(m, 0, badParent);
    Seeder good(m, 4 << 20);
    torrent::Engine engine(configFor(root));
    std::string error;
    auto s = engine.open(refFor(m, {bad.port(), good.port()}), torrent::Want(), error);
    CHECK(s != nullptr);
    if (s != nullptr) {
        CHECK(waitFor([&s] { return s->size() > 0; }, 15));
        CHECK(readEquals(s, 51, 0, SIZE));
        s->close();
    }
    engine.shutdown();
    removeAll(root);
}

TEST(engine_resume_without_peers) {
    std::string root = tempRoot();
    const int64_t SIZE = 8ll << 20;
    Made m = makeTorrent(root, "Kept.mp4", {{"Kept.mp4", SIZE, 61}}, 256 * 1024, true, false);
    std::string resume = torrent::cache::resumeFile(root + "engine/", m.hash);
    {
        Seeder seed(m);
        torrent::Engine engine(configFor(root));
        std::string error;
        auto s = engine.open(refFor(m, {seed.port()}), torrent::Want(), error);
        CHECK(s != nullptr && ready(s, 30));
        CHECK(waitFor([&s] { return s->progress().fileDone == (8ll << 20); }, 20));
        s->close();
        struct stat st{};
        CHECK(waitFor([&resume, &st] { return stat(resume.c_str(), &st) == 0 && st.st_size > 0; }, 6));
        engine.shutdown();
    }   // the seeder is gone
    torrent::Engine engine(configFor(root));   // the app started again
    std::string error;
    double t0 = now();
    auto s = engine.open(refFor(m, {}), torrent::Want(), error);
    CHECK(s != nullptr);
    if (s != nullptr) {
        CHECK(ready(s, 10));
        std::printf("  ready from the cache after %.2f s, no peers\n", now() - t0);
        CHECK(readEquals(s, 61, 0, SIZE));
        CHECK_EQ(s->progress().peers, 0);
        s->close();
    }
    engine.shutdown();
    removeAll(root);
}

TEST(engine_cache_limit) {
    std::string root = tempRoot();
    std::string cacheRoot = root + "engine/";
    // three torrents played before (20 MiB each), the oldest first
    const char *keys[] = {"1111111111111111111111111111111111111111", "2222222222222222222222222222222222222222",
                          "3333333333333333333333333333333333333333"};
    for (int i = 0; i < 3; i++) {
        writeGenerated(torrent::cache::dataDir(cacheRoot, keys[i]) + "/f.mkv", 70 + (uint64_t) i, 20ll << 20);
        torrent::cache::touch(cacheRoot, keys[i]);
        std::string used = torrent::cache::dirFor(cacheRoot, keys[i]) + "/used";
        struct utimbuf t{};
        t.actime = t.modtime = std::time(nullptr) - 3600 * (3 - i);
        utime(used.c_str(), &t);
    }
    Made m = makeTorrent(root, "New.mkv", {{"New.mkv", 30ll << 20, 74}}, 512 * 1024, true, false);
    Seeder seed(m);
    torrent::EngineConfig c = configFor(root);
    c.cacheLimitBytes = 64ll << 20;   // 60 MiB kept + 30 MiB new: the two oldest go (50 MiB stays)
    torrent::Engine engine(c);
    std::string error;
    auto s = engine.open(refFor(m, {seed.port()}), torrent::Want(), error);
    CHECK(s != nullptr && ready(s, 30));
    std::vector<torrent::cache::Entry> left = torrent::cache::list(cacheRoot);
    bool has1 = false, has2 = false, has3 = false, hasNew = false;
    for (const auto &e: left) {
        has1 |= e.key == keys[0];
        has2 |= e.key == keys[1];
        has3 |= e.key == keys[2];
        hasNew |= e.key == m.hash;
    }
    CHECK(!has1 && !has2 && has3 && hasNew);
    // while it plays, clearing the cache keeps it
    engine.clearCache();
    left = torrent::cache::list(cacheRoot);
    CHECK(left.size() == 1 && left[0].key == m.hash);
    s->close();
    engine.shutdown();
    engine.clearCache();
    CHECK(torrent::cache::list(cacheRoot).empty());
    CHECK_EQ(engine.cacheBytes(), (int64_t) 0);
    removeAll(root);
}

TEST(engine_seeder_leaves_another_comes) {
    std::string root = tempRoot();
    const int64_t SIZE = 16ll << 20;
    Made m = makeTorrent(root, "Swarm.mkv", {{"Swarm.mkv", SIZE, 81}}, 256 * 1024, true, false);
    torrent::EngineConfig c = configFor(root);
    c.listenPort = freePort();
    torrent::Engine engine(c);
    std::string error;
    std::shared_ptr<torrent::Stream> s;
    {
        Seeder first(m, 2 << 20);
        s = engine.open(refFor(m, {first.port()}), torrent::Want(), error);
        CHECK(s != nullptr);
        if (s == nullptr) {
            return;
        }
        CHECK(readEquals(s, 81, 0, 2ll << 20));
    }   // the first seeder leaves
    std::atomic<bool> done{false};
    std::atomic<bool> ok{false};
    std::thread reader([&] {
        ok = readEquals(s, 81, 0, SIZE);
        done = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    Seeder second(m);
    second.connectTo(c.listenPort);   // it reaches the engine (an incoming connection)
    CHECK(waitFor([&done] { return done.load(); }, 40));
    if (!done) {
        s->close();   // the reader returns
    }
    reader.join();
    CHECK(ok);
    s->close();
    engine.shutdown();
    removeAll(root);
}

TEST(engine_cancel_close_shutdown) {
    std::string root = tempRoot();
    Made m = makeTorrent(root, "Waiting.mkv", {{"Waiting.mkv", 4ll << 20, 91}}, 256 * 1024, true, false);
    torrent::Engine engine(configFor(root));
    std::string error;
    std::vector<char> b(4096);

    // no peer at all: the metadata never comes; a cancelled read returns at once
    auto s = engine.open(refFor(m, {}), torrent::Want(), error);
    CHECK(s != nullptr);
    if (s == nullptr) {
        return;
    }
    CHECK(waitFor([&s] { return s->progress().phase == torrent::Phase::Metadata; }, 5));
    CHECK(s->progress().secondsWithoutPeers >= 0);
    std::atomic<bool> cancel{false};
    std::atomic<int64_t> result{99};
    double t0 = now();
    std::thread r1([&] { result = s->read(0, b.data(), 4096, &cancel); });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    cancel = true;
    r1.join();
    CHECK_EQ(result.load(), (int64_t) -1);
    CHECK(now() - t0 < 1.5);

    // close() from another thread
    result = 99;
    std::thread r2([&] { result = s->read(0, b.data(), 4096, nullptr); });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    s->close();
    r2.join();
    CHECK_EQ(result.load(), (int64_t) -1);

    // shutdown with a read waiting
    auto s2 = engine.open(refFor(m, {}), torrent::Want(), error);
    CHECK(s2 != nullptr);
    result = 99;
    std::thread r3([&] { result = s2->read(0, b.data(), 4096, nullptr); });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    t0 = now();
    engine.shutdown();
    r3.join();
    CHECK_EQ(result.load(), (int64_t) -1);
    std::printf("  shutdown in %.2f s\n", now() - t0);
    CHECK(now() - t0 < 8);
    CHECK(!engine.running());
    removeAll(root);
}

TEST(engine_unwritable_root) {
    logOnce();
    torrent::EngineConfig c;
    c.root = "/proc/v7-no-such-place/torrents/";
    c.isolated = true;
    torrent::Engine engine(c);
    torrent::Ref r;
    r.infoHash = "c9e15763f722f23e98a29decdfae341b98d53056";
    std::string error;
    CHECK(engine.open(r, torrent::Want(), error) == nullptr);
    CHECK_EQ(error, std::string("storage"));
    CHECK(!engine.running());
}

// NG27: a download: its own folder (never evicted with the cache), the whole file whatever the cache limit, resumed
// after a stop; a stream of the same torrent while it downloads shares its data; discard() removes the folder
TEST(engine_download_whole_file) {
    std::string root = tempRoot();
    const int64_t SIZE = 24ll << 20;
    Made m = makeTorrent(root, "Pack", {{"Film.2020.1080p.mkv", SIZE, 91}, {"Film.2020.1080p.tr.srt", 3000, 92},
                                        {"sample.mkv", 1 << 20, 93}}, 256 * 1024, true, false);
    Seeder seed(m, 3 << 20);
    torrent::EngineConfig c = configFor(root);
    c.cacheLimitBytes = 64ll << 20;   // the cache's floor; the file would fit, but a download ignores it anyway
    torrent::Engine engine(c);
    const std::string dlRoot = root + "downloads/temp/torrents/";
    torrent::OpenOptions o;
    o.root = dlRoot;
    o.wholeFile = true;
    torrent::Ref ref = refFor(m, {seed.port()});
    ref.fileIdx = 0;
    std::string error;
    auto s = engine.open(ref, torrent::Want(), error, o);
    CHECK(s != nullptr);
    if (s == nullptr) {
        return;
    }
    // stopped part way, then opened again: what was there is kept (resume data in the download's folder)
    CHECK(waitFor([&] { return s->progress().fileDone >= (4ll << 20); }, 30));
    s->close();
    CHECK(waitFor([&] { return fs::exists(torrent::cache::resumeFile(dlRoot, m.hash)); }, 10));
    s = engine.open(ref, torrent::Want(), error, o);
    CHECK(s != nullptr && waitFor([&] { return s->progress().fileDone >= (4ll << 20); }, 10));
    // a video plays: the download stops (downloads/download_manager.h); a stream of the same torrent then uses the
    // download's folder and data (one stream per torrent: it takes the torrent over), and the download goes on after
    s->close();
    auto st = engine.open(ref, torrent::Want(), error);
    CHECK(st != nullptr && readEquals(st, 91, 0, 1 << 20));
    CHECK(st != nullptr && st->filePath().rfind(dlRoot, 0) == 0);
    st->close();
    s = engine.open(ref, torrent::Want(), error, o);
    CHECK(s != nullptr);
    if (s == nullptr) {
        return;
    }
    CHECK(waitFor([&] { torrent::Progress p = s->progress(); return p.fileSize == SIZE && p.fileDone == SIZE; }, 60));
    std::string path = s->filePath();
    CHECK(path.rfind(dlRoot, 0) == 0 && fs::fileSize(path) == SIZE);
    CHECK(torrent::cache::list(root + "engine/").empty() || torrent::cache::list(root + "engine/")[0].key != m.hash
          || torrent::cache::list(root + "engine/")[0].bytes < (1 << 20));
    // the subtitle file came with it
    std::vector<std::string> subs = s->subtitleFiles();
    CHECK(subs.size() == 1 && subs[0].find(".tr.srt") != std::string::npos);
    s->close();
    // moved out by the caller, then the folder goes
    std::string kept = root + "kept.mkv";
    CHECK(std::rename(path.c_str(), kept.c_str()) == 0);
    engine.discard(ref, dlRoot);
    CHECK(!fs::exists(torrent::cache::dirFor(dlRoot, m.hash)) && fs::fileSize(kept) == SIZE);
    engine.shutdown();
    removeAll(root);
}

// NG27: a download that cannot fit on the drive fails at once (nothing written)
TEST(engine_download_reserve) {
    std::string root = tempRoot();
    Made m = makeTorrent(root, "Big.mkv", {{"Big.mkv", 8ll << 20, 95}}, 256 * 1024, true, false);
    Seeder seed(m);
    torrent::EngineConfig c = configFor(root);
    c.keepFreeBytes = int64_t(1) << 62;   // a reserve no drive has
    torrent::Engine engine(c);
    torrent::OpenOptions o;
    o.root = root + "dl/";
    o.wholeFile = true;
    std::string error;
    auto s = engine.open(refFor(m, {seed.port()}), torrent::Want(), error, o);
    CHECK(s != nullptr && waitFor([&] { return s->progress().phase == torrent::Phase::Failed; }, 30));
    CHECK(s->progress().error == torrent::Error::DiskFull);
    s->close();
    engine.shutdown();
    removeAll(root);
}

// NG27 regression: a file of a v1 multi-file torrent that does not start on a block boundary (a 3000-byte file before
// it), read while its pieces trickle in: every read that stops at a missing piece and goes on once it arrived must
// give the piece's bytes (a buffered reader once served read-ahead zeros there)
TEST(engine_unaligned_file_read_at_the_edge) {
    std::string root = tempRoot();
    const int64_t SIZE = 6ll << 20;
    Made m = makeTorrent(root, "Show", {{"A.nfo", 3000, 96}, {"Show.S01E01.mkv", SIZE, 97}}, 256 * 1024, true, false);
    Seeder seed(m, 1 << 20);
    torrent::Engine engine(configFor(root));
    torrent::Want want;
    want.filename = "Show.S01E01.mkv";
    std::string error;
    auto s = engine.open(refFor(m, {seed.port()}), want, error);
    CHECK(s != nullptr && readEquals(s, 97, 0, SIZE, 100 * 1000));
    if (s != nullptr) {
        s->close();
    }
    engine.shutdown();
    removeAll(root);
}


// NG27: a torrent download as the download manager runs it (app/torrent_download.h): stopped part way and run again,
// it goes on; complete, the file is at the partial-file path, its subtitle file beside the final path, and the
// torrent's folder is gone
TEST(engine_torrent_download_job) {
    std::string root = tempRoot();
    const int64_t SIZE = 12ll << 20;
    Made m = makeTorrent(root, "Show", {{"Show.S01E01.mkv", 6ll << 20, 81}, {"Show.S01E02.1080p.mkv", SIZE, 82},
                                        {"Show.S01E02.Turkish.srt", 2000, 83}}, 256 * 1024, true, false);
    Seeder seed(m, 2 << 20);
    torrent::Engine engine(configFor(root));
    const std::string dlRoot = root + "downloads/temp/torrents/";
    fs::ensureDir(root + "downloads/temp");
    fs::ensureDir(root + "downloads/episodes");
    dl::TorrentJob job;
    job.item.kind = dl::Kind::Episode;
    job.item.fileName = "episode_tt9_1_2.mkv";
    job.item.season = 1;
    job.item.episode = 2;
    job.item.torrent = torrent::canonicalMagnet(refFor(m, {seed.port()}), true);   // no fileIdx: the episode is found
    job.partPath = root + "downloads/temp/episode_tt9_1_2.mkv.part";
    job.cancel = std::make_shared<std::atomic<bool>>(false);
    int64_t seen = 0;
    job.progress = [&](int64_t done, int64_t total, double) {
        seen = done;
        if (done >= (3ll << 20) && total == SIZE) {
            job.cancel->store(true);   // paused part way
        }
    };
    auto clock = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    auto sleep = [](double s) { std::this_thread::sleep_for(std::chrono::milliseconds((int) (s * 1000))); };
    const std::string finalPath = root + "downloads/episodes/episode_tt9_1_2.mkv";
    dl::TorrentResult r = torrentdl::run(engine, dlRoot, job, finalPath, clock, sleep);
    CHECK(r.end == dl::TorrentResult::End::Stopped && r.done >= (3ll << 20) && r.total == SIZE);
    CHECK(!fs::exists(job.partPath));
    // run again: goes on from what is there
    job.cancel->store(false);
    int64_t firstSeen = -1;
    job.progress = [&](int64_t done, int64_t, double) {
        if (firstSeen < 0) {
            firstSeen = done;
        }
        seen = done;
    };
    r = torrentdl::run(engine, dlRoot, job, finalPath, clock, sleep);
    CHECK(r.end == dl::TorrentResult::End::Completed && r.done == SIZE);
    CHECK(firstSeen >= (3ll << 20));
    CHECK(fs::fileSize(job.partPath) == SIZE);
    std::string sub = root + "downloads/episodes/episode_tt9_1_2.tur.srt";
    CHECK(fs::fileSize(sub) == 2000);
    CHECK(!fs::exists(torrent::cache::dirFor(dlRoot, m.hash)));
    // the episode is the right file: E02's pattern
    std::ifstream in(job.partPath, std::ios::binary);
    char b[4096];
    in.read(b, sizeof b);
    std::vector<char> want(sizeof b);
    fill(want, 82, 0);
    CHECK(in.gcount() == (std::streamsize) sizeof b && std::memcmp(b, want.data(), sizeof b) == 0);
    // a torrent without the episode: failed for good
    job.item.episode = 7;
    job.partPath = root + "downloads/temp/episode_tt9_1_7.mkv.part";
    r = torrentdl::run(engine, dlRoot, job, root + "downloads/episodes/episode_tt9_1_7.mkv", clock, sleep);
    CHECK(r.end == dl::TorrentResult::End::Fail && r.problem == dl::Problem::TorrentInvalid);
    engine.shutdown();
    removeAll(root);
}

TEST(torrent_download_sidecar_names) {
    std::vector<std::string> n = torrentdl::sidecarNames("/d/movies/movie_12.mkv",
            {"/t/Film.Turkish.srt", "/t/Subs/2_English.srt", "/t/Film.tr.forced.ass", "/t/extra.srt"});
    CHECK(n.size() == 4);
    CHECK_EQ(n[0], std::string("movie_12.tur.srt"));
    CHECK_EQ(n[1], std::string("movie_12.eng.srt"));
    CHECK_EQ(n[2], std::string("movie_12.tur.2.ass"));
    CHECK_EQ(n[3], std::string("movie_12.1.srt"));
}
