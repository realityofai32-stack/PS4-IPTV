// NG28-FIX1: when mpv needs a film's next picture (the pull clock).
//
// Until NG28 a film's picture that motion smoothing had not finished was waited for without a limit (live streams
// waited LIVE_WAIT). When the processors cannot keep up (the owner's console: a 3840x1600 HEVC Main10 film decoded in
// software, smoothed at 60 FPS) every such wait holds up mpv's video thread, the picture reaches the screen after its
// time and mpv drops pictures to catch up: 156 waits and 375 dropped pictures in about two minutes, 0 dropped by the
// decoder. tests/v7-ng3/test_pacing.cpp reproduces it on the PC (docs/ng28fix1/PERFORMANCE.md).
//
// The filter cannot see the screen, but mpv asks for each picture at a steady distance before it is shown. For a
// picture that was ready when mpv asked, `wall - pts` is that distance plus a constant; the smallest such value of the
// last WINDOW seconds is the earliest mpv asks. A picture may be waited for until
//     pts + earliest + allowance,   allowance = ALLOWANCE_PERIODS output periods (never less than MIN_ALLOWANCE)
// and is then replaced by the nearer source picture (counted as repeated, as for live streams). That keeps the
// picture on time, so mpv drops nothing; pictures that make it in time are shown as before.
//
// No deadline is given before WARM pictures were on time (a new file, a seek: mpv makes a new filter), and the clock
// starts again when an on-time picture is asked for more than JUMP later than the earliest (a pause, a wait for data):
// waiting then is as before. Pure: host-tested (tests/host/test_ng28fix1.cpp).

#ifndef PS4IPTV_PLAYER_ENHANCE_PULL_CLOCK_H
#define PS4IPTV_PLAYER_ENHANCE_PULL_CLOCK_H

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <utility>

namespace enhance {

    class PullClock {
    public:
        static constexpr int WARM = 8;                   // on-time pictures before a deadline is given
        static constexpr double WINDOW = 2.0;            // seconds of on-time pictures the earliest is taken from
        static constexpr double JUMP = 0.25;             // later than the earliest by this: the clock starts again
        static constexpr double ALLOWANCE_PERIODS = 1.5; // output periods a picture may come after the earliest
        static constexpr double MIN_ALLOWANCE = 0.012;   // seconds
        static constexpr double MAX_PERIOD = 0.1;        // spacing above this is not an output period (a gap)

        void reset() {
            samples.clear();
            onTimeCount = 0;
            lastPts = std::numeric_limits<double>::quiet_NaN();
            period = 0;
        }

        // every picture handed to mpv, in order: the output period
        void pulled(double pts) {
            if (!std::isfinite(pts)) {
                return;
            }
            if (std::isfinite(lastPts)) {
                const double d = pts - lastPts;
                if (d > 0.002 && d < MAX_PERIOD) {
                    period = period <= 0 ? d : period * 0.9 + d * 0.1;
                }
            }
            lastPts = pts;
        }

        // a picture that was ready when mpv asked for it, at `wall` (seconds, monotonic)
        void onTime(double pts, double wall) {
            if (!std::isfinite(pts) || !std::isfinite(wall)) {
                return;
            }
            const double offset = wall - pts;
            // compared with what was known before the window moves: after a long pause every older picture is out of
            // the window, and the pause would go unnoticed
            if (!samples.empty() && offset > earliest() + JUMP) {
                samples.clear();     // paused, sought or waited for data: measured again
                onTimeCount = 0;
            }
            while (!samples.empty() && wall - samples.front().first > WINDOW) {
                samples.pop_front();
            }
            samples.emplace_back(wall, offset);
            onTimeCount++;
        }

        bool known() const { return onTimeCount >= WARM && !samples.empty(); }

        // the monotonic time until which the picture `pts` may be waited for; NaN: unknown (wait as long as it takes)
        double deadline(double pts) const {
            if (!known() || !std::isfinite(pts)) {
                return std::numeric_limits<double>::quiet_NaN();
            }
            return pts + earliest() + allowance();
        }

        double allowance() const {
            return std::max(MIN_ALLOWANCE, period * ALLOWANCE_PERIODS);
        }

        double outputPeriod() const { return period; }

    private:
        double earliest() const {
            double m = std::numeric_limits<double>::infinity();
            for (const auto &s: samples) {
                m = std::min(m, s.second);
            }
            return m;
        }

        std::deque<std::pair<double, double>> samples;   // (wall, wall - pts) of on-time pictures
        int onTimeCount = 0;
        double lastPts = std::numeric_limits<double>::quiet_NaN();
        double period = 0;
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_PULL_CLOCK_H
