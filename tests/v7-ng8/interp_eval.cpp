// NG8: motion interpolation measured against real in-between pictures (PC tool, not a PS4 measurement).
//
//   interp_eval <clips.txt> <quality 0..2> [csv] [dumpDir]
//
// clips.txt: one clip per line: <name> <width> <height> <frames.yuv> <step>. frames.yuv holds yuv420p pictures
// 0 1 2 ...; pictures 0, step, 2*step ... are the source, every other one is rebuilt from its two neighbours at its
// real phase (step 2: 0.5; step 3: 1/3 and 2/3, as at Match screen) and compared with the real one. A 60 fps clip with
// step 2 is exactly 30 -> 60. Lines starting with # are skipped.
//
// Per clip, for the rebuilt pictures (and the plain blend of the neighbours, for reference):
//   PSNR Y / PSNR UV, SSIM (luma, 8x8 windows, step 4)
//   grid+    steps across the 8-pixel block grid beyond those inside blocks, minus the same in the real picture
//            (0 = no block structure added), columns and rows averaged
//   broken   8x8 luma blocks whose mean error is 24 levels or more (% of blocks)
//   flicker  mean |mean error| of 16x16 luma blocks: a local brightness error, shown on every other output picture
//            (or two of three), is seen as flicker
//   shimmer  mean |E(t) - E(t - step)| of luma: how much the error pattern changes between consecutive rebuilt pictures
//            of the same phase (errors that jump around instead of staying put)
//   ghost    % of pixels where the blend is clearly wrong (|blend - real| >= 20) and the output is closer to the blend
//            than to the real picture: a double image
//   ms       PairMotion::analyse per pair and render per picture, one thread
// csv: one line per clip appended to that file. dumpDir: worst picture (most broken blocks) of each clip as
// <clip>-{real,out,blend,err}.pgm (V7_DUMP_AT=n: picture n instead, the same one for every variant).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "../../src/player/enhance/motion.h"
using namespace enhance;

namespace {
    double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    bool readFrame(FILE *f, const Image &img) {
        for (const Plane &p: img.p)
            for (int y = 0; y < p.height; y++)
                if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
        return true;
    }

    double sse(const Plane &a, const Plane &b) {
        double s = 0;
        for (int y = 0; y < a.height; y++)
            for (int x = 0; x < a.width; x++) { const double d = a.row(y)[x] - b.row(y)[x]; s += d * d; }
        return s;
    }

    double psnr(double s, double n) { return s > 0 ? std::min(60.0, 10 * std::log10(65025 * n / s)) : 60; }

    double ssimOf(const Plane &a, const Plane &b) {
        double total = 0; long n = 0;
        for (int y = 0; y + 8 <= a.height; y += 4)
            for (int x = 0; x + 8 <= a.width; x += 4) {
                double sa = 0, sb = 0, aa = 0, bb = 0, ab = 0;
                for (int j = 0; j < 8; j++)
                    for (int i = 0; i < 8; i++) {
                        const double p = a.row(y + j)[x + i], q = b.row(y + j)[x + i];
                        sa += p; sb += q; aa += p * p; bb += q * q; ab += p * q;
                    }
                const double ma = sa / 64, mb = sb / 64, va = aa / 64 - ma * ma, vb = bb / 64 - mb * mb, cov = ab / 64 - ma * mb;
                total += (2 * ma * mb + 6.5025) * (2 * cov + 58.5225) / ((ma * ma + mb * mb + 6.5025) * (va + vb + 58.5225));
                n++;
            }
        return total / (double) n;
    }

    double gridRatio(const Plane &p, bool vertical) {
        double on = 0, off = 0; long nOn = 0, nOff = 0;
        for (int y = 1; y < p.height; y++)
            for (int x = 1; x < p.width; x++) {
                const int k = vertical ? x : y;
                const int d = vertical ? std::abs(p.row(y)[x] - p.row(y)[x - 1]) : std::abs(p.row(y)[x] - p.row(y - 1)[x]);
                if (k % 8 == 0) { on += d; nOn++; } else { off += d; nOff++; }
            }
        return (on / (double) nOn) / std::max(0.5, off / (double) nOff);
    }

    struct Sums {
        double sseY = 0, sseUV = 0, ssim = 0, grid = 0, flicker = 0, shimmer = 0, ghost = 0;
        long broken = 0, blocks = 0, shimmerN = 0;
    };

    // mean |mean error| of 16x16 blocks
    double flickerOf(const Plane &o, const Plane &t) {
        double total = 0; long n = 0;
        for (int by = 0; by + 16 <= o.height; by += 16)
            for (int bx = 0; bx + 16 <= o.width; bx += 16) {
                int s = 0;
                for (int j = 0; j < 16; j++)
                    for (int i = 0; i < 16; i++) s += o.row(by + j)[bx + i] - t.row(by + j)[bx + i];
                total += std::abs(s) / 256.0; n++;
            }
        return total / (double) n;
    }

