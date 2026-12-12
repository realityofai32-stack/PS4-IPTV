// NG26 evaluation (not product code), from NG18-FIX2's fix2eval.cpp: + edge bands, the worst blocks and the blocks at
// motion edges (where the chosen vectors of neighbouring 8x8 blocks differ), and error maps (EMAP=<pic>,<pic>...).
// NG17-FIX2 evaluation (not product code). One source file, built against each sealed engine's
// src/player/enhance/{motion,image}.cpp: the CPU engine the console's GPU reproduces bit for bit (checked on the console
// every session). High quality, as NG15+ fixes it (NG9's ladder could only go lower).
//
//   fix2eval gt   <name> <w> <h> <frames.yuv> <step> <outdir> [broadcast]
//       real high-frame-rate footage: frames i and i+step are the sources, the ones between are the truth
//   fix2eval play <name> <w> <h> <frames.yuv> <srcfps> <outdir> [broadcast] [outfps=59.94]
//       the playback cadence: output n at n/outfps, pair floor(t*src), phase its fraction; a pair the engine refuses
//       (cut, uncertain) shows the nearer source, as VideoSession does. Also writes the native presentation (each
//       source held) for comparison.
//
// Both write <outdir>/<name>.y (the output pictures' luma, raw), <name>.csv (one line a picture) and print one line.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#define private public
#include "player/enhance/motion.h"
#undef private
using namespace enhance;

static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}
static double mse(const Plane &a, const Plane &b) {
    double s = 0;
    for (int y = 0; y < a.height; y++) for (int x = 0; x < a.width; x++) { double d = a.row(y)[x] - b.row(y)[x]; s += d * d; }
    return s / ((double) a.width * a.height);
}
static double psnrOf(double m) { return m <= 0 ? 99 : 10 * std::log10(65025 / m); }
static double grad(const Plane &p) {
    double g = 0;
    for (int y = 1; y < p.height; y++) for (int x = 1; x < p.width; x++)
        g += std::abs(p.row(y)[x] - p.row(y)[x - 1]) + std::abs(p.row(y)[x] - p.row(y - 1)[x]);
    return g;
}
static double broken(const Plane &o, const Plane &t) {
    long n = 0, b = 0;
    for (int by = 0; by + 8 <= o.height; by += 8) for (int bx = 0; bx + 8 <= o.width; bx += 8) {
        int s = 0;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) s += std::abs(o.row(by + y)[bx + x] - t.row(by + y)[bx + x]);
        n++; b += s / 64 >= 24;
    }
    return 100.0 * b / n;
}
static double ghost(const Plane &o, const Plane &t, const Plane &bl) {
    long g = 0;
    for (int y = 0; y < o.height; y++) for (int x = 0; x < o.width; x++) {
        int ov = o.row(y)[x], tv = t.row(y)[x], bv = bl.row(y)[x];
        g += std::abs(bv - tv) >= 20 && std::abs(ov - bv) < std::abs(ov - tv);
    }
    return 100.0 * g / ((double) o.width * o.height);
}
static double seams(const Plane &o, const Plane &t) {
    long n = 0, s = 0;
    for (int y = 0; y + 8 <= o.height; y += 8) for (int x = 4; x < o.width; x += 4) {
        int so = 0, st = 0;
        for (int j = 0; j < 8; j++) { so += std::abs(o.row(y + j)[x] - o.row(y + j)[x - 1]); st += std::abs(t.row(y + j)[x] - t.row(y + j)[x - 1]); }
        n++; s += so - st >= 16 * 8;
    }
    for (int y = 4; y < o.height; y += 4) for (int x = 0; x + 8 <= o.width; x += 8) {
        int so = 0, st = 0;
        for (int i = 0; i < 8; i++) { so += std::abs(o.row(y)[x + i] - o.row(y - 1)[x + i]); st += std::abs(t.row(y)[x + i] - t.row(y - 1)[x + i]); }
        n++; s += so - st >= 16 * 8;
    }
    return 100.0 * s / n;
}
// % of 16x16 regions whose mean (signed) error is >= 6 levels: brighter/darker than the truth (flicker, wrong light)
static double flicker(const Plane &o, const Plane &t) {
    long n = 0, f = 0;
    for (int by = 0; by + 16 <= o.height; by += 16) for (int bx = 0; bx + 16 <= o.width; bx += 16) {
        int s = 0;
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) s += o.row(by + y)[bx + x] - t.row(by + y)[bx + x];
        n++; f += std::abs(s) >= 6 * 256;
    }
    return 100.0 * f / n;
}
static double meanY(const Plane &p) {
    double s = 0;
    for (int y = 0; y < p.height; y++) for (int x = 0; x < p.width; x++) s += p.row(y)[x];
    return s / ((double) p.width * p.height);
}
static uint64_t hashOf(const Image &img) {
    uint64_t h = 1469598103934665603ull;
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            for (int x = 0; x < p.width; x++) { h ^= p.row(y)[x]; h *= 1099511628211ull; }
    return h;
}
static void writeY(FILE *f, const Image &img) {
    const Plane &p = img.p[0];
    for (int y = 0; y < p.height; y++) fwrite(p.row(y), 1, (size_t) p.width, f);
}

