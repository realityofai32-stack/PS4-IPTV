// Which of a title's streams plays (host-testable, no platform calls). Several add-ons answer for one title
// (stremio-core's model: every add-on of the collection that answers `stream` for the type and id); their streams
// are merged and ordered, the choice remembers what played, and a stream that cannot be opened hands over to the
// next one.
//
//   choose()        1. the stream that played last for this title (same add-on, same name / description / file
//                      name: the same file, so a resume position stays valid)
//                   2. an episode: the add-on and binge group of the stream the series played last (the next episode
//                      of the same release, like Stremio's "binge group")
//                   3. the automatic order (quality::rankAuto: console fit, audio language, subtitles, resolution)
//   nextFallback()  the next stream in the automatic order that was not tried yet
//   Reliability     what went wrong lately (this app run only): an add-on whose streams failed, a network that could not
//                   keep up with a bitrate. Both only lower a stream in the automatic order.
//   Relinks         a link refused or gone while it played (it expired): the add-ons are asked again for a fresh one,
//                   at the same position, before another source is tried
//   readyToStart()  the player starts once every add-on answered, as soon as the remembered stream is there, or a
//                   short grace period after the first playable stream (a slow add-on never holds playback back;
//                   its streams still reach Options > Source)
//
// Nothing here stores or logs an address.

#ifndef PS4IPTV_APP_STREAM_CHOICE_H
#define PS4IPTV_APP_STREAM_CHOICE_H

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "source_types.h"
#include "../iptv/stream_quality.h"

namespace streamchoice {

    constexpr size_t MAX_OPTIONS = 60;           // streams kept for a title, all add-ons together
    constexpr double START_GRACE = 2.5;          // seconds after the first playable stream
    constexpr int MAX_AUTO_FALLBACKS = 2;        // automatic hand-overs per play (then the normal retry rules)

    // what is remembered about a stream that played (never its address)
    struct Remembered {
        std::string addon;        // the add-on's manifest id
        std::string key;          // quality::streamKey(name, description, filename)
        std::string bingeGroup;   // "" = none
        std::string torrent;      // NG27: a torrent's info-hash (lower-case hex; "" = not a torrent): a season pack's
                                  // next episode comes from the same torrent
        bool manual = false;      // picked by hand (Options > Source, the details page's Sources)
        int64_t at = 0;           // unix time
    };

    // the key a stream is remembered by
    std::string keyOf(const sources::StreamOption &o);

    // the key a hand-picked stream is known by in the player (VodItem::pickedStream): its add-on and keyOf()
    std::string pickKey(const sources::StreamOption &o);

    Remembered remember(const sources::StreamOption &o, bool manual, int64_t now);

    // adds `found` (one add-on's answer, in its order) to `all`: the same address once; over MAX_OPTIONS together,
    // keepBalanced chooses which stay
    void merge(std::vector<sources::StreamOption> &all, const std::vector<sources::StreamOption> &found);

    // 1.0.0: the streams kept when there are more than `cap` (indices into `options`, in their order). An add-on
    // lists its best picture first: Torrentio answered John Wick 3 (2026-12-12) with 482 streams, the first 83 of
    // them 4K, so the first 60 left only 4K, which this console plays least well, and no 1080p. Each resolution keeps
    // a share instead, in the add-on's own order within it: per round 3 of 1080p, 2 of 4K (1440p and above), 2 of
    // 720p, 1 below 720p and 1 that says none; a resolution with fewer leaves its room to the others.
    std::vector<size_t> keepBalanced(const std::vector<sources::StreamOption> &options, size_t cap);

    constexpr double NETWORK_MEMORY = 1800;      // seconds a stalled network's limit is kept
    constexpr int MAX_RELINKS = 4;               // fresh links per item
    constexpr double RELINK_AFTER = 5;           // seconds of playback before a lost link counts as expired

    class Reliability {

    public:

        void failed(const std::string &addonId);

        void played(const std::string &addonId);   // takes one failure back

        double penalty(const std::string &addonId) const;

        // playback stalled while data arrived at `mbps`: streams above it are ranked lower for a while. Slower than
        // any film (< 0.3) says nothing about the network and is ignored.
        void stalled(double mbps, double now);

        // Mbit/s (0 = nothing known)
        double limitMbps(double now) const;

    private:

        std::map<std::string, int> failures;
        double limit = 0;
        double limitAt = 0;
    };

    class Relinks {

    public:

        void reset() { used = 0; }

        // linkLost: HTTP 401 / 403 / 404 / 410; playedSeconds: since this link was opened. true = ask for a fresh one.
        bool allow(bool linkLost, double playedSeconds);

    private:

        int used = 0;
    };

    // what the order depends on besides the streams themselves
    struct Context {
        std::string audioLanguage;
        std::string subtitleLanguage;
        double runtimeSeconds = 0;                     // of the title (0 = unknown): bitrate = size / runtime
        quality::Preference preference = quality::Preference::Balanced;
        const Reliability *reliability = nullptr;
        double now = 0;
        // what servers answered (by option address): a stream that is gone or refused goes last
        const std::map<std::string, streamfacts::Check> *checks = nullptr;
    };

    // a stream's estimated average bitrate in Mbit/s (a checked size first, then the claimed one; 0 = unknown)
    double mbpsOf(const sources::StreamOption &option, const Context &context);

    // NG27: how much lower a torrent ranks than a direct link saying the same (0 for a direct link): a torrent needs
    // peers and takes longer to start; few seeders (as its add-on states them) lower it more
    double torrentPenalty(const sources::StreamOption &o, const quality::Advertised &a);

    // the automatic order of `options` (quality::rank over what each says, with its subtitle files' languages)
    std::vector<size_t> order(const std::vector<sources::StreamOption> &options, const Context &context);

    // the options already tried: by address, and by what they say about themselves (a fresh link of the same stream
    // has another address) when only one option says that
    std::set<size_t> triedOptions(const std::vector<sources::StreamOption> &options,
                                  const std::set<std::string> &urls, const std::set<std::string> &keys);

    // the option to play (see above); `order` as returned by order(); 0 when options is empty
    size_t choose(const std::vector<sources::StreamOption> &options, const std::vector<size_t> &order,
                  const Remembered *item, const Remembered *series);

    // the remembered stream of this title is among the options
    bool hasRemembered(const std::vector<sources::StreamOption> &options, const Remembered *item);

    // the next option to try after the ones in `tried`: the first of `order` not tried; options.size() when none
    size_t nextFallback(const std::vector<size_t> &order, const std::set<size_t> &tried, size_t count);

    bool readyToStart(bool allAnswered, size_t playable, bool rememberedFound, double sinceFirstPlayable);

    // NG21: an add-on's status clip instead of the film. Debrid add-ons answer a stream they cannot deliver yet (not
    // cached, a failed download, a refused account) with a short video of their own ("downloading", "failed access":
    // Torrentio's static/videos, Comet's status_videos), and that clip plays without an error.
    //   by its size: what the server answered is under STATUS_CLIP_BYTES (no film or episode is that small)
    //   by its length once open: under STATUS_CLIP_SECONDS while the title runs 10 minutes or more; half of it when
    //   the title's runtime is not known
    constexpr int64_t STATUS_CLIP_BYTES = 20LL * 1024 * 1024;
    constexpr double STATUS_CLIP_SECONDS = 90;
    bool statusClipSize(const streamfacts::Check &check);
    bool statusClipLength(double durationSeconds, double runtimeSeconds);
}

#endif // PS4IPTV_APP_STREAM_CHOICE_H
