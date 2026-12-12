// NG19: picture subtitles drawn as text-subtitle layers (src/player/subtitle_layers.h). Every case composes the
// layers the way the console's GPU does (libass parts: colour x coverage, SRC_ALPHA / ONE_MINUS_SRC_ALPHA blending)
// and compares with what mpv's RGBA path would show (premultiplied palette, ONE / ONE_MINUS_SRC_ALPHA), over several
// backgrounds, at the subtitle's own size and scaled up with bilinear filtering (720p / SD subtitles on 1080p).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "check.h"
#include "../../src/player/subtitle_layers.h"

namespace {

    struct Picture {
        int w = 0, h = 0;
        std::vector<uint8_t> px;          // palette indexes
        std::vector<uint32_t> palette;    // 0xAARRGGBB straight
    };

    struct Rgb {
        double r = 0, g = 0, b = 0;
    };

    uint32_t argb(int a, int r, int g, int b) {
        return ((uint32_t) a << 24) | ((uint32_t) r << 16) | ((uint32_t) g << 8) | (uint32_t) b;
    }

    // a ring-shaped "letter": fill inside r0, outline r0..r1, antialiased edges, transparent outside. Inner edge =
    // entries mixing fill and outline (opaque), outer edge = the outline colour fading out.
    Picture letter(int w, int h, uint32_t fill, uint32_t outline, int ramp) {
        Picture p;
        p.w = w;
        p.h = h;
        p.px.assign((size_t) w * h, 0);
        p.palette.push_back(0);   // 0: transparent
        const int fa = (int) (fill >> 24), fr = (int) (fill >> 16 & 255), fg = (int) (fill >> 8 & 255), fb = (int) (fill & 255);
        const int oa = (int) (outline >> 24), orr = (int) (outline >> 16 & 255), og = (int) (outline >> 8 & 255),
                ob = (int) (outline & 255);
        // 1..ramp: inner mixes (fill -> outline), ramp+1..2 ramp: outline fading out
        for (int i = 0; i <= ramp; i++) {
            const double t = (double) i / ramp;
            p.palette.push_back(argb((int) std::lround(fa + (oa - fa) * t), (int) std::lround(fr + (orr - fr) * t),
                                     (int) std::lround(fg + (og - fg) * t), (int) std::lround(fb + (ob - fb) * t)));
        }
        for (int i = 1; i <= ramp; i++) {
            p.palette.push_back(argb(oa * (ramp - i) / ramp, orr, og, ob));
        }
        const double cx = w / 2.0, cy = h / 2.0, r0 = std::min(w, h) * 0.25, r1 = std::min(w, h) * 0.4;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const double d = std::hypot(x + 0.5 - cx, y + 0.5 - cy);
                int index = 0;
                if (d < r0) {
                    index = 1;   // fill
                } else if (d < r0 + 2) {
                    index = 1 + (int) std::lround((d - r0) / 2 * ramp);   // inner edge
                } else if (d < r1) {
                    index = 1 + ramp;   // outline
                } else if (d < r1 + 2) {
                    index = 1 + ramp + std::max(1, (int) std::lround((d - r1) / 2 * ramp));
                }
                p.px[(size_t) y * w + x] = (uint8_t) std::min(index, (int) p.palette.size() - 1);
            }
        }
        return p;
    }

    // mpv's RGBA path for one source pixel: premultiplied with sd_lavc.c's integer rounding
    void premultiplied(uint32_t c, double out[4]) {
        const int a = (int) (c >> 24), r = (int) (c >> 16 & 255), g = (int) (c >> 8 & 255), b = (int) (c & 255);
        out[0] = (r * a / 255) / 255.0;
        out[1] = (g * a / 255) / 255.0;
        out[2] = (b * a / 255) / 255.0;
        out[3] = a / 255.0;
    }

    // bilinear sample of a per-pixel quantity at the source position (sx, sy) (pixel centres at .5; transparent
    // outside, as mpv's 1-pixel padding)
    template<typename F>
    double bilinear(const Picture &p, double sx, double sy, F value) {
        sx -= 0.5;
        sy -= 0.5;
        const int x0 = (int) std::floor(sx), y0 = (int) std::floor(sy);
        const double fx = sx - x0, fy = sy - y0;
        double sum = 0;
        for (int dy = 0; dy < 2; dy++) {
            for (int dx = 0; dx < 2; dx++) {
                const int x = x0 + dx, y = y0 + dy;
                const double wgt = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy);
                if (wgt == 0 || x < 0 || y < 0 || x >= p.w || y >= p.h) {
                    continue;
                }
                sum += wgt * value(p.px[(size_t) y * p.w + x]);
            }
        }
        return sum;
    }

    // largest difference (0..255) between the two paths over the background, at `scale`
    double compare(const Picture &p, const v7_sub_layer_plan &plan, double scale, const Rgb &bg) {
        const int ow = (int) std::lround(p.w * scale), oh = (int) std::lround(p.h * scale);
        double worst = 0;
        for (int y = 0; y < oh; y++) {
            for (int x = 0; x < ow; x++) {
                const double sx = (x + 0.5) / scale, sy = (y + 0.5) / scale;
                double ref[4];
                for (int ch = 0; ch < 4; ch++) {
                    ref[ch] = bilinear(p, sx, sy, [&](uint8_t i) {
                        double v[4];
                        premultiplied(i < p.palette.size() ? p.palette[i] : 0, v);
                        return v[ch];
                    });
                }
                Rgb want{ref[0] + bg.r * (1 - ref[3]), ref[1] + bg.g * (1 - ref[3]), ref[2] + bg.b * (1 - ref[3])};
                Rgb got = bg;
                for (int l = 0; l < plan.count; l++) {
                    const double m = bilinear(p, sx, sy, [&](uint8_t i) { return plan.mask[l][i] / 255.0; });
                    const uint32_t c = plan.color[l];
                    const double opacity = (255 - (int) (c & 255)) / 255.0;
                    const double a = m * opacity;
                    got.r = (c >> 24) / 255.0 * a + got.r * (1 - a);
                    got.g = (c >> 16 & 255) / 255.0 * a + got.g * (1 - a);
                    got.b = (c >> 8 & 255) / 255.0 * a + got.b * (1 - a);
                }
                worst = std::max({worst, std::fabs(want.r - got.r) * 255, std::fabs(want.g - got.g) * 255,
                                  std::fabs(want.b - got.b) * 255});
            }
        }
        return worst;
    }

    double worstOver(const Picture &p, const v7_sub_layer_plan &plan, double scale) {
        double worst = 0;
        for (Rgb bg: {Rgb{0, 0, 0}, Rgb{1, 1, 1}, Rgb{0.5, 0.5, 0.5}, Rgb{0.9, 0.2, 0.1}, Rgb{0.1, 0.6, 0.9}}) {
            worst = std::max(worst, compare(p, plan, scale, bg));
        }
        return worst;
    }

    v7_sub_layer_plan planFor(const Picture &p, sublayers::Stats *stats = nullptr, bool gray = false) {
        v7_sub_layer_plan plan{};
        CHECK(sublayers::plan(p.palette.data(), (int) p.palette.size(), p.px.data(), p.w, p.h, p.w, gray, plan,
                              stats));
        return plan;
    }
}

