#include "subtitle_layers.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

// Everything sizeable lives on the heap: this runs on one of mpv's threads (sub/sd_lavc.c, once per subtitle event),
// and their stack size on the console is not known.

namespace sublayers {

    namespace {

        constexpr int MAX_GROUPS = V7_SUB_LAYERS_MAX - 1;   // colour layers above the base
        constexpr double SAME_AS_BASE = 3.0;                 // colour distance (0..255 per channel) read as the base
        constexpr double ON_LINE = 6.0;                      // distance from a base..colour line still on it
        constexpr size_t BASE_CANDIDATES = 8;

        struct Rgb {
            double r = 0, g = 0, b = 0;
        };

        Rgb minus(const Rgb &a, const Rgb &b) { return {a.r - b.r, a.g - b.g, a.b - b.b}; }

        Rgb times(const Rgb &a, double k) { return {a.r * k, a.g * k, a.b * k}; }

        double dot(const Rgb &a, const Rgb &b) { return a.r * b.r + a.g * b.g + a.b * b.b; }

        double length(const Rgb &a) { return std::sqrt(dot(a, a)); }

        bool sameRgb(const Rgb &a, const Rgb &b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

        struct Entry {
            int index = 0;
            Rgb c;
            double a = 0;        // opacity 0..1
            long count = 0;      // pixels
        };

        // where an entry sits relative to the base and one colour layer
        struct Place {
            int group = -1;      // -1: the base itself
            double t = 0;        // 0 = base colour .. 1 = the layer's colour
            double residual = 0; // distance of the entry's colour from that point
        };

        Place placeOn(const Rgb &c, const Rgb &base, const Rgb &g, int group) {
            const Rgb d = minus(c, base);
            const Rgb dir = minus(g, base);
            const double len2 = dot(dir, dir);
            Place p;
            p.group = group;
            if (len2 <= 0) {
                p.residual = length(d);
                return p;
            }
            p.t = std::min(1.0, std::max(0.0, dot(d, dir) / len2));
            p.residual = length(minus(d, times(dir, p.t)));
            return p;
        }

        // the best place among the base and the colour layers
        Place bestPlace(const Entry &e, const Rgb &base, const std::vector<Rgb> &groups) {
            Place best;
            best.residual = length(minus(e.c, base));
            for (size_t k = 0; k < groups.size(); k++) {
                const Place p = placeOn(e.c, base, groups[k], (int) k);
                if (p.residual < best.residual - 1e-9) {
                    best = p;
                }
            }
            return best;
        }

        struct Fit {
            Rgb base;
            std::vector<Rgb> groups;     // colour layers' colours
            std::vector<Place> places;   // per entry
            double error = 0;            // sum over pixels of opacity x residual
            double maxResidual = 0;
        };

        // colour layers for one base: entries far from the base, strongest first, start a layer or join the line
        // they lie on (a further colour on the same line moves the layer's colour out to it)
        Fit fitFor(const Rgb &base, const std::vector<Entry> &entries) {
            Fit f;
            f.base = base;
            std::vector<size_t> order(entries.size());
            for (size_t i = 0; i < order.size(); i++) {
                order[i] = i;
            }
            auto strength = [&](const Entry &e) { return (double) e.count * e.a * length(minus(e.c, base)); };
            std::stable_sort(order.begin(), order.end(),
                             [&](size_t x, size_t y) { return strength(entries[x]) > strength(entries[y]); });
            for (size_t i: order) {
                const Entry &e = entries[i];
                const Rgb d = minus(e.c, base);
                if (length(d) <= SAME_AS_BASE) {
                    continue;
                }
                int joined = -1;
                double joinedResidual = ON_LINE;
                double joinedT = 0;
                for (size_t k = 0; k < f.groups.size(); k++) {
                    const Rgb dir = minus(f.groups[k], base);
                    const double t = dot(d, dir) / dot(dir, dir);
                    if (t <= 0) {
                        continue;
                    }
                    const double residual = length(minus(d, times(dir, t)));
                    if (residual <= joinedResidual) {
                        joined = (int) k;
                        joinedResidual = residual;
                        joinedT = t;
                    }
                }
                if (joined >= 0) {
                    if (joinedT > 1) {
                        f.groups[(size_t) joined] = e.c;   // the line's far end
                    }
                } else if (f.groups.size() < (size_t) MAX_GROUPS) {
                    f.groups.push_back(e.c);
                }
            }
            f.places.resize(entries.size());
            for (size_t i = 0; i < entries.size(); i++) {
                const Entry &e = entries[i];
                f.places[i] = bestPlace(e, base, f.groups);
                f.error += (double) e.count * e.a * f.places[i].residual;
                f.maxResidual = std::max(f.maxResidual, f.places[i].residual);
            }
            return f;
        }

        uint8_t level(double v) {
            return (uint8_t) std::lround(std::min(1.0, std::max(0.0, v)) * 255.0);
        }

        uint32_t libassColor(const Rgb &c) {
            return ((uint32_t) std::lround(c.r) << 24) | ((uint32_t) std::lround(c.g) << 16)
                   | ((uint32_t) std::lround(c.b) << 8);
        }
    }

