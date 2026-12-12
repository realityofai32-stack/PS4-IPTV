// How the player reads a torrent: an mpv protocol of the app's own, "v7t://<stream id>" (libmpv's stream_cb API,
// mpv_stream_cb_add_ro). mpv's demuxer reads the file through Stream::read on its own thread; a read waits for the
// pieces (torrent/engine.h: their deadlines follow the reads), a seek tells the engine where reading goes next, and
// mpv's cancellation (stop, another file, quit) ends a waiting read at once. No network socket is opened for it: nothing
// on the console or the home network can reach the stream.
//
// The demuxer cache (player/stability.cpp: cache=yes, cache-secs, cache-pause) works as for any network stream.

#ifndef PS4IPTV_TORRENT_MPV_BRIDGE_H
#define PS4IPTV_TORRENT_MPV_BRIDGE_H

#include <functional>
#include <memory>
#include <string>

struct mpv_handle;

namespace torrent {
    class Stream;

    namespace bridge {

        constexpr const char *SCHEME = "v7t";

        // where open() finds the streams (the app's engine); set before any v7t:// address is opened
        void setResolver(std::function<std::shared_ptr<Stream>(int id)> resolver);

        // registers the protocol with this mpv instance (after mpv_initialize). false: libmpv refused it.
        bool install(mpv_handle *handle);

        // "v7t://12"
        std::string addressOf(int streamId);

        // the stream id in "v7t://12"; -1 when it is not such an address
        int idOf(const std::string &address);
    }
}

#endif // PS4IPTV_TORRENT_MPV_BRIDGE_H
