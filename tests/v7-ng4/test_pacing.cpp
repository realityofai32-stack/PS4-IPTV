#include "../../src/player/hwdec/validated/runtime.h"
#include "../../src/player/hwdec/validated/platform.h"

#include <cassert>
#include <cstdio>

static uint64_t now = 1000000;
extern "C" uint64_t hwi_clock() { return now; }

int main() {
    using namespace v7hw;
    beginPlayback();
    setRefreshHz(0);
    assert(swapLeadUs() == 0);
    setRefreshHz(59.94);
    assert(swapLeadUs() == 1600);
    rendered(MPV_RENDER_FRAME_INFO_PRESENT, 9060, 8900, 9000);
    assert(swappedPictures() == 0);
    now += 16683;
    afterSwap();
    assert(swappedPictures() == 1);
    afterSwap();
    assert(swappedPictures() == 1);
    for (const auto type: {MPV_RENDER_FRAME_INFO_REDRAW, MPV_RENDER_FRAME_INFO_REPEAT}) {
        rendered(MPV_RENDER_FRAME_INFO_PRESENT | type, 0, 0, 0);
        afterSwap();
    }
    assert(swappedPictures() == 1);
    rendered(MPV_RENDER_FRAME_INFO_PRESENT, 21000, 22500, 23000);
    now += 16683;
    afterSwap();
    assert(swappedPictures() == 2);
    assert(presentationTiming(59.94).find("2 timed frames, 1 completed rendering") != std::string::npos);
    assert(presentationTiming(59.94).find("1 already late at render start") != std::string::npos);
    assert(presentationSummary(59.94).find("2 new pictures") != std::string::npos);
    endPlayback();
    beginPlayback();
    assert(swappedPictures() == 0);
    // NG12: swap return minus target, and pictures off their timestamps' rhythm (one swap a refresh late)
    const uint64_t first = now;
    for (int i = 0; i < 10; ++i) {
        const int64_t target = (int64_t) first + 10000 + i * 16683;
        rendered(MPV_RENDER_FRAME_INFO_PRESENT, target, (int64_t) now, (int64_t) now);
        now += i == 5 ? 2 * 16683 : 16683;
        afterSwap();
    }
    const std::string rhythm = presentationRhythm(59.94);
    assert(rhythm.find("p50 6.5 p95 23.5 ms (10)") != std::string::npos);
    assert(rhythm.find("1 of 9 pictures off") != std::string::npos);
    assert(rhythm.find("not HDMI scanout") != std::string::npos);
    assert(rhythm.find("NG17-FIX1: 0 more held") != std::string::npos);
    endPlayback();
    // NG17-FIX1: 50 fps on 59.94 Hz, shown 1, 1, 1, 1, 2 refreshes (the cadence): none off its rhythm, the 2-refresh
    // holds counted apart; one picture shown 3 refreshes is still off
    beginPlayback();
    {
        const uint64_t start = now;
        for (int i = 0; i < 21; ++i) {
            const int64_t target = (int64_t) start + 10000 + i * 20000;
            rendered(MPV_RENDER_FRAME_INFO_PRESENT, target, (int64_t) now, (int64_t) now);
            now += i == 17 ? 3 * 16683 : i % 5 == 4 ? 2 * 16683 : 16683;
            afterSwap();
        }
        const std::string cadence = presentationRhythm(59.94);
        assert(cadence.find("1 of 20 pictures off") != std::string::npos);
        assert(cadence.find("NG17-FIX1: 4 more held") != std::string::npos);
    }
    endPlayback();
    beginPlayback();
    assert(presentationRhythm(59.94).find("no timed pictures") != std::string::npos);
    puts("PASS refresh lead, request and render deadlines, and distinct-frame swap counters");
}
