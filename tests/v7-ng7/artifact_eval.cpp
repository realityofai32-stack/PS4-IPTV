// NG7: what kind of artifacts the motion pictures have, measured against ground truth (PC tool, not a PS4 measurement).
//
//   artifact_eval <w> <h> <frames.yuv> <quality 0..2> [dumpPrefix]
//
// frames.yuv: yuv420p pictures 0 1 2 ...; every odd one is left out, rebuilt at phase 0.5 from its neighbours and
// compared with the real one (for a 50 fps source this is exactly 25 -> 50). For the rebuilt picture, the blend of the
// neighbours and the repeat of the earlier one it reports:
//   - PSNR / SSIM (luma);
//   - grid blockiness ("pixelation"): how much stronger the steps across the 8-pixel block grid are than the steps
//     inside blocks, minus the same ratio in the real picture. 0 = no block structure added. Vertical grid lines
//     (steps between columns) and horizontal ones (steps between rows) separately;
//   - torn rows ("tearing"): rows on the 8-pixel grid where at least 40 % of the width has a step of 24 or more levels
//     that the real picture does not have. A whole-width break like this is what tearing looks like;
//   - broken blocks: 8x8 blocks whose mean error is 24 levels or more, split by where they are:
//       edge    a block where the 16x16 vectors around it differ by more than 4 pixels (object edges, occlusion);
//       flat    vectors around agree, yet the block is wrong (wrong vector, repeated pattern, fade);
//       border  the 16 pixels at the picture's edge (what enters or leaves the picture).
// With dumpPrefix the worst picture (most broken blocks) is written as <prefix>-{truth,v7,blend,err}.pgm.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../../src/player/enhance/motion.h"
using namespace enhance;

namespace {
    bool readFrame(FILE *f, const Image &img) {
        for (const Plane &p: img.p)
            for (int y = 0; y < p.height; y++)
                if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
        return true;
    }

    double psnrOf(const Plane &a, const Plane &b) {
        double s = 0;
        for (int y = 0; y < a.height; y++)
            for (int x = 0; x < a.width; x++) { double d = a.row(y)[x] - b.row(y)[x]; s += d * d; }
        s /= (double) a.width * a.height;
        return s > 0 ? std::min(60.0, 10 * std::log10(65025 / s)) : 60;
    }

    double ssimOf(const Plane &a, const Plane &b) {
        double total = 0; long n = 0;
        for (int y = 0; y + 8 <= a.height; y += 4)
            for (int x = 0; x + 8 <= a.width; x += 4) {
                double sa = 0, sb = 0, aa = 0, bb = 0, ab = 0;
                for (int j = 0; j < 8; j++)
                    for (int i = 0; i < 8; i++) { double p = a.row(y + j)[x + i], q = b.row(y + j)[x + i]; sa += p; sb += q; aa += p * p; bb += q * q; ab += p * q; }
                double ma = sa / 64, mb = sb / 64, va = aa / 64 - ma * ma, vb = bb / 64 - mb * mb, cov = ab / 64 - ma * mb;
                total += (2 * ma * mb + 6.5025) * (2 * cov + 58.5225) / ((ma * ma + mb * mb + 6.5025) * (va + vb + 58.5225)); n++;
            }
        return total / (double) n;
    }

    // ratio of the mean step across grid lines to the mean step elsewhere; vertical: between columns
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

    int tornRows(const Plane &out, const Plane &truth) {
        int torn = 0;
        for (int y = 8; y < out.height; y += 8) {
            int wide = 0;
            for (int x = 0; x < out.width; x++) {
                const int s = std::abs(out.row(y)[x] - out.row(y - 1)[x]), t = std::abs(truth.row(y)[x] - truth.row(y - 1)[x]);
                wide += s - t >= 24;
            }
            torn += wide * 10 >= out.width * 4;
        }
        return torn;
    }

    struct Broken { int edge = 0, flat = 0, border = 0, blocks = 0; };

    Broken broken(const Plane &out, const Plane &truth, const PairMotion &m, std::vector<uint8_t> *err) {
        Broken b;
        for (int by = 0; by + 8 <= out.height; by += 8)
            for (int bx = 0; bx + 8 <= out.width; bx += 8) {
                int sum = 0;
                for (int j = 0; j < 8; j++)
                    for (int i = 0; i < 8; i++) sum += std::abs(out.row(by + j)[bx + i] - truth.row(by + j)[bx + i]);
                b.blocks++;
                const int mean = sum / 64;
                if (err)
                    for (int j = 0; j < 8; j++)
                        for (int i = 0; i < 8; i++) (*err)[(size_t) (by + j) * out.width + bx + i] = (uint8_t) std::min(255, mean * 4);
                if (mean < 24) continue;
                if (bx < 16 || by < 16 || bx + 24 > out.width || by + 24 > out.height) { b.border++; continue; }
                const Vector c = m.vectorAt(bx, by);
                int spread = 0;
                for (int dy = -16; dy <= 16; dy += 16)
                    for (int dx = -16; dx <= 16; dx += 16) {
                        const Vector v = m.vectorAt(bx + dx, by + dy);
                        spread = std::max(spread, std::max(std::abs(v.x - c.x), std::abs(v.y - c.y)));
                    }
                (spread > 8 ? b.edge : b.flat)++;   // half pixels: 8 = 4 pixels
            }
        return b;
    }

