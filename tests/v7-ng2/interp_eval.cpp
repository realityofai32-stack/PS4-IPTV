// Quality of the motion interpolation on real footage (PC tool, not a PS4 measurement).
//   interp_eval <w> <h> <frames.yuv> <threads> [dumpPrefix dumpIndex]
// frames.yuv: yuv420p pictures 0 1 2 3 ...; every odd one is left out, rebuilt from its neighbours and compared.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "../../src/player/enhance/motion.h"
using namespace enhance;

static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}

static double mse(const Plane &a, const Plane &b) {
    double s = 0;
    for (int y = 0; y < a.height; y++)
        for (int x = 0; x < a.width; x++) { double d = a.row(y)[x] - b.row(y)[x]; s += d * d; }
    return s / a.width / a.height;
}

static double ssim(const Plane &a, const Plane &b) {   // 8x8 windows, step 4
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

static void dump(const std::string &name, const Plane &p) {
    if (FILE *f = fopen(name.c_str(), "wb")) {
        fprintf(f, "P5\n%d %d\n255\n", p.width, p.height);
        for (int y = 0; y < p.height; y++) fwrite(p.row(y), 1, (size_t) p.width, f);
        fclose(f);
    }
}

int main(int argc, char **argv) {
    if (argc < 5) return 2;
    int w = atoi(argv[1]), h = atoi(argv[2]);
    FILE *f = fopen(argv[3], "rb");
    Workers workers(atoi(argv[4]));
    Interpolator in;
    Buffer a, b, truth, out[4];
    bool ok = f && in.resize(w, h) && a.resize(w, h) && b.resize(w, h) && truth.resize(w, h);
    for (Buffer &o: out) ok = ok && o.resize(w, h);
    if (!ok || !readFrame(f, a.image())) return 2;
    in.push(a.image(), workers);
    double psnr[4] = {}, ss[4] = {}, worst[4] = {99, 99, 99, 99}, searchMs = 0, renderMs[2] = {};
    int n = 0, cuts = 0, refused[2] = {}, rendered[2] = {}, index = 0;
    auto now = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    while (readFrame(f, truth.image()) && readFrame(f, b.image())) {
        double t0 = now();
        in.push(b.image(), workers);
        bool scene = in.analyse(workers);
        searchMs += now() - t0;
        cuts += !scene;
        out[0].copyFrom(a.image());
        for (int i = 0; i < 3; i++)
            for (int y = 0; y < a.image().p[i].height; y++)
                for (int x = 0; x < a.image().p[i].width; x++)
                    out[1].image().p[i].row(y)[x] = (uint8_t) ((a.image().p[i].row(y)[x] + b.image().p[i].row(y)[x] + 1) / 2);
        for (int q = 0; q < 2; q++) {
            t0 = now();
            bool made = in.render(a.image(), b.image(), 0.5, q ? Quality::Full : Quality::Light, out[2 + q].image(), workers);
            renderMs[q] += now() - t0;
            if (made) rendered[q]++; else { refused[q]++; out[2 + q].copyFrom(a.image()); }
        }
        for (int m = 0; m < 4; m++) {
            double e = mse(out[m].image().p[0], truth.image().p[0]), p = e > 0 ? 10 * std::log10(65025 / e) : 60;
            p = std::min(p, 60.0);
            psnr[m] += p; worst[m] = std::min(worst[m], p); ss[m] += ssim(out[m].image().p[0], truth.image().p[0]);
        }
        if (argc > 6 && index == atoi(argv[6])) {
            dump(std::string(argv[5]) + "-truth.pgm", truth.image().p[0]);
            dump(std::string(argv[5]) + "-blend.pgm", out[1].image().p[0]);
            dump(std::string(argv[5]) + "-full.pgm", out[3].image().p[0]);
        }
        std::swap(a, b); n++; index++;
    }
    const char *names[] = {"repeat", "blend", "motion light", "motion full"};
    printf("%d pictures rebuilt, %d cuts\n", n, cuts);
    for (int m = 0; m < 4; m++) printf("  %-13s PSNR %.2f dB (worst %.2f)  SSIM %.4f\n", names[m], psnr[m] / n, worst[m], ss[m] / n);
    printf("  generated: light %d (refused %d), full %d (refused %d)\n", rendered[0], refused[0], rendered[1], refused[1]);
    printf("  this PC, %d thread(s): search %.2f ms, render light %.2f ms, full %.2f ms per picture\n", workers.threads(), searchMs / n, renderMs[0] / n, renderMs[1] / n);
}
