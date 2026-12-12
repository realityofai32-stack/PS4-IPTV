// NG27: a torrent through the player's path on this PC: engine (torrent/engine.h) -> mpv protocol "v7t://"
// (torrent/mpv_bridge.h) -> libmpv (the PC's, vo=null / ao=null, the app's cache options). The films are made here
// with FFmpeg (test pattern + tone, H.264 / AAC): no third-party content. The seeder is slow (about four times the
// film's bitrate) so the film plays while its pieces arrive.
//
// Checked: an MKV and an MP4 whose index ("moov") is at the END of the file both load and play; a seek far ahead
// lands there; the film plays to its end; stopping while a read waits for a piece that never comes returns at once.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <sys/stat.h>

#include <mpv/client.h>

#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/ip_filter.hpp>
#include <libtorrent/torrent_info.hpp>

#include "../host/check.h"
#include "../../src/platform/log.h"
#include "../../src/torrent/engine.h"
#include "../../src/torrent/mpv_bridge.h"

namespace lt = libtorrent;

namespace {
    void logOnce() {
        static bool started = false;
        if (!started) {
            started = true;
            const char *d = std::getenv("V7_TORRENT_LOG_DIR");
            diag::init(d != nullptr && *d ? d : "build/torrent-tests/log-player");
            std::atexit([] { diag::shutdown(); });
        }
    }

    double now() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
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

    // a 120 s film: 640x360 test pattern at 25 fps, a 440 Hz tone; keyframes every 2 s (about 15 MB)
    bool makeFilm(const std::string &path, bool mp4) {
        std::string cmd = "ffmpeg -nostdin -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 "
                          "-f lavfi -i sine=frequency=440:sample_rate=48000 -t 120 -c:v libx264 -preset veryfast "
                          "-g 50 -b:v 900k -c:a aac -b:a 96k ";
        cmd += mp4 ? "-movflags -faststart " : "";
        cmd += "'" + path + "'";
        return std::system(cmd.c_str()) == 0;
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

    struct Swarm {
        std::shared_ptr<lt::torrent_info> ti;
        std::unique_ptr<lt::session> seeder;
        std::string hash;
        int port = 0;
    };

    Swarm seed(const std::string &dir, const std::string &name, int uploadLimit) {
        Swarm w;
        lt::file_storage fsto;
        lt::add_files(fsto, dir + name);
        lt::create_torrent t(fsto, 64 * 1024, lt::create_torrent::v1_only);
        lt::set_piece_hashes(t, dir);
        std::vector<char> buf;
        lt::bencode(std::back_inserter(buf), t.generate());
        w.ti = std::make_shared<lt::torrent_info>(buf, lt::from_span);
        lt::settings_pack p;
        p.set_str(lt::settings_pack::listen_interfaces, "127.0.0.1:0");
        p.set_bool(lt::settings_pack::enable_dht, false);
        p.set_bool(lt::settings_pack::enable_lsd, false);
        p.set_bool(lt::settings_pack::enable_upnp, false);
        p.set_bool(lt::settings_pack::enable_natpmp, false);
        p.set_int(lt::settings_pack::upload_rate_limit, uploadLimit);
        p.set_int(lt::settings_pack::alert_mask, 0);
        w.seeder.reset(new lt::session(p));
        limitLocalPeers(*w.seeder);
        lt::add_torrent_params atp;
        atp.ti = w.ti;
        atp.save_path = dir;
        atp.flags |= lt::torrent_flags::seed_mode;
        atp.flags &= ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused);
        w.seeder->add_torrent(atp);
        for (int i = 0; i < 100 && w.seeder->listen_port() == 0; i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        w.port = w.seeder->listen_port();
        static const char *HEX = "0123456789abcdef";
        for (char c: w.ti->info_hashes().v1) {
            w.hash += HEX[((unsigned char) c) >> 4];
            w.hash += HEX[((unsigned char) c) & 15];
        }
        return w;
    }

    struct Player {
        mpv_handle *h = nullptr;

        Player() {
            h = mpv_create();
            const char *opts[][2] = {{"vo", "null"}, {"ao", "null"}, {"terminal", "no"}, {"load-scripts", "no"},
                                     {"ytdl", "no"}, {"cache", "yes"}, {"cache-secs", "20"},
                                     {"demuxer-max-bytes", "32MiB"}, {"cache-pause", "yes"},
                                     {"cache-pause-wait", "1"}, {"hr-seek", "yes"}, {"speed", "3"}};
            for (auto &o: opts) {
                mpv_set_option_string(h, o[0], o[1]);
            }
            mpv_initialize(h);
        }

        ~Player() {
            mpv_terminate_destroy(h);
        }

        void command(std::vector<const char *> args) {
            args.push_back(nullptr);
            mpv_command(h, args.data());
        }

        double timePos() {
            double t = -1;
            if (mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &t) < 0) {
                return -1;
            }
            return t;
        }

        // the next event of this id within `seconds` (other events are skipped); for END_FILE the reason
        bool waitEvent(mpv_event_id id, double seconds, int *reason = nullptr) {
            double until = now() + seconds;
            while (now() < until) {
                mpv_event *e = mpv_wait_event(h, 0.1);
                if (e->event_id == id) {
                    if (reason != nullptr && id == MPV_EVENT_END_FILE) {
                        *reason = (int) static_cast<mpv_event_end_file *>(e->data)->reason;
                    }
                    return true;
                }
                if (e->event_id == MPV_EVENT_END_FILE && id != MPV_EVENT_END_FILE) {
                    auto *ef = static_cast<mpv_event_end_file *>(e->data);
                    std::printf("  file ended early: reason %d error %s\n", (int) ef->reason,
                                mpv_error_string(ef->error));
                    return false;
                }
            }
            return false;
        }

        bool waitTime(double atLeast, double seconds) {
            double until = now() + seconds;
            while (now() < until) {
                mpv_wait_event(h, 0.1);
                if (timePos() >= atLeast) {
                    return true;
                }
            }
            return false;
        }
    };

