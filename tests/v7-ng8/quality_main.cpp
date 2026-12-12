// The Validation step motion-quality on the PC: the same code on the same media folder as the console.
//   quality <media folder>                     prints each case, its numbers and its pixel hash
//   quality <media folder> <file> <seconds>...  explore: High and Low at those places of one file
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "../../src/player/bench/speed_bench.h"
#include "../../src/player/bench/suite.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: quality <media folder>\n");
        return 2;
    }
    std::atomic<bool> go{false};
    for (int i = 3; i < argc; i++) {
        std::string error;
        const bench::Pictures p = bench::loadPictures(std::string(argv[1]) + "/" + argv[2], atof(argv[i]), 9, go, error);
        for (enhance::Quality q: {enhance::Quality::High, enhance::Quality::Low}) {
            const bench::PairQuality r = bench::measureQuality(p, q, go);
            printf("%s %s q%d: %d drawn, PSNR %.2f blend %.2f grid %+.3f %s\n", argv[2], argv[i], (int) q, r.made,
                   r.psnr, r.blendPsnr, r.grid, error.c_str());
        }
    }
    if (argc > 3) {
        return 0;
    }
    bench::Context c;
    c.dir = std::string(argv[1]) + "/";
    c.cancel = &go;
    c.line = [](const std::string &t) { printf("  %s\n", t.c_str()); };
    const bench::Outcome o = bench::motionQuality(c);
    printf("%s: %s\n", consoletest::stateName(o.state), o.text.c_str());
    return o.state == consoletest::State::Failed ? 1 : 0;
}
