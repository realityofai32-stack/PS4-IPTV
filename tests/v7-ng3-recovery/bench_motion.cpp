// Replay identical input and phases through the sealed NG3 and current motion kernels.
#include "motion.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace enhance;

static bool transfer(FILE *f, const Image &image, bool writing) {
    for (const Plane &p: image.p) {
        for (int y = 0; y < p.height; ++y) {
            size_t n = writing ? fwrite(p.row(y), 1, p.width, f) : fread(p.row(y), 1, p.width, f);
            if (n != static_cast<size_t>(p.width)) {
                return false;
            }
        }
    }
    return true;
}

int main(int argc, char **argv) {
    if (argc != 7) {
        fprintf(stderr, "usage: %s width height input.yuv quality phases output.yuv\n", argv[0]);
        return 2;
    }
    const int w = atoi(argv[1]), h = atoi(argv[2]), phases = atoi(argv[5]);
    const int level = atoi(argv[4]);
    if (level < 0 || level > 2 || phases < 1 || phases > 2) {
        return 2;
    }
    FILE *in = fopen(argv[3], "rb"), *out = fopen(argv[6], "wb");
    Pyramid pa, pb;
    Buffer a, b, result[2];
    PairMotion motion;
    if (!in || !out || !pa.resize(w, h) || !pb.resize(w, h) || !a.resize(w, h) || !b.resize(w, h)
        || !result[0].resize(w, h) || !result[1].resize(w, h) || !motion.resize(w, h) || !transfer(in, a.image(), false)) {
        return 2;
    }
    pa.build(a.image().p[0]);
    std::vector<double> pairMs, renderMs;
    unsigned made = 0, cuts = 0;
    double blocksMs = 0;
    using Clock = std::chrono::steady_clock;
    auto elapsed = [](Clock::time_point start, Clock::time_point stop) {
        return std::chrono::duration<double, std::milli>(stop - start).count();
    };
    while (transfer(in, b.image(), false)) {
        auto start = Clock::now();
        pb.build(b.image().p[0]);
        const bool analysed = motion.analyse(a.image(), pa, b.image(), pb, effortOf(static_cast<Quality>(level)));
        cuts += !analysed;
        bool rendered[2]{};
        auto analysedAt = Clock::now();
        for (int p = 0; p < phases; ++p) {
            const double phase = phases == 1 ? 0.5 : (p + 1) * 0.4;
            rendered[p] = analysed && motion.render(a.image(), b.image(), phase, result[p].image());
        }
        auto end = Clock::now();
        pairMs.push_back(elapsed(start, end));
        renderMs.push_back(elapsed(analysedAt, end));
        blocksMs += motion.stepSeconds()[STEP_BLOCKS] * 1000;
        for (int p = 0; p < phases; ++p) {
            if (fputc(rendered[p], out) == EOF) {
                return 2;
            }
            if (rendered[p]) {
                ++made;
                if (!transfer(out, result[p].image(), true)) {
                    return 2;
                }
            }
        }
        std::swap(a, b);
        std::swap(pa, pb);
    }
    fclose(in);
    if (fclose(out) != 0 || pairMs.empty()) {
        return 2;
    }
    auto percentile = [](std::vector<double> &values, unsigned pct) {
        std::sort(values.begin(), values.end());
        return values[(values.size() - 1) * pct / 100];
    };
    const double p50 = percentile(pairMs, 50), p95 = percentile(pairMs, 95);
    printf("%dx%d q=%d phases=%d pairs=%zu generated=%u cuts=%u pair p50=%.3f p95=%.3f ms "
           "render p50=%.3f ms block cost mean=%.3f ms\n",
           w, h, level, phases, pairMs.size(), made, cuts, p50, p95,
           percentile(renderMs, 50), blocksMs / pairMs.size());
}