    bool plan(const uint32_t *palette, int colors, const uint8_t *pixels, int w, int h, int stride, bool gray,
              v7_sub_layer_plan &out, Stats *stats) {
        std::memset(&out, 0, sizeof(out));
        if (stats != nullptr) {
            *stats = Stats{};
        }
        if (palette == nullptr || (pixels == nullptr && w > 0 && h > 0) || colors < 0 || w < 0 || h < 0
            || stride < w) {
            return false;
        }
        colors = std::min(colors, 256);
        std::vector<long> counts(256, 0);
        for (int y = 0; y < h; y++) {
            const uint8_t *row = pixels + (size_t) y * (size_t) stride;
            for (int x = 0; x < w; x++) {
                counts[row[x]]++;
            }
        }
        std::vector<Entry> entries;
        for (int i = 0; i < colors; i++) {
            const uint32_t v = palette[i];
            const int a = (int) (v >> 24);
            if (counts[(size_t) i] == 0 || a == 0) {
                continue;
            }
            int r = (int) ((v >> 16) & 0xFF), g = (int) ((v >> 8) & 0xFF), b = (int) (v & 0xFF);
            if (gray) {
                r = g = b = (r + g + b) / 3;   // mpv's sub-gray (sd_lavc.c convert_pal)
            }
            Entry e;
            e.index = i;
            e.c = {(double) r, (double) g, (double) b};
            e.a = a / 255.0;
            e.count = counts[(size_t) i];
            entries.push_back(e);
        }
        if (stats != nullptr) {
            stats->visibleEntries = (int) entries.size();
        }
        if (entries.empty()) {
            return true;
        }

        // base candidates: the distinct colours, most see-through coverage (the edges) first, then most pixels
        struct Candidate {
            Rgb c;
            double edge = 0;     // pixels x transparency
            double weight = 0;   // pixels x opacity
        };
        std::vector<Candidate> cands;
        double totalWeight = 0;
        for (const Entry &e: entries) {
            auto it = std::find_if(cands.begin(), cands.end(), [&](const Candidate &c) { return sameRgb(c.c, e.c); });
            if (it == cands.end()) {
                cands.push_back(Candidate{e.c, 0, 0});
                it = cands.end() - 1;
            }
            it->edge += (double) e.count * (1.0 - e.a);
            it->weight += (double) e.count * e.a;
            totalWeight += (double) e.count * e.a;
        }
        std::stable_sort(cands.begin(), cands.end(), [](const Candidate &x, const Candidate &y) {
            return x.edge != y.edge ? x.edge > y.edge : x.weight > y.weight;
        });
        if (cands.size() > BASE_CANDIDATES) {
            cands.resize(BASE_CANDIDATES);
        }

        // the base with the smallest fit error; near-equal errors keep the earlier (more edge-like) candidate
        Fit best = fitFor(cands[0].c, entries);
        for (size_t k = 1; k < cands.size(); k++) {
            Fit f = fitFor(cands[k].c, entries);
            if (f.error < best.error - 0.05 * totalWeight) {   // better by 0.05 colour levels a pixel on average
                best = std::move(f);
            }
        }

        // the masks: base mb = (1 - t) A / (1 - t A), colour layer mo = t A
        std::vector<uint8_t> masks((size_t) V7_SUB_LAYERS_MAX * 256, 0);
        auto mask = [&](size_t layer, int index) -> uint8_t & { return masks[layer * 256 + (size_t) index]; };
        for (size_t i = 0; i < entries.size(); i++) {
            const Entry &e = entries[i];
            const Place &p = best.places[i];
            if (p.group < 0 || p.t <= 0) {
                mask(0, e.index) = level(e.a);
                continue;
            }
            const double tA = p.t * e.a;
            const double mb = tA >= 1.0 - 1e-9 ? e.a : (1.0 - p.t) * e.a / (1.0 - tA);
            mask(0, e.index) = level(mb);
            mask(1 + (size_t) p.group, e.index) = level(tA);
        }
        for (size_t layer = 0; layer < 1 + best.groups.size(); layer++) {
            bool used = false;
            for (const Entry &e: entries) {
                used = used || mask(layer, e.index) != 0;
            }
            if (!used) {
                continue;
            }
            const int at = out.count++;
            out.color[at] = libassColor(layer == 0 ? best.base : best.groups[layer - 1]);
            std::memcpy(out.mask[at], &masks[layer * 256], 256);
        }
        if (stats != nullptr) {
            stats->layers = out.count;
            stats->maxResidual = best.maxResidual;
            stats->weightedResidual = totalWeight > 0 ? best.error / totalWeight : 0;
        }
        return true;
    }
}

namespace {
    std::atomic<unsigned long long> partsPlanned{0}, layersPlanned{0}, partsRefused{0};
}

sublayers::Counters sublayers::counters() {
    Counters c;
    c.parts = partsPlanned.load(std::memory_order_relaxed);
    c.layers = layersPlanned.load(std::memory_order_relaxed);
    c.refused = partsRefused.load(std::memory_order_relaxed);
    return c;
}

extern "C" int v7_sub_layers_plan(const uint32_t *palette, int nb_colors, const uint8_t *pixels, int w, int h,
                                  int stride, int gray, struct v7_sub_layer_plan *plan, size_t plan_size) {
    if (plan == nullptr || plan_size != sizeof(struct v7_sub_layer_plan)
        || !sublayers::plan(palette, nb_colors, pixels, w, h, stride, gray != 0, *plan)) {
        partsRefused.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    partsPlanned.fetch_add(1, std::memory_order_relaxed);
    layersPlanned.fetch_add((unsigned long long) plan->count, std::memory_order_relaxed);
    return 1;
}
