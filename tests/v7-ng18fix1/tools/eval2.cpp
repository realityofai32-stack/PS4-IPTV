// NG18-FIX1: Picture Restoration against clean masters, with what the NG18 console run left: large blotches and
// uneven shadows, colour blotches, their change from picture to picture, and how much faint texture survives (wax).
//   eval2 <master.yuv> <test.yuv> <W> <H> <frames> <auto | off | ng18> [key=value ...] [-o out.yuv]
// auto: the player's own measurement and strength (restoration.h, one picture in four measured, as session.cpp);
// ng18: NG18's restoration (the same levels, no texture gates, no coarse stage, level 0 still restored); key=value
// overrides a field of every picture's strength (threshold gate texture colourTexture radius block side colour guide
// coarseColour coarseGuide activity colourActivity far limit).
// The restoration is restoration::restorePicture: the processor's twin of the GPU programs, the same bytes.
// Printed for the input and for the restored pictures, against the master:
//   psnr     luma PSNR;  cpsnr colour PSNR
//   block    grid blockiness in the master's smooth areas (step across the 8-px grid minus elsewhere, levels)
//   blot     blotchiness: RMS of a 16x16 tile's mean minus the mean of its 8 neighbours, over dark tiles (master mean
//            < 64) where the master and its neighbours are smooth (tile deviation < 2.5): large irregular patches
//            and uneven shadows. The master's own value is printed: its real shading is the floor, not 0.
//   cblot    the same for colour (U and V, 8x8 colour tiles)
//   flick    mean change of a smooth dark tile's mean error from one picture to the next (boiling blotches, levels);
//            cflick the same for colour
//   faint    the share of the master's faint texture that is left: the 3x3 high-pass projected on the master's, where
//            the master has faint texture (5x5 deviation 1..5) (wax: lower). Dither and noise add nothing to it.
//   cerr     RMS colour error of the dark smooth tiles' means against the master (colour flattened or shifted)
//   detail   high-frequency energy in strong texture (deviation > 6) against the master's; edge: RMS error within
//            2 px of strong edges (halos, blur)
//   black    mean change of 16x16 tiles whose input mean is at most 24 (black level); shift: mean change; changed:
//            share of pixels
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "player/enhance/restoration.h"

namespace {
    struct Frame {
        int w = 0, h = 0;
        std::vector<uint8_t> d;

        uint8_t *y() { return d.data(); }
        const uint8_t *y() const { return d.data(); }
        uint8_t *c(int i) { return d.data() + (size_t) w * h + (size_t) (i - 1) * (w / 2) * (h / 2); }
        const uint8_t *c(int i) const { return d.data() + (size_t) w * h + (size_t) (i - 1) * (w / 2) * (h / 2); }
    };

    bool readFrame(FILE *f, Frame &fr) {
        fr.d.resize((size_t) fr.w * fr.h * 3 / 2);
        return fread(fr.d.data(), 1, fr.d.size(), f) == fr.d.size();
    }

    void parallel(int n, const std::function<void(int, int)> &f) {
        const int T = 4;   // the project's parallelism limit
        std::vector<std::thread> t;
        for (int i = 0; i < T; i++) t.emplace_back([&, i] { f(n * i / T, n * (i + 1) / T); });
        for (auto &x: t) x.join();
    }

    void restore(const Frame &in, Frame &out, const restoration::Strength &s) {
        out = in;
        const int w = in.w, h = in.h;
        using restoration::Plane;
        const Plane src[3] = {{const_cast<uint8_t *>(in.y()), w}, {const_cast<uint8_t *>(in.c(1)), w / 2},
                              {const_cast<uint8_t *>(in.c(2)), w / 2}};
        const Plane dst[3] = {{out.y(), w}, {out.c(1), w / 2}, {out.c(2), w / 2}};
        parallel(h, [&](int a, int b) { restoration::lumaRows(src[0].data, w, w, h, dst[0].data, w, s, a, b); });
        for (int c = 1; c < 3; c++) {
            parallel(h / 2, [&](int a, int b) {
                restoration::chromaRows(src[c].data, w / 2, w / 2, h / 2, src[0].data, w, dst[c].data, w / 2, s, a, b);
            });
        }
        if (!s.coarseOn()) return;
        const int CH = restoration::cellsY(h);
        const size_t n = (size_t) restoration::cellsX(w) * CH;
        std::vector<uint32_t> cells(n), colours(n), corr(n);
        parallel(CH, [&](int a, int b) { restoration::cellRows(dst, w, h, cells.data(), colours.data(), a, b); });
        parallel(CH, [&](int a, int b) {
            restoration::coarseRows(cells.data(), colours.data(), w, h, s, corr.data(), a, b);
        });
        for (int c = 1; c < 3; c++) {
            parallel(h / 2, [&](int a, int b) {
                restoration::applyRows(dst[c], c, w, h, cells.data(), colours.data(), corr.data(), s, a, b);
            });
        }
    }