// brightness change of a pair: mean, and the share of 64x64 areas whose mean moved by >= 12 levels
static void lightChange(const Plane &a, const Plane &b, double &dMean, double &areas) {
    long n = 0, moved = 0;
    double sa = 0, sb = 0;
    for (int by = 0; by + 64 <= a.height; by += 64) for (int bx = 0; bx + 64 <= a.width; bx += 64) {
        long ta = 0, tb = 0;
        for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) { ta += a.row(by + y)[bx + x]; tb += b.row(by + y)[bx + x]; }
        n++; moved += std::labs(ta - tb) >= 12L * 4096; sa += ta; sb += tb;
    }
    dMean = (sb - sa) / (4096.0 * std::max(1L, n));
    areas = 100.0 * moved / std::max(1L, n);
}

// NG26: mean absolute error in the outer bands (64 px left and right, 32 px top and bottom) and inside them
static void bands(const Plane &o, const Plane &t, double &edge, double &inner) {
    double se = 0, si = 0; long ne = 0, ni = 0;
    for (int y = 0; y < o.height; y++) for (int x = 0; x < o.width; x++) {
        const int d = std::abs(o.row(y)[x] - t.row(y)[x]);
        if (x < 64 || x >= o.width - 64 || y < 32 || y >= o.height - 32) { se += d; ne++; } else { si += d; ni++; }
    }
    edge = se / std::max(1L, ne); inner = si / std::max(1L, ni);
}
// NG26: mean absolute error of the worst 1 % of 16x16 blocks (local damage the picture's mean hides)
static double worst(const Plane &o, const Plane &t) {
    std::vector<int> e;
    for (int by = 0; by + 16 <= o.height; by += 16) for (int bx = 0; bx + 16 <= o.width; bx += 16) {
        int s = 0;
        for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) s += std::abs(o.row(by + y)[bx + x] - t.row(by + y)[bx + x]);
        e.push_back(s);
    }
    std::sort(e.begin(), e.end(), std::greater<int>());
    const size_t n = std::max<size_t>(1, e.size() / 100);
    double s = 0; for (size_t i = 0; i < n; i++) s += e[i];
    return s / (256.0 * n);
}
// NG26: mean absolute error of the 8x8 blocks whose drawn vector differs (> 2 px) from a neighbour's: motion edges
// (an object over another movement, what is covered and uncovered); share of such blocks in %
static void motionEdges(const PairMotion &m, const Plane &o, const Plane &t, double &err, double &share) {
    const int fc = m.cols * 2, fr = m.rows * 2;
    double s = 0; long n = 0;
    for (int r = 0; r < fr; r++) for (int c = 0; c < fc; c++) {
        const Vector v = m.fine[(size_t) (r * fc + c)];
        bool edge = false;
        for (int dr = -1; dr <= 1 && !edge; dr++) for (int dc = -1; dc <= 1 && !edge; dc++) {
            const int rr = r + dr, cc = c + dc;
            if (rr < 0 || cc < 0 || rr >= fr || cc >= fc) continue;
            const Vector u = m.fine[(size_t) (rr * fc + cc)];
            edge = std::abs(u.x - v.x) > 4 || std::abs(u.y - v.y) > 4;
        }
        if (!edge) continue;
        for (int y = r * 8; y < std::min(o.height, r * 8 + 8); y++) for (int x = c * 8; x < std::min(o.width, c * 8 + 8); x++)
            s += std::abs(o.row(y)[x] - t.row(y)[x]);
        n++;
    }
    err = n ? s / (64.0 * n) : 0;
    share = 100.0 * n / std::max(1, fc * fr);
}
// NG26: |made - real| * 4 of one picture (PGM)
static void errorMap(const std::string &path, const Plane &o, const Plane &t) {
    FILE *f = fopen(path.c_str(), "wb");
    fprintf(f, "P5 %d %d 255\n", o.width, o.height);
    for (int y = 0; y < o.height; y++) for (int x = 0; x < o.width; x++) fputc(std::min(255, 4 * std::abs(o.row(y)[x] - t.row(y)[x])), f);
    fclose(f);
}
static bool wanted(int pic) {
    const char *e = getenv("EMAP");
    if (!e) return false;
    std::string s = std::string(",") + e + ",";
    return s.find("," + std::to_string(pic) + ",") != std::string::npos;
}

