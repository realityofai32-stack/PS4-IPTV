// NG18: the console test's verdict on a playback step with Picture Restoration (bench::judge): every source picture shown
// restored, or the step fails; restoration's own faults fail it; its numbers are in the line. The judge's older test
// (tests/v7-ng3/test_bench.cpp) still uses fields NG15 removed and does not build since; this one covers NG18's rules
// and the NG15 rules a restoration step depends on.   tests/v7-ng18/check_judge.sh
#include <cstdio>
#include <cstdlib>
#include <string>

#include "player/bench/suite.h"
#include "player/enhance/pipeline.h"

using namespace bench;

static int checks = 0, failures = 0;
#define CHECK(c) do { checks++; if (!(c)) { failures++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// 20 s of a 24 fps film shown at 24 fps on a 60 Hz screen, restored, measured as a good console run would be
static Played restoredFilm() {
    Played p;
    p.started = true;
    p.seconds = p.wanted = p.positionAdvance = 20;
    p.sourceFps = 24;
    p.screenHz = 60;
    p.smooth = (int) enhance::Smooth::Off;
    p.rendered = p.swapped = 480;
    p.swapMeasured = true;
    p.sustainedSeconds = 15;
    p.sustainedSwaps = 360;
    p.sustainedGaps[1] = 180;   // 24 on 60: 2 and 3 refreshes
    p.sustainedGaps[2] = 180;
    p.dropped = 1;
    p.hardware = p.hardwareRequired = true;
    p.running = true;
    p.askedRestore = true;
    p.restored = 480;
    return p;
}

static bool fails(Played p, const std::string &why) {
    const Outcome o = judge(p);
    const bool ok = o.state == consoletest::State::Failed && o.text.compare(0, why.size(), why) == 0;
    if (!ok) fprintf(stderr, "  expected \"%s\", got %s: %s\n", why.c_str(), consoletest::stateName(o.state), o.text.c_str());
    return ok;
}

