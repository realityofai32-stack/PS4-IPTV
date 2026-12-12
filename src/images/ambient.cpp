#include <algorithm>
#include <cmath>
#include <cstring>

#include "ambient.h"

namespace images {
    namespace ambient {

        Tint tint(const Average &c) {
            Tint t;
            const float high = std::max({c.r, c.g, c.b}) / 255;
            const float low = std::min({c.r, c.g, c.b}) / 255;
            if (high < 0.03f) {
                return t;   // black artwork gives no light
            }
            const float pale = std::min(1.0f, std::max(0.0f, (low * 255 - 110) / 90));
            float l = (high + low) / 2;
            float s = high == low ? 0 : (high - low) / (l > 0.5f ? 2 - high - low : high + low);
            // hue, as the position between the strongest and the weakest channel: kept exactly
            const float span = high - low;
            auto place = [&](float v) { return span > 0 ? (v / 255 - low) / span : 0.5f; };
            l = std::min(0.6f, std::max(0.42f, l));
            s = std::min(0.75f, s * 1.25f) * (1 - 0.6f * pale);
            const float top = l < 0.5f ? l * (1 + s) : l + s - l * s;
            const float bottom = 2 * l - top;
            t.r = (bottom + (top - bottom) * place(c.r)) * 255;
            t.g = (bottom + (top - bottom) * place(c.g)) * 255;
            t.b = (bottom + (top - bottom) * place(c.b)) * 255;
            // dark artwork: less light too, without a step at black
            t.strength = (1 - PALE_CUT * pale) * std::min(1.0f, high / 0.25f);
            return t;
        }

        float falloff(float d) {
            if (d >= REACH) {
                return 0;
            }
            const float k = 1 - std::max(0.0f, d) / REACH;
            return k * k * std::sqrt(k);   // k^2.5
        }

        namespace {

            struct Side {
                Average c[EdgeColors::PARTS];
            };

            // a side's colours, smoothed along it (each is sampled from 8 % of the poster: no single detail stands out)
            Side smooth(const Average *in) {
                Side out;
                constexpr int N = EdgeColors::PARTS;
                for (int i = 0; i < N; i++) {
                    float weights = 0;
                    Average sum;
                    for (int j = -2; j <= 2; j++) {
                        const Average &a = in[std::min(N - 1, std::max(0, i + j))];
                        const float k = 3.0f - (float) std::abs(j);
                        sum.r += a.r * k;
                        sum.g += a.g * k;
                        sum.b += a.b * k;
                        weights += k;
                    }
                    out.c[i] = {sum.r / weights, sum.g / weights, sum.b / weights};
                }
                return out;
            }

            Average at(const Side &s, float t) {
                float f = std::min(1.0f, std::max(0.0f, t)) * (float) (EdgeColors::PARTS - 1);
                int i = std::min(EdgeColors::PARTS - 2, (int) f);
                f -= (float) i;
                const Average &a = s.c[i], &b = s.c[i + 1];
                return {a.r + (b.r - a.r) * f, a.g + (b.g - a.g) * f, a.b + (b.b - a.b) * f};
            }
        }

        bool edgeLight(const EdgeColors &colors, int w, int h, int radius, uint8_t *pixels, int pitch) {
            const int tw = w + 2 * MARGIN, th = h + 2 * MARGIN;
            if (pixels == nullptr || w <= 0 || h <= 0 || pitch < tw * 4) {
                return false;
            }
            const float r = (float) std::min(std::max(radius, 0), std::min(w, h) / 2);
            const Side top = smooth(colors.top), bottom = smooth(colors.bottom), left = smooth(colors.left),
                    right = smooth(colors.right);
            uint32_t seed = 0x7A3B19C5u;
            auto noise = [&seed]() {   // -1 .. 1, triangular
                float n = -1;
                for (int i = 0; i < 2; i++) {
                    seed = seed * 1664525u + 1013904223u;
                    n += (float) (seed >> 16) / 65535.0f;
                }
                return n;
            };
            // the distance from the rounded outline (negative inside)
            auto distance = [&](float x, float y) {
                const float qx = std::fabs(x - (float) w / 2) - ((float) w / 2 - r);
                const float qy = std::fabs(y - (float) h / 2) - ((float) h / 2 - r);
                const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
                return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
            };
            bool any = false;
            for (int y = 0; y < th; y++) {
                uint8_t *row = pixels + (size_t) y * (size_t) pitch;
                memset(row, 0, (size_t) tw * 4);
                const float py = (float) (y - MARGIN) + 0.5f;
                for (int x = 0; x < tw; x++) {
                    if (x == MARGIN + 16 && y > MARGIN + 16 && y < MARGIN + h - 16 && w > 64) {
                        x = MARGIN + w - 16;   // the poster covers the middle: nothing to work out there
                    }
                    const float px = (float) (x - MARGIN) + 0.5f;
                    const float d = distance(px, py);
                    if (d < -2) {
                        continue;   // under the poster (two pixels of it, so that no gap shows at its edge)
                    }
                    const float ds = std::max(0.0f, distance(px, py - SHADOW_DROP));
                    float shadow = ds >= REACH ? 0 : SHADOW_ALPHA * (1 - ds / REACH) * (1 - ds / REACH);
                    const float f = falloff(d);
                    float alpha = 0;
                    Tint t;
                    if (f > 0) {
                        // the four sides' colours, each by how close that side is: smooth around the corners
                        const Average c[4] = {at(left, py / (float) h), at(right, py / (float) h),
                                              at(top, px / (float) w), at(bottom, px / (float) w)};
                        const float away[4] = {std::fabs(px), std::fabs((float) w - px), std::fabs(py),
                                               std::fabs((float) h - py)};
                        Average mix;
                        float weights = 0;
                        for (int i = 0; i < 4; i++) {
                            const float k = 1 / ((away[i] + 18) * (away[i] + 18));
                            mix.r += c[i].r * k;
                            mix.g += c[i].g * k;
                            mix.b += c[i].b * k;
                            weights += k;
                        }
                        t = tint({mix.r / weights, mix.g / weights, mix.b / weights});
                        alpha = MAX_ALPHA * t.strength * f;
                    }
                    // the light over the shadow, as one straight-alpha pixel
                    const float both = 1 - (1 - shadow) * (1 - alpha);
                    if (both <= 0.002f) {
                        continue;
                    }
                    const float share = alpha / both;
                    uint8_t *p = row + (size_t) x * 4;
                    p[0] = (uint8_t) std::lround(t.r * share);
                    p[1] = (uint8_t) std::lround(t.g * share);
                    p[2] = (uint8_t) std::lround(t.b * share);
                    // the noise ends before the light does: the outer pixels stay exactly transparent
                    const float a = both * 255 + noise() * 0.9f * std::min(1.0f, both * 40);
                    p[3] = (uint8_t) std::lround(std::min(255.0f, std::max(0.0f, a)));
                    any |= p[3] > 0;
                }
            }
            return any;
        }
    }
}