// NG26: each 32x32 tile matched to the truth within +-2 pixels first: a clean picture a little off the real camera
// path (shake, uneven motion no interpolation can know) scores well; tearing, ghosts, deformation do not.
static std::vector<double> lastTiles; static int lastCols = 0;
static void aligned(const Plane &o, const Plane &t, double &mean, double &worstTile) {
    lastCols = o.width / 32;
    std::vector<double> e;
    for (int by = 0; by + 32 <= o.height; by += 32) for (int bx = 0; bx + 32 <= o.width; bx += 32) {
        int best = INT32_MAX;
        for (int dy = -2; dy <= 2; dy++) for (int dx = -2; dx <= 2; dx++) {
            int s = 0;
            for (int y = 0; y < 32 && s < best; y++) {
                const int ty = std::min(t.height - 1, std::max(0, by + y + dy));
                const uint8_t *orow = o.row(by + y) + bx, *trow = t.row(ty);
                for (int x = 0; x < 32; x++) s += std::abs(orow[x] - trow[std::min(t.width - 1, std::max(0, bx + x + dx))]);
            }
            best = std::min(best, s);
        }
        e.push_back(best / 1024.0);
    }
    lastTiles = e;
    double s = 0; for (double v: e) s += v;
    mean = s / std::max<size_t>(1, e.size());
    std::sort(e.begin(), e.end(), std::greater<double>());
    const size_t n = std::max<size_t>(1, e.size() / 100);
    double w = 0; for (size_t i = 0; i < n; i++) w += e[i];
    worstTile = w / n;
}
#ifdef VORACLE
namespace enhance { extern const Plane *g_truth; }
#endif
#ifdef ORACLE
namespace enhance { extern int g_forceSide; }
// per pixel the best of: as made, from A only, from B only (and the bound of choosing only between A and B)
static void oracle(const Plane &m, const Plane &a, const Plane &b, const Plane &t, const Plane &best, double &mseBest, double &mseSide) {
    // per 8x8 block (what an engine could choose), not per pixel (the min of noisy samples flatters every clip)
    double s1 = 0, s2 = 0;
    for (int by = 0; by < t.height; by += 8) for (int bx = 0; bx < t.width; bx += 8) {
        long em = 0, ea = 0, eb = 0;
        const int y1 = std::min(t.height, by + 8), x1 = std::min(t.width, bx + 8);
        for (int y = by; y < y1; y++) for (int x = bx; x < x1; x++) {
            const int tv = t.row(y)[x], dm = m.row(y)[x] - tv, da = a.row(y)[x] - tv, db = b.row(y)[x] - tv;
            em += dm * dm; ea += da * da; eb += db * db;
        }
        const long side = std::min(ea, eb), all = std::min(em, side);
        const Plane &src = all == em ? m : all == ea ? a : b;
        for (int y = by; y < y1; y++) for (int x = bx; x < x1; x++) best.row(y)[x] = src.row(y)[x];
        s1 += all; s2 += side;
    }
    const double n = (double) t.width * t.height;
    mseBest = s1 / n; mseSide = s2 / n;
}
#endif
static FILE *pairCsv = nullptr;
static double tVec = 0, tBlk = 0, tPic = 0, tAn = 0; static int tN = 0;
static void timeRender(const PairMotion &m) { tVec += m.stepSeconds()[STEP_VECTORS]; tBlk += m.stepSeconds()[STEP_BLOCKS]; tPic += m.stepSeconds()[STEP_PICTURE]; tN++; }
static void pairLine(int k, bool scene, const PairMotion &m, const Plane &a, const Plane &b) {
    double d, ar;
    lightChange(a, b, d, ar);
#ifdef ENGINE_NG17
    const int kept = m.keptAsScene();
#else
    const int kept = -1;
    (void) m;
#endif
    fprintf(pairCsv, "%d,%d,%d,%.2f,%.2f\n", k, scene, kept, d, ar);
}

