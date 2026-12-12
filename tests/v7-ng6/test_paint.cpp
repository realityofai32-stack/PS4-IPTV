// PC test: src/player/gpu/paint.cl compiled as C++ draws the same bytes as the processor's code, for the pictures and
// vectors that PairMotion really produces and for random ones. The buffers have exactly the size the GPU gets, so ASan
// finds every access outside of them. This says nothing about the PS4's GPU itself.

#include "host_cl.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "../../src/player/enhance/motion.h"

using namespace enhance;

static long checks = 0, failures = 0;
#define REQUIRE(x) do { checks++; if (!(x)) { failures++; if (failures < 20) \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static std::mt19937 rng(11);

struct Frame {
    Image image;
    std::vector<uint8_t> bytes;

    Frame(int w, int h) : bytes((size_t) (w * h + 2 * (w / 2) * ((h + 1) / 2))) {
        uint8_t *at = bytes.data();
        for (int i = 0; i < 3; i++) {
            Plane &p = image.p[i];
            p.width = p.stride = i ? w / 2 : w;
            p.height = i ? (h + 1) / 2 : h;
            p.data = at;
            at += p.stride * p.height;
        }
    }
};

static long long elsewhere[4] = {};   // trust 0, between, overlap, stationary: what the cases covered

// the picture exactly as the GPU would draw it, into its own buffers
static void draw(const PaintJob &job, Frame &result) {
    std::vector<uint32_t> blocks((size_t) (job.cols * job.rows) * 2);
    for (size_t i = 0; i < blocks.size() / 2; i++) {
        const Vector v = job.vectors[i];
        blocks[2 * i] = ((uint32_t) (uint16_t) v.x) | (uint32_t) (uint16_t) v.y << 16;
        blocks[2 * i + 1] = job.trust[i] | (job.stationary[i] ? 256u : 0u);
        elsewhere[0] += job.trust[i] == 0;
        elsewhere[1] += job.trust[i] > 0 && job.trust[i] < 16;
        elsewhere[3] += job.broadcast && job.stationary[i];
        if (i % (size_t) job.cols != 0) {
            const Vector o = job.vectors[i - 1];
            elsewhere[2] += std::abs(v.x - o.x) > 2 || std::abs(v.y - o.y) > 2;
        }
    }
    for (int plane = 0; plane < 3; plane++) {
        const Plane &a = job.from.p[plane], &b = job.to.p[plane], &o = result.image.p[plane];
        const uint32_t pitch = (uint32_t) (o.width + 15) & ~15u;
        std::vector<uint8_t> from((size_t) pitch * (size_t) a.height), to(from.size());
        std::vector<uint32_t> out(from.size() / 4, 0xa5a5a5a5u);
        for (int y = 0; y < o.height; y++) {
            memcpy(&from[(size_t) y * pitch], a.row(y), (size_t) o.width);
            memcpy(&to[(size_t) y * pitch], b.row(y), (size_t) o.width);
        }
        const uint32_t words = (uint32_t) o.width / 4;
        const uint32_t flags = (job.nearIsFrom ? 1u : 0u) | (job.overlap ? 2u : 0u) | (job.broadcast ? 4u : 0u);
        for (int part = 0; part < 4; part++) {   // in slices, like the player
            const uint32_t first = (uint32_t) (o.height * part / 4), end = (uint32_t) (o.height * (part + 1) / 4);
            hostcl::dispatch((words + 63) / 64, end - first, [&] {
                hostcl::paint(from.data(), to.data(), blocks.data(), out.data(), pitch, (uint32_t) o.width,
                              (uint32_t) o.height, words, (uint32_t) job.cols, (uint32_t) job.rows, plane != 0,
                              job.phase, job.farWeight, job.toWeight, flags, first);
            });
        }
        for (int y = 0; y < o.height; y++) {
            memcpy(o.row(y), reinterpret_cast<uint8_t *>(out.data()) + (size_t) y * pitch, (size_t) o.width);
            for (uint32_t w = words; w < pitch / 4; w++) {
                REQUIRE(out[(size_t) y * pitch / 4 + w] == 0xa5a5a5a5u);   // nothing beyond a row
            }
        }
    }
}

struct Simulated : PictureMaker {
    Frame *result = nullptr;
    bool use = false;
    int calls = 0;