TEST(subtitle_layers_pgs_white_on_black_outline) {
    // the usual Blu-ray subtitle: white letters, black outline, antialiased both ways
    Picture p = letter(64, 48, argb(255, 255, 255, 255), argb(255, 0, 0, 0), 8);
    sublayers::Stats st;
    v7_sub_layer_plan plan = planFor(p, &st);
    CHECK_EQ(plan.count, 2);
    CHECK_EQ(plan.color[0], 0x00000000u);   // base: the outline (the colour at the edges)
    CHECK_EQ(plan.color[1], 0xFFFFFF00u);   // white, opaque
    CHECK(st.maxResidual < 1.0);
    CHECK(worstOver(p, plan, 1.0) <= 1.5);
    CHECK(worstOver(p, plan, 1.5) <= 1.5);  // 720p PGS on a 1080p screen
    CHECK(worstOver(p, plan, 2.5) <= 1.5);  // SD on 1080p
}

TEST(subtitle_layers_yellow_and_box) {
    Picture yellow = letter(48, 40, argb(255, 255, 230, 0), argb(255, 10, 10, 10), 6);
    v7_sub_layer_plan plan = planFor(yellow);
    CHECK_EQ(plan.count, 2);
    CHECK(worstOver(yellow, plan, 1.0) <= 1.5);
    CHECK(worstOver(yellow, plan, 2.0) <= 1.5);

    // white text on a see-through black box (DVB / teletext style): the box is the base
    Picture box = letter(48, 40, argb(255, 255, 255, 255), argb(128, 0, 0, 0), 6);
    for (size_t i = 0; i < box.px.size(); i++) {
        if (box.px[i] == 0) {
            box.px[i] = (uint8_t) (box.palette.size() - 1);   // the faintest outline entry fills the box
        }
    }
    box.palette.back() = argb(128, 0, 0, 0);
    plan = planFor(box);
    CHECK_EQ(plan.count, 2);
    CHECK_EQ(plan.color[0], 0x00000000u);
    CHECK(worstOver(box, plan, 1.0) <= 1.5);
    // scaled, the letter's see-through inner edge (white fading into the half-transparent box) is not linear in the
    // masks: measured 16.3 levels at 1.5x and 16.0 at 2.5x on that 1-pixel edge only (opaque edges stay exact)
    CHECK(worstOver(box, plan, 1.5) <= 17.0);
    CHECK(worstOver(box, plan, 2.5) <= 17.0);
}

