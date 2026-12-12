// NG20-FIX1: the numbers colour.cl works with (colour_layout.h): mpv 0.34.1's colour mapping for one source
// description, as tables and constants. Header-only, no mpv, no FFmpeg: the host tests drive it.
#ifndef PS4IPTV_PLAYER_COLOUR_TABLES_H
#define PS4IPTV_PLAYER_COLOUR_TABLES_H

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "colour_layout.h"

namespace colourmap {

    enum class Trc { Bt1886, Srgb, Linear, Gamma22, Gamma28, Hlg, Pq };

    struct Source {
        int depth = 8;              // 8 ... 16
        bool fullRange = false;
        double kr = 0.2126, kb = 0.0722;   // the matrix's luma coefficients
        double prim[8] = {0.64, 0.33, 0.30, 0.60, 0.15, 0.06, 0.3127, 0.3290};   // R, G, B, white (CIE xy)
        Trc trc = Trc::Bt1886;
        double peak = 0;            // HDR: the signal's peak / 203 nit (mpv's sig-peak); <= 0: PQ 10000, HLG 1000 nit
    };

    struct Tables {
        std::vector<float> data;    // CL_FLOATS
        uint32_t flags = 0;         // CL_DEEP | CL_HDR | CL_HLG | CL_DITHER
        double peak = 0;            // what the HDR tone mapping used (x 203 nit)
    };

    namespace detail {
        using M3 = double[3][3];

