// NG18: evaluation of the Picture Restoration on the PC against clean references.
//   eval <ref.yuv> <test.yuv> <W> <H> <frames> [threshold gate radius cthreshold guide | auto | off] [out.yuv]
// Runs src/player/gpu/restore.cl compiled as C++ (the processor's twin of the GPU program) on every frame of test.yuv
// and prints, for test.yuv as it is and for the restored frames, measured against the clean reference:
//   psnr      luma PSNR, whole picture / smooth areas (reference 5x5 deviation < 1.5) / texture (> 6)
//   ssim      luma SSIM (8x8 windows, whole picture)
//   block     blockiness of the picture itself: mean step across the 8-pixel grid minus the mean step elsewhere, in
//             smooth areas (levels; 0 = no grid)
//   detail    high-frequency energy in texture areas against the reference's (1 = all of it, > 1 = added)
//   still     mean frame-to-frame change where the reference does not change (temporal noise / flicker)
//   cpsnr     colour PSNR (U and V together)
//   shift     mean luma change against test.yuv (brightness), changed: share of pixels changed
// "auto" uses the player's own measurement (restoration.h) per frame, as the player does.
#include "host_cl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#ifdef WITH_ANALYSIS
#include "../../../src/player/enhance/restoration.h"
#endif

namespace {
    struct Frame {
        int w, h;
        std::vector<uint8_t> y, u, v;
        uint8_t *plane(int i) { return i == 0 ? y.data() : i == 1 ? u.data() : v.data(); }
        const uint8_t *plane(int i) const { return i == 0 ? y.data() : i == 1 ? u.data() : v.data(); }
    };

    bool readFrame(FILE *f, Frame &fr) {
        fr.y.resize((size_t) fr.w * fr.h);
        fr.u.resize((size_t) fr.w * fr.h / 4);
        fr.v.resize((size_t) fr.w * fr.h / 4);
        return fread(fr.y.data(), 1, fr.y.size(), f) == fr.y.size() && fread(fr.u.data(), 1, fr.u.size(), f) == fr.u.size()
               && fread(fr.v.data(), 1, fr.v.size(), f) == fr.v.size();
    }

    struct Params {
        int threshold = 0, gate = 0, radius = 0, cthreshold = 0, guide = 0, block = 0, side = 0;
    };

    void parallelRows(int h, const std::function<void(int, int)> &f) {
        const int n = 12;
        std::vector<std::thread> t;
        for (int i = 0; i < n; i++) {
            t.emplace_back([&, i] { f(h * i / n, h * (i + 1) / n); });
        }
        for (auto &x: t) x.join();
    }

    void restore(const Frame &in, Frame &out, const Params &p) {
        out = in;
        const int W = in.w, H = in.h;
        parallelRows(H, [&](int a, int b) {
            for (int y = a; y < b; y++) {
                for (int x = 0; x < W; x++) {
                    out.y[(size_t) y * W + x] = (uint8_t) hostcl::lumaPixel(in.y.data(), (uint) W, W, H, x, y,
                                                                            p.threshold, p.gate, p.radius, p.block, p.side);
                }
            }
        });
        const int CW = W / 2, CH = H / 2;
        for (int c = 1; c < 3; c++) {
            parallelRows(CH, [&](int a, int b) {
                for (int y = a; y < b; y++) {
                    for (int x = 0; x < CW; x++) {
                        out.plane(c)[(size_t) y * CW + x] = (uint8_t) hostcl::chromaPixel(
                                in.plane(c), (uint) CW, CW, CH, in.y.data(), (uint) W, x, y, p.cthreshold, p.guide,
                                std::max(1, p.radius / 2));
                    }
                }
            });
        }
    }

    // reference masks: 5x5 standard deviation
    void deviation(const Frame &r, std::vector<float> &dev) {
        const int W = r.w, H = r.h;
        dev.assign((size_t) W * H, 0);
        parallelRows(H, [&](int a, int b) {
            for (int y = a; y < b; y++) {
                for (int x = 0; x < W; x++) {
                    double s = 0, s2 = 0;
                    for (int dy = -2; dy <= 2; dy++) {
                        for (int dx = -2; dx <= 2; dx++) {
                            const int v = r.y[(size_t) std::clamp(y + dy, 0, H - 1) * W + std::clamp(x + dx, 0, W - 1)];
                            s += v;
                            s2 += v * v;
                        }
                    }
                    dev[(size_t) y * W + x] = (float) std::sqrt(std::max(0.0, s2 / 25 - (s / 25) * (s / 25)));
                }
            }
        });
    }

