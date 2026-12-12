// See check_bench.sh. The console test's measurements with the real FFmpeg 5.0 software decoders on the PC (there is
// no PS4 decoder here: H.264 is compared with itself, other threads and other files).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../../src/player/bench/decode_bench.h"
#include "../../src/player/bench/speed_bench.h"
#include "../../src/player/bench/suite.h"
#include "../../src/app/console_test.h"

using namespace bench;
using namespace enhance;

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

int main(int argc, char **argv) {
    REQUIRE(argc == 6);   // <8 refs 1080p h264> <6 refs 720p h264> <10-bit hevc> <1080p film> <folder of the test's media>
    std::atomic<bool> go{false}, cancelled{true};
    auto run = [&](const char *path, int threads, int pictures, bool hashes) {
        DecodeRequest r;
        r.path = path;
        r.threads = threads;
        r.maxPictures = pictures;
        r.hashes = hashes;
        DecodeResult d = decode(r, go);
        printf("  %s\n", d.text().c_str());
        return d;
    };
    DecodeResult one = run(argv[1], 1, 40, true), many = run(argv[1], 6, 40, true), other = run(argv[2], 4, 40, true);
    REQUIRE(one.ok() && one.complete && one.pictures == 40 && one.hashes.size() == 40 && one.width == 1920 && one.sourceFps == 24);
    REQUIRE(difference(one, many).empty());                          // any number of threads: the same pictures
    REQUIRE(difference(one, other).find("differs") != std::string::npos);
    DecodeResult broken = many;
    broken.hashes[21] ^= 1;
    broken.hashes[30] ^= 1;
    REQUIRE(difference(one, broken) == "picture 22 of 40 differs (2 in all)");
    broken = many;
    std::swap(broken.hashes[7], broken.hashes[8]);                  // the order counts
    REQUIRE(!difference(one, broken).empty());
    broken.hashes.pop_back();
    REQUIRE(difference(one, broken) == "39 picture(s) instead of 40");
    DecodeResult fast = run(argv[1], 6, 0, false), ten = run(argv[3], 6, 40, true);
    REQUIRE(fast.complete && fast.pictures == 48 && fast.hashes.empty() && !difference(one, fast).empty());
    REQUIRE(ten.ok() && ten.codec == "hevc" && ten.format == "yuv420p10le" && ten.hashes[0] != 0 && ten.hashes[0] != ten.hashes[20]);

    DecodeRequest bad;   // nothing crashes, every problem has a name
    bad.path = "/nonexistent.mkv";
    REQUIRE(decode(bad, go).error.find("open") == 0);
    bad.path = argv[1];
    bad.decoder = "h264_ps4";
    REQUIRE(decode(bad, go).error == "no decoder for it in this build");
    bad.decoder = "hevc";
    REQUIRE(!decode(bad, go).ok());
    bad.decoder.clear();
    REQUIRE(decode(bad, cancelled).error == "cancelled" && !difference(one, decode(bad, cancelled)).empty());
    bad.maxSeconds = 0;
    DecodeResult early = decode(bad, go);
    REQUIRE(early.error.empty() || early.error == "no pictures");
    REQUIRE(!early.complete);

    std::string error;
    Pictures film = loadPictures(argv[4], 5, 9, go, error);
    REQUIRE(film.size() == 9 && error.empty() && film[0]->image().width() == 1920);
    REQUIRE(loadPictures(argv[3], 0, 4, go, error).empty() && error == "not 8-bit 4:2:0");
    REQUIRE(loadPictures("/nonexistent", 0, 4, go, error).empty() && !error.empty());
    for (int q = 0; q < QUALITIES; q++) {
        PairSpeed s = measurePairs(film, (Quality) q, 0.8, go);
        double steps = s.small;
        for (double v: s.steps) steps += v;
        printf("  quality %d: pair p50 %.1f p95 %.1f ms, %d made, %d refused, steps add up to %.1f of %.1f ms\n", q,
               s.pair.percentile(0.5), s.pair.percentile(0.95), s.made, s.refused, steps, s.pair.mean());
        REQUIRE(s.pair.count() >= 8 && s.made + s.refused == (int) s.pair.count() && s.made > 0);
        REQUIRE(steps > s.pair.mean() * 0.9 && steps < s.pair.mean() * 1.1);   // the steps explain the whole time
    }
    REQUIRE(!effortOf(Quality::Low).fine && effortOf(Quality::High).fine);
    double single = measurePairThreads(film, Quality::Medium, 1, 1, go), four = measurePairThreads(film, Quality::Medium, 4, 1, go);
    printf("  threads: 1 -> %.1f, 4 -> %.1f pairs a second\n", single, four);
    // The time-limited samples vary with scheduling and cover different pairs.
    // Throughput comparisons use the separate replay of the same input frames.
    REQUIRE(single > 0 && four > 0);
    // NG18: the processor's picture filters are gone (Picture Restoration runs on the GPU: tests/v7-ng6/check_paint.sh)
    REQUIRE(measurePairThreads(film, Quality::Low, 2, 5, cancelled) == 0);
    REQUIRE(measurePairs(Pictures(), Quality::Low, 1, go).pair.count() == 0);
    // the console test's steps on its real media; there is no PS4 decoder here, so FFmpeg's own stands in for it
    Context c;
    c.dir = std::string(argv[5]) + "/";
    c.hardware = "h264";
    c.cancel = &go;
    c.scale = 0.2;
    c.line = [](const std::string &t) { printf("    %s\n", t.c_str()); };
    Outcome same = extendedPictures(c);
    printf("  extended: %s: %s (%d pictures, up to %d references)\n", consoletest::stateName(same.state), same.text.c_str(), same.pictures, same.references);
    REQUIRE(same.state == consoletest::State::Passed && same.pictures == 480 && same.references == 8);
    REQUIRE(c.reference.size() == 4);   // kept: the same files at the next depth need no software decoding again
    for (int wrong: {0, 57, 119}) {     // one wrong picture in one file, or two swapped ones: never a proof
        Context bad = c;
        bad.reference["film-1080p-8refs.mkv"].hashes[(size_t) wrong] ^= 1;
        Outcome o = extendedPictures(bad);
        REQUIRE(o.state == consoletest::State::Failed && o.text == "film-1080p-8refs.mkv: picture " + std::to_string(wrong + 1) + " of 120 differs (1 in all)");
    }
    Context swapped = c;
    std::swap(swapped.reference["film-720p-6refs.mkv"].hashes[10], swapped.reference["film-720p-6refs.mkv"].hashes[11]);
    REQUIRE(extendedPictures(swapped).state == consoletest::State::Failed);
    Context broken2 = c;                 // the hardware decoder refuses the file
    broken2.hardware = "h264_ps4";
    REQUIRE(extendedPictures(broken2).state == consoletest::State::Failed);
    Context empty = c;
    empty.dir = "/nonexistent/";
    for (auto step: {extendedPictures, standardPictures, motionSpeed, motionQuality, gpuRestore, softwareSpeed}) REQUIRE(step(empty).state == consoletest::State::Skipped);
    Context halted = c;
    halted.cancel = &cancelled;
    halted.reference.clear();
    for (auto step: {extendedPictures, standardPictures, motionSpeed, motionQuality, gpuRestore, softwareSpeed}) REQUIRE(step(halted).state == consoletest::State::Skipped);
    Outcome standard = standardPictures(c);
    REQUIRE(standard.state == consoletest::State::Passed && standard.pictures == 240);
    Outcome software = softwareSpeed(c), motion = motionSpeed(c);
    printf("  software: %s\n  motion: %s\n", software.text.c_str(), motion.text.c_str());
    REQUIRE(software.state == consoletest::State::Passed && motion.state == consoletest::State::Passed);
    // NG8: the motion pictures of the film against the real ones, exactly the pixels the console must draw
    Outcome quality = motionQuality(c);
    printf("  motion quality: %s: %s\n", consoletest::stateName(quality.state), quality.text.c_str());
    REQUIRE(quality.state == consoletest::State::Passed);
    for (const char *codec: {"h264", "hevc", "vp9"}) REQUIRE(software.text.find(codec) != std::string::npos);
    // What the decoder really used is checked after every decode (two for each file). Any complaint makes the whole
    // step fail, whichever file and whichever of the two it was.
    for (int wrongAt = 0; wrongAt <= 8; wrongAt++) {
        Context u = c;
        int calls = 0;
        u.used = [&calls, wrongAt]() -> std::string { return ++calls == wrongAt ? "it decoded in software" : ""; };
        const Outcome o = extendedPictures(u);
        if (wrongAt == 0) {
            REQUIRE(o.state == consoletest::State::Passed && calls == 8 && o.references == 8);
        } else {
            REQUIRE(o.state == consoletest::State::Failed && calls == wrongAt);
            REQUIRE(o.text.find("it decoded in software") != std::string::npos);
        }
    }
    // NG19-FIX1 (ported by NG27; NG3 failed the step here): a decoder that could only be set up at a smaller depth
    // (direct memory) says nothing about the asked one. That file is "not tested at this depth"; the proof covers
    // the others, and without a file of more than 4 references it is no proof at all (Unsupported, never Passed).
    {
        Context u = c;
        int calls = 0;
        u.used = [&calls]() -> std::string { return ++calls == 1 ? "only depth 3 was possible" : ""; };   // the 5-ref file
        const Outcome o = extendedPictures(u);
        REQUIRE(o.state == consoletest::State::Passed && o.references == 8 && calls == 7);
        REQUIRE(o.text.find("not tested at this depth (direct memory): film-818p-5refs.mkv") != std::string::npos);
        Context none = c;
        none.used = []() -> std::string { return "only depth 3 was possible"; };
        const Outcome n = extendedPictures(none);
        REQUIRE(n.state == consoletest::State::Unsupported && n.references == 0);
    }
    {
        Context u = c;
        u.used = []() -> std::string { return "it used the extended mode"; };
        REQUIRE(standardPictures(u).state == consoletest::State::Failed);
    }

    // what counts as passed in a playback step: each fault alone is enough to fail.
    // NG27: ported to the judge as it is since NG15 / NG18 / NG26-FIX2 (src/player/bench/suite.cpp); every fault of the
    // NG3-NG9 version is kept, through the field that took its place: the swap rate -> the sustained cadence of new
    // pictures against the target (50 / 60 FPS, the screen's rate at most), "cadence kept" -> one-refresh gaps,
    // "full quality" (one quality since NG15) -> pictures the smoothing missed, "smoothing given up" -> the reason it
    // stayed idle, processor filters (gone in NG18) -> restoration. tests/v7-ng18/test_judge.cpp covers restoration
    // and the 50 FPS cadences in more detail.
    Played good;
    good.started = good.running = good.askedSmooth = true;
    good.smooth = (int) Smooth::Fixed60;
    good.screenHz = 59.94;
    good.sourceFps = 24;
    good.seconds = good.wanted = 20;
    good.positionAdvance = 20;
    good.rendered = 1200;
    good.swapped = 1199;
    good.swapMeasured = true;
    good.sustainedSeconds = 15;
    good.sustainedSwaps = 899;      // 59.93 a second
    good.sustainedGaps[0] = 899;    // every refresh a new picture
    good.created = 700;
    good.dropped = 9;               // 0.75 % of 1199 (1 % allowed)
    REQUIRE(judge(good).state == consoletest::State::Passed);
    auto fails = [&good](auto change, const char *why) {
        Played p = good;
        change(p);
        Outcome o = judge(p);
        if (o.state != consoletest::State::Failed || o.text.find(why) != 0) { fprintf(stderr, "%s: %s\n", why, o.text.c_str()); return false; }
        return true;
    };
    REQUIRE(fails([](Played &p) { p.started = false; }, "it did not start"));
    REQUIRE(fails([](Played &p) { p.seconds = 11; }, "the media clock advanced too little"));
    REQUIRE(fails([](Played &p) { p.positionAdvance = 0; }, "the media clock advanced too little"));
    REQUIRE(fails([](Played &p) { p.rendered = 0; }, "it did not start"));
    REQUIRE(fails([](Played &p) { p.sustainedSwaps = 800; }, "too few new pictures reached the screen"));
    REQUIRE(fails([](Played &p) { p.sustainedGaps[0] = 800; p.sustainedGaps[1] = 99; }, "pictures were repeated on the screen"));
    REQUIRE(fails([](Played &p) { p.missed = 20; }, "the smoothing missed pictures"));
    REQUIRE(fails([](Played &p) { p.created = 0; }, "no pictures were made"));
    REQUIRE(fails([](Played &p) { p.audioRequired = true; }, "audio output or the audio clock"));
    REQUIRE(fails([](Played &p) { p.hardwareRequired = true; }, "the session fell back to software"));
    REQUIRE(fails([](Played &p) { p.running = false; }, "the processing did not run"));      // the PC preview's case
    REQUIRE(fails([](Played &p) { p.idle = "NeedsGpu"; }, "the smoothing did not run (NeedsGpu)"));
    REQUIRE(fails([](Played &p) { p.askedRestore = true; p.restored = 400; p.unrestored = 3; },
                  "3 pictures were shown without restoration"));
    REQUIRE(fails([](Played &p) { p.sourceFps = 0; }, "the video's rate is not known"));
    REQUIRE(fails([](Played &p) { p.dropped = 12; }, "too many dropped"));                  // 1.0 % of 1198.8
    REQUIRE(fails([](Played &p) { p.sustainedDrops = 2; }, "too many dropped"));            // after the first 5 s
    REQUIRE(fails([](Played &p) {
        p.sourceFps = 50;
        p.askedSmooth = false;
        p.smooth = 0;
        p.dropped = 50;
        p.seconds = p.positionAdvance = 23.8;
        p.wanted = 24;
        p.swapped = 1140;
    }, "too many dropped"));   // NG2's 50 fps clip: 4.2 %
    REQUIRE(fails([](Played &p) { p.rhythmSamples = 1000; p.offRhythm = 20; }, "pictures were shown off their rhythm"));
    REQUIRE(fails([](Played &p) { p.longestGapMs = 1001.3; }, "the picture froze for 1001 ms"));   // NG5: passed
    REQUIRE(fails([](Played &p) { p.avOver80 = 3; }, "sound and picture drifted apart (3 samples over 80 ms)"));
    {
        Played p = good;
        p.longestGapMs = 100.1;     // NG5's film with Double: two late refreshes are no freeze
        REQUIRE(judge(p).state == consoletest::State::Passed);
        p.askedGpu = true;
        p.drawnByGpu = 650;
        REQUIRE(judge(p).state == consoletest::State::Passed);
        p.hardwareRequired = false;
        p.softwareBecause = "interlaced";   // NG19-FIX1: hardware not applicable: reported, not a failure
        REQUIRE(judge(p).state == consoletest::State::Passed
                && judge(p).text.find("hardware not applicable: interlaced") != std::string::npos);
    }
    REQUIRE(fails([](Played &p) { p.askedGpu = true; p.drawnByGpu = 500; }, "the GPU drew too few"));
    REQUIRE(fails([](Played &p) { p.askedGpu = true; p.drawnByGpu = 700; p.gpuProblem = "a wrong pixel"; },
                  "GPU drawing stopped (a wrong pixel)"));
    REQUIRE(fails([](Played &p) { p.askedGpu = true; p.drawnByGpu = 700; p.askedGpuMotion = true; p.searched = 600;
                                  p.searchedByGpu = 290; }, "the GPU searched too few of the pairs"));
    REQUIRE(fails([](Played &p) { p.askedGpu = true; p.drawnByGpu = 700; p.askedGpuMotion = true; p.searched = 600;
                                  p.searchedByGpu = 590; p.gpuMotionProblem = "broken: a wrong vector"; },
                  "GPU motion search stopped (broken: a wrong vector)"));
    {
        Context none = c;           // a PC has no graphics processor to use
        REQUIRE(gpuDrawing(none).state == consoletest::State::Skipped);
        REQUIRE(gpuMotion(none).state == consoletest::State::Skipped);
    }
    Played unchanged;      // nothing asked for: only the start, the time and the drops count (1 % since NG15)
    unchanged.started = true;
    unchanged.seconds = unchanged.wanted = 20;
    unchanged.positionAdvance = 20;
    unchanged.rendered = 1000;
    unchanged.sourceFps = 50;
    unchanged.dropped = 10;
    REQUIRE(judge(unchanged).state == consoletest::State::Passed);
    unchanged.dropped = 11;
    REQUIRE(judge(unchanged).state == consoletest::State::Failed);
    printf("PASS console test measurements (FFmpeg 5.0 software decoders on the PC; no PS4 result)\n");
}