int main() {
    const Played good = restoredFilm();
    const Outcome o = judge(good);
    printf("restored film: %s: %s\n", consoletest::stateName(o.state), o.text.c_str());
    CHECK(o.state == consoletest::State::Passed && o.text.find("restored 480 of 480") != std::string::npos);

    Played p = good;   // one picture shown as decoded: every displayed picture is treated alike, or the step fails
    p.restored = 479;
    p.unrestored = 1;
    CHECK(fails(p, "1 pictures were shown without restoration"));
    p = good;
    p.restored = 0;
    CHECK(fails(p, "no picture was restored"));
    // NG18-FIX1: footage measured clean is shown as decoded, as restoration asks: it passes, all or part of it
    p = good;
    p.restored = 0;
    p.clean = 480;
    {
        const Outcome c = judge(p);
        printf("clean film: %s: %s\n", consoletest::stateName(c.state), c.text.c_str());
        CHECK(c.state == consoletest::State::Passed && c.text.find("restored 0 of 480 (480 clean") != std::string::npos);
    }
    p.restored = 200;
    p.clean = 280;
    p.restoreP50 = 4.2;
    p.restoreP95 = 6.5;
    {
        const Outcome c = judge(p);
        CHECK(c.state == consoletest::State::Passed && c.text.find("restoration ms p50 4.2 p95 6.5") != std::string::npos);
    }
    p.unrestored = 1;   // ... but one shown without it still fails
    CHECK(fails(p, "1 pictures were shown without restoration"));
    p = good;
    p.restoreProblem = "a wrong pixel in row 540";
    CHECK(fails(p, "picture restoration stopped (a wrong pixel in row 540)"));
    p = good;
    p.running = false;   // the filter left the chain
    CHECK(fails(p, "the processing did not run"));

    // restoration's cost shows in the playback rules, unchanged: a slower GPU must not pass on fewer pictures
    p = good;
    p.sustainedSwaps = 340;
    CHECK(fails(p, "too few new pictures reached the screen"));
    p = good;
    p.dropped = 6;   // over 1 % of 480
    CHECK(fails(p, "too many dropped pictures"));
    p = good;
    p.longestGapMs = 300;
    CHECK(fails(p, "the picture froze for 300 ms"));

    // restoration with 60 FPS: both rules at once, and the smoothing's own ones still apply
    Played both = good;
    both.smooth = (int) enhance::Smooth::Fixed60;
    both.askedSmooth = true;
    both.sustainedSwaps = (uint64_t) (enhance::FIXED_60_HZ * 15);
    both.sustainedGaps[0] = both.sustainedSwaps;
    both.sustainedGaps[1] = both.sustainedGaps[2] = 0;
    both.swapped = both.rendered = 1200;
    both.created = 720;
    both.askedGpu = true;
    both.drawnByGpu = 720;
    CHECK(judge(both).state == consoletest::State::Passed);
    p = both;
    p.unrestored = 2;
    CHECK(fails(p, "2 pictures were shown without restoration"));
    p = both;
    p.missed = 20;
    CHECK(fails(p, "the smoothing missed pictures"));
    p = both;
    p.gpuProblem = "the drawing took too long";
    CHECK(fails(p, "GPU drawing stopped"));

    // NG26-FIX2: the 50 FPS target on the console's 59.94 Hz output: 50 new pictures a second are the cadence (each
    // held one or two refreshes: not "repeated", never judged per refresh), fewer fail; restoration's rules as before
    Played fifty = both;
    fifty.smooth = (int) enhance::Smooth::Fixed50;
    fifty.sourceFps = 25;
    fifty.screenHz = enhance::FIXED_60_HZ;
    fifty.sustainedSwaps = 50 * 15;
    fifty.sustainedGaps[0] = 600;   // 59.94 / 50: four in five held one refresh, one in five two
    fifty.sustainedGaps[1] = 150;
    fifty.sustainedGaps[2] = 0;
    fifty.swapped = fifty.rendered = 1000;
    fifty.created = 500;
    fifty.drawnByGpu = 500;
    const Outcome fiftyOutcome = judge(fifty);
    printf("50 FPS: %s: %s\n", consoletest::stateName(fiftyOutcome.state), fiftyOutcome.text.c_str());
    CHECK(fiftyOutcome.state == consoletest::State::Passed && fiftyOutcome.text.find("of 50.00") != std::string::npos);
    p = fifty;
    p.sustainedSwaps = 30 * 15;   // the source's own 25 and a few: the target not met
    CHECK(fails(p, "too few new pictures reached the screen"));
    // 60 FPS on that output is judged against 59.94 (never more: the PS4 sends 59.94 Hz)
    p = both;
    p.screenHz = enhance::FIXED_60_HZ;
    CHECK(judge(p).text.find("of 59.94") != std::string::npos);
    // a source above 31 fps with either target: its own rate is the cadence (nothing to make)
    Played native = good;
    native.askedRestore = false;
    native.smooth = (int) enhance::Smooth::Fixed60;
    native.sourceFps = 50;
    native.screenHz = enhance::FIXED_60_HZ;
    native.sustainedSwaps = 50 * 15;
    native.sustainedGaps[0] = 600;
    native.sustainedGaps[1] = 150;
    native.sustainedGaps[2] = 0;
    native.swapped = native.rendered = 1000;
    const Outcome nativeOutcome = judge(native);
    CHECK(nativeOutcome.state == consoletest::State::Passed && nativeOutcome.text.find("of 50.00") != std::string::npos);
    native.smooth = (int) enhance::Smooth::Fixed50;
    CHECK(judge(native).state == consoletest::State::Passed);

    // a step without restoration knows nothing of it
    Played off = good;
    off.askedRestore = false;
    off.restored = 0;
    off.unrestored = 480;
    const Outcome offOutcome = judge(off);
    CHECK(offOutcome.state == consoletest::State::Passed && offOutcome.text.find("restored") == std::string::npos);

    // NG28FIX1K2: the film's own pace over the sustained part. Real time passes and is in the line; the owner's
    // NG28FIX1K console run (0.88 of real time, no drop) fails, also where the screen's cadence looked right
    Played paced = good;
    paced.sustainedAdvance = 15.0;
    paced.sustainedClock = 15.05;
    const Outcome pacedOutcome = judge(paced);
    CHECK(pacedOutcome.state == consoletest::State::Passed
          && pacedOutcome.text.find("media 99.7 % of real time") != std::string::npos);
    paced.sustainedAdvance = 0.88 * 15.05;
    CHECK(fails(paced, "the film played slower than real time"));
    paced.sustainedAdvance = 0.981 * 15.05;   // the margin: a picture at each end of 15 s is about 0.6 %
    CHECK(judge(paced).state == consoletest::State::Passed);
    paced = good;   // under MIN_REALTIME_SECONDS, or not measured (a step that seeks): not judged on it
    paced.sustainedAdvance = 2;
    paced.sustainedClock = 4;
    CHECK(judge(paced).state == consoletest::State::Passed);
    CHECK(judge(good).text.find("of real time") == std::string::npos);

    printf("%s judge: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