    Made paint(const PaintJob &job, const Stop *, int &) override {
        calls++;
        draw(job, *result);
        if (use) {
            for (int i = 0; i < 3; i++) {
                for (int y = 0; y < job.out.p[i].height; y++) {
                    memcpy(job.out.p[i].row(y), result->image.p[i].row(y), (size_t) job.out.p[i].width);
                }
            }
        }
        return use ? Made::Yes : Made::No;
    }
};

// a textured background that moves, objects that move differently, a still corner, noise, and an area without a match
static void scene(Frame &f, int t, int kind) {
    const int w = f.image.p[0].width, h = f.image.p[0].height;
    for (int plane = 0; plane < 3; plane++) {
        const Plane &p = f.image.p[plane];
        const int s = plane ? 2 : 1;
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.width; x++) {
                const double X = x * s - t * (kind == 1 ? 7.5 : 3.0), Y = y * s - t * (kind == 2 ? 4.5 : 1.0);
                double v = 120 + 50 * std::sin(X * 0.21 + plane) * std::cos(Y * 0.17) + 30 * std::sin((X + 2 * Y) * 0.05);
                const double ox = x * s - (w * 0.4 + t * 13.0), oy = y * s - (h * 0.5 - t * 6.0);
                if (ox * ox + oy * oy < 900) {
                    v = 200 + 40 * std::sin(ox * 0.6) * std::sin(oy * 0.5);
                }
                if (x * s < 96 && y * s < 48) {
                    v = ((x * s / 6 + y * s / 5) & 1) ? 235 : 20;   // a scoreboard
                }
                if (kind == 3 && x * s > w * 5 / 6) {
                    v = (double) (rng() & 255);                     // no match at all
                }
                p.row(y)[x] = (uint8_t) std::min(255.0, std::max(0.0, v + (double) (rng() % 5)));
            }
        }
    }
}

static bool same(const Frame &a, const Frame &b) { return a.bytes == b.bytes; }

static void realPictures(int w, int h) {
    for (int kind = 0; kind < 4; kind++) {
        Frame a(w, h), b(w, h), cpu(w, h), gpu(w, h), used(w, h);
        scene(a, 0, kind);
        scene(b, 1, kind);
        Pyramid pa, pb;
        REQUIRE(pa.resize(w, h) && pb.resize(w, h));
        pa.build(a.image.p[0]);
        pb.build(b.image.p[0]);
        for (int q = 0; q < QUALITIES; q++) {
            for (bool broadcast: {false, true}) {
                Effort effort = effortOf((Quality) q);
                effort.broadcast = broadcast;
                PairMotion motion;
                REQUIRE(motion.resize(w, h));
                if (!motion.analyse(a.image, pa, b.image, pb, effort)) {
                    REQUIRE(!"every scene must give a pair");
                    continue;
                }
                for (double phase: {0.5, 0.2, 0.4, 0.417, 0.6, 0.834, 0.004, 0.996}) {
                    Simulated maker;
                    maker.result = &gpu;
                    // refused: the processor draws the picture, with the same job
                    const bool ok = motion.render(a.image, b.image, phase, cpu.image, nullptr, &maker);
                    REQUIRE(!motion.madeElsewhere());
                    REQUIRE(maker.calls == (ok ? 1 : 0));
                    if (!ok) {
                        continue;
                    }
                    REQUIRE(same(cpu, gpu));
                    maker.use = true;
                    REQUIRE(motion.render(a.image, b.image, phase, used.image, nullptr, &maker));
                    REQUIRE(motion.madeElsewhere() && same(cpu, used));
                    REQUIRE(motion.render(a.image, b.image, phase, used.image) && !motion.madeElsewhere());
                }
            }
        }
    }
}

int main() {
    realPictures(320, 180);
    realPictures(448, 272);
    realPictures(360, 202);   // blocks that reach over the edges, colour planes with an odd number of rows
    printf("covered blocks: %lld without trust, %lld partly, %lld at edges, %lld still\n", elsewhere[0], elsewhere[1],
           elsewhere[2], elsewhere[3]);
    for (long long n: elsewhere) {
        REQUIRE(n > 0);
    }
    printf("%s paint: %ld checks, %ld failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures != 0;
}
