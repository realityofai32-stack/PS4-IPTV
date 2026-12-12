// NG7: how much each picture mode changes real pictures (PC tool). Answers "the modes look almost the same" with numbers.
//   picture_eval <w> <h> <frames.yuv> [count] [dump prefix]   (dump: the first picture, original and every mode, PGM)
// Per mode (presets.h): mean absolute change of luma, share of pixels changed by 2 or more levels, the largest change,
// and the sharpness ratio (mean |Laplacian| after / before; 1.00 = unchanged).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "../../src/player/enhance/filters.h"
#include "../../src/player/enhance/presets.h"
using namespace enhance;

static bool readFrame(FILE *f, const Image &img) {
    for (const Plane &p: img.p)
        for (int y = 0; y < p.height; y++)
            if (fread(p.row(y), 1, (size_t) p.width, f) != (size_t) p.width) return false;
    return true;
}

static double lap(const Plane &p) {
    double s = 0;
    for (int y = 1; y + 1 < p.height; y++)
        for (int x = 1; x + 1 < p.width; x++)
            s += std::abs(4 * p.row(y)[x] - p.row(y)[x - 1] - p.row(y)[x + 1] - p.row(y - 1)[x] - p.row(y + 1)[x]);
    return s;
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    const int w = atoi(argv[1]), h = atoi(argv[2]), count = argc > 4 ? atoi(argv[4]) : 30;
    const char *names[] = {"Original", "Cinema", "TV clean-up", "Crisp", "Sports"};
    for (int m = 1; m < PICTURES; m++) {
        FILE *f = fopen(argv[3], "rb");
        Buffer in, prev, den, out;
        if (!f || !in.resize(w, h) || !prev.resize(w, h) || !den.resize(w, h) || !out.resize(w, h)) return 2;
        const FilterSettings fs = make((Picture) m, Smooth::Off).filters;
        double mean = 0, changed = 0, lapIn = 0, lapOut = 0; int most = 0, n = 0; bool first = true;
        while (n < count && readFrame(f, in.image())) {
            const Plane &src = in.image().p[0];
            const Plane *base = &src;
            if (fs.denoise) {
                if (first) prev.copyFrom(in.image());
                denoiseRows(src, prev.image().p[0], den.image().p[0], 0, h);
                base = &den.image().p[0];
            }
            if (fs.deband || fs.sharpen > 0) detailRows(*base, out.image().p[0], false, fs.deband, fs.sharpen, 0, h);
            else copyPlane(*base, out.image().p[0], 0, h);
            copyPlane(out.image().p[0], prev.image().p[0], 0, h);
            const Plane &o = out.image().p[0];
            if (first && argc > 5) {
                for (int k = 0; k < 2; k++) {
                    const Plane &q = k == 0 ? src : o;
                    if (k == 0 && m != 1) continue;
                    if (FILE *d = fopen((std::string(argv[5]) + "-" + std::to_string(k == 0 ? 0 : m) + ".pgm").c_str(), "wb")) {
                        fprintf(d, "P5\n%d %d\n255\n", w, h);
                        for (int y = 0; y < h; y++) fwrite(q.row(y), 1, (size_t) w, d);
                        fclose(d);
                    }
                }
            }
            first = false;
            double s = 0; long c = 0;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) { const int d = std::abs(o.row(y)[x] - src.row(y)[x]); s += d; c += d >= 2; if (d > most) most = d; }
            mean += s / ((double) w * h); changed += (double) c / ((double) w * h);
            lapIn += lap(src); lapOut += lap(o); n++;
        }
        fclose(f);
        printf("  %-12s mean change %.2f levels, %5.1f %% of pixels by 2+, largest %3d, sharpness x%.3f\n", names[m],
               mean / n, 100 * changed / n, most, lapOut / lapIn);
    }
}
