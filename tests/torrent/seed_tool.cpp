// NG27: a seeder for the PC previews (tests/ui-preview/session.sh torrent): seeds a folder of locally generated files
// on 127.0.0.1 (or the address given: scripts/hwtest/torrent-lab.py seeds the console on the local network) with no
// DHT, no LSD, no UPnP / NAT-PMP and no trackers of its own, at a chosen upload rate, until it is stopped. It writes the torrent's v1 info hash and its file list (index, size, path) to <out>, one line each:
//   hash <hex>
//   file <index> <size> <path>
// Usage: torrent_seed <parent folder> <folder name> <port> <upload KiB/s, 0 = no limit> <out file> [listen address]
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include <libtorrent/bencode.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/ip_filter.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/torrent_info.hpp>

namespace lt = libtorrent;

namespace {
    std::atomic<bool> g_stop{false};

    void onSignal(int) {
        g_stop = true;
    }
}

int main(int argc, char **argv) {
    if (argc != 6 && argc != 7) {
        std::fprintf(stderr, "usage: %s <parent> <name> <port> <upload KiB/s> <out> [listen address]\n", argv[0]);
        return 2;
    }
    const std::string parent = argv[1], name = argv[2], out = argv[4 + 1];
    const std::string address = argc == 7 ? argv[6] : "127.0.0.1";
    const int port = std::atoi(argv[3]), upKiB = std::atoi(argv[4]);
    std::signal(SIGTERM, onSignal);
    std::signal(SIGINT, onSignal);

    lt::file_storage fsto;
    lt::add_files(fsto, parent + "/" + name);
    lt::create_torrent t(fsto, 256 * 1024, lt::create_torrent::v1_only);
    lt::set_piece_hashes(t, parent);
    std::vector<char> buf;
    lt::bencode(std::back_inserter(buf), t.generate());
    auto ti = std::make_shared<lt::torrent_info>(buf, lt::from_span);

    std::FILE *f = std::fopen(out.c_str(), "w");
    if (f == nullptr) {
        std::perror("out");
        return 1;
    }
    static const char *HEX = "0123456789abcdef";
    std::string hash;
    for (char c: ti->info_hashes().v1) {
        hash += HEX[((unsigned char) c) >> 4];
        hash += HEX[((unsigned char) c) & 15];
    }
    std::fprintf(f, "hash %s\n", hash.c_str());
    const lt::file_storage &fs = ti->files();
    for (lt::file_index_t i: fs.file_range()) {
        std::fprintf(f, "file %d %lld %s\n", static_cast<int>(i), (long long) fs.file_size(i), fs.file_path(i).c_str());
    }
    std::fclose(f);

    lt::settings_pack p;
    p.set_str(lt::settings_pack::listen_interfaces, address + ":" + std::to_string(port));
    p.set_bool(lt::settings_pack::enable_dht, false);
    p.set_bool(lt::settings_pack::enable_lsd, false);
    p.set_bool(lt::settings_pack::enable_upnp, false);
    p.set_bool(lt::settings_pack::enable_natpmp, false);
    p.set_int(lt::settings_pack::upload_rate_limit, upKiB * 1024);
    p.set_int(lt::settings_pack::alert_mask, 0);
    lt::session ses(p);
    // loopback and local-network peers are in libtorrent's unlimited local class: the global class, so the rate
    // limit holds
    lt::ip_filter filter;
    filter.add_rule(lt::make_address("0.0.0.0"), lt::make_address("255.255.255.255"),
                    1u << static_cast<std::uint32_t>(lt::session::global_peer_class_id));
    ses.set_peer_class_filter(filter);
    lt::add_torrent_params atp;
    atp.ti = ti;
    atp.save_path = parent;
    atp.flags |= lt::torrent_flags::seed_mode;
    atp.flags &= ~(lt::torrent_flags::auto_managed | lt::torrent_flags::paused);
    lt::torrent_handle h = ses.add_torrent(atp);
    std::fprintf(stderr, "seeding %s (%d files) on %s:%d at %d KiB/s\n", hash.c_str(), fs.num_files(), address.c_str(),
                 port, upKiB);
    int64_t lastUp = -1;
    while (!g_stop) {
        std::this_thread::sleep_for(std::chrono::seconds(2));
        lt::torrent_status st = h.status();
        if (st.all_time_upload != lastUp) {
            lastUp = st.all_time_upload;
            std::fprintf(stderr, "uploaded %.1f MiB to %d peers\n", (double) lastUp / 1048576.0, st.num_peers);
        }
    }
    return 0;
}