    struct Acc {
        double se = 0, cse = 0;
        long n = 0, cn = 0;
        double grid = 0, off = 0;
        long gridN = 0, offN = 0;
        double blot = 0, cblot = 0, blotRef = 0, cblotRef = 0;
        long blotN = 0, cblotN = 0;
        double fxy = 0, fxx = 0, fyy = 0, cerr = 0;
        long cerrN = 0;
        double flick = 0, cflick = 0;
        long flickN = 0, cflickN = 0;
        double faint = 0, faintRef = 0, detail = 0, detailRef = 0, edge = 0;
        long edgeN = 0;
        double black = 0, shift = 0;
        long blackN = 0, changed = 0, all = 0;
        std::vector<double> prevTile, prevCTile;   // per tile mean error of the previous picture (NAN = not smooth)
    };

    double psnr(double se, long n) { return n == 0 ? 0 : se == 0 ? 99 : 10 * std::log10(255.0 * 255.0 / (se / n)); }

    // 5x5 deviation of the master's luma
    void deviation(const Frame &r, std::vector<float> &dev) {
        const int W = r.w, H = r.h;
        dev.assign((size_t) W * H, 0);
        parallel(H, [&](int a, int b) {
            for (int y = a; y < b; y++) {
                for (int x = 0; x < W; x++) {
                    double s = 0, s2 = 0;
                    for (int dy = -2; dy <= 2; dy++) {
                        for (int dx = -2; dx <= 2; dx++) {
                            const int v = r.y()[(size_t) std::clamp(y + dy, 0, H - 1) * W + std::clamp(x + dx, 0, W - 1)];
                            s += v;
                            s2 += v * v;
                        }
                    }
                    dev[(size_t) y * W + x] = (float) std::sqrt(std::max(0.0, s2 / 25 - (s / 25) * (s / 25)));
                }
            }
        });
    }

