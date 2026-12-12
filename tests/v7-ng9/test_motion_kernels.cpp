// The motion search of the graphics processor (src/player/gpu/motion.cl), compiled as C++ and run in the order of
// motion_plan.cpp, against the processor's own search: every vector and cost of both directions must be the same.
//   test_motion_kernels <validation-media-ng7 folder>   real pictures of the console test, and made-up ones
//   test_motion_kernels                                 made-up ones only
#include <atomic>
#include <algorithm>
#include <cstdio>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "../../src/player/bench/speed_bench.h"
#include "../../src/player/enhance/motion.h"
#include "../../src/player/gpu/motion_plan.h"

#ifndef HOST_CL_FILE
#define HOST_CL_FILE "../../src/player/gpu/motion.cl"
#endif
#define V7_HOST_PAUSE() std::this_thread::yield()
inline int v7HostLooks = 1 << 30;   // how long a row waits for the one before it (the fault test: shorter)
#define V7_HOST_LOOKS v7HostLooks
#include "../gpu-lab/host_cl.h"

using namespace enhance;
namespace mp = gpu::motionplan;

namespace {

    int failures = 0, compared = 0, threadedPairs = 0;
    bool threadedRows = false;   // NG10: the groups of each run of rows on threads of their own, started last row first
    bool skipFirstRow = false;   // NG10 fault test: the first row of the first run of rows never runs
    uint32_t gaveUp = 0;         // ... and the mark the rows after it left in MB_STATUS

    void fail(const char *what) {
        printf("FAIL %s\n", what);
        failures++;
    }

    void runGroup(const mp::Op &op, const uint32_t *ctx, uint32_t x, uint32_t y, uint32_t i) {
        hostcl::current = hostcl::Item{x, y, i};
        switch (op.kernel) {
            case mp::PAD: hostcl::pad(ctx, op.t); break;
            case mp::HALVE: hostcl::halve(ctx, op.t); break;
            case mp::WIDE: hostcl::wide(ctx, op.t); break;
            case mp::NEARBY_FIRST: hostcl::nearbyFirst(ctx, op.t); break;
            case mp::NEARBY_ROWS: hostcl::nearbyRows(ctx, op.t); break;
            case mp::PAN: hostcl::pan(ctx, op.t); break;
            case mp::QUARTER_FIRST: hostcl::quarterFirst(ctx, op.t); break;
            case mp::QUARTER_ROWS: hostcl::quarterRows(ctx, op.t); break;
            case mp::HALF_FIRST: hostcl::halfFirst(ctx, op.t); break;
            case mp::HALF_ROWS: hostcl::halfRows(ctx, op.t); break;
            case mp::REVERSE_ROWS: hostcl::reverseRows(ctx, op.t); break;
            case mp::LONELY: hostcl::lonely(ctx, op.t); break;
            case mp::REFINE: hostcl::refine(ctx, op.t); break;
            default: break;
        }
    }

    // the kernels by their plan names; one item per group for the searches (motion.cl: they write from item 0 only)
    void runOp(const mp::Op &op, const uint32_t *ctx) {
        if (op.rows && threadedRows) {
            // every row at the same time, the last ones started first: each must wait for the row it needs
            std::vector<std::thread> rows;
            for (uint32_t k = op.groupsX * op.groupsY; k-- > 0;) {
                rows.emplace_back([&op, ctx, k] { runGroup(op, ctx, k % op.groupsX, k / op.groupsX, 0); });
            }
            for (std::thread &t: rows) {
                t.join();
            }
            return;
        }
        const bool perItem = op.kernel == mp::PAD || op.kernel == mp::HALVE || op.kernel == mp::LONELY
                             || op.kernel == mp::REFINE;
        for (uint32_t y = 0; y < op.groupsY; y++) {
            for (uint32_t x = 0; x < op.groupsX; x++) {
                for (uint32_t i = 0; i < (perItem ? 64u : 1u); i++) {
                    runGroup(op, ctx, x, y, i);
                }
            }
        }
    }

    // a bulk op as the engine may send it: in 1 .. 5 parts
    void runSplit(const mp::Op &op, const uint32_t *ctx, std::mt19937 &rng) {
        const uint32_t parts = op.bulk ? 1 + rng() % 5 : 1;
        for (uint32_t k = 0; k < parts; k++) {
            runOp(mp::partOf(op, k, parts), ctx);
        }
    }