        inline void mul(const M3 a, const M3 b, M3 r) {
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) {
                    r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
                }
            }
        }

        inline bool inv(const M3 m, M3 r) {
            const double d = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
                             - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                             + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            if (std::fabs(d) < 1e-12) {
                return false;
            }
            r[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / d;
            r[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / d;
            r[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / d;
            r[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / d;
            r[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / d;
            r[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / d;
            r[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / d;
            r[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / d;
            r[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / d;
            return true;
        }

        // RGB -> XYZ of a set of primaries (mpv's mp_get_rgb2xyz_matrix)
        inline bool rgb2xyz(const double xy[8], M3 m) {
            M3 p, pi;
            for (int i = 0; i < 3; i++) {
                const double x = xy[2 * i], y = xy[2 * i + 1];
                if (y <= 0) {
                    return false;
                }
                p[0][i] = x / y;
                p[1][i] = 1;
                p[2][i] = (1 - x - y) / y;
            }
            if (!inv(p, pi) || xy[7] <= 0) {
                return false;
            }
            const double w[3] = {xy[6] / xy[7], 1, (1 - xy[6] - xy[7]) / xy[7]};
            for (int i = 0; i < 3; i++) {
                const double s = pi[i][0] * w[0] + pi[i][1] * w[1] + pi[i][2] * w[2];
                for (int j = 0; j < 3; j++) {
                    m[j][i] = p[j][i] * s;
                }
            }
            return true;
        }

        // Bradford adaptation of an RGB -> XYZ matrix from one white to another (mpv's mp_apply_chromatic_adaptation)
        inline void adapt(const double ws[2], const double wd[2], M3 m) {
            const M3 b = {{0.8951, 0.2664, -0.1614}, {-0.7502, 1.7135, 0.0367}, {0.0389, -0.0685, 1.0296}};
            M3 bi, d = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}}, t1, t2, out;
            inv(b, bi);
            const double xs[3] = {ws[0] / ws[1], 1, (1 - ws[0] - ws[1]) / ws[1]};
            const double xd[3] = {wd[0] / wd[1], 1, (1 - wd[0] - wd[1]) / wd[1]};
            for (int i = 0; i < 3; i++) {
                const double cs = b[i][0] * xs[0] + b[i][1] * xs[1] + b[i][2] * xs[2];
                const double cd = b[i][0] * xd[0] + b[i][1] * xd[1] + b[i][2] * xd[2];
                d[i][i] = cd / cs;
            }
            mul(d, b, t1);
            mul(bi, t1, t2);
            mul(t2, m, out);
            std::memcpy(m, out, sizeof(out));
        }
    }

    // SMPTE ST 2084: signal -> nit / 10000, and back
    inline double pqEotf(double v) {
        const double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128, c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32,
                     c3 = 2392.0 / 4096 * 32;
        const double e = std::pow(v < 0 ? 0 : v > 1 ? 1 : v, 1 / m2);
        const double n = e - c1 > 0 ? e - c1 : 0;
        return std::pow(n / (c2 - c3 * e), 1 / m1);
    }

    inline double pqOetf(double l) {
        const double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128, c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32,
                     c3 = 2392.0 / 4096 * 32;
        const double p = std::pow(l < 0 ? 0 : l, m1);
        return std::pow((c1 + c2 * p) / (1 + c3 * p), m2);
    }

    // the source signal (one channel) -> linear light (x 203 nit for PQ; HLG: scene light / 3.17955, before the OOTF)
    inline double linearize(Trc trc, double v) {
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        switch (trc) {
            case Trc::Srgb: return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
            case Trc::Linear: return v;
            case Trc::Gamma22: return std::pow(v, 2.2);
            case Trc::Gamma28: return std::pow(v, 2.8);
            case Trc::Hlg: {
                const double a = 0.17883277, b = 0.28466892, c = 0.55991073;
                return (v <= 0.5 ? 4.0 * v * v : std::exp((v - c) / a) + b) / 3.17955;
            }
            case Trc::Pq: return pqEotf(v) * (10000.0 / 203.0);
            default: return std::pow(v, 2.4);
        }
    }

    // linear light -> the output signal: mpv 0.34.1 pass_colormanage() keeps the source's curve, except linear light
    // and HDR, shown with gamma 2.2
    inline double delinearize(Trc trc, double l) {
        l = l < 0 ? 0 : l > 1 ? 1 : l;
        switch (trc) {
            case Trc::Srgb: return l <= 0.0031308 ? l * 12.92 : 1.055 * std::pow(l, 1 / 2.4) - 0.055;
            case Trc::Gamma28: return std::pow(l, 1 / 2.8);
            case Trc::Bt1886: return std::pow(l, 1 / 2.4);
            default: return std::pow(l, 1 / 2.2);   // gamma 2.2, linear, HLG, PQ
        }
    }

    // mpv 0.34.1 pass_tone_map(), BT.2390 with sig_avg 0.25 (no peak detection): one channel, linear (x 203 nit)
    inline double bt2390(double x, double peak) {
        const double sig = x < peak ? x : peak;
        const double pqpeak = pqOetf(peak / (10000.0 / 203.0));
        const double scale = 1.0 / pqpeak;
        double s = pqOetf(sig / (10000.0 / 203.0)) * scale;
        const double maxlum = pqOetf(1.0 / (10000.0 / 203.0)) * scale;   // mpv's 0.580690 * scale
        const double ks = 1.5 * maxlum - 0.5;
        if (s >= ks) {
            const double tb = (s - ks) / (1.0 - ks), tb2 = tb * tb, tb3 = tb2 * tb;
            s = (2 * tb3 - 3 * tb2 + 1) * ks + (tb3 - 2 * tb2 + tb) * (1 - ks) + (-2 * tb3 + 3 * tb2) * maxlum;
        }
        return pqEotf(s * pqpeak) * (10000.0 / 203.0);
    }

    // mpv's desaturation coefficient for the tone mapped largest channel
    inline double desaturation(double t) {
        const double k = (t - 0.18 > 1e-6 ? t - 0.18 : 1e-6) / (t > 1 ? t : 1);
        return 0.75 * std::pow(k, 1.5);
    }

    // the value a log-indexed entry stands for: the middle of its bucket
    inline double logValue(int i) {
        uint32_t u = ((uint32_t) (i + ((127 + CL_LOG_MIN) << CL_LOG_MANT)) << (23 - CL_LOG_MANT))
                     | (1u << (22 - CL_LOG_MANT));
        float f;
        std::memcpy(&f, &u, sizeof(f));
        return f;
    }

    inline bool hdr(Trc t) { return t == Trc::Pq || t == Trc::Hlg; }

    // false: a description these tables cannot hold (error says why)
    inline bool build(const Source &s, Tables &out, std::string &error) {
        static const double BT709[8] = {0.64, 0.33, 0.30, 0.60, 0.15, 0.06, 0.3127, 0.3290};
        if (s.depth < 8 || s.depth > 16 || s.kr <= 0 || s.kb <= 0 || s.kr + s.kb >= 1) {
            error = "unusual depth or matrix";
            return false;
        }
        detail::M3 src, dst, dsti, cms;
        if (!detail::rgb2xyz(s.prim, src) || !detail::rgb2xyz(BT709, dst) || !detail::inv(dst, dsti)) {
            error = "unusual primaries";
            return false;
        }
        if (std::fabs(s.prim[6] - BT709[6]) > 1e-4 || std::fabs(s.prim[7] - BT709[7]) > 1e-4) {
            detail::adapt(s.prim + 6, BT709 + 6, src);
        }
        detail::mul(dsti, src, cms);
        out.data.assign(CL_FLOATS, 0.0f);
        float *t = out.data.data();
        out.flags = (s.depth > 8 ? CL_DEEP | CL_DITHER : 0u) | (hdr(s.trc) ? CL_HDR : 0u)
                    | (s.trc == Trc::Hlg ? CL_HLG : 0u);
        double peak = s.peak > 0 ? s.peak : s.trc == Trc::Pq ? 10000.0 / 203.0 : 1000.0 / 203.0;
        if (peak < 1.0) {
            peak = 1.0;
        }
        out.peak = hdr(s.trc) ? peak : 0;

        const double sc = (double) (1 << (s.depth - 8));
        if (s.fullRange) {
            const double mx = (double) ((1 << s.depth) - 1);
            t[CL_YSCALE] = (float) (1 / mx);
            t[CL_YOFF] = 0;
            t[CL_CSCALE] = (float) (1 / mx);
            t[CL_COFF] = (float) (-(double) (1 << (s.depth - 1)) / mx);
        } else {
            t[CL_YSCALE] = (float) (1 / (219 * sc));
            t[CL_YOFF] = (float) (-16.0 / 219.0);
            t[CL_CSCALE] = (float) (1 / (224 * sc));
            t[CL_COFF] = (float) (-128.0 / 224.0);
        }
        const double kr = s.kr, kb = s.kb, kg = 1 - kr - kb;
        t[CL_RCR] = (float) (2 * (1 - kr));
        t[CL_GCB] = (float) (-2 * (1 - kb) * kb / kg);
        t[CL_GCR] = (float) (-2 * (1 - kr) * kr / kg);
        t[CL_BCB] = (float) (2 * (1 - kb));
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++) {
                t[CL_CMS + 3 * i + j] = (float) cms[i][j];
            }
            t[CL_SRC_LUMA + i] = (float) src[1][i];
            t[CL_DST_LUMA + i] = (float) dst[1][i];
        }
        t[CL_PEAK] = (float) peak;
        const double r7 = 0.2126, b7 = 0.0722, g7 = 1 - r7 - b7;
        t[CL_OY] = (float) r7;
        t[CL_OY + 1] = (float) g7;
        t[CL_OY + 2] = (float) b7;
        t[CL_OCB] = (float) (-r7 / (2 * (1 - b7)));
        t[CL_OCB + 1] = (float) (-g7 / (2 * (1 - b7)));
        t[CL_OCB + 2] = 0.5f;
        t[CL_OCR] = 0.5f;
        t[CL_OCR + 1] = (float) (-g7 / (2 * (1 - r7)));
        t[CL_OCR + 2] = (float) (-b7 / (2 * (1 - r7)));
        t[CL_OUT_YSCALE] = 219.0f;
        t[CL_OUT_YOFF] = 16.0f;
        t[CL_OUT_CSCALE] = 224.0f;
        t[CL_OUT_COFF] = 128.0f;

        for (int i = 0; i <= CL_LIN_N; i++) {
            t[CL_LIN_AT + i] = (float) linearize(s.trc, (double) i / CL_LIN_N);
        }
        for (int i = 1; i <= (CL_DELIN_OCT << CL_LOG_MANT); i++) {
            t[CL_DELIN_AT + i] = (float) delinearize(s.trc, logValue(i));
        }
        if (hdr(s.trc)) {
            for (int i = 1; i <= (CL_TONE_OCT << CL_LOG_MANT); i++) {
                const double tm = bt2390(logValue(i), peak);
                t[CL_TONE_AT + 2 * i] = (float) tm;
                t[CL_TONE_AT + 2 * i + 1] = (float) desaturation(tm);
            }
        }
        if (s.trc == Trc::Hlg) {
            for (int i = 1; i <= (CL_OOTF_OCT << CL_LOG_MANT); i++) {
                t[CL_OOTF_AT + i] = (float) (1.000749 * std::pow(logValue(i), 0.2));
            }
        }
        return true;
    }

    // mpv 0.34.1's names (video/csputils.c, as video-params gives them) -> a Source. false: a description these tables
    // do not cover (error says which part): the plan then keeps NG20's fallbacks
    inline bool describe(const std::string &matrix, const std::string &levels, const std::string &primaries,
                         const std::string &gamma, double peak, int depth, Source &s, std::string &error) {
        s = Source();
        s.depth = depth;
        s.fullRange = levels == "full";
        if (matrix == "bt.709" || matrix == "auto" || matrix.empty()) {
            s.kr = 0.2126;
            s.kb = 0.0722;
        } else if (matrix == "bt.601") {
            s.kr = 0.299;
            s.kb = 0.114;
        } else if (matrix == "smpte-240m") {
            s.kr = 0.212;
            s.kb = 0.087;
        } else if (matrix == "bt.2020-ncl" || matrix == "bt.2020-cl") {   // constant luminance read as the other
            s.kr = 0.2627;
            s.kb = 0.0593;
        } else {
            error = "matrix " + matrix;
            return false;
        }
        struct Named { const char *name; double xy[8]; };
        static const Named PRIMARIES[] = {
            {"bt.709", {0.640, 0.330, 0.300, 0.600, 0.150, 0.060, 0.3127, 0.3290}},
            {"bt.601-525", {0.630, 0.340, 0.310, 0.595, 0.155, 0.070, 0.3127, 0.3290}},
            {"bt.601-625", {0.640, 0.330, 0.290, 0.600, 0.150, 0.060, 0.3127, 0.3290}},
            {"bt.2020", {0.708, 0.292, 0.170, 0.797, 0.131, 0.046, 0.3127, 0.3290}},
            {"bt.470m", {0.670, 0.330, 0.210, 0.710, 0.140, 0.080, 0.310, 0.316}},
            {"dci-p3", {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.314, 0.351}},
            {"display-p3", {0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.3127, 0.3290}},
        };
        const std::string prim = primaries == "auto" || primaries.empty() ? "bt.709" : primaries;
        bool found = false;
        for (const Named &n: PRIMARIES) {
            if (prim == n.name) {
                std::memcpy(s.prim, n.xy, sizeof(s.prim));
                found = true;
            }
        }
        if (!found) {
            error = "primaries " + primaries;
            return false;
        }
        if (gamma == "bt.1886" || gamma == "auto" || gamma.empty()) {
            s.trc = Trc::Bt1886;
        } else if (gamma == "srgb") {
            s.trc = Trc::Srgb;
        } else if (gamma == "linear") {
            s.trc = Trc::Linear;
        } else if (gamma == "gamma2.2") {
            s.trc = Trc::Gamma22;
        } else if (gamma == "gamma2.8") {
            s.trc = Trc::Gamma28;
        } else if (gamma == "hlg") {
            s.trc = Trc::Hlg;
        } else if (gamma == "pq") {
            s.trc = Trc::Pq;
        } else {
            error = "transfer " + gamma;
            return false;
        }
        s.peak = hdr(s.trc) && peak > 1.0001 ? peak : 0;
        return true;
    }
}

#endif // PS4IPTV_PLAYER_COLOUR_TABLES_H