TEST(subtitle_layers_single_colour_and_gray) {
    // white text antialiased straight onto transparency: one layer, exact
    Picture p = letter(40, 40, argb(255, 255, 255, 255), argb(0, 255, 255, 255), 6);
    v7_sub_layer_plan plan = planFor(p);
    CHECK_EQ(plan.count, 1);
    CHECK(worstOver(p, plan, 1.0) <= 1.5);
    CHECK(worstOver(p, plan, 2.0) <= 1.5);

    // sub-gray: colours averaged like mpv, still exact against the averaged reference
    Picture c = letter(40, 40, argb(255, 255, 200, 0), argb(255, 0, 0, 90), 6);
    v7_sub_layer_plan grayPlan = planFor(c, nullptr, true);
    Picture averaged = c;
    for (uint32_t &v: averaged.palette) {
        const int m = (int) (((v >> 16 & 255) + (v >> 8 & 255) + (v & 255)) / 3);
        v = argb((int) (v >> 24), m, m, m);
    }
    CHECK(worstOver(averaged, grayPlan, 1.0) <= 1.5);
}

TEST(subtitle_layers_several_colours) {
    // DVB-style speakers in white, yellow, cyan and green, all with a black outline, in one picture
    const uint32_t fills[] = {argb(255, 255, 255, 255), argb(255, 255, 255, 0), argb(255, 0, 255, 255),
                              argb(255, 0, 255, 0)};
    Picture all;
    all.w = 4 * 32;
    all.h = 32;
    all.px.assign((size_t) all.w * all.h, 0);
    all.palette.push_back(0);
    for (int k = 0; k < 4; k++) {
        Picture one = letter(32, 32, fills[k], argb(255, 0, 0, 0), 5);
        const size_t offset = all.palette.size() - 1;
        for (size_t i = 1; i < one.palette.size(); i++) {
            all.palette.push_back(one.palette[i]);
        }
        for (int y = 0; y < 32; y++) {
            for (int x = 0; x < 32; x++) {
                const uint8_t v = one.px[(size_t) y * 32 + x];
                all.px[(size_t) y * all.w + k * 32 + x] = v == 0 ? 0 : (uint8_t) (v + offset);
            }
        }
    }
    sublayers::Stats st;
    v7_sub_layer_plan plan = planFor(all, &st);
    CHECK_EQ(plan.count, 5);
    CHECK_EQ(plan.color[0], 0x00000000u);
    CHECK(st.maxResidual < 1.0);
    CHECK(worstOver(all, plan, 1.0) <= 1.5);
    CHECK(worstOver(all, plan, 1.5) <= 2.0);
}