    // what the graphics processor would find for (from, to), as the engine runs it
    bool gpuSearch(const Image &from, const Image &to, const Effort &e, std::vector<Vector> v[2],
                   std::vector<uint16_t> cost[2], const Pyramid *check[2]) {
        const int w = from.width(), h = from.height(), pitch = (w + 63) & ~63;
        mp::Sizes s;
        if (!mp::sizesOf(w, h, pitch, s)) {
            fail("size refused");
            return false;
        }
        const mp::Layout l = mp::layoutOf(s);
        std::vector<uint8_t> fast(l.fastBytes + 4096, 0xcd), shared(l.sharedBytes + 4096, 0);
        // the frames as the painter copies them: rows of `pitch`, something else behind them
        std::vector<uint8_t> frame[2];
        uint64_t y[2];
        for (int p = 0; p < 2; p++) {
            const Image &img = p == 0 ? from : to;
            frame[p].assign((size_t) pitch * (size_t) h + mp::SLACK, 0x5a);
            for (int r = 0; r < h; r++) {
                memcpy(frame[p].data() + (size_t) r * pitch, img.p[0].row(r), (size_t) w);
            }
            y[p] = (uint64_t) (uintptr_t) frame[p].data();
        }
        const uint64_t fastAt = (uint64_t) (uintptr_t) fast.data(), sharedAt = (uint64_t) (uintptr_t) shared.data();
        auto *ctx = reinterpret_cast<uint32_t *>(fast.data() + l.context);
        const int directions = e.backward ? 2 : 1;
        mp::fillContext(ctx, s, l, directions, e, y, fastAt, sharedAt);
        std::vector<mp::Op> before, after;
        mp::planOf(s, directions, e.reverse, before, after);
        std::mt19937 rng((unsigned) (w * 31 + h));
        bool skipped = false;
        for (const mp::Op &op: before) {
            if (skipFirstRow && op.rows && !skipped) {
                skipped = true;
                for (uint32_t k = 0; k < op.groupsX * op.groupsY; k++) {
                    if (k % op.groupsX != 0) {
                        runGroup(op, ctx, k % op.groupsX, k / op.groupsX, 0);
                    }
                }
                continue;
            }
            runSplit(op, ctx, rng);
        }
        if (skipFirstRow) {
            gaveUp = *reinterpret_cast<const uint32_t *>(shared.data() + l.buffer[0][MB_STATUS]);
            return false;
        }
        // the pyramid must be the processor's, and its border the edge repeated (kernel::area), at every level
        for (int p = 0; p < 2 && check[p]; p++) {
            for (int level = 0; level < mp::LEVELS; level++) {
                const Plane &cpu = level == 0 ? (p == 0 ? from : to).p[0] : check[p]->level(level);
                const uint8_t *g = fast.data() + l.pyramid[p] + s.levelOrigin[level];
                const int pad = mp::padOf(level), pitch = s.levelPitch[level];
                if (cpu.width != s.levelWidth[level] || cpu.height != s.levelHeight[level]) {
                    fail("level size");
                    return false;
                }
                for (int r = -pad; r < cpu.height + pad; r++) {
                    const uint8_t *row = cpu.row(std::min(std::max(r, 0), cpu.height - 1));
                    for (int c = -pad; c < pitch - pad; c++) {
                        if (g[(ptrdiff_t) r * pitch + c] != row[std::min(std::max(c, 0), cpu.width - 1)]) {
                            printf("pyramid of picture %d, level %d, pixel %d, %d differs\n", p, level, c, r);
                            fail("pyramid");
                            return false;
                        }
                    }
                }
            }
        }
        for (int d = 0; d < directions; d++) {
            if (*reinterpret_cast<const uint32_t *>(shared.data() + l.buffer[d][MB_STATUS]) != 0) {
                fail("a row gave up");
                return false;
            }
        }
        const size_t blocks = (size_t) s.blocks(0);
        for (int d = 0; d < directions; d++) {
            auto *last = reinterpret_cast<const uint32_t *>(shared.data() + l.buffer[d][MB_FINAL_V]);
            auto *small = reinterpret_cast<const uint32_t *>(shared.data() + l.buffer[d][MB_LAST_SMALL]);
            std::vector<Vector> lv(blocks), sv(blocks);
            for (size_t i = 0; i < blocks; i++) {
                lv[i] = mp::unpacked(last[i]);
                sv[i] = mp::unpacked(small[i]);
            }
            Vector common, main;
            bool shorter;
            const Plane &a0 = d == 0 ? from.p[0] : to.p[0], &b0 = d == 0 ? to.p[0] : from.p[0];
            PairMotion::choose(a0, b0, e.halfPixel, w, h, s.cols[0], s.rows[0], lv.data(), sv.data(), common, main,
                               shorter);
            mp::setChoice(ctx, d, common, main, shorter);
        }
        for (const mp::Op &op: after) {
            runSplit(op, ctx, rng);
        }
        for (int d = 0; d < directions; d++) {
            auto *out = reinterpret_cast<const uint32_t *>(shared.data() + l.buffer[d][MB_OUT]);
            v[d].resize(blocks);
            cost[d].resize(blocks);
            for (size_t i = 0; i < blocks; i++) {
                v[d][i] = mp::unpacked(out[2 * i]);
                cost[d][i] = (uint16_t) out[2 * i + 1];
            }
        }
        return true;
    }

