// NG17: the Validation steps ref60-quality, motion-quality and ng17-quality on the PC: the same code on the same media
// as the console (their pixel hashes go into src/player/bench/suite.cpp).
//   ng17_quality <media folder> [ng16]   (ng16: ref60-quality and motion-quality with the NG16 rules: the sealed hashes)
#include <atomic>
#include <cstdio>
#include <string>

#include "../../src/player/bench/suite.h"
#include "../../src/player/enhance/motion.h"

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: ng17_quality <media folder>\n");
        return 2;
    }
    std::atomic<bool> go{false};
    bench::Context c;
    c.dir = std::string(argv[1]) + "/";
    c.cancel = &go;
    c.line = [](const std::string &t) { printf("  %s\n", t.c_str()); };
    const bool ng16 = argc > 2 && std::string(argv[2]) == "ng16";
    enhance::setNg17Rules(!ng16);
    int failed = 0;
    for (auto step: {bench::reference60, bench::motionQuality, bench::ng17Quality}) {
        if (ng16 && step == bench::ng17Quality) break;
        const bench::Outcome o = step(c);
        printf("%s: %s\n", consoletest::stateName(o.state), o.text.c_str());
        failed += o.state == consoletest::State::Failed;
    }
    return failed ? 1 : 0;
}