    double high(const uint8_t *p, int W, int x, int y) {
        int s = 0;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) s += p[(size_t) (y + dy) * W + x + dx];
        return p[(size_t) y * W + x] - s / 9.0;
    }

    double hf(const uint8_t *p, int W, int x, int y) { return std::fabs(high(p, W, x, y)); }

    void measure(const Frame &ref, const Frame &t, const Frame &orig, const std::vector<float> &dev, Acc &a) {
        const int W = ref.w, H = ref.h;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                const size_t i = (size_t) y * W + x;
                const double d = (double) t.y()[i] - ref.y()[i];
                a.se += d * d;
                a.n++;
                const bool inner = x > 1 && y > 1 && x < W - 2 && y < H - 2;
                if (inner && dev[i] >= 1.0f && dev[i] <= 5.0f) {
                    const double p = high(t.y(), W, x, y), q = high(ref.y(), W, x, y);
                    a.fxy += p * q;
                    a.fxx += p * p;
                    a.fyy += q * q;
                }
                if (inner && dev[i] > 6.0f) {
                    a.detail += hf(t.y(), W, x, y);
                    a.detailRef += hf(ref.y(), W, x, y);
                }
                if (inner) {
                    const int gx = std::abs((int) ref.y()[i + 1] - ref.y()[i - 1]),
                              gy = std::abs((int) ref.y()[i + W] - ref.y()[i - W]);
                    if (gx + gy > 40) {
                        for (int k = -2; k <= 2; k++) {
                            const size_t j = (size_t) y * W + x + k;
                            const double e = (double) t.y()[j] - ref.y()[j];
                            a.edge += e * e;
                            a.edgeN++;
                        }
                    }
                }
                if (x > 0 && dev[i] < 1.5f && dev[i - 1] < 1.5f) {
                    const double step = std::abs((int) t.y()[i] - (int) t.y()[i - 1]);
                    if (x % 8 == 0) { a.grid += step; a.gridN++; } else { a.off += step; a.offN++; }
                }
                if (y > 0 && dev[i] < 1.5f && dev[i - W] < 1.5f) {
                    const double step = std::abs((int) t.y()[i] - (int) t.y()[i - W]);
                    if (y % 8 == 0) { a.grid += step; a.gridN++; } else { a.off += step; a.offN++; }
                }
                a.shift += (int) t.y()[i] - (int) orig.y()[i];
                a.changed += t.y()[i] != orig.y()[i];
                a.all++;
            }
        }
        for (int c = 1; c < 3; c++) {
            for (size_t i = 0; i < (size_t) W * H / 4; i++) {
                const double d = (double) t.c(c)[i] - ref.c(c)[i];
                a.cse += d * d;
                a.cn++;
            }
        }
        // 16x16 tiles (8x8 colour): means of the master, the picture, the input; smooth = deviation < 2.5
        const int TX = W / 16, TY = H / 16;
        std::vector<double> mr((size_t) TX * TY), mt(mr.size()), mo(mr.size()), cr(mr.size() * 2), ct(cr.size());
        std::vector<char> smooth(mr.size());
        for (int ty = 0; ty < TY; ty++) {
            for (int tx = 0; tx < TX; tx++) {
                double s = 0, s2 = 0, st = 0, so = 0;
                for (int y = ty * 16; y < ty * 16 + 16; y++) {
                    for (int x = tx * 16; x < tx * 16 + 16; x++) {
                        const size_t i = (size_t) y * W + x;
                        s += ref.y()[i];
                        s2 += (double) ref.y()[i] * ref.y()[i];
                        st += t.y()[i];
                        so += orig.y()[i];
                    }
                }
                const size_t k = (size_t) ty * TX + tx;
                mr[k] = s / 256;
                mt[k] = st / 256;
                mo[k] = so / 256;
                smooth[k] = std::sqrt(std::max(0.0, s2 / 256 - mr[k] * mr[k])) < 2.5;
                for (int c = 1; c < 3; c++) {
                    double a1 = 0, a2 = 0;
                    for (int y = ty * 8; y < ty * 8 + 8; y++)
                        for (int x = tx * 8; x < tx * 8 + 8; x++) {
                            const size_t i = (size_t) y * (W / 2) + x;
                            a1 += ref.c(c)[i];
                            a2 += t.c(c)[i];
                        }
                    cr[k * 2 + c - 1] = a1 / 64;
                    ct[k * 2 + c - 1] = a2 / 64;
                }
                if (mo[k] <= 24) {
                    a.black += mt[k] - mo[k];
                    a.blackN++;
                }
            }
        }
        std::vector<double> tile(mr.size(), NAN), ctile(cr.size(), NAN);
        for (int ty = 1; ty + 1 < TY; ty++) {
            for (int tx = 1; tx + 1 < TX; tx++) {
                const size_t k = (size_t) ty * TX + tx;
                bool ok = mr[k] < 64;
                double nr = 0, nt = 0, ncr[2] = {0, 0}, nct[2] = {0, 0};
                for (int dy = -1; dy <= 1 && ok; dy++) {
                    for (int dx = -1; dx <= 1; dx++) {
                        const size_t j = (size_t) (ty + dy) * TX + tx + dx;
                        ok = ok && smooth[j];
                        if (dx == 0 && dy == 0) continue;
                        nr += mr[j];
                        nt += mt[j];
                        for (int c = 0; c < 2; c++) {
                            ncr[c] += cr[j * 2 + c];
                            nct[c] += ct[j * 2 + c];
                        }
                    }
                }
                if (!ok) continue;
                const double lr = mr[k] - nr / 8, lt = mt[k] - nt / 8;
                a.blot += lt * lt;
                a.blotRef += lr * lr;
                a.blotN++;
                tile[k] = mt[k] - mr[k];
                for (int c = 0; c < 2; c++) {
                    const double qr = cr[k * 2 + c] - ncr[c] / 8, qt = ct[k * 2 + c] - nct[c] / 8;
                    a.cblot += qt * qt;
                    a.cblotRef += qr * qr;
                    a.cblotN++;
                    ctile[k * 2 + c] = ct[k * 2 + c] - cr[k * 2 + c];
                }
            }
        }
        if (!a.prevTile.empty()) {
            for (size_t i = 0; i < tile.size(); i++) {
                if (!std::isnan(tile[i]) && !std::isnan(a.prevTile[i])) {
                    a.flick += std::fabs(tile[i] - a.prevTile[i]);
                    a.flickN++;
                }
            }
            for (size_t i = 0; i < ctile.size(); i++) {
                if (!std::isnan(ctile[i]) && !std::isnan(a.prevCTile[i])) {
                    a.cflick += std::fabs(ctile[i] - a.prevCTile[i]);
                    a.cflickN++;
                    a.cerr += ctile[i] * ctile[i];
                    a.cerrN++;
                }
            }
        }
        a.prevTile = tile;
        a.prevCTile = ctile;
    }

    void print(const char *what, const Acc &a) {
        printf("  %-9s psnr %6.2f cpsnr %6.2f  block %5.3f  blot %5.3f cblot %5.3f (master %5.3f %5.3f) cerr %5.3f  flick %5.3f "
               "cflick %5.3f  faint %.3f detail %.3f edge %5.2f  black %+.3f shift %+.3f changed %5.1f %%\n",
               what, psnr(a.se, a.n), psnr(a.cse, a.cn), a.gridN && a.offN ? a.grid / a.gridN - a.off / a.offN : 0,
               a.blotN ? std::sqrt(a.blot / a.blotN) : 0, a.cblotN ? std::sqrt(a.cblot / a.cblotN) : 0,
               a.blotN ? std::sqrt(a.blotRef / a.blotN) : 0, a.cblotN ? std::sqrt(a.cblotRef / a.cblotN) : 0, a.cerrN ? std::sqrt(a.cerr / a.cerrN) : 0,
               a.flickN ? a.flick / a.flickN : 0,
               a.cflickN ? a.cflick / a.cflickN : 0, a.fyy > 0 ? a.fxy / a.fyy : 0,
               a.detailRef > 0 ? a.detail / a.detailRef : 0, a.edgeN ? std::sqrt(a.edge / a.edgeN) : 0,
               a.blackN ? a.black / a.blackN : 0, a.all ? a.shift / a.all : 0, a.all ? 100.0 * a.changed / a.all : 0);
    }

    bool set(restoration::Strength &s, const std::string &key, int v) {
        std::map<std::string, int *> f = {
                {"threshold", &s.threshold}, {"gate", &s.gate}, {"texture", &s.texture}, {"colourTexture", &s.colourTexture}, {"radius", &s.radius}, {"block", &s.block},
                {"side", &s.side}, {"colour", &s.colourThreshold}, {"guide", &s.guide},  {"coarseColour", &s.coarseColour}, {"coarseGuide", &s.coarseGuide}, {"activity", &s.activity},
                {"colourActivity", &s.colourActivity}, {"far", &s.far}, {"limit", &s.limit}};
        auto i = f.find(key);
        if (i == f.end()) return false;
        *i->second = v;
        return true;
    }
}

