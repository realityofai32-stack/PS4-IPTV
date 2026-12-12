/* SPDX-License-Identifier: GPL-3.0-or-later
 * CPU-observed swap-return cadence; no readback, hash, IO, or allocation on a
 * frame. Neither this nor libmpv's flags proves physical HDMI scanout.
 */
#include "runtime.h"
#include "platform.h"
#include "../../../platform/log.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace v7hw {
    namespace {
        bool active = false, pending = false, timed = false;
        int64_t leadUs = 0;
        uint64_t presents = 0, first = 0, last = 0, maxGap = 0, targetSamples = 0, requestsLate = 0, uploadsLate = 0;
        int64_t targetInProcessUs = 0, worstTargetUs = 0;
        std::array<uint64_t, 501> gaps{}, lateSwaps{};
        // NG12: signed swap return - target, 1 ms bins from -OFFSET_LOW ms; pictures whose display interval differs from
        // their timestamps' interval by 3/4 of a refresh or more
        constexpr int OFFSET_LOW = 100;
        std::array<uint64_t, 601> offsets{};
        uint64_t rhythmSamples = 0, offRhythm = 0;
        uint64_t cadenceHolds = 0;   // NG17-FIX1: beyond 3/4 of a refresh, but held as long as the cadence requires
        int64_t previousSwap = 0, previousTarget = 0, rhythmRefreshUs = 0;

        // NG17-FIX1: whether a picture asked for `asked` us was shown for a whole number of refreshes that its own
        // interval requires on this screen (within 1/4 refresh). A 20 ms picture (50 fps) on a 59.94 Hz screen is
        // shown for 1 or 2 refreshes, one in five for 2: 13.4 ms longer than asked, which NG12's 3/4-refresh rule
        // counted as off its rhythm although nothing was late or dropped. 24 fps: 2 or 3 refreshes; 59.94: 1.
        bool cadenceHold(int64_t shown, int64_t asked, int64_t refresh) {
            if (refresh <= 0 || asked <= 0) return false;
            const double q = static_cast<double>(asked) / static_cast<double>(refresh);
            const int64_t lo = static_cast<int64_t>(std::floor(q + 0.1)), hi = static_cast<int64_t>(std::ceil(q - 0.1));
            for (int64_t n: {lo, hi}) {
                if (n >= 1 && std::llabs(shown - n * refresh) * 4 < refresh) return true;
            }
            return false;
        }
    }

    void setRefreshHz(double hz) {
        leadUs = hz >= 48 && hz <= 120 ? 1600 : 0;
        rhythmRefreshUs = hz >= 20 && hz <= 130 ? static_cast<int64_t>(std::llround(1e6 / hz)) : 0;
    }

    int64_t swapLeadUs() { return leadUs; }

    void beginPlayback() {
        active = true;
        pending = timed = false;
        presents = first = last = maxGap = targetSamples = requestsLate = uploadsLate = 0;
        worstTargetUs = 0;
        gaps.fill(0);
        lateSwaps.fill(0);
        offsets.fill(0);
        rhythmSamples = offRhythm = cadenceHolds = 0;
        previousSwap = previousTarget = 0;
    }

    void rendered(uint64_t flags, int64_t targetTime, int64_t startTime, int64_t completeTime) {
        if (!active || !(flags & MPV_RENDER_FRAME_INFO_PRESENT)
            || (flags & (MPV_RENDER_FRAME_INFO_REDRAW | MPV_RENDER_FRAME_INFO_REPEAT))) {
            return;
        }
        pending = true;
        timed = targetTime > 0;
        if (timed) {
            const int64_t lead = targetTime - completeTime;
            targetInProcessUs = static_cast<int64_t>(hwi_clock()) + lead;
            requestsLate += startTime - targetTime > 1000;
            uploadsLate += lead < -1000;
        }
    }

    void afterSwap() {
        // Our mpv context uses audio timing. Acknowledging swaps there makes
        // libmpv's VO wait for each SDL swap before it can start its next frame.
        if (!pending) return;
        pending = false;
        const uint64_t now = hwi_clock();
        if (presents) {
            const uint64_t gap = now - last;
            gaps[std::min<uint64_t>(gap / 1000, gaps.size() - 1)]++;
            maxGap = std::max(maxGap, gap);
        } else {
            first = now;
        }
        last = now;
        presents++;
        if (timed) {
            targetSamples++;
            const int64_t late = static_cast<int64_t>(now) - targetInProcessUs;
            worstTargetUs = std::max(worstTargetUs, late);
            lateSwaps[std::min<size_t>(lateSwaps.size() - 1, static_cast<size_t>(std::max<int64_t>(0, late) / 1000))]++;
            const int64_t bin = std::clamp<int64_t>((late + OFFSET_LOW * 1000 + 500000) / 1000 - 500, 0,
                                                    static_cast<int64_t>(offsets.size()) - 1);
            offsets[static_cast<size_t>(bin)]++;
            if (previousSwap != 0 && rhythmRefreshUs > 0) {
                const int64_t shown = static_cast<int64_t>(now) - previousSwap;
                const int64_t asked = targetInProcessUs - previousTarget;
                rhythmSamples++;
                if (std::llabs(shown - asked) * 4 >= rhythmRefreshUs * 3) {
                    const bool hold = cadenceHold(shown, asked, rhythmRefreshUs);
                    cadenceHolds += hold;
                    offRhythm += !hold;
                }
            }
            previousSwap = static_cast<int64_t>(now);
            previousTarget = targetInProcessUs;
        } else {
            previousSwap = 0;
        }
    }

    std::string presentationRhythm(double screenHz) {
        uint64_t n = 0;
        for (uint64_t c: offsets) n += c;
        if (n == 0) return "NG12 rhythm: no timed pictures";
        auto percentile = [&](double share) {
            const uint64_t wanted = std::max<uint64_t>(1, static_cast<uint64_t>(std::ceil(share * static_cast<double>(n))));
            uint64_t seen = 0;
            for (size_t i = 0; i < offsets.size(); ++i) {
                seen += offsets[i];
                if (seen >= wanted) return static_cast<double>(i) - OFFSET_LOW + 0.5;   // the middle of its 1 ms bin
            }
            return static_cast<double>(offsets.size()) - OFFSET_LOW;
        };
        return diag::format("NG12 rhythm (app swap returns on the CPU clock, not HDMI scanout): swap return minus mpv's "
                            "target p5 %.1f p50 %.1f p95 %.1f ms (%llu); %llu of %llu pictures off their timestamps' "
                            "rhythm by 3/4 refresh or more (%.2f %%) at %.2f Hz; NG17-FIX1: %llu more held exactly "
                            "the refreshes their own rate needs on this screen (not counted)",
                            percentile(0.05), percentile(0.5), percentile(0.95), (unsigned long long) n,
                            (unsigned long long) offRhythm, (unsigned long long) rhythmSamples,
                            rhythmSamples ? 100.0 * static_cast<double>(offRhythm) / static_cast<double>(rhythmSamples) : 0.0,
                            screenHz, (unsigned long long) cadenceHolds);
    }

    uint64_t swappedPictures() { return presents; }

    Presentation presentationCounts(double screenHz) {
        Presentation p;
        p.presents = presents;
        p.seconds = presents >= 2 && last > first ? (last - first) / 1e6 : 0;
        p.longestGapMs = presents < 2 ? 0 : maxGap / 1000.0;
        p.rhythmSamples = rhythmSamples;
        p.offRhythm = offRhythm;
        p.cadenceHolds = cadenceHolds;
        if (screenHz > 0) {
            const double refresh = 1000 / screenHz;
            for (size_t i = 0; i < gaps.size(); ++i) {
                const int count = static_cast<int>(std::lround((i + 0.5) / refresh));
                p.gaps[std::clamp(count, 1, 4) - 1] += gaps[i];
            }
        }
        return p;
    }

    double longestSwapGapMs() { return presents < 2 ? 0 : maxGap / 1000.0; }

    std::string presentationSummary(double screenHz) {
        if (presents < 2 || last <= first) return "too few new pictures";
        const double seconds = (last - first) / 1e6;
        std::string text = diag::format("%llu new pictures swapped in %.1f s = %.2f a second, longest gap %.1f ms",
                                        (unsigned long long)presents, seconds, (presents - 1) / seconds, maxGap / 1000.0);
        if (screenHz > 0) {
            const double refresh = 1000 / screenHz;
            uint64_t intervals[5]{};
            for (size_t i = 0; i < gaps.size(); ++i) {
                const int count = static_cast<int>(std::lround((i + 0.5) / refresh));
                intervals[std::clamp(count, 1, 4)] += gaps[i];
            }
            const double scale = 100.0 / (presents - 1);
            text += diag::format(". Swap gaps of 1 / 2 / 3 / 4+ refreshes at %.2f Hz: %.1f / %.1f / %.1f / %.1f %%",
                                 screenHz, scale * intervals[1], scale * intervals[2], scale * intervals[3], scale * intervals[4]);
        }
        return text;
    }

    std::string presentationTiming(double screenHz) {
        std::string text = diag::format("%llu timed frames, %llu completed rendering over 1 ms after mpv's target, "
                                        "%llu already late at render start, worst swap return %.1f ms after target, lead %.1f ms",
                                        (unsigned long long)targetSamples, (unsigned long long)uploadsLate, (unsigned long long)requestsLate,
                                        worstTargetUs / 1000.0, leadUs / 1000.0);
        if (screenHz > 0 && targetSamples > 0) {
            const size_t refresh = static_cast<size_t>(std::ceil(1000 / screenHz));
            uint64_t count = 0;
            for (size_t i = refresh; i < lateSwaps.size(); ++i) count += lateSwaps[i];
            text += diag::format(", %llu swap returns at least %zu ms after target", (unsigned long long)count, refresh);
        }
        return text;
    }

    void endPlayback() {
        const uint64_t samples = presents ? presents - 1 : 0;
        uint64_t count = 0, p95 = 0;
        for (size_t i = 0; samples > 0 && i < gaps.size(); ++i) {
            count += gaps[i];
            if (count * 100 >= samples * 95) {
                p95 = i == gaps.size() - 1 ? (maxGap + 999) / 1000 : i + 1;
                break;
            }
        }
        LOG_I("player", "HW1_PRESENTATION nonrepeat_requests=%llu swap_span_us=%llu interval_p95_ms_upper=%llu max_interval_us=%llu",
              (unsigned long long)presents, (unsigned long long)(last - first), (unsigned long long)p95,
              (unsigned long long)maxGap);
        active = pending = false;
    }
}