    void comparePair(const char *name, const Image &from, const Image &to, const Effort &e) {
        const int w = from.width(), h = from.height();
        Pyramid pf, pt;
        PairMotion cpu;
        if (!pf.resize(w, h) || !pt.resize(w, h) || !cpu.resize(w, h)) {
            fail("memory");
            return;
        }
        pf.build(from.p[0]);
        pt.build(to.p[0]);
        cpu.analyse(from, pf, to, pt, e);
        threadedRows = compared % 2 == 0;   // every other pair
        std::vector<Vector> v[2];
        std::vector<uint16_t> c[2];
        const Pyramid *check[2] = {&pf, &pt};
        if (!gpuSearch(from, to, e, v, c, check)) {
            return;
        }
        const int directions = e.backward ? 2 : 1;
        const size_t blocks = (size_t) cpu.blockColumns() * (size_t) cpu.blockRows();
        int wrong = 0;
        for (int d = 0; d < directions; d++) {
            for (size_t i = 0; i < blocks; i++) {
                const Vector a = cpu.vectors(d)[i], b = v[d][i];
                if (!(a == b) || cpu.costs(d)[i] != c[d][i]) {
                    if (wrong < 5) {
                        printf("  %s d%d block %zu (%zu, %zu): gpu %d,%d cost %u, cpu %d,%d cost %u\n", name, d, i,
                               i % (size_t) cpu.blockColumns(), i / (size_t) cpu.blockColumns(), b.x, b.y,
                               (unsigned) c[d][i], a.x, a.y, (unsigned) cpu.costs(d)[i]);
                    }
                    wrong++;
                }
            }
        }
        compared++;
        threadedPairs += threadedRows ? 1 : 0;
        printf("%s%s %dx%d backward %d steps %d halfPixel %d reverse %d: %s (%d of %zu differ)\n", name,
               threadedRows ? " (rows on threads)" : "", w, h,
               (int) e.backward, e.steps, (int) e.halfPixel, (int) e.reverse, wrong ? "DIFFERENT" : "same", wrong,
               blocks * (size_t) directions);
        if (wrong) {
            fail(name);
        }
    }

    std::vector<Effort> efforts() {
        std::vector<Effort> out;
        for (Quality q: {Quality::High, Quality::Medium, Quality::Low}) {
            out.push_back(effortOf(q));
        }
        return out;
    }

