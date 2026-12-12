// NG17 evaluation footage (not product code): effects added to real high-frame-rate footage, per source frame, so the
// true in-between frames stay exact (frame index = time). Raw 8-bit 4:2:0 in and out; "-" = stdin / stdout.
//   synth <in.yuv> <w> <h> <out.yuv> <effects> [seed]
// Sizes and speeds are for 1920 pixels across and scale with the width.
// effects: comma list of
//   rain     ~2400 streaks in 3 depth layers, 25..95 px per 50p frame, motion blurred (exposure 0.5 frame), wind
//   neon     4 coloured soft lights; 2 flicker (random on/off every 1..4 frames), 1 pulses, 1 sweeps across
//   dark     picture scaled to a night scene (Y 16..~70) plus fresh sensor grain each frame
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static uint32_t rng(uint32_t &s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
static double unit(uint32_t &s) { return (rng(s) & 0xffffff) / 16777216.0; }

int main(int argc, char **argv) {
    if (argc < 6) { fprintf(stderr, "usage: synth in w h out effects [seed]\n"); return 2; }
    const int w = atoi(argv[2]), h = atoi(argv[3]);
    const std::string fx = argv[5];
    const uint32_t seed0 = argc > 6 ? (uint32_t) atoi(argv[6]) : 1234u;
    const bool rain = fx.find("rain") != std::string::npos, neon = fx.find("neon") != std::string::npos,
               dark = fx.find("dark") != std::string::npos;
    FILE *in = std::string(argv[1]) == "-" ? stdin : fopen(argv[1], "rb");
    FILE *out = std::string(argv[4]) == "-" ? stdout : fopen(argv[4], "wb");
    const double scale = w / 1920.0;
    if (!in || !out) return 1;
    const int cw = (w + 1) / 2, ch = (h + 1) / 2;
    std::vector<uint8_t> f((size_t) w * h + 2 * (size_t) cw * ch);
    uint8_t *Y = f.data(), *U = Y + (size_t) w * h, *V = U + (size_t) cw * ch;
    struct Drop { double x, y, vx, vy, len, a; };
    std::vector<Drop> drops;
    uint32_t s = seed0;
    if (rain) {
        const int count = (int) std::lround(2400 * scale * scale);
        for (int i = 0; i < count; i++) {
            const int layer = i % 3;   // 0 far (slow, faint, short) .. 2 near (fast, bright, long)
            Drop d;
            d.x = unit(s) * (w + 200 * scale) - 100 * scale;
            d.y = unit(s) * h;
            d.vy = ((25 + 25 * layer) + unit(s) * 20) * scale;
            d.vx = d.vy * (0.12 + 0.05 * unit(s));
            d.len = 0.5 * d.vy;   // exposure: half a frame
            d.a = 0.30 + 0.2 * layer + 0.1 * unit(s);
            drops.push_back(d);
        }
    }
    std::vector<float> acc((size_t) w * h);
    // neon lights: centre, radius, colour (dY, dU, dV per unit intensity)
    struct Light { double x, y, r, dy, du, dv; };
    const Light lights[4] = {{0.18 * w, 0.30 * h, 0.22 * w, 70, 30, 60},     // magenta
                             {0.80 * w, 0.25 * h, 0.20 * w, 60, 40, -45},    // cyan
                             {0.55 * w, 0.75 * h, 0.25 * w, 55, -35, 50},    // orange/red
                             {0.00, 0.55 * h, 0.15 * w, 75, 25, -30}};       // sweeping blue-white
    bool on[2] = {true, true};
    int hold[2] = {0, 0};
    uint32_t ns = seed0 * 7 + 3;
    for (int t = 0;; t++) {
        if (fread(f.data(), 1, f.size(), in) != f.size()) break;
        if (dark) {
            for (size_t i = 0; i < (size_t) w * h; i++) {
                double v = (Y[i] - 16) / 219.0;
                v = std::pow(std::max(0.0, v), 1.6) * 0.25;
                double g = ((int) (rng(ns) & 15) - 7.5) * 0.5;   // grain +-4 levels, new each frame
                Y[i] = (uint8_t) std::clamp((int) std::lround(16 + v * 219 + g), 0, 255);
            }
            for (size_t i = 0; i < (size_t) cw * ch; i++) {
                U[i] = (uint8_t) std::lround(128 + (U[i] - 128) * 0.35);
                V[i] = (uint8_t) std::lround(128 + (V[i] - 128) * 0.35);
            }
        }
        if (neon) {
            double I[4];
            for (int k = 0; k < 2; k++) {
                if (--hold[k] <= 0) { on[k] = unit(ns) < 0.6; hold[k] = 1 + (int) (rng(ns) % 4); }
                I[k] = on[k] ? 1.0 : 0.08;
            }
            I[2] = 0.55 + 0.45 * std::sin(t * 0.9);
            I[3] = 0.9;
            Light sweep = lights[3];
            sweep.x = std::fmod(t * 0.045 * w, 1.3 * w) - 0.15 * w;
            for (int y = 0; y < h; y++) {
                for (int x = 0; x < w; x++) {
                    double dy = 0, du = 0, dv = 0;
                    for (int k = 0; k < 4; k++) {
                        const Light &L = k == 3 ? sweep : lights[k];
                        const double d2 = ((x - L.x) * (x - L.x) + (y - L.y) * (y - L.y)) / (L.r * L.r);
                        if (d2 > 4) continue;
                        const double fall = I[k] * std::exp(-d2 * 1.5);
                        dy += fall * L.dy;
                        if (((x | y) & 1) == 0) { du += fall * L.du; dv += fall * L.dv; }
                    }
                    const size_t i = (size_t) y * w + x;
                    // lit surfaces: brighter in proportion to what is there, plus the light's own glow
                    const double base = Y[i] - 16;
                    Y[i] = (uint8_t) std::clamp((int) std::lround(16 + base * (1 + dy / 90.0) + dy * 0.45), 0, 255);
                    if (((x | y) & 1) == 0) {
                        const size_t c = (size_t) (y / 2) * cw + x / 2;
                        U[c] = (uint8_t) std::clamp((int) std::lround(U[c] + du * 0.6), 0, 255);
                        V[c] = (uint8_t) std::clamp((int) std::lround(V[c] + dv * 0.6), 0, 255);
                    }
                }
            }
        }
        if (rain) {
            std::fill(acc.begin(), acc.end(), 0.f);
            for (const Drop &d: drops) {
                // position at the end of the exposure; the streak reaches back len along the motion
                const double ex = d.x + d.vx * t, eyRaw = d.y + d.vy * t;
                const double period = h + 2 * d.len;   // (wraps at the bottom)
                const double ey = std::fmod(eyRaw, period) - d.len;
                const double x0 = std::fmod(ex, (double) w + 200 * scale) - 100 * scale;
                const double nx = d.vx / d.vy;
                const int steps = (int) d.len + 1;
                for (int k = 0; k < steps; k++) {
                    const double yy = ey - k, xx = x0 - k * nx;
                    const int yi = (int) std::floor(yy), xi = (int) std::floor(xx);
                    const double fx2 = xx - xi;
                    if (yi < 0 || yi >= h || xi < 0 || xi + 1 >= w) continue;
                    const float a = (float) d.a * (k < 3 ? (k + 1) / 4.f : 1.f);
                    acc[(size_t) yi * w + xi] += a * (float) (1 - fx2);
                    acc[(size_t) yi * w + xi + 1] += a * (float) (d.vy > 70 * scale ? 1.0 : fx2);
                    if (d.vy > 70 * scale && xi + 2 < w) acc[(size_t) yi * w + xi + 2] += a * (float) fx2;
                }
            }
            for (size_t i = 0; i < (size_t) w * h; i++) {
                const float a = std::min(1.f, acc[i]);
                if (a > 0) {
                    const int target = dark ? 110 : 225;   // rain catches light
                    Y[i] = (uint8_t) std::lround(Y[i] + (target - Y[i]) * a * 0.8f);
                }
            }
        }
        fwrite(f.data(), 1, f.size(), out);
    }
    if (in != stdin) fclose(in);
    if (out != stdout) fclose(out); else fflush(out);
    return 0;
}
