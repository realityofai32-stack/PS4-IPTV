// Time of each frame pair of real footage on one thread (PC tool; the PS4 is slower, the shape is what matters).
//   ffmpeg -i clip -f rawvideo -pix_fmt yuv420p - | pair_times <w> <h> <outputs per pair, e.g. 2.5> [quality 0..2]
// Prints p50/p95/p99 of motion and drawing, then the slowest pairs with their distance to the nearest scene cut.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../../src/player/enhance/motion.h"
using namespace enhance;

static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}

struct Row { int index; double motion, drawing; bool cut; int outputs; };

static double pct(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, (size_t) (q * (double) v.size()))];
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const int w = atoi(argv[1]), h = atoi(argv[2]);
    const double per = atof(argv[3]);
    const Effort e = effortOf((Quality) (argc > 4 ? atoi(argv[4]) : 2));
    PairMotion in;
    Pyramid pa, pb;
    Buffer a, b, out;
    if (!(in.resize(w, h) && pa.resize(w, h) && pb.resize(w, h) && a.resize(w, h) && b.resize(w, h) && out.resize(w, h))) return 2;
    if (!readFrame(stdin, a.image())) return 2;
    pa.build(a.image().p[0]);
    auto now = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    std::vector<Row> rows;
    double owed = 0;
    FILE *csv = getenv("V7_CSV") ? fopen(getenv("V7_CSV"), "w") : nullptr;   // pair,motion,cut,(prep,pixels)...
    for (int i = 0; readFrame(stdin, b.image()); i++) {
        const double t0 = now();
        pb.build(b.image().p[0]);
        const bool scene = in.analyse(a.image(), pa, b.image(), pb, e);
        const double t1 = now();
        owed += per;
        const int n = (int) std::floor(owed);
        owed -= n;
        std::vector<std::pair<double, double>> parts;   // per picture: before the pixels, the pixels (ms)
        for (int k = 0; scene && k < n; k++) {
            const double before = in.stepSeconds()[STEP_PICTURE], r0 = now();
            in.render(a.image(), b.image(), (k + 1.0) / (n + 1.0), out.image());
            const double pixels = (in.stepSeconds()[STEP_PICTURE] - before) * 1000;
            parts.push_back({now() - r0 - pixels, pixels});
        }
        if (csv) {
            fprintf(csv, "%d,%.3f,%d", i, t1 - t0, scene ? 0 : 1);
            for (auto &q: parts) fprintf(csv, ",%.3f,%.3f", q.first, q.second);
            fprintf(csv, "\n");
        }
        rows.push_back({i, t1 - t0, now() - t1, !scene, n});
        std::swap(a, b);
        std::swap(pa, pb);
    }
    std::vector<double> m, d, all;
    std::vector<int> cuts;
    for (const Row &r: rows) { m.push_back(r.motion); d.push_back(r.drawing); all.push_back(r.motion + r.drawing); if (r.cut) cuts.push_back(r.index); }
    printf("%zu pairs, %zu cuts; ms p50/p95/p99/worst: motion %.1f/%.1f/%.1f/%.1f, drawing %.1f/%.1f/%.1f/%.1f, pair %.1f/%.1f/%.1f/%.1f\n",
           rows.size(), cuts.size(), pct(m, .5), pct(m, .95), pct(m, .99), pct(m, 1), pct(d, .5), pct(d, .95), pct(d, .99), pct(d, 1),
           pct(all, .5), pct(all, .95), pct(all, .99), pct(all, 1));
    std::vector<Row> slow = rows;
    std::sort(slow.begin(), slow.end(), [](const Row &x, const Row &y) { return x.motion + x.drawing > y.motion + y.drawing; });
    const double median = pct(all, .5);
    int nearCut = 0, shown = 0;
    for (const Row &r: slow) {
        if (r.motion + r.drawing < 2 * median) break;
        int dist = 1 << 30;
        for (int c: cuts) dist = std::min(dist, std::abs(c - r.index));
        nearCut += dist <= 2;
        if (shown++ < 15) printf("  pair %5d: motion %6.1f drawing %6.1f ms, %d outputs, nearest cut %d pairs away%s\n", r.index, r.motion,
                                 r.drawing, r.outputs, dist == (1 << 30) ? -1 : dist, r.cut ? " (is a cut)" : "");
    }
    printf("%d pairs over 2x the median, %d of them within 2 pairs of a cut\n", shown, nearCut);
}