    // made-up pictures: noise moved by a known amount, with a moving square and stripes (repeated patterns)
    void madeUp(int w, int h, int dx, int dy, unsigned seed) {
        Buffer a, b;
        if (!a.resize(w, h) || !b.resize(w, h)) {
            fail("memory");
            return;
        }
        std::mt19937 rng(seed);
        std::vector<uint8_t> base((size_t) (w + 64) * (size_t) (h + 64));
        for (auto &p: base) {
            p = (uint8_t) (rng() & 0xff);
        }
        // smooth it a little, so that it looks like a picture
        for (int pass = 0; pass < 2; pass++) {
            for (size_t i = 1; i + 1 < base.size(); i++) {
                base[i] = (uint8_t) ((base[i - 1] + 2 * base[i] + base[i + 1] + 2) / 4);
            }
        }
        auto at = [&](int x, int y) { return base[(size_t) (y + 32) * (size_t) (w + 64) + (size_t) (x + 32)]; };
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const bool stripe = (x / 6) % 2 == 0 && y > h / 2;
                a.image().p[0].row(y)[x] = stripe ? 40 : at(x, y);
                const int sx = std::min(std::max(x - dx, -32), w + 31), sy = std::min(std::max(y - dy, -32), h + 31);
                const bool square = x > w / 3 && x < w / 3 + 64 && y > h / 4 && y < h / 4 + 48;
                b.image().p[0].row(y)[x] = square ? 230 : stripe ? 40 : at(sx, sy);
            }
        }
        for (int c = 1; c < 3; c++) {
            for (int y = 0; y < a.image().p[c].height; y++) {
                memset(a.image().p[c].row(y), 128, (size_t) a.image().p[c].width);
                memset(b.image().p[c].row(y), 128, (size_t) b.image().p[c].width);
            }
        }
        char name[64];
        snprintf(name, sizeof(name), "made-up %+d,%+d", dx, dy);
        for (const Effort &e: efforts()) {
            comparePair(name, a.image(), b.image(), e);
        }
        Effort other = effortOf(Quality::High);
        other.steps = 2;
        other.halfPixel = false;
        other.reverse = false;
        comparePair(name, a.image(), b.image(), other);
    }

    void realPictures(const std::string &folder, const char *file, double start, int count, bool allEfforts) {
        std::atomic<bool> cancel{false};
        std::string error;
        const bench::Pictures p = bench::loadPictures(folder + "/" + file, start, count, cancel, error);
        if (p.size() < 2) {
            printf("%s: %s\n", file, error.empty() ? "no pictures" : error.c_str());
            fail("pictures");
            return;
        }
        char name[160];
        for (size_t i = 0; i + 1 < p.size(); i++) {
            snprintf(name, sizeof(name), "%s at %.1f s #%zu", file, start, i);
            const std::vector<Effort> list = allEfforts ? efforts() : std::vector<Effort>{effortOf(Quality::High)};
            for (const Effort &e: list) {
                comparePair(name, p[i]->image(), p[i + 1]->image(), e);
            }
        }
    }
}

int main(int argc, char **argv) {
    madeUp(320, 184, 5, -3, 1);
    madeUp(256, 144, -17, 9, 2);
    madeUp(392, 202, 40, 22, 3);
    {   // a row whose row before it never comes: it gives up and marks the pair (epoch 1) instead of waiting forever
        Buffer a;
        if (a.resize(320, 184)) {
            for (int c = 0; c < 3; c++) {
                for (int y = 0; y < a.image().p[c].height; y++) {
                    memset(a.image().p[c].row(y), (y * 7) & 0xff, (size_t) a.image().p[c].width);
                }
            }
            std::vector<Vector> v[2];
            std::vector<uint16_t> c[2];
            const Pyramid *none[2] = {nullptr, nullptr};
            v7HostLooks = 2000;
            skipFirstRow = true;
            gpuSearch(a.image(), a.image(), effortOf(Quality::High), v, c, none);
            skipFirstRow = false;
            v7HostLooks = 1 << 30;
        }
        printf("a missing row: the rows after it gave up with mark %u\n", (unsigned) gaveUp);
        if (gaveUp != 1) {
            fail("a missing row");
        }
    }
    if (argc > 1) {
        const std::string media = argv[1];
        const int many = getenv("V7_MANY") ? atoi(getenv("V7_MANY")) : 3;
        realPictures(media, "film-1080p24.mkv", 30, many, true);
        realPictures(media, "pitch-1080p25.mkv", 4, many, true);
        realPictures(media, "pitch-720p25.mkv", 6, many, false);
        realPictures(media, "film-818p-5refs.mkv", 3, 2, false);
        realPictures(media, "film-1080p24.mkv", 5, many, false);
        realPictures(media, "film-1080p24.mkv", 10, 2, true);
    }
    printf("%d pairs compared (%d with the rows on threads), %d failures\n", compared, threadedPairs, failures);
    return failures == 0 && compared > 0 ? 0 : 1;
}
