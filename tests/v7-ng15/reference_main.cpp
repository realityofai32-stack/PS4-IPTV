// NG15: the Validation steps ref60-quality and motion-quality on the PC: the same code on the same media as the console.
//   reference <media folder>                 both steps, their numbers and pixel hashes
//   reference <media folder> <seconds>...    explore ref60 at those places
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "../../src/player/bench/speed_bench.h"
#include "../../src/player/bench/suite.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: reference <media folder> [seconds...]\n");
        return 2;
    }
    std::atomic<bool> go{false};
    for (int i = 2; i < argc; i++) {
        std::string error;
        const bench::Pictures p = bench::loadPictures(std::string(argv[1]) + "/" + bench::media::REF_60, atof(argv[i]),
                                                      17, go, error);
        const bench::PairQuality r = bench::measureQuality(p, enhance::PLAYBACK_QUALITY, go, 1080 - 140, 1080 - 50);
        printf("%s s: %d drawn, PSNR %.2f repeat %.2f blend %.2f broken %.3f %% p99 %.0f detail %.3f caption %.2f "
               "grid %+.3f %016llx %s\n", argv[i], r.made, r.psnr, r.repeatPsnr, r.blendPsnr, 100 * r.brokenShare,
               r.worstBlock, r.sharpness, r.stillPsnr, r.grid, (unsigned long long) r.hash, error.c_str());
    }
    if (argc > 2) {
        return 0;
    }
    bench::Context c;
    c.dir = std::string(argv[1]) + "/";
    c.cancel = &go;
    c.line = [](const std::string &t) { printf("  %s\n", t.c_str()); };
    int failed = 0;
    for (auto step: {bench::reference60, bench::motionQuality}) {
        const bench::Outcome o = step(c);
        printf("%s: %s\n", consoletest::stateName(o.state), o.text.c_str());
        failed += o.state == consoletest::State::Failed;
    }
    return failed ? 1 : 0;
}