    void dump(const std::string &name, const uint8_t *p, int w, int h, ptrdiff_t stride) {
        if (FILE *f = fopen(name.c_str(), "wb")) {
            fprintf(f, "P5\n%d %d\n255\n", w, h);
            for (int y = 0; y < h; y++) fwrite(p + y * stride, 1, (size_t) w, f);
            fclose(f);
        }
    }

    struct Clip { std::string name, path; int w = 0, h = 0, step = 2; };

    bool evaluate(const Clip &c, const Effort &e, FILE *csv, const char *dumpDir) {
        FILE *f = fopen(c.path.c_str(), "rb");
        if (!f) { fprintf(stderr, "%s: cannot open\n", c.path.c_str()); return false; }
        const int w = c.w, h = c.h, step = c.step;
        PairMotion m;
        Pyramid pa, pb;
        Buffer a, b, out, blend, worst[3];
        std::vector<Buffer> mids((size_t) step - 1), lastOut((size_t) step - 1);
        bool ok = m.resize(w, h) && pa.resize(w, h) && pb.resize(w, h) && a.resize(w, h) && b.resize(w, h)
                  && out.resize(w, h) && blend.resize(w, h);
        for (Buffer &x: worst) ok = ok && x.resize(w, h);
        for (Buffer &x: mids) ok = ok && x.resize(w, h);
        for (Buffer &x: lastOut) ok = ok && x.resize(w, h);
        if (!ok || !readFrame(f, a.image())) { fclose(f); return false; }
        std::vector<std::vector<int16_t>> lastErr((size_t) step - 1);
        pa.build(a.image().p[0]);
        Sums s[2];   // 0: V7, 1: blend
        int pictures = 0, pairs = 0, cuts = 0, refused = 0, worstCount = -1, worstAt = -1;
        double analyseMs = 0, renderMs = 0, partMs[3] = {};
        const double pixY = (double) w * h, pixUV = 2.0 * (w / 2) * (h / 2);
        std::vector<uint8_t> err((size_t) w * h), worstErr;
        for (;;) {
            bool more = true;
            for (Buffer &x: mids) more = more && readFrame(f, x.image());
            if (!more || !readFrame(f, b.image())) break;
            pb.build(b.image().p[0]);
            double t0 = now();
            const bool scene = m.analyse(a.image(), pa, b.image(), pb, e);
            analyseMs += (now() - t0) * 1000;
            cuts += !scene;
            pairs++;
            for (int j = 1; j < step; j++) {
                const double phase = (double) j / step;
                const int tw = (int) std::lround(phase * 16);
                for (int i = 0; i < 3; i++)
                    for (int y = 0; y < a.image().p[i].height; y++)
                        for (int x = 0; x < a.image().p[i].width; x++)
                            blend.image().p[i].row(y)[x] = (uint8_t) ((a.image().p[i].row(y)[x] * (16 - tw)
                                                                      + b.image().p[i].row(y)[x] * tw + 8) >> 4);
                t0 = now();
                const bool made = scene && m.render(a.image(), b.image(), phase, out.image());
                renderMs += (now() - t0) * 1000;
                if (!made) { refused += scene; out.copyFrom(blend.image()); }
                const Image &truth = mids[(size_t) j - 1].image();
                const Plane &t = truth.p[0];
                const double tg = gridRatio(t, true) + gridRatio(t, false);
                const Image *outs[2] = {&out.image(), &blend.image()};
                for (int k = 0; k < 2; k++) {
                    const Image &o = *outs[k];
                    Sums &z = s[k];
                    z.sseY += sse(o.p[0], t);
                    z.sseUV += sse(o.p[1], truth.p[1]) + sse(o.p[2], truth.p[2]);
                    z.ssim += ssimOf(o.p[0], t);
                    z.grid += (gridRatio(o.p[0], true) + gridRatio(o.p[0], false) - tg) / 2;
                    z.flicker += flickerOf(o.p[0], t);
                    int count = 0;
                    for (int by = 0; by + 8 <= h; by += 8)
                        for (int bx = 0; bx + 8 <= w; bx += 8) {
                            int sum = 0;
                            for (int y = 0; y < 8; y++)
                                for (int x = 0; x < 8; x++) sum += std::abs(o.p[0].row(by + y)[bx + x] - t.row(by + y)[bx + x]);
                            z.blocks++;
                            count += sum / 64 >= 24;
                            if (k == 0)
                                for (int y = 0; y < 8; y++)
                                    for (int x = 0; x < 8; x++) err[(size_t) (by + y) * w + bx + x] = (uint8_t) std::min(255, sum / 16);
                        }
                    z.broken += count;
                    long ghosts = 0;
                    std::vector<int16_t> e16((size_t) w * h);
                    for (int y = 0; y < h; y++)
                        for (int x = 0; x < w; x++) {
                            const int ov = o.p[0].row(y)[x], tv = t.row(y)[x], bv = blend.image().p[0].row(y)[x];
                            ghosts += std::abs(bv - tv) >= 20 && std::abs(ov - bv) < std::abs(ov - tv);
                            e16[(size_t) y * w + x] = (int16_t) (ov - tv);
                        }
                    z.ghost += 100.0 * (double) ghosts / pixY;
                    if (k == 0) {
                        std::vector<int16_t> &last = lastErr[(size_t) j - 1];
                        if (!last.empty()) {
                            double d = 0;
                            for (size_t i = 0; i < e16.size(); i++) d += std::abs(e16[i] - last[i]);
                            z.shimmer += d / pixY;
                            z.shimmerN++;
                        }
                        last = e16;
                        // V7_DUMP_AT=n: picture n (counted from 0 over the clip) instead of the worst, to compare variants
                        static const char *at = getenv("V7_DUMP_AT");
                        if (at ? pictures == atoi(at) : count > worstCount) {
                            worstCount = count;
                            worstAt = pictures;
                            worst[0].copyFrom(truth); worst[1].copyFrom(o); worst[2].copyFrom(blend.image());
                            worstErr = err;
                        }
                    }
                }
                pictures++;
            }
            for (int k = 0; k < 3; k++) partMs[k] += m.stepSeconds()[STEP_VECTORS + k] * 1000;
            std::swap(a, b);
            std::swap(pa, pb);
        }
        fclose(f);
        if (pictures == 0) return false;
        const double n = pictures;
        printf("%-14s %4dx%-4d step %d: %d pictures, %d cuts, %d refused | analyse %.1f ms/pair, render %.1f ms/picture"
               " (vectors %.1f, blocks %.1f, pixels %.1f)\n", c.name.c_str(), w, h, step, pictures, cuts, refused,
               analyseMs / pairs, renderMs / n, partMs[0] / n, partMs[1] / n, partMs[2] / n);
        const char *names[] = {"V7", "blend"};
        for (int k = 0; k < 2; k++) {
            const Sums &z = s[k];
            printf("   %-6s PSNR Y %5.2f UV %5.2f  SSIM %.4f  grid+ %+.3f  broken %5.2f %%  flicker %.3f  shimmer %s  ghost %.2f %%\n",
                   names[k], psnr(z.sseY, pixY * n), psnr(z.sseUV, pixUV * n), z.ssim / n, z.grid / n,
                   100.0 * (double) z.broken / (double) z.blocks, z.flicker / n,
                   k == 0 && z.shimmerN ? std::to_string(z.shimmer / (double) z.shimmerN).substr(0, 5).c_str() : "  -  ",
                   z.ghost / n);
        }
        if (csv) {
            const Sums &z = s[0];
            fprintf(csv, "%s,%d,%d,%d,%d,%.3f,%.3f,%.5f,%.4f,%.3f,%.4f,%.4f,%.3f,%.2f,%.2f,%.3f,%.3f\n", c.name.c_str(), w, h,
                    step, pictures, psnr(z.sseY, pixY * n), psnr(z.sseUV, pixUV * n), z.ssim / n, z.grid / n,
                    100.0 * (double) z.broken / (double) z.blocks, z.flicker / n,
                    z.shimmerN ? z.shimmer / (double) z.shimmerN : 0.0, z.ghost / n, analyseMs / pairs, renderMs / n,
                    psnr(s[1].sseY, pixY * n), s[1].ssim / n);
        }
        if (dumpDir) {
            const std::string p = std::string(dumpDir) + "/" + c.name;
            const Plane &w0 = worst[0].image().p[0], &w1 = worst[1].image().p[0], &w2 = worst[2].image().p[0];
            dump(p + "-real.pgm", w0.row(0), w, h, w0.stride);
            dump(p + "-out.pgm", w1.row(0), w, h, w1.stride);
            dump(p + "-blend.pgm", w2.row(0), w, h, w2.stride);
            dump(p + "-err.pgm", worstErr.data(), w, h, w);
            printf("   dumped picture %d (%d broken blocks)\n", worstAt, worstCount);
        }
        return true;
    }
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: interp_eval <clips.txt> <quality 0..2> [csv] [dumpDir]\n");
        return 2;
    }
    const Effort e = effortOf((Quality) atoi(argv[2]));
    FILE *csv = argc > 3 && argv[3][0] ? fopen(argv[3], "a") : nullptr;
    std::ifstream list(argv[1]);
    std::string line;
    int failed = 0;
    while (std::getline(list, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream in(line);
        Clip c;
        if (!(in >> c.name >> c.w >> c.h >> c.path >> c.step) || c.step < 2 || c.step > 4) {
            fprintf(stderr, "bad line: %s\n", line.c_str());
            failed++;
            continue;
        }
        failed += !evaluate(c, e, csv, argc > 4 ? argv[4] : nullptr);
        fflush(stdout);
    }
    if (csv) fclose(csv);
    return failed ? 1 : 0;
}
