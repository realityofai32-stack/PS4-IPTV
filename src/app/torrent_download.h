// NG27: torrent downloads (Stremio add-ons): the download manager's torrent transfer (downloads/download_manager.h
// TorrentJob) run by the app's torrent engine (torrent/engine.h).
//
// The torrent is opened in the downloads' own folder (temp/torrents/<info hash>/: never removed with the streaming
// cache) and the whole chosen file is downloaded, as long as the drive keeps its reserve. A stop (pause, a video
// starting, a cancel, the app closing) closes it with its resume data: the next run goes on where it was. Complete,
// the file is renamed to the download's partial-file path (the manager checks its size and renames it into movies/ or
// episodes/), the subtitle files that came with it are renamed beside the final file ("movie_12.tur.srt"), and the
// torrent's folder is removed. While it downloads it also uploads, within Settings' upload limit; it stops sharing
// when it ends.
#ifndef PS4IPTV_APP_TORRENT_DOWNLOAD_H
#define PS4IPTV_APP_TORRENT_DOWNLOAD_H

#include <functional>
#include <string>
#include <vector>

#include "../downloads/download_manager.h"

namespace torrent {
    class Engine;
}

namespace torrentdl {
    struct Limits {
        double noPeersSeconds = 180;    // nobody at all this long: retried later (NoPeers)
        double noDataSeconds = 300;     // peers, but nothing of the file arrives
        double tick = 0.25;             // seconds between looks
    };

    // `root`: the downloads' torrent folder ("<downloads>/temp/torrents/"); `finalPath`: where the manager will put the
    // finished file (its subtitle files go beside it); clock: monotonic seconds; sleep: waits that long
    dl::TorrentResult run(torrent::Engine &engine, const std::string &root, const dl::TorrentJob &job,
                          const std::string &finalPath, std::function<double()> clock,
                          std::function<void(double)> sleep, const Limits &limits = Limits());

    // the names the subtitle files get beside `finalPath` ("movie_12.mkv" + "Film.Turkish.srt" -> "movie_12.tur.srt";
    // a second one of a language, or one without a language, gets a number: "movie_12.tur.2.srt", "movie_12.1.srt")
    std::vector<std::string> sidecarNames(const std::string &finalPath, const std::vector<std::string> &subtitleFiles);

    // folders under `root` that no download refers to (`hashes`: those of the manifest's torrent downloads): removed
    // when the manifest was read completely. Returns how many went.
    int sweepOrphans(const std::string &root, const std::vector<std::string> &hashes);
}

#endif // PS4IPTV_APP_TORRENT_DOWNLOAD_H