    torrent::EngineConfig configFor(const std::string &root) {
        logOnce();
        torrent::EngineConfig c;
        c.root = root + "engine/";
        c.isolated = true;
        c.userAgent = "V7 Player test";
        return c;
    }

    void playFilm(bool mp4) {
        std::string root = tempRoot();
        std::string name = mp4 ? "Generated.Film.mp4" : "Generated.Film.mkv";
        mkdir((root + "seed").c_str(), 0755);
        bool made = makeFilm(root + "seed/" + name, mp4);
        CHECK(made);
        if (!made) {
            return;
        }
        Swarm w = seed(root + "seed/", name, 512 * 1024);   // ~4x the film's ~1 Mbit/s
        torrent::Engine engine(configFor(root));
        torrent::bridge::setResolver([&engine](int id) { return engine.find(id); });
        torrent::Ref ref;
        ref.infoHash = w.hash;
        ref.peers.push_back("127.0.0.1:" + std::to_string(w.port));
        std::string error;
        auto s = engine.open(ref, torrent::Want(), error);
        CHECK(s != nullptr);
        if (s == nullptr) {
            return;
        }
        double t0 = now();
        while (s->size() < 0 && now() - t0 < 20) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        s->setBytesPerSecond((double) s->size() / 120.0);   // the app knows the runtime (the add-on's meta)
        bool isReady = false;
        while (now() - t0 < 30 && !isReady) {
            torrent::Phase p = s->progress().phase;
            isReady = p == torrent::Phase::Ready;
            if (p == torrent::Phase::Failed) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        CHECK(isReady);
        CHECK(s->progress().fileDone < s->size() / 2);   // it starts long before the film is there
        std::printf("  %s ready after %.2f s, %lld of %lld bytes there\n", mp4 ? "MP4 (index at the end)" : "MKV",
                    now() - t0, (long long) s->progress().fileDone, (long long) s->size());
        {
            Player player;
            CHECK(torrent::bridge::install(player.h));
            std::string address = torrent::bridge::addressOf(s->id());
            player.command({"loadfile", address.c_str()});
            CHECK(player.waitEvent(MPV_EVENT_FILE_LOADED, 20));
            CHECK(player.waitTime(2, 20));
            // far ahead: pieces there are asked for at once
            player.command({"seek", "100", "absolute"});
            CHECK(player.waitTime(100, 20));
            int reason = -1;
            CHECK(player.waitEvent(MPV_EVENT_END_FILE, 40, &reason));
            CHECK_EQ(reason, (int) MPV_END_FILE_REASON_EOF);
            std::printf("  played to the end %.1f s after it was opened\n", now() - t0);
        }
        s->close();
        engine.shutdown();
        torrent::bridge::setResolver(nullptr);
        removeAll(root);
    }
}

TEST(player_mkv_through_torrent) {
    playFilm(false);
}

TEST(player_mp4_index_at_end) {
    playFilm(true);
}

TEST(player_stop_while_waiting) {
    // the seeder leaves before the film is there: mpv waits in a read; stopping must end it at once
    std::string root = tempRoot();
    mkdir((root + "seed").c_str(), 0755);
    bool made = makeFilm(root + "seed/Stop.mkv", false);
    CHECK(made);
    if (!made) {
        return;
    }
    torrent::Engine engine(configFor(root));
    torrent::bridge::setResolver([&engine](int id) { return engine.find(id); });
    std::shared_ptr<torrent::Stream> s;
    {
        Swarm w = seed(root + "seed/", "Stop.mkv", 256 * 1024);
        torrent::Ref ref;
        ref.infoHash = w.hash;
        ref.peers.push_back("127.0.0.1:" + std::to_string(w.port));
        std::string error;
        s = engine.open(ref, torrent::Want(), error);
        CHECK(s != nullptr);
        double t0 = now();
        while (s != nullptr && now() - t0 < 30 && s->progress().phase != torrent::Phase::Ready) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }   // the only seeder is gone
    if (s == nullptr) {
        return;
    }
    {
        Player player;
        torrent::bridge::install(player.h);
        std::string address = torrent::bridge::addressOf(s->id());
        player.command({"loadfile", address.c_str()});
        player.waitEvent(MPV_EVENT_FILE_LOADED, 10);
        player.command({"seek", "115", "absolute"});   // pieces nobody can send now
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        double t0 = now();
        player.command({"stop"});
        int reason = -1;
        CHECK(player.waitEvent(MPV_EVENT_END_FILE, 5, &reason));
        std::printf("  stopped %.2f s after asking\n", now() - t0);
        CHECK(now() - t0 < 3);
    }
    s->close();
    engine.shutdown();
    torrent::bridge::setResolver(nullptr);
    removeAll(root);
}

TEST(player_unknown_stream) {
    logOnce();
    torrent::bridge::setResolver([](int) { return std::shared_ptr<torrent::Stream>(); });
    Player player;
    CHECK(torrent::bridge::install(player.h));
    player.command({"loadfile", "v7t://4242"});
    int reason = -1;
    CHECK(player.waitEvent(MPV_EVENT_END_FILE, 5, &reason));
    CHECK_EQ(reason, (int) MPV_END_FILE_REASON_ERROR);
    CHECK_EQ(torrent::bridge::idOf("v7t://12"), 12);
    CHECK_EQ(torrent::bridge::idOf("v7t://"), -1);
    CHECK_EQ(torrent::bridge::idOf("v7t://1a"), -1);
    CHECK_EQ(torrent::bridge::idOf("http://x/1"), -1);
    CHECK_EQ(torrent::bridge::idOf("v7t://12345678901"), -1);
    torrent::bridge::setResolver(nullptr);
}
