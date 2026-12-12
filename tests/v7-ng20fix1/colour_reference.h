// NG20-FIX1: mpv 0.34.1's colour mapping in double precision, per pixel (the GLSL tests/v7-ng20/shader_oracle dumped
// for each case), with the chroma handled as colour.cl does: each pixel its chroma sample, the output chroma from the
// mean R'G'B' of its four pixels, no dither. Used by colour_check.cpp (real pictures) and the host tests (made ones).
// Compared as the console shows it: BT.709 limited -> R'G'B' 0..255 (mpv's default shader).
#ifndef V7_TESTS_COLOUR_REFERENCE_H
#define V7_TESTS_COLOUR_REFERENCE_H

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "player/colour/colour_tables.h"

namespace colourref {
    using namespace colourmap;

inline int W, H, D;

inline int sample(const uint8_t *f, int plane, int x, int y, int depth) {
    const size_t off = plane == 0 ? 0 : (size_t) W * H + (plane == 2 ? (size_t) (W / 2) * (H / 2) : 0);
    const int stride = plane == 0 ? W : W / 2;
    return depth > 8 ? ((const uint16_t *) f)[off + (size_t) y * stride + x] : f[off + (size_t) y * stride + x];
}

// mpv's GLSL for the case, in double: one picture (8-bit 4:2:0 out)
inline void reference(const Source &s, const Tables &tb, const uint8_t *in, uint8_t *out) {
    const float *t = tb.data.data();
    const bool hdr = colourmap::hdr(s.trc);
    const double peak = tb.peak;
    const double sc = 1 << (s.depth - 8);
    for (int cy = 0; cy < H / 2; cy++) {
        for (int cx = 0; cx < W / 2; cx++) {
            const double Cb = (sample(in, 1, cx, cy, s.depth) - 128 * sc) / (224 * sc);
            const double Cr = (sample(in, 2, cx, cy, s.depth) - 128 * sc) / (224 * sc);
            double acc[3] = {0, 0, 0};
            for (int k = 0; k < 4; k++) {
                const int x = 2 * cx + (k & 1), y = 2 * cy + (k >> 1);
                const double Y = (sample(in, 0, x, y, s.depth) - 16 * sc) / (219 * sc);
                double l[3] = {linearize(s.trc, Y + t[CL_RCR] * Cr),
                               linearize(s.trc, Y + t[CL_GCB] * Cb + t[CL_GCR] * Cr),
                               linearize(s.trc, Y + t[CL_BCB] * Cb)}, o[3];
                if (s.trc == Trc::Hlg) {
                    const double luma = t[CL_SRC_LUMA] * l[0] + t[CL_SRC_LUMA + 1] * l[1] + t[CL_SRC_LUMA + 2] * l[2];
                    const double f = 1.000749 * std::pow(luma, 0.2);
                    for (double &v: l) v *= f;
                }
                if (hdr) {
                    int idx = 0;
                    if (l[1] > l[idx]) idx = 1;
                    if (l[2] > l[idx]) idx = 2;
                    double sig[3];
                    for (int i = 0; i < 3; i++) sig[i] = bt2390(l[i], peak);
                    const double orig = l[idx] < peak ? l[idx] : peak;
                    const double coeff = desaturation(sig[idx]);
                    for (int i = 0; i < 3; i++) {
                        const double lin = orig > 0 ? l[i] * (sig[idx] / orig) : 0;
                        l[i] = lin + (sig[i] - lin) * coeff;
                    }
                }
                for (int i = 0; i < 3; i++)
                    o[i] = t[CL_CMS + 3 * i] * l[0] + t[CL_CMS + 3 * i + 1] * l[1] + t[CL_CMS + 3 * i + 2] * l[2];
                const double cmin = std::fmin(o[0], std::fmin(o[1], o[2]));
                if (cmin < 0) {
                    const double luma = t[CL_DST_LUMA] * o[0] + t[CL_DST_LUMA + 1] * o[1] + t[CL_DST_LUMA + 2] * o[2];
                    const double kk = cmin / (cmin - luma);
                    for (double &v: o) v += (luma - v) * kk;
                }
                const double cmax = std::fmax(o[0], std::fmax(o[1], o[2]));
                if (cmax > 1) for (double &v: o) v /= cmax;
                for (int i = 0; i < 3; i++) {
                    o[i] = delinearize(s.trc, o[i]);
                    acc[i] += o[i];
                }
                const long q = std::lrint((0.2126 * o[0] + 0.7152 * o[1] + 0.0722 * o[2]) * 219 + 16);
                out[(size_t) y * W + x] = (uint8_t) (q < 0 ? 0 : q > 255 ? 255 : q);
            }
            for (double &v: acc) v /= 4;
            const double u = t[CL_OCB] * acc[0] + t[CL_OCB + 1] * acc[1] + t[CL_OCB + 2] * acc[2];
            const double v = t[CL_OCR] * acc[0] + t[CL_OCR + 1] * acc[1] + t[CL_OCR + 2] * acc[2];
            const long qu = std::lrint(u * 224 + 128), qv = std::lrint(v * 224 + 128);
            out[(size_t) W * H + (size_t) cy * (W / 2) + cx] = (uint8_t) (qu < 0 ? 0 : qu > 255 ? 255 : qu);
            out[(size_t) W * H * 5 / 4 + (size_t) cy * (W / 2) + cx] = (uint8_t) (qv < 0 ? 0 : qv > 255 ? 255 : qv);
        }
    }
}

inline void shown(const uint8_t *f, int x, int y, double rgb[3]) {
    const double Y = (sample(f, 0, x, y, 8) - 16) / 219.0, Cb = (sample(f, 1, x / 2, y / 2, 8) - 128) / 224.0,
                 Cr = (sample(f, 2, x / 2, y / 2, 8) - 128) / 224.0;
    rgb[0] = Y + 1.5748 * Cr;
    rgb[1] = Y - 0.187324 * Cb - 0.468124 * Cr;
    rgb[2] = Y + 1.8556 * Cb;
    for (int i = 0; i < 3; i++) rgb[i] = 255 * (rgb[i] < 0 ? 0 : rgb[i] > 1 ? 1 : rgb[i]);
}

struct Err {
    double se = 0, mx = 0;
    long n = 0;
    std::vector<long> hist = std::vector<long>(4096, 0);

    void add(const uint8_t *ref, const uint8_t *o) {
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                double a[3], b[3];
                shown(ref, x, y, a);
                shown(o, x, y, b);
                for (int i = 0; i < 3; i++) {
                    const double d = std::fabs(a[i] - b[i]);
                    se += d * d;
                    mx = std::fmax(mx, d);
                    const int h = (int) (d * 10);
                    hist[h > 4095 ? 4095 : h]++;
                    n++;
                }
            }
        }
    }

    double psnr() const { return se == 0 ? 99 : 10 * std::log10(255.0 * 255.0 / (se / n)); }

    double p999() const {
        long c = 0;
        for (int i = 0; i < 4096; i++) {
            c += hist[i];
            if (c >= n * 0.999) return i / 10.0;
        }
        return 409.5;
    }

    void print(const char *name) const {
        printf("  %-24s PSNR %6.2f dB  p99.9 %6.1f  max %6.1f (8-bit levels)\n", name, psnr(), p999(), mx);
    }
};

}

#endif // V7_TESTS_COLOUR_REFERENCE_H