struct Engine {
    PairMotion m;
    Pyramid pa, pb;
    Effort eff;
    explicit Engine(int w, int h, bool bc) {
        m.resize(w, h); pa.resize(w, h); pb.resize(w, h);
        eff = effortOf(Quality::High);
        eff.broadcast = bc;
    }
};

int main(int argc, char **argv) {
    if (argc < 8) { fprintf(stderr, "usage: see the header\n"); return 2; }
    const std::string mode = argv[1], name = argv[2], out = argv[7];
    const int w = atoi(argv[3]), h = atoi(argv[4]);
    const bool bc = argc > 8 && atoi(argv[8]) != 0;
    FILE *f = fopen(argv[5], "rb");
    if (!f) return 1;
    Engine e(w, h, bc);
    FILE *ys = fopen((out + "/" + name + ".y").c_str(), "wb");
    FILE *csv = fopen((out + "/" + name + ".csv").c_str(), "w");
    uint64_t all = 1469598103934665603ull;
    pairCsv = fopen((out + "/" + name + "-pairs.csv").c_str(), "w");
    fprintf(pairCsv, "pair,scene,kept,dMean,lightAreas\n");
    if (mode == "gt") {
        const int step = atoi(argv[6]);
        Buffer a, b, made, blend;
        std::vector<Buffer> mids((size_t) step - 1);
        a.resize(w, h); b.resize(w, h); made.resize(w, h); blend.resize(w, h);
        for (auto &x: mids) x.resize(w, h);
        if (!readFrame(f, a.image())) return 1;
        e.pa.build(a.image().p[0]);
        fprintf(csv, "pic,pair,phase,made,psnr,ghost,broken,seam,flick,sharp,dY,hash,nearPsnr,blendPsnr,dMean,areas,nearFlick,edgeMae,innerMae,worst,medgeMae,medgeShare,alMae,alWorst,orBest,orSide\n");
        double sumMse = 0, low = 99, sG = 0, sB = 0, sS = 0, sF = 0, sH = 0, sE = 0, sI = 0, sW = 0, sM = 0, sMs = 0;
        int mN = 0;
        double sAl = 0, sAw = 0, sOb = 0, sOs = 0, sNp = 0, sNs = 0, sNa = 0, sNw = 0;
        Buffer onlyA, onlyB, bestOf;
        onlyA.resize(w, h); onlyB.resize(w, h); bestOf.resize(w, h);
        int pic = 0, pairs = 0, subs = 0;
        for (;;) {
            bool more = true;
            for (auto &x: mids) more = more && readFrame(f, x.image());
            if (!more || !readFrame(f, b.image())) break;
            e.pb.build(b.image().p[0]);
            const auto t0 = std::chrono::steady_clock::now();
            const bool scene = e.m.analyse(a.image(), e.pa, b.image(), e.pb, e.eff);
            tAn += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            pairLine(pairs, scene, e.m, a.image().p[0], b.image().p[0]);
            for (int j = 1; j < step; j++) {
                const double phase = (double) j / step;
                const int tw = (int) std::lround(phase * 16);
                for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
                    blend.image().p[0].row(y)[x] = (uint8_t) ((a.image().p[0].row(y)[x] * (16 - tw) + b.image().p[0].row(y)[x] * tw + 8) >> 4);
#ifdef VORACLE
                enhance::g_truth = &mids[(size_t) j - 1].image().p[0];
#endif
                const bool ok = scene && e.m.render(a.image(), b.image(), phase, made.image());
#ifdef VORACLE
                enhance::g_truth = nullptr;
#endif
                if (scene) timeRender(e.m);
                if (!ok) { made.copyFrom(phase <= 0.5 ? a.image() : b.image()); subs++; }
                const Plane &o = made.image().p[0], &t = mids[(size_t) j - 1].image().p[0];
                const double m2 = mse(o, t), p = psnrOf(m2), gh = ghost(o, t, blend.image().p[0]), br = broken(o, t),
                             se = seams(o, t), fl = flicker(o, t), sh = grad(o) / std::max(1.0, grad(t)), dy = meanY(o) - meanY(t);
                const uint64_t hv = hashOf(made.image());
                all = (all ^ hv) * 1099511628211ull;
                sumMse += m2; low = std::min(low, p); sG += gh; sB += br; sS += se; sF += fl; sH += sh;
                double dMe, ar; lightChange(a.image().p[0], b.image().p[0], dMe, ar);
                const Plane &nr = (phase <= 0.5 ? a : b).image().p[0];
                double eE, eI, mE = 0, mS = 0; bands(o, t, eE, eI);
                const double wo = worst(o, t);
                if (ok) { motionEdges(e.m, o, t, mE, mS); sM += mE; sMs += mS; mN++; }
                sE += eE; sI += eI; sW += wo;
                if (wanted(pic)) errorMap(out + "/" + name + "-err" + std::to_string(pic) + ".pgm", o, t);
                double alM, alW; aligned(o, t, alM, alW); sAl += alM; sAw += alW;
                if (wanted(pic)) {   // the aligned error of each 32x32 tile, x 8
                    FILE *g = fopen((out + "/" + name + "-al" + std::to_string(pic) + ".pgm").c_str(), "wb");
                    const int rows = (int) lastTiles.size() / std::max(1, lastCols);
                    fprintf(g, "P5 %d %d 255\n", lastCols * 32, rows * 32);
                    for (int y = 0; y < rows * 32; y++) for (int x = 0; x < lastCols * 32; x++)
                        fputc(std::min(255, (int) (8 * lastTiles[(size_t) (y / 32 * lastCols + x / 32)])), g);
                    fclose(g);
                }
                double orB = m2, orS = m2;
#ifdef ORACLE
                if (ok) {
                    enhance::g_forceSide = 1; e.m.render(a.image(), b.image(), phase, onlyA.image());
                    enhance::g_forceSide = 2; e.m.render(a.image(), b.image(), phase, onlyB.image());
                    enhance::g_forceSide = 0;
                    oracle(o, onlyA.image().p[0], onlyB.image().p[0], t, bestOf.image().p[0], orB, orS);
                    const Plane &nOnly = (phase <= 0.5 ? onlyA : onlyB).image().p[0];
                    double nm, nw; aligned(nOnly, t, nm, nw);
                    sNp += mse(nOnly, t); sNs += grad(nOnly) / std::max(1.0, grad(t)); sNa += nm; sNw += nw;
                }
#endif
                sOb += orB; sOs += orS;
                fprintf(csv, "%d,%d,%.3f,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.4f,%.2f,%016llx,%.3f,%.3f,%.2f,%.2f,%.3f,%.3f,%.3f,%.3f,%.3f,%.2f,%.3f,%.3f,%.3f,%.3f\n", pic, pairs, phase, ok, p, gh, br,
                        se, fl, sh, dy, (unsigned long long) hv, psnrOf(mse(nr, t)), psnrOf(mse(blend.image().p[0], t)), dMe, ar, flicker(nr, t),
                        eE, eI, wo, mE, mS, alM, alW, psnrOf(orB), psnrOf(orS));
                writeY(ys, made.image());
                pic++;
            }
            a.copyFrom(b.image());
            std::swap(e.pa, e.pb);
            pairs++;
        }
        const int n = std::max(1, pic);
#ifdef ORACLE
        printf("%-12s nearer-only: psnr %6.2f sharp %.3f aligned %5.2f alworst %6.2f\n", name.c_str(), psnrOf(sNp / n), sNs / n, sNa / n, sNw / n);
#endif
        printf("%-12s gt%d pics %3d psnr %6.2f low %6.2f ghost %5.2f broken %5.2f seam %5.2f flick %5.2f sharp %.3f edge %5.2f inner %5.2f worst %6.2f medge %5.2f (%4.1f%%) aligned %5.2f alworst %6.2f oracle %6.2f side %6.2f subs %3d hash %016llx ms analyse %.2f vectors %.3f blocks %.3f picture %.2f\n",
               name.c_str(), step, pic, psnrOf(sumMse / n), low, sG / n, sB / n, sS / n, sF / n, sH / n, sE / n, sI / n, sW / n,
               sM / std::max(1, mN), sMs / std::max(1, mN), sAl / n, sAw / n, psnrOf(sOb / n), psnrOf(sOs / n), subs,
               (unsigned long long) all, 1000 * tAn / std::max(1, pairs), 1000 * tVec / std::max(1, tN),
               1000 * tBlk / std::max(1, tN), 1000 * tPic / std::max(1, tN));
    } else {
        // the playback cadence: sources kept in memory (short clips)
        const double src = atof(argv[6]), outfps = argc > 9 ? atof(argv[9]) : 60000.0 / 1001;
        std::vector<std::unique_ptr<Buffer>> frames;   // stable: a Buffer's image views its own memory
        for (;;) {
            frames.emplace_back(new Buffer);
            frames.back()->resize(w, h);
            if (!readFrame(f, frames.back()->image())) { frames.pop_back(); break; }
        }
        const int count = (int) frames.size();
        Buffer made;
        made.resize(w, h);
        FILE *nat = fopen((out + "/" + name + "-native.y").c_str(), "wb");
        fprintf(csv, "out,t,src,phase,kind,meanY,nativeMeanY,hash\n");
        int analysed = -1, outN = 0, madeN = 0, subs = 0, cutPairs = 0;
        bool scene = false;
        for (;; outN++) {
            const double t = outN / outfps, s = t * src;
            const int k = (int) std::floor(s + 1e-9);
            if (k + 1 >= count) break;
            const double phase = s - k;
            const char *kind = "source";
            if (phase < 1e-6) {
                made.copyFrom(frames[(size_t) k]->image());
            } else {
                if (analysed != k) {
                    e.pa.build(frames[(size_t) k]->image().p[0]);
                    e.pb.build(frames[(size_t) k + 1]->image().p[0]);
                    scene = e.m.analyse(frames[(size_t) k]->image(), e.pa, frames[(size_t) k + 1]->image(), e.pb, e.eff);
                    cutPairs += !scene;
                    analysed = k;
                    pairLine(k, scene, e.m, frames[(size_t) k]->image().p[0], frames[(size_t) k + 1]->image().p[0]);
                }
                const bool ok = scene && e.m.render(frames[(size_t) k]->image(), frames[(size_t) k + 1]->image(), phase, made.image());
#ifdef DEBUG_DUMP
                if (getenv("DUMP_OUT") && atoi(getenv("DUMP_OUT")) == outN) e.m.debugDump((out + "/dump.bin").c_str());
#endif
                if (ok) { kind = "made"; madeN++; }
                else { made.copyFrom(frames[(size_t) (phase <= 0.5 ? k : k + 1)]->image()); kind = scene ? "refused" : "cut"; subs++; }
            }
            const uint64_t hv = hashOf(made.image());
            all = (all ^ hv) * 1099511628211ull;
            writeY(ys, made.image());
            writeY(nat, frames[(size_t) k]->image());
            fprintf(csv, "%d,%.5f,%d,%.4f,%s,%.3f,%.3f,%016llx\n", outN, t, k, phase, kind, meanY(made.image().p[0]),
                    meanY(frames[(size_t) k]->image().p[0]), (unsigned long long) hv);
        }
        fclose(nat);
        printf("%-20s play outputs %4d made %4d substitutes %3d (cut pairs %d of %d) hash %016llx\n", name.c_str(), outN,
               madeN, subs, cutPairs, count - 1, (unsigned long long) all);
    }
    fclose(csv);
    fclose(ys);
    fclose(pairCsv);
    return 0;
}