    void dump(const std::string &name, const uint8_t *p, int w, int h, int stride) {
        if (FILE *f = fopen(name.c_str(), "wb")) {
            fprintf(f, "P5\n%d %d\n255\n", w, h);
            for (int y = 0; y < h; y++) fwrite(p + (size_t) y * stride, 1, (size_t) w, f);
            fclose(f);
        }
    }
}

int main(int argc, char **argv) {
    if (argc < 5) return 2;
    const int w = atoi(argv[1]), h = atoi(argv[2]);
    const Effort e = effortOf((Quality) atoi(argv[4]));
    FILE *f = fopen(argv[3], "rb");
    PairMotion in;
    Pyramid pa, pb;
    Buffer a, b, truth, v7, blend, worst[3];
    bool ok = f && in.resize(w, h) && pa.resize(w, h) && pb.resize(w, h) && a.resize(w, h) && b.resize(w, h)
              && truth.resize(w, h) && v7.resize(w, h) && blend.resize(w, h);
    for (Buffer &o: worst) ok = ok && o.resize(w, h);
    if (!ok || !readFrame(f, a.image())) return 2;
    pa.build(a.image().p[0]);
    std::vector<uint8_t> err((size_t) w * h), worstErr;
    double psnr[3] = {}, ssim[3] = {}, gridV[3] = {}, gridH[3] = {};
    int torn[3] = {}, n = 0, cuts = 0, refused = 0, worstCount = -1, worstIndex = -1;
    Broken total[3];
    std::vector<int> perPicture;
    while (readFrame(f, truth.image()) && readFrame(f, b.image())) {
        pb.build(b.image().p[0]);
        cuts += !in.analyse(a.image(), pa, b.image(), pb, e);
        for (int i = 0; i < 3; i++)
            for (int y = 0; y < a.image().p[i].height; y++)
                for (int x = 0; x < a.image().p[i].width; x++)
                    blend.image().p[i].row(y)[x] = (uint8_t) ((a.image().p[i].row(y)[x] + b.image().p[i].row(y)[x] + 1) / 2);
        if (!in.render(a.image(), b.image(), 0.5, v7.image())) { refused++; v7.copyFrom(blend.image()); }
        const Plane &t = truth.image().p[0];
        const double tv = gridRatio(t, true), th = gridRatio(t, false);
        const Plane *outs[3] = {&a.image().p[0], &blend.image().p[0], &v7.image().p[0]};
        for (int m = 0; m < 3; m++) {
            psnr[m] += psnrOf(*outs[m], t);
            ssim[m] += ssimOf(*outs[m], t);
            gridV[m] += gridRatio(*outs[m], true) - tv;
            gridH[m] += gridRatio(*outs[m], false) - th;
            torn[m] += tornRows(*outs[m], t);
            const Broken br = broken(*outs[m], t, in, m == 2 ? &err : nullptr);
            total[m].edge += br.edge; total[m].flat += br.flat; total[m].border += br.border; total[m].blocks += br.blocks;
            if (m == 2) {
                const int count = br.edge + br.flat + br.border;
                perPicture.push_back(count);
                if (count > worstCount) {
                    worstCount = count; worstIndex = n;
                    worst[0].copyFrom(truth.image()); worst[1].copyFrom(v7.image()); worst[2].copyFrom(blend.image());
                    worstErr = err;
                }
            }
        }
        std::swap(a, b);
        std::swap(pa, pb);
        n++;
    }
    if (n == 0) return 2;
    std::sort(perPicture.begin(), perPicture.end());
    printf("%d pictures rebuilt, %d cuts, %d refused (shown as blend)\n", n, cuts, refused);
    const char *names[] = {"repeat", "blend", "V7 motion"};
    for (int m = 0; m < 3; m++) {
        const Broken &t = total[m];
        const double share = 100.0 / t.blocks;
        printf("  %-9s PSNR %5.2f  SSIM %.4f  grid+ cols %+.3f rows %+.3f  torn rows %d  broken blocks %.2f %% "
               "(edge %.2f, flat %.2f, border %.2f)\n", names[m], psnr[m] / n, ssim[m] / n, gridV[m] / n, gridH[m] / n,
               torn[m], share * (t.edge + t.flat + t.border), share * t.edge, share * t.flat, share * t.border);
    }
    printf("  V7 broken blocks per picture: median %d, p90 %d, max %d (picture %d)\n", perPicture[perPicture.size() / 2],
           perPicture[perPicture.size() * 9 / 10], perPicture.back(), worstIndex);
    if (argc > 5) {
        const std::string p = argv[5];
        dump(p + "-truth.pgm", worst[0].image().p[0].row(0), w, h, (int) (worst[0].image().p[0].row(1) - worst[0].image().p[0].row(0)));
        dump(p + "-v7.pgm", worst[1].image().p[0].row(0), w, h, (int) (worst[1].image().p[0].row(1) - worst[1].image().p[0].row(0)));
        dump(p + "-blend.pgm", worst[2].image().p[0].row(0), w, h, (int) (worst[2].image().p[0].row(1) - worst[2].image().p[0].row(0)));
        dump(p + "-err.pgm", worstErr.data(), w, h, w);
    }
}
