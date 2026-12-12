// The screen's refresh rate, measured from the app's own buffer swaps (they wait for the screen) while it draws
// Two windows must agree. A window accepts gaps of a few refreshes if enough
// swaps also complete on consecutive refreshes. This lets a 48 fps stream
// reveal a 60 Hz screen without treating a 30 fps loop as a 60 Hz measurement.

#ifndef PS4IPTV_PLAYER_ENHANCE_REFRESH_H
#define PS4IPTV_PLAYER_ENHANCE_REFRESH_H

#include <array>
#include <cmath>

namespace enhance {

    // Can a screen show this many pictures a second evenly: every picture for the same whole number of refreshes? The TV
    // and film rates (23.976, 29.97, 59.94) count as 24, 30 and 60: one refresh more or less in 17 seconds.
    inline bool shownEvenly(double fps, double hz) {
        if (fps <= 0 || hz <= 0 || fps > hz * 1.005) {
            return false;   // more pictures than refreshes: some are never shown
        }
        const double each = hz / fps, whole = std::round(each);
        return std::fabs(each - whole) < whole * 0.005;
    }

    class RefreshMeter {
    public:
        static constexpr int RUN = 90;

        // after each swap: `t` in seconds. Returns true when the rate is found (or changes).
        bool swapped(double t) {
            const double gap = t - last;
            last = t;
            if (!(gap > 0.002 && gap < 0.090)) {
                // NG12: an idle screen or a hitch says nothing either way: skipped, the window goes on. (It used to
                // start again, so NG9's console knew the rate only 3.8 s into its first video, then made 59.94
                // pictures a second instead of 48 at once, fell behind and stepped down four times.) Two whole
                // windows must still agree.
                return false;
            }
            for (std::size_t i = 0; i < rates.size(); ++i) {
                const double ticks = gap * rates[i];
                const auto whole = std::lround(ticks);
                if (whole < 1 || whole > 4 || std::fabs(ticks - whole) > 0.0025 * rates[i]) continue;
                ++votes[i].matching;
                votes[i].consecutive += whole == 1;
                votes[i].elapsed += gap;
                votes[i].refreshes += whole;
            }
            if (++count < RUN) {
                return false;
            }
            count = 0;
            double known = 0;
            for (std::size_t i = 0; i < rates.size(); ++i) {
                const Vote &vote = votes[i];
                if (vote.matching >= RUN * 9 / 10 && vote.consecutive >= RUN / 2
                    && std::fabs(vote.elapsed * rates[i] - vote.refreshes) <= vote.refreshes * 0.006) {
                    known = rates[i];
                }
            }
            votes = {};
            bool agreed = known > 0 && known == candidate;
            candidate = known;
            if (!agreed || known == rateHz) {
                return false;
            }
            rateHz = known;
            return true;
        }

        double hz() const { return rateHz; }

    private:
        struct Vote {
            int matching = 0, consecutive = 0;
            long refreshes = 0;
            double elapsed = 0;
        };
        static constexpr std::array<double, 3> rates{50.0, 60000 / 1001.0, 120000 / 1001.0};
        std::array<Vote, rates.size()> votes{};
        double last = 0, candidate = 0, rateHz = 0;
        int count = 0;
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_REFRESH_H
