// Notices that the hardware decoder cannot keep up with a video, so that software can take over.
//
// The time a decoder needs for a picture (its call and the copy) is compared with the time the picture lasts. It only
// waits inside the call when its queue is full, so as long as it keeps up this is small. At or above the picture's
// time it can never catch up, at any pipeline depth. A busy scene is not enough: the decoder must be too slow in
// nearly all of the last 10 checks (about 2.5 s), and the viewer must be affected (frames were dropped, or sound and
// picture drift apart).

#ifndef PS4IPTV_PLAYER_SPEED_WATCH_H
#define PS4IPTV_PLAYER_SPEED_WATCH_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

class SpeedWatch {
public:
    static constexpr int CHECKS = 10, SLOW_CHECKS = 8;
    static constexpr double SHARE = 0.97;          // of a picture's time
    static constexpr uint64_t FIRST_PICTURES = 48;  // the start has its own rhythm
    static constexpr double DRIFT = 0.1;           // seconds between sound and picture

    void reset() { *this = SpeedWatch(); }

    // One check (about 4 a second, in calm playback only). pictureMs: call + copy per picture, recently. fps: of the
    // video itself, not of what the processing makes of it. pictures: decoded so far in this session. drops: frames
    // dropped by mpv so far. avSync: seconds, NaN = not known. True (once): too slow.
    bool check(double pictureMs, double fps, uint64_t pictures, long long drops, double avSync) {
        if (done || fps <= 0 || pictureMs <= 0 || pictures < FIRST_PICTURES) {
            return false;
        }
        const bool late = pictureMs * fps / 1000 >= SHARE;
        const bool dropped = lastDrops >= 0 && drops > lastDrops;
        lastDrops = drops;
        slow[next] = late;
        hurt[next] = dropped || (std::isfinite(avSync) && std::fabs(avSync) > DRIFT);
        next = (next + 1) % CHECKS;
        filled = std::min(CHECKS, filled + 1);
        int slowChecks = 0, hurtChecks = 0;
        for (int i = 0; i < filled; i++) {
            slowChecks += slow[i];
            hurtChecks += hurt[i];
        }
        done = filled == CHECKS && slowChecks >= SLOW_CHECKS && hurtChecks >= 2;
        return done;
    }

private:
    bool slow[CHECKS] = {}, hurt[CHECKS] = {}, done = false;
    int next = 0, filled = 0;
    long long lastDrops = -1;
};

// A complete, steady media-time window of video delivery. Ignore jumps,
// counters reset by a decoder switch, and isolated bursts.
class DeliveryWatch {
public:
    struct Window {
        double loss;
        unsigned affectedSamples;
    };

    void reset() { *this = DeliveryWatch(); }

    std::optional<Window> sample(double position, long long drops, double fps) {
        if (!std::isfinite(position) || !std::isfinite(fps) || position < 0 || fps <= 0 || drops < 0) {
            reset();
            return {};
        }
        if (start < 0 || position < last || position > last + 1.5 || drops < lastDrops) {
            start = last = position;
            startDrops = lastDrops = drops;
            affected = 0;
            return {};
        }
        if (position > last && drops > lastDrops) ++affected;
        last = position;
        lastDrops = drops;
        const double seconds = position - start;
        if (seconds < 4) return {};
        const Window result{(drops - startDrops) / (seconds * fps), affected};
        start = position;
        startDrops = drops;
        affected = 0;
        return result;
    }

private:
    double start = -1, last = -1;
    long long startDrops = 0, lastDrops = 0;
    unsigned affected = 0;
};

#endif // PS4IPTV_PLAYER_SPEED_WATCH_H
