// NG13-FIX2: the main loop's stall recorder (src/player/loop_watch.h). It must find the long passes, put their time
// in the right part, keep the longest in time order, and cost nothing when not recording.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "player/loop_watch.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

using namespace loopwatch;

static std::array<double, PHASES> pass(Phase p, double ms) {
    std::array<double, PHASES> a{};
    a[INPUT] = 0.4;
    a[PLAYER] = 0.3;
    a[VIDEO_RENDER] = 1.5;
    a[DRAW_SWAP] = 14;   // a normal pass: mostly waiting for the screen in the swap
    a[p] += ms;
    return a;
}

int main() {
    Record r;
    r.reset(1000 / 59.94);
    REQUIRE(r.threshold() > 25.0 && r.threshold() < 25.1);
    // the console's pattern: one 2-3 refresh pass every 10 s among 59.94 passes a second
    double at = 0;
    int stalls = 0;
    for (int i = 0; i < 60 * 60; i++, at += 1 / 59.94) {
        if (i > 0 && i % 600 == 0) {
            r.add(at, pass(i % 1200 == 0 ? PLAYER : DRAW_SWAP, 20 + (i / 600) * 3), true);
            stalls++;
        } else {
            r.add(at, pass(SCREENS, 0.1), true);
        }
    }
    REQUIRE(r.passes() == 3600 && r.stalls() == (uint64_t) stalls);
    REQUIRE(r.largestCounts()[PLAYER] == 2 && r.largestCounts()[DRAW_SWAP] == 3);
    int n = 0;
    auto w = r.worst(n);
    REQUIRE(n == 5);
    for (int i = 1; i < n; i++) REQUIRE(w[(size_t) i].at > w[(size_t) i - 1].at);
    REQUIRE(w[0].at > 9.9 && w[0].at < 10.1);
    const std::string s = r.summary();
    printf("%s\n", s.c_str());
    REQUIRE(s.find("3600 passes, 5 over 25.0 ms") != std::string::npos);
    REQUIRE(s.find("longest part: player 2, draw+swap 3") != std::string::npos);
    REQUIRE(s.find("at 10.01 s") != std::string::npos);
    // more stalls than kept: the longest WORST stay
    Record many;
    many.reset(16.683);
    for (int i = 0; i < 20; i++) many.add(i, pass(JOBS, 10 + i), false);
    many.worst(n);
    REQUIRE(n == Record::WORST && many.stalls() == 20);
    auto kept = many.worst(n);
    REQUIRE(kept[0].ms > 10 + 11 && kept[0].phaseMs[JOBS] >= 10 + 12);
    // an idle screen's numbers: none
    Record none;
    none.reset(0);
    REQUIRE(none.summary().find("0 passes, 0 over 25.0 ms") != std::string::npos);

    // the app's flow on the real clock: the parts in order, a slow part found
    startRecording(59.94);
    for (int i = 0; i < 3; i++) {
        beginPass();
        mark(INPUT);
        mark(SCREENS);
        mark(JOBS);
        if (i == 1) std::this_thread::sleep_for(std::chrono::milliseconds(40));
        mark(IMAGES);
        mark(NATIVE);
        mark(PLAYER);
        mark(SCREENS);
        video(1.0, 2.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
        endPass();
    }
    const Record &c = current();
    REQUIRE(c.passes() == 3 && c.stalls() == 1);
    REQUIRE(c.largestCounts()[IMAGES] == 1);
    REQUIRE(c.stallMs()[VIDEO_RENDER] == 1.0 && c.stallMs()[VIDEO_WAIT] == 2.0);
    stopRecording();
    beginPass();
    endPass();
    REQUIRE(current().passes() == 3);   // not recording: nothing added
    printf("loop watch PASS\n");
    return 0;
}