int main(int argc, char **argv) {
    if (argc < 7) {
        fprintf(stderr, "usage: eval2 master.yuv test.yuv W H frames auto|off|ng18 [key=value ...] [-o out.yuv]\n");
        return 2;
    }
    const int W = atoi(argv[3]), H = atoi(argv[4]), frames = atoi(argv[5]);
    const std::string mode = argv[6];
    std::vector<std::pair<std::string, int>> overrides;
    FILE *fo = nullptr;
    for (int i = 7; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) {
            fo = fopen(argv[++i], "wb");
            continue;
        }
        const size_t eq = a.find('=');
        restoration::Strength probe;
        if (eq == std::string::npos || !set(probe, a.substr(0, eq), 0)) {
            fprintf(stderr, "unknown: %s\n", a.c_str());
            return 2;
        }
        overrides.emplace_back(a.substr(0, eq), atoi(a.c_str() + eq + 1));
    }
    FILE *fr = fopen(argv[1], "rb"), *ft = fopen(argv[2], "rb");
    if (!fr || !ft) {
        fprintf(stderr, "cannot open inputs\n");
        return 1;
    }
    Frame ref, t, out;
    ref.w = t.w = W;
    ref.h = t.h = H;
    Acc before, after;
    std::vector<float> dev;
    restoration::Adaptive adaptive;
    restoration::Strength s;
    for (int i = 0; i < frames && readFrame(fr, ref) && readFrame(ft, t); i++) {
        if (mode != "off") {
            s = adaptive.next(i % 4 == 0 ? restoration::measure(t.y(), W, W, H) : restoration::Defects(), W, H);
            if (mode == "ng18" && !s.any()) {
                s.threshold = s.gate = s.colourThreshold = 1;   // NG18's level 0
                s.guide = 2;
                s.radius = std::clamp((W * 20 + 960) / 1920, 6, 20);
            }
            if (mode == "ng18") {
                s.coarseColour = s.far = s.limit = 0;   // NG18 exactly: no coarse stage, no texture gates
                s.texture = s.colourTexture = 255;
            }
            for (auto &o: overrides) set(s, o.first, o.second);
        }
        restore(t, out, s);
        deviation(ref, dev);
        measure(ref, t, t, dev, before);
        measure(ref, out, t, dev, after);
        if (fo) fwrite(out.d.data(), 1, out.d.size(), fo);
    }
    printf("last strength: %s\n", restoration::describe(adaptive.last(), s).c_str());
    print("input", before);
    print("restored", after);
    if (fo) fclose(fo);
    return 0;
}
