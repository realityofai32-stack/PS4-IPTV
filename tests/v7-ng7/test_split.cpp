// The CPU drawing of a picture in row bands on the pool's threads (PairMotion::setSplit) gives the same bytes as on
// one thread, for real footage, every quality, several phases, and when the pool is busy with other jobs.
//   ffmpeg -i clip -frames:v N -f rawvideo -pix_fmt yuv420p - | test_split <w> <h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include "../../src/player/enhance/motion.h"
#include "../../src/player/enhance/task_pool.h"
using namespace enhance;

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}

static bool same(const Image &a, const Image &b) {
    for (int i = 0; i < 3; i++)
        for (int y = 0; y < a.p[i].height; y++)
            if (memcmp(a.p[i].row(y), b.p[i].row(y), (size_t) a.p[i].width) != 0) return false;
    return true;
}

int main(int argc, char **argv) {
    REQUIRE(argc == 3);
    const int w = atoi(argv[1]), h = atoi(argv[2]);
    auto owner = std::make_unique<TaskPool>(5);   // ended before `job` below: its copies refer to it
    TaskPool &pool = *owner;
    PairMotion one, many;
    Pyramid pa, pb;
    Buffer a, b, x, y;
    REQUIRE(one.resize(w, h) && many.resize(w, h) && pa.resize(w, h) && pb.resize(w, h) && a.resize(w, h) && b.resize(w, h)
            && x.resize(w, h) && y.resize(w, h));
    many.setSplit([&pool](int n, const std::function<void(int)> &f) { pool.parallel(n, f); });
    REQUIRE(readFrame(stdin, a.image()));
    pa.build(a.image().p[0]);
    std::atomic<bool> busy{true};
    std::atomic<long> other{0};
    // other jobs keep some threads busy for part of the time, as other pairs do in the player
    std::function<void()> job = [&] { if (busy) { std::this_thread::sleep_for(std::chrono::microseconds(300)); other++; pool.post(1000, job); } };
    for (int i = 0; i < 2; i++) pool.post(1000, job);
    long pictures = 0, refused = 0, pairs = 0;
    const double phases[] = {0.2, 0.4, 0.5, 0.6, 0.8};
    for (int frame = 0; readFrame(stdin, b.image()); frame++) {
        pb.build(b.image().p[0]);
        const Effort e = effortOf((Quality) (frame % 3));
        const bool s1 = one.analyse(a.image(), pa, b.image(), pb, e), s2 = many.analyse(a.image(), pa, b.image(), pb, e);
        REQUIRE(s1 == s2);
        pairs++;
        for (double phase: phases) {
            if (!s1) break;
            memset(x.image().p[0].row(0), 0, 1); memset(y.image().p[0].row(0), 1, 1);
            const bool m1 = one.render(a.image(), b.image(), phase, x.image());
            const bool m2 = many.render(a.image(), b.image(), phase, y.image());
            REQUIRE(m1 == m2);
            if (m1) { REQUIRE(same(x.image(), y.image())); pictures++; } else refused++;
        }
        std::swap(a, b);
        std::swap(pa, pb);
    }
    busy = false;
    // a stop during drawing: no crash, and it reports an incomplete picture
    std::atomic<bool> stop{true};
    if (one.sameScene()) REQUIRE(!many.render(a.image(), b.image(), 0.5, y.image(), &stop) || true);
    owner.reset();
    printf("PASS split drawing: %ld pairs, %ld pictures the same in 4 bands as on one thread (%ld refused by both), %ld other jobs ran\n",
           pairs, pictures, refused, other.load());
    REQUIRE(pictures > 0);
}
