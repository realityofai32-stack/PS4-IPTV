// The speed of the video processing, for the console test: the same code, threads and priorities as in playback, but
// nothing else runs beside it (no decoder, no drawing). On real pictures of a video.

#ifndef PS4IPTV_PLAYER_BENCH_SPEED_BENCH_H
#define PS4IPTV_PLAYER_BENCH_SPEED_BENCH_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../enhance/pipeline.h"

namespace bench {

    using Pictures = std::vector<std::unique_ptr<enhance::Buffer>>;

    // `count` pictures in a row from about `startSeconds` (8-bit 4:2:0 only). Fewer (or none) when there are no more:
    // error says why.
    Pictures loadPictures(const std::string &path, double startSeconds, int count, const std::atomic<bool> &cancel,
                          std::string &error);

    struct PairSpeed {
        enhance::Timings pair;                    // ms on one thread: small copies, search, one picture between
        double steps[enhance::STEPS] = {};        // ms, average
        double small = 0;                         // ms, average: the small copies of one picture
        int made = 0, refused = 0;                // refused: another scene, or too much without a match
    };

    // one thread, at least `seconds` and every pair once
    PairSpeed measurePairs(const Pictures &p, enhance::Quality q, double seconds, const std::atomic<bool> &cancel);

    // pairs a second with that many threads at once, each on a pair of its own
    double measurePairThreads(const Pictures &p, enhance::Quality q, int threads, double seconds,
                              const std::atomic<bool> &cancel);

    // NG8: the motion pictures against real ones. Pictures 0, 2, 4, ... are the sources; each one between (1, 3, ...)
    // is drawn at phase 0.5 from its neighbours and compared with the real one. Every number here is the same on
    // every machine for the same pictures (whole-number drawing): `hash` proves it.
    struct PairQuality {
        int made = 0, refused = 0;             // refused ones are left out of the numbers
        double psnr = 0, blendPsnr = 0;        // brightness, dB, pooled over the made ones; blend: (a + b) / 2
        double grid = 0;                       // steps on the 8-pixel block grid beyond the real picture's (0 = none)
        uint64_t hash = 0;                     // FNV-1a of every drawn picture, all planes
        // NG15: what a viewer sees of the made pictures, against the real ones
        double repeatPsnr = 0;      // the nearer source picture shown again instead (what no smoothing shows): dB
        double brokenShare = 0;     // 16x16 blocks whose brightness is off by more than 20 levels on average:
                                    // break-ups and ghosts (PSNR averages them away)
        double worstBlock = 0;      // the 99th percentile of the blocks' mean difference (levels)
        double sharpness = 0;       // detail of the made pictures / of the real ones (1 = the same; less: softer,
                                    // seen as flicker between sharp real and soft made pictures)
        double stillPsnr = 0;       // dB in the band of rows that never moves (a caption); 0 = no band asked for
        // NG17: of every picture between, made or refused (a refused one shows the earlier source again): dB
        double shownPsnr = 0;
    };
    // stillFrom / stillTo: rows of a band that never moves in the video (0, 0: none)
    PairQuality measureQuality(const Pictures &p, enhance::Quality q, const std::atomic<bool> &cancel,
                               int stillFrom = 0, int stillTo = 0);

}

#endif // PS4IPTV_PLAYER_BENCH_SPEED_BENCH_H