    struct Acc {
        double se = 0, seSmooth = 0, seTex = 0, ssim = 0, cse = 0;
        long n = 0, nSmooth = 0, nTex = 0, ssimN = 0, cn = 0;
        double gridStep = 0, offStep = 0;
        long gridN = 0, offN = 0;
        double hf = 0, hfRef = 0;
        double still = 0, stillRef = 0;
        long stillN = 0;
        double shift = 0;
        long changed = 0, all = 0;
    };

    double psnr(double se, long n) { return n == 0 ? 0 : se == 0 ? 99 : 10 * std::log10(255.0 * 255.0 / (se / n)); }

    void measure(const Frame &ref, const Frame &t, const Frame *prevRef, const Frame *prevT, const Frame &orig,
                 const std::vector<float> &dev, Acc &a) {
        const int W = ref.w, H = ref.h;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                const size_t i = (size_t) y * W + x;
                const double d = (double) t.y[i] - ref.y[i];
                a.se += d * d;
                a.n++;
                if (dev[i] < 1.5f) { a.seSmooth += d * d; a.nSmooth++; }
                if (dev[i] > 6.f) {
                    a.seTex += d * d;
                    a.nTex++;
                    if (x > 0 && y > 0 && x < W - 1 && y < H - 1) {
                        auto hf = [&](const Frame &f) {
                            int s = 0;
                            for (int dy = -1; dy <= 1; dy++)
                                for (int dx = -1; dx <= 1; dx++) s += f.y[(size_t) (y + dy) * W + x + dx];
                            return std::fabs(f.y[i] - s / 9.0);
                        };
                        a.hf += hf(t);
                        a.hfRef += hf(ref);
                    }
                }
                if (x > 0 && dev[i] < 1.5f && dev[i - 1] < 1.5f) {
                    const double step = std::abs((int) t.y[i] - (int) t.y[i - 1]);
                    if (x % 8 == 0) { a.gridStep += step; a.gridN++; } else { a.offStep += step; a.offN++; }
                }
                if (y > 0 && dev[i] < 1.5f && dev[i - W] < 1.5f) {
                    const double step = std::abs((int) t.y[i] - (int) t.y[i - W]);
                    if (y % 8 == 0) { a.gridStep += step; a.gridN++; } else { a.offStep += step; a.offN++; }
                }
                if (prevRef && std::abs((int) ref.y[i] - (int) prevRef->y[i]) == 0 && dev[i] < 3.f) {
                    a.still += std::abs((int) t.y[i] - (int) prevT->y[i]);
                    a.stillN++;
                }
                a.shift += (int) t.y[i] - (int) orig.y[i];
                a.changed += t.y[i] != orig.y[i];
                a.all++;
            }
        }
        for (int c = 1; c < 3; c++) {
            for (size_t i = 0; i < (size_t) W * H / 4; i++) {
                const double d = (double) t.plane(c)[i] - ref.plane(c)[i];
                a.cse += d * d;
                a.cn++;
            }
        }
        // SSIM on 8x8 windows, step 8
        for (int y = 0; y + 8 <= H; y += 8) {
            for (int x = 0; x + 8 <= W; x += 8) {
                double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
                for (int dy = 0; dy < 8; dy++) {
                    for (int dx = 0; dx < 8; dx++) {
                        const double p = ref.y[(size_t) (y + dy) * W + x + dx], q = t.y[(size_t) (y + dy) * W + x + dx];
                        sa += p; sb += q; saa += p * p; sbb += q * q; sab += p * q;
                    }
                }
                const double ma = sa / 64, mb = sb / 64, va = saa / 64 - ma * ma, vb = sbb / 64 - mb * mb,
                             cv = sab / 64 - ma * mb, c1 = 6.5025, c2 = 58.5225;
                a.ssim += ((2 * ma * mb + c1) * (2 * cv + c2)) / ((ma * ma + mb * mb + c1) * (va + vb + c2));
                a.ssimN++;
            }
        }
    }

    void print(const char *what, const Acc &a) {
        printf("  %-9s psnr %6.2f / smooth %6.2f / texture %6.2f  ssim %.4f  block %5.3f  detail %.3f  still %.3f"
               "  cpsnr %6.2f  shift %+.3f  changed %5.1f %%\n",
               what, psnr(a.se, a.n), psnr(a.seSmooth, a.nSmooth), psnr(a.seTex, a.nTex), a.ssim / std::max(1L, a.ssimN),
               a.gridN && a.offN ? a.gridStep / a.gridN - a.offStep / a.offN : 0, a.hfRef > 0 ? a.hf / a.hfRef : 0,
               a.stillN ? a.still / a.stillN : 0, psnr(a.cse, a.cn), a.all ? a.shift / a.all : 0,
               a.all ? 100.0 * a.changed / a.all : 0);
    }
}

