// Compare the native decoder's NV12 copy and portable video filter on the
// same source bytes. Build separately against the two checkpoint sources.
#include "filters.h"
#include "hwdec_core.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
    uint64_t hash(const enhance::Image &image) {
        uint64_t h = 1469598103934665603ull;
        for (const auto &plane: image.p) {
            for (int y = 0; y < plane.height; ++y) {
                for (int x = 0; x < plane.width; ++x) {
                    h = (h ^ plane.row(y)[x]) * 1099511628211ull;
                }
            }
        }
        return h;
    }

    template<typename F>
    void measure(const char *name, F work, const enhance::Buffer &out) {
        std::vector<double> ms;
        for (unsigned i = 0; i < 320; ++i) {
            const auto start = std::chrono::steady_clock::now();
            work(i % 2);
            const double elapsed = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - start).count();
            if (i >= 16) ms.push_back(elapsed);
        }
        std::sort(ms.begin(), ms.end());
        printf("%s median %.4f ms p95 %.4f ms hash=%016llx\n", name, ms[ms.size() / 2], ms[(ms.size() - 1) * 95 / 100],
               static_cast<unsigned long long>(hash(out.image())));
    }
}

int main() {
    constexpr int w = 1920, h = 1080, stored = 1088, pitch = 2048;
    enhance::Buffer current[2], previous, out;
    std::vector<uint8_t> nv12[2];
    if (!current[0].resize(w, h) || !current[1].resize(w, h) || !previous.resize(w, h) || !out.resize(w, h)) return 1;
    uint32_t noise = 73;
    auto next = [&] {
        noise = noise * 1664525u + 1013904223u;
        return noise >> 24;
    };
    for (unsigned i = 0; i < 2; ++i) {
        nv12[i].resize(pitch * stored * 3 / 2);
        for (auto &byte: nv12[i]) byte = static_cast<uint8_t>(next());
    }
    for (int p = 0; p < 3; ++p) {
        const auto &prior = previous.image().p[p];
        for (int y = 0; y < prior.height; ++y) {
            for (int x = 0; x < prior.width; ++x) {
                const int v = 32 + next() % 192;
                prior.row(y)[x] = v;
                for (int i = 0; i < 2; ++i) {
                    const int nearby = (x / 8 + y / 8) % 3 ? int(next() % 5) - 2 : 16;
                    current[i].image().p[p].row(y)[x] = v + nearby;
                }
            }
        }
    }
    const auto *d = out.image().p;
    measure("1080p NV12 to I420", [&](unsigned i) {
        if (!hwdec::copyNv12(nv12[i].data(), nv12[i].size(), pitch, stored, 0, 0, w, h, d[0].data, d[0].stride,
                            d[1].data, d[1].stride, d[2].data, d[2].stride)) std::abort();
    }, out);
    measure("1080p temporal denoise", [&](unsigned i) {
        for (int p = 0; p < 3; ++p)
            enhance::denoiseRows(current[i].image().p[p], previous.image().p[p], d[p], 0, d[p].height);
    }, out);
}
