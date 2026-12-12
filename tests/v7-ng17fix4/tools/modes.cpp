// NG17-FIX4 audit: Settings > Video > Picture modes on identical source frames, with the player's own filter code
// (src/player/enhance/filters.cpp, presets.h). Same order as VideoSession::filter(): denoise (temporal), then
// deband + sharpen. Writes the processed luma and prints what changed and what it cost (one thread, PC).
//   modes <name> <w> <h> <in.yuv> <frames> <outdir>
#include "player/enhance/filters.h"
#include "player/enhance/presets.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
using namespace enhance;
struct Buf { std::vector<uint8_t> d; Image im; };
static void make(Buf &b, int w, int h) {
    const int cw = (w + 1) / 2, ch = (h + 1) / 2;
    b.d.assign((size_t) w * h + 2 * (size_t) cw * ch, 0);
    b.im.p[0] = {b.d.data(), w, w, h};
    b.im.p[1] = {b.d.data() + (size_t) w * h, cw, cw, ch};
    b.im.p[2] = {b.d.data() + (size_t) w * h + (size_t) cw * ch, cw, cw, ch};
}
int main(int argc, char **argv) {
    if (argc < 7) return 2;
    const std::string name = argv[1]; const int w = atoi(argv[2]), h = atoi(argv[3]); const int frames = atoi(argv[5]);
    const std::string out = argv[6];
    FILE *in = fopen(argv[4], "rb"); if (!in) return 1;
    std::vector<Buf> src(frames);
    for (int i = 0; i < frames; i++) { make(src[i], w, h); if (fread(src[i].d.data(), 1, src[i].d.size(), in) != src[i].d.size()) return 1; }
    const char *names[] = {"original", "cinema", "cleantv", "crisp", "sports", "deband", "denoise", "sharp10", "sharp26"};
    for (int m = 1; m < 9; m++) {
        FilterSettings f;
        if (m < PICTURES) f = make((Picture) m, Smooth::Off).filters;
        else if (m == 5) f.deband = true;
        else if (m == 6) f.denoise = true;
        else f.sharpen = m == 7 ? 10 : 26;
        if (getenv("PARTS") && m < PICTURES) continue;
        Buf prev, res; make(prev, w, h); make(res, w, h);
        FILE *o = fopen((out + "/" + name + "-" + names[m] + ".y").c_str(), "wb");
        double msDen = 0, msDet = 0; long changed = 0, big = 0, sumAbs = 0, maxAbs = 0; double gIn = 0, gOut = 0;
        long staticPx = 0; double tIn = 0, tOut = 0; std::vector<uint8_t> lastOut;
        for (int i = 0; i < frames; i++) {
            Image from = src[i].im;
            auto t0 = std::chrono::steady_clock::now();
            if (f.denoise) {
                for (int c = 0; c < 3; c++) {
                    if (i == 0) copyPlane(src[i].im.p[c], prev.im.p[c], 0, src[i].im.p[c].height);
                    else denoiseRows(src[i].im.p[c], prev.im.p[c], prev.im.p[c], 0, src[i].im.p[c].height);
                }
                from = prev.im;
            }
            auto t1 = std::chrono::steady_clock::now();
            for (int c = 0; c < 3; c++) detailRows(from.p[c], res.im.p[c], c != 0, f.deband, f.sharpen, 0, from.p[c].height);
            auto t2 = std::chrono::steady_clock::now();
            msDen += std::chrono::duration<double, std::milli>(t1 - t0).count();
            msDet += std::chrono::duration<double, std::milli>(t2 - t1).count();
            fwrite(res.d.data(), 1, (size_t) w * h, o);
            const uint8_t *a = src[i].d.data(), *b = res.d.data();
            for (int y = 1; y < h - 1; y++) for (int x = 1; x < w - 1; x++) {
                const size_t k = (size_t) y * w + x; const int d = std::abs(a[k] - b[k]);
                changed += d > 0; big += d >= 3; sumAbs += d; if (d > maxAbs) maxAbs = d;
                gIn += std::abs(a[k + 1] - a[k]) + std::abs(a[k + w] - a[k]);
                gOut += std::abs(b[k + 1] - b[k]) + std::abs(b[k + w] - b[k]);
            }
            if (i > 0) {   // temporal noise where the source hardly changes (|diff| <= 3): denoise's target
                const uint8_t *pa = src[i - 1].d.data();
                for (size_t k = 0; k < (size_t) w * h; k += 3) if (std::abs(a[k] - pa[k]) <= 3) {
                    staticPx++; tIn += std::abs(a[k] - pa[k]); tOut += std::abs(b[k] - lastOut[k]);
                }
            }
            lastOut.assign(b, b + (size_t) w * h);
        }
        fclose(o);
        const double px = (double) (w - 2) * (h - 2) * frames;
        printf("%-10s %-8s changed %5.1f %%  >=3 levels %5.2f %%  mean %.3f  max %3ld  edge energy %+5.1f %%  still-area "
               "frame-to-frame %.3f -> %.3f  ms/frame denoise %.2f detail %.2f\n", name.c_str(), names[m], 100 * changed / px,
               100 * big / px, sumAbs / px, maxAbs, 100 * (gOut / gIn - 1), staticPx ? tIn / staticPx : 0,
               staticPx ? tOut / staticPx : 0, msDen / frames, msDet / frames);
    }
}