int main(int argc, char **argv) {
    if (argc < 6) {
        fprintf(stderr, "usage: eval ref.yuv test.yuv W H frames [t g r ct guide block side | auto | off] [out.yuv]\n");
        return 2;
    }
    const int W = atoi(argv[3]), H = atoi(argv[4]), frames = atoi(argv[5]);
    Params p;
    bool automatic = false;
    int next = 6;
    if (argc > 6 && std::string(argv[6]) == "auto") {
        automatic = true;
        next = 7;
    } else if (argc > 6 && std::string(argv[6]) == "off") {
        next = 7;
    } else if (argc > 12) {
        p = {atoi(argv[6]), atoi(argv[7]), atoi(argv[8]), atoi(argv[9]), atoi(argv[10]), atoi(argv[11]), atoi(argv[12])};
        next = 13;
    }
    FILE *fr = fopen(argv[1], "rb"), *ft = fopen(argv[2], "rb");
    FILE *fo = argc > next ? fopen(argv[next], "wb") : nullptr;
    if (!fr || !ft) {
        fprintf(stderr, "cannot open inputs\n");
        return 1;
    }
    Frame ref{W, H}, t{W, H}, out{W, H}, prevRef{W, H}, prevT{W, H}, prevOut{W, H};
    Acc before, after;
    std::vector<float> dev;
#ifdef WITH_ANALYSIS
    restoration::Adaptive adaptive;
#endif
    for (int i = 0; i < frames && readFrame(fr, ref) && readFrame(ft, t); i++) {
#ifdef WITH_ANALYSIS
        if (automatic) {
            // as the player (session.cpp): one picture in four is measured
            const restoration::Strength s = adaptive.next(i % 4 == 0 ? restoration::measure(t.y.data(), W, W, H)
                                                                     : restoration::Defects(), W, H);
            p = {s.threshold, s.gate, s.radius, s.colourThreshold, s.guide, s.block, s.side};
            if (i % 10 == 0) {
                fprintf(stderr, "frame %d: %s\n", i, restoration::describe(adaptive.last(), s).c_str());
            }
        }
#else
        (void) automatic;
#endif
        restore(t, out, p);
        deviation(ref, dev);
        measure(ref, t, i ? &prevRef : nullptr, &prevT, t, dev, before);
        measure(ref, out, i ? &prevRef : nullptr, &prevOut, t, dev, after);
        if (fo) {
            fwrite(out.y.data(), 1, out.y.size(), fo);
            fwrite(out.u.data(), 1, out.u.size(), fo);
            fwrite(out.v.data(), 1, out.v.size(), fo);
        }
        prevRef = ref;
        prevT = t;
        prevOut = out;
    }
    printf("params t %d g %d r %d ct %d guide %d block %d side %d%s\n", p.threshold, p.gate, p.radius, p.cthreshold, p.guide, p.block, p.side,
           automatic ? " (auto, last frame)" : "");
    print("input", before);
    print("restored", after);
    if (fo) fclose(fo);
    return 0;
}