TEST(subtitle_layers_edges_and_errors) {
    v7_sub_layer_plan plan{};
    const uint32_t pal[2] = {0, argb(255, 255, 255, 255)};
    const uint8_t px[4] = {0, 1, 7, 1};   // index 7 >= nb_colors: transparent, like mpv's zero-filled palette
    CHECK_EQ(v7_sub_layers_plan(pal, 2, px, 2, 2, 2, 0, &plan, sizeof(plan)), 1);
    CHECK_EQ(plan.count, 1);
    CHECK_EQ((int) plan.mask[0][1], 255);
    CHECK_EQ((int) plan.mask[0][7], 0);
    CHECK_EQ(v7_sub_layers_plan(pal, 2, px, 2, 2, 2, 0, &plan, sizeof(plan) - 1), 0);   // another struct layout
    CHECK_EQ(v7_sub_layers_plan(pal, 2, px, 2, 2, 1, 0, &plan, sizeof(plan)), 0);       // stride < width
    CHECK_EQ(v7_sub_layers_plan(nullptr, 2, px, 2, 2, 2, 0, &plan, sizeof(plan)), 0);
    // nothing visible: no layers
    const uint32_t clear[2] = {0, argb(0, 255, 255, 255)};
    CHECK_EQ(v7_sub_layers_plan(clear, 2, px, 2, 2, 2, 0, &plan, sizeof(plan)), 1);
    CHECK_EQ(plan.count, 0);
    // the worst case of colours: 256 random entries still give at most 6 layers and report their error
    std::vector<uint32_t> noisy(256);
    std::vector<uint8_t> pixels(256);
    uint32_t seed = 12345;
    for (int i = 0; i < 256; i++) {
        seed = seed * 1103515245u + 12345u;
        noisy[(size_t) i] = seed | 0xFF000000u;
        pixels[(size_t) i] = (uint8_t) i;
    }
    sublayers::Stats st;
    CHECK(sublayers::plan(noisy.data(), 256, pixels.data(), 16, 16, 16, false, plan, &st));
    CHECK(plan.count >= 1 && plan.count <= V7_SUB_LAYERS_MAX);
    CHECK(st.maxResidual > 0);
}

// NG19: the C entry point mpv calls counts what it planned and refused (Validation's proof on the console)
TEST(subtitle_layers_counters) {
    const sublayers::Counters before = sublayers::counters();
    const uint32_t palette[2] = {0x00000000u, 0xFFFFFFFFu};
    const uint8_t pixels[4] = {0, 1, 1, 0};
    v7_sub_layer_plan plan;
    CHECK_EQ(v7_sub_layers_plan(palette, 2, pixels, 2, 2, 2, 0, &plan, sizeof(plan)), 1);
    CHECK_EQ(v7_sub_layers_plan(palette, 2, pixels, 2, 2, 2, 0, &plan, sizeof(plan) - 1), 0);
    const sublayers::Counters after = sublayers::counters();
    CHECK_EQ(after.parts - before.parts, 1ull);
    CHECK_EQ(after.layers - before.layers, (unsigned long long) plan.count);
    CHECK_EQ(after.refused - before.refused, 1ull);
}
