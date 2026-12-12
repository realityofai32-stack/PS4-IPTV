#include "pipeline.h"

#include "refresh.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace enhance {

    namespace {
        constexpr double SLOW_SHARE = 0.15, SLOW_SECONDS = 0.002;   // of a source picture's time; never less than 2 ms
    }

    bool Sample::noticeable(double waited, double interval) {
        return waited > std::max(SLOW_SECONDS, interval * SLOW_SHARE);
    }

    void Timings::add(double ms) {
        if (ms < 0 || !std::isfinite(ms)) {
            return;
        }
        const double scaled = ms <= 0.02 ? 0 : std::log(ms / 0.02) / std::log(1.1) + 1;
        bins[static_cast<int>(std::min<double>(BINS - 1, scaled))]++;
        n++;
        total += ms;
        most = std::max(most, ms);
    }

    double Timings::percentile(double share) const {
        if (n == 0) {
            return 0;
        }
        const uint64_t wanted = std::max<uint64_t>(1, (uint64_t) std::ceil(share * (double) n));
        uint64_t seen = 0;
        for (int i = 0; i + 1 < BINS; i++) {
            seen += bins[i];
            if (seen >= wanted) {
                return std::min(most, 0.02 * std::pow(1.1, i));   // the upper end of the step
            }
        }
        return most;
    }

    Control &Control::get() {
        static Control c;
        return c;
    }

    void Control::setSettings(const Settings &wanted) {
        std::lock_guard<std::mutex> l(mutex);
        s.wanted = s.active = wanted;
        s.quality = PLAYBACK_QUALITY;
        s.load = 0;
    }

    void Control::setBypass(bool original) {
        std::lock_guard<std::mutex> l(mutex);
        s.bypass = original;
    }

    void Control::setScreenHz(double hz) {
        std::lock_guard<std::mutex> l(mutex);
        s.screenHz = hz >= 20 && hz <= 130 ? hz : 0;
    }

    void Control::newVideo() {
        std::lock_guard<std::mutex> l(mutex);
        lastWait.store(-1e9);
        Stats fresh;
        fresh.wanted = s.wanted;
        fresh.screenHz = s.screenHz;
        fresh.active = s.wanted;
        s = fresh;
        ++currentSession;   // a worker from the previous file may still be closing
        pairs = 0;
    }

    void Control::addDropped(int frames, double now) {
        const double waitAt = lastWait.load();
        std::lock_guard<std::mutex> l(mutex);
        if (s.running && !s.bypass) {
            s.drops += (uint64_t) std::max(0, frames);
            if (now >= 0 && now - waitAt <= DROP_AFTER_WAIT) {
                s.dropsAfterWait += (uint64_t) std::max(0, frames);
            }
        }
    }

    Stats Control::stats() const {
        std::lock_guard<std::mutex> l(mutex);
        return s;
    }

    uint64_t Control::beginSession(Idle idle, int threads) {
        std::lock_guard<std::mutex> l(mutex);
        s.running = true;
        s.idle = idle;
        s.threads = threads;
        return ++currentSession;
    }

    void Control::endSession(uint64_t session) {
        updateForSession(session, [](Stats &st) {
            st.running = false;
            st.delayMs = 0;
        });
    }

    Rung Control::active(bool &bypass, double &screenHz) {
        std::lock_guard<std::mutex> l(mutex);
        bypass = s.bypass;
        screenHz = s.screenHz;
        return Rung{s.wanted, PLAYBACK_QUALITY};
    }

    void Control::report(const Sample &sample, uint64_t session) {
        std::lock_guard<std::mutex> l(mutex);
        if (session != 0 && session != currentSession) {
            return;
        }
        s.wait.add(sample.waited * 1000);
        s.waits += Sample::noticeable(sample.waited, sample.interval);
        s.load = s.load <= 0 ? sample.load() : s.load * 0.9 + sample.load() * 0.1;
    }

    void Control::pairDone(double ms, const double *stepSeconds, uint64_t session, double firstPhaseMs) {
        std::lock_guard<std::mutex> l(mutex);
        if (session != currentSession) {
            return;
        }
        s.pair.add(ms);
        if (firstPhaseMs > 0) s.firstPhase.add(firstPhaseMs);
        pairs++;
        for (int i = 0; i < STEPS; i++) {
            s.stepMs[i] += (stepSeconds[i] * 1000 - s.stepMs[i]) / (double) pairs;
        }
    }

    double targetHz(Smooth mode, double screenHz) {
        if (mode == Smooth::Off) {
            return 0;
        }
        // the console's "60 Hz" output is 60000/1001 (RefreshMeter reads every 60 Hz output as that)
        const double hz = mode == Smooth::Fixed60 ? FIXED_60_HZ : FIXED_50_HZ;
        // never more pictures than a known output shows (no PS4 output measured so far is below 59.94 Hz)
        const bool known = screenHz >= 20 && screenHz <= 130;
        return known && screenHz < hz * 0.99 ? screenHz : hz;
    }

    std::vector<Instant> instants(double first, double second, Smooth mode, double screenHz, double &grid,
                                  double sourceHz) {
        // NG15-NG26: Fixed60 used 60000/1001 and Match Screen the measured rate (60000/1001 on the console): the same
        // pictures. NG26-FIX2: targetHz() gives them for both targets
        const double hz = targetHz(mode, screenHz);
        std::vector<Instant> out;
        double length = second - first;
        if (!(length > 0) || length > MAX_GAP || mode == Smooth::Off) {
            grid = std::numeric_limits<double>::quiet_NaN();
            out.push_back({first, 0});
            return out;
        }
        const double span = length * hz;
        const double ratio = sourceHz > 0 ? hz / sourceHz : span;
        const double whole = std::round(ratio);
        // Container timebases can alternate 33 and 34 ms at 30 fps.
        // Determine the cadence from the running source rate and allow
        // timestamp rounding within it, without spanning a real gap.
        const bool integerCadence = whole >= 2 && whole <= 5 && std::fabs(ratio - whole) < 0.03
                                    && std::fabs(span - whole) < 0.20;
        if (hz <= 0 || integerCadence) {
            // 30 -> 60 (and 29.97 on 60), 25 -> 50: evenly spread, every source picture kept at its own time
            int n = hz <= 0 ? 2 : (int) whole;
            for (int i = 0; i < n; i++) {
                out.push_back({first + length * i / n, (double) i / n});
            }
            grid = std::numeric_limits<double>::quiet_NaN();
            return out;
        }
        // 24 -> 60, 25 -> 60, 24 -> 50, 29.97 -> 50: the target's own moments, whatever the source's
        double step = 1 / hz;
        if (!(grid >= first - step) || grid > second + step) {
            grid = first;
        }
        for (int guard = 0; grid < second - step * 0.02 && guard < 32; guard++, grid += step) {
            double phase = (grid - first) / length;
            out.push_back({grid, phase < 0.04 ? 0 : std::min(phase, 1.0)});
        }
        return out;   // may be empty (a source picture shorter than the screen's)
    }

    bool Cadence::add(double pts, double maxGap) {
        bool ok = std::isfinite(pts) && (!started || (pts - last > 0.001 && pts - last <= maxGap));
        if (!ok) {
            reset();
            if (!std::isfinite(pts)) {
                return false;
            }
        } else if (started) {
            intervals[next] = pts - last;
            next = (next + 1) % 16;
            count = std::min(16, count + 1);
        }
        last = pts;
        started = true;
        return ok;
    }

    void Cadence::reset() {
        started = false;
        count = next = 0;
    }

    double Cadence::fps() const {
        if (count < 3) {
            return 0;
        }
        double sum = 0, low = intervals[0], high = low;
        for (int i = 0; i < count; i++) {
            sum += intervals[i];
            low = std::min(low, intervals[i]);
            high = std::max(high, intervals[i]);
        }
        // Recognize a steady rate early, including millisecond-rounded PTS.
        if (count < 8 && high - low > 0.05 * (sum / count)) {
            return 0;
        }
        return count / sum;
    }
}
