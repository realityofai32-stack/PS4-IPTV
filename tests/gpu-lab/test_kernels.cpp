// SPDX-License-Identifier: GPL-3.0-only
// PC test: kernels.cl compiled as C++ (host_cl.h) against the independent reference (reference.h) and V7's own motion
// code (player/enhance/kernels.h). Buffers have exactly the allowed size, so ASan finds every access outside of them.
// This says nothing about the PS4's GPU.

#include "host_cl.h"
#include "reference.h"

#include <cstdio>
#include <random>
#include <vector>

#include "../../src/player/enhance/kernels.h"

static int checks = 0, failures = 0;

#define REQUIRE(x) do { checks++; if (!(x)) { failures++; if (failures < 20) { \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } } while (0)

using reference::Vector;

static std::mt19937 rng(7);

struct Picture {
    int width, height, pitch;
    std::vector<uint32_t> words;   // exactly the rows and the padding that a kernel may read

    Picture(int w, int h, int pitchBytes) : width(w), height(h), pitch(pitchBytes),
        words(((size_t) pitchBytes * h + reference::PICTURE_PAD) / 4) {}

    uint8_t *data() { return reinterpret_cast<uint8_t *>(words.data()); }

    void random() {
        for (uint32_t &w: words) w = rng();
    }

    enhance::Plane plane() {
        enhance::Plane p;
        p.data = data();
        p.width = width;
        p.height = height;
        p.stride = pitch;
        return p;
    }
};

static void testHalve() {
    for (int w: {8, 64, 252, 260, 960}) {
        for (int h: {2, 5, 34}) {
            Picture in(2 * w, 2 * h, 2 * w + (w == 252 ? 24 : 0)), out(w, h, w + (w == 64 ? 64 : 0)), want = out;
            in.random();
            // the last row of the input is read up to its end only, and the output beyond a row must not change
            out.random();
            want.words = out.words;
            hostcl::dispatch((uint32_t) (w / 4 + 63) / 64, (uint32_t) h, [&] {
                hostcl::halve(in.words.data(), out.words.data(), (uint32_t) in.pitch / 4, (uint32_t) out.pitch / 4, (uint32_t) w / 4);
            });
            reference::halve(in.data(), in.pitch, want.data(), want.pitch, w, h);
            REQUIRE(out.words == want.words);
            Picture own(w, h, w);
            enhance::kernel::half(in.plane(), own.plane(), 0, h);
            bool same = true;
            for (int y = 0; y < h; y++) same = same && memcmp(own.data() + y * w, want.data() + y * want.pitch, (size_t) w) == 0;
            REQUIRE(same);   // V7's own pyramid gives the same picture
        }
    }
}

static void testSearch() {
    int edge = 0, tested = 0, beyond = 0;
    for (int round = 0; round < 14; round++) {
        // 176 x 112 gives 11 x 7 blocks, but the level above only 5 x 3 (1080p does the same: 67 rows, 33 above)
        const int w = round % 3 ? 176 : 256, h = round % 4 ? 112 : 144, pitch = w + (round % 2 ? 32 : 0);
        const int range = round % 4, shift = round % 3 == 1 ? 1 : 0;
        const uint32_t lambda = round % 2 ? 4 : 0;
        Picture cur(w, h, pitch), ref(w, h, pitch);
        if (round % 5 == 4) {   // many ties: flat areas
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) cur.data()[y * pitch + x] = ref.data()[y * pitch + x] = (uint8_t) (x / 64 * 40);
        } else if (round % 2) {
            cur.random();
            ref.random();
        } else {
            reference::draw(cur.data(), pitch, w, h, 0);
            reference::draw(ref.data(), pitch, w, h, 2);
        }
        // the level above really has this many whole blocks: often fewer than half of these (its list has exactly
        // that size here, so ASan sees a block beyond it being used)
        const int bx = w / 16, by = h / 16, px = (w >> shift) / 16, py = (h >> shift) / 16;
        beyond += ((by - 1) >> shift) >= py || ((bx - 1) >> shift) >= px;
        std::vector<Vector> pred((size_t) (px * py)), out((size_t) (bx * by)), want = out;
        for (Vector &v: pred) {   // also far outside the picture: the limits must hold
            v.x = (int16_t) ((int) (rng() % 61) - 30);
            v.y = (int16_t) ((int) (rng() % 41) - 20);
            if (rng() % 7 == 0) v.x = (int16_t) (rng() % 2 ? 400 : -400);
            if (rng() % 7 == 0) v.y = (int16_t) (rng() % 2 ? 300 : -300);
        }
        hostcl::dispatch((uint32_t) (bx + 63) / 64, (uint32_t) by, [&] {
            hostcl::search(cur.words.data(), ref.words.data(), reinterpret_cast<uint32_t *>(pred.data()),
                           reinterpret_cast<uint32_t *>(out.data()), (uint32_t) pitch / 4, (uint32_t) w, (uint32_t) h,
                           (uint32_t) bx, (uint32_t) px, (uint32_t) py, (uint32_t) shift, range, lambda);
        });
        reference::search(cur.data(), ref.data(), pred.data(), want.data(), pitch, w, h, bx, by, px, py, shift, range, lambda);
        for (size_t i = 0; i < out.size(); i++) {
            const int x = (int) (i % (size_t) bx) * 16, y = (int) (i / (size_t) bx) * 16;
            REQUIRE(memcmp(&out[i], &want[i], sizeof(Vector)) == 0);
            REQUIRE(x + out[i].x >= 0 && x + out[i].x <= w - 16 && y + out[i].y >= 0 && y + out[i].y <= h - 16);
            edge += x + out[i].x == 0 || x + out[i].x == w - 16 || y + out[i].y == 0 || y + out[i].y == h - 16;
            if (lambda == 0) {   // V7's own comparison of two blocks gives the same cost
                REQUIRE((uint32_t) enhance::kernel::sad16(cur.data() + y * pitch + x, pitch, ref.data() + (y + out[i].y) * pitch + x + out[i].x, pitch, 1 << 30) == out[i].cost);
                tested++;
            }
        }
    }
    REQUIRE(edge > 100);      // the limits were really reached
    REQUIRE(tested > 300);
    REQUIRE(beyond > 2);      // and blocks without one above them were tested
}

static void testBetween() {
    for (int round = 0; round < 12; round++) {
        const int shift = round % 2, w = 208, h = round % 3 == 0 ? 120 : 152, pitch = w + (round % 4 == 3 ? 16 : 0);
        const int bx = (w << shift) / 16, by = (h << shift) / 16;
        Picture first(w, h, pitch), second(w, h, pitch), out(w, h, pitch), want = out;
        first.random();
        second.random();
        std::vector<Vector> v((size_t) (bx * by));
        for (Vector &u: v) {
            const int reach = round < 4 ? 3 : 90;   // odd and even, small and far outside the picture
            u.x = (int16_t) ((int) (rng() % (unsigned) (2 * reach + 1)) - reach);
            u.y = (int16_t) ((int) (rng() % (unsigned) (2 * reach + 1)) - reach);
        }
        hostcl::dispatch((uint32_t) (w / 4 + 63) / 64, (uint32_t) h, [&] {
            hostcl::between(first.data(), second.data(), reinterpret_cast<uint32_t *>(v.data()), out.words.data(),
                            (uint32_t) pitch, (uint32_t) w, (uint32_t) h, (uint32_t) w / 4, (uint32_t) bx, (uint32_t) by,
                            (uint32_t) shift);
        });
        reference::between(first.data(), second.data(), v.data(), want.data(), pitch, w, h, bx, by, shift);
        bool same = true;
        for (int y = 0; y < h; y++) same = same && memcmp(out.data() + y * pitch, want.data() + y * pitch, (size_t) w) == 0;
        REQUIRE(same);
        if (shift == 0) {   // every whole block: the average of what V7's own code fetches
            for (int j = 0; j < by; j++) for (int i = 0; i < bx; i++) {
                const Vector &u = v[(size_t) (j * bx + i)];
                alignas(16) uint8_t a[256], b[256];
                enhance::kernel::fetch<16>(first.plane(), 32 * i - u.x, 32 * j - u.y, 16, a);
                enhance::kernel::fetch<16>(second.plane(), 32 * i + u.x, 32 * j + u.y, 16, b);
                bool ok = true;
                for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++)
                    ok = ok && out.data()[(16 * j + y) * pitch + 16 * i + x] == (a[16 * y + x] + b[16 * y + x] + 1) / 2;
                REQUIRE(ok);
            }
        }
    }
}

static void testSmall() {
    for (uint32_t n: {1u, 64u, 65u, 1000u}) {
        std::vector<uint32_t> out(n + 1, 0x5a5a5a5au), want = out;
        hostcl::dispatch((n + 63) / 64, 1, [&] { hostcl::fill(out.data(), n, 0xdeadbeefu); });
        reference::fill(want.data(), n, 0xdeadbeefu);
        REQUIRE(out == want);
        std::vector<hostcl::uint4> from(n), to(n + 1);
        for (auto &f: from) for (uint32_t &x: f.v) x = rng();
        hostcl::dispatch((n + 63) / 64, 1, [&] { hostcl::copy16(from.data(), to.data(), n); });
        REQUIRE(memcmp(from.data(), to.data(), n * 16) == 0 && to[n].v[0] == 0 && to[n].v[3] == 0);
        std::vector<uint32_t> s(n + 1, 1);
        hostcl::dispatch((n + 63) / 64, 1, [&] { hostcl::spin(s.data(), n, 37); });
        bool same = s[n] == 1;
        for (uint32_t i = 0; i < n; i++) same = same && s[i] == reference::spin(i, 37);
        REQUIRE(same);
    }
}

// The whole chain on pictures whose movement is known: it must find the movements and draw nearly the true picture.
static void testMeaning() {
    const int w = 640, h = 384, bx = w / 16, by = h / 16;
    Picture a(w, h, w), b(w, h, w), truth(w, h, w), out(w, h, w), blend(w, h, w);
    reference::draw(a.data(), w, w, h, 0);
    reference::draw(b.data(), w, w, h, 2);
    reference::draw(truth.data(), w, w, h, 1);
    std::vector<Vector> zero((size_t) (bx * by)), v = zero;
    hostcl::dispatch(1, (uint32_t) by, [&] {
        hostcl::search(a.words.data(), b.words.data(), reinterpret_cast<uint32_t *>(zero.data()),
                       reinterpret_cast<uint32_t *>(v.data()), (uint32_t) w / 4, (uint32_t) w, (uint32_t) h,
                       (uint32_t) bx, (uint32_t) bx, (uint32_t) by, 0, 12, 2);
    });
    int right = 0, inside = 0;
    for (int j = 1; j < by - 1; j++) for (int i = 1; i < bx - 1; i++) {
        const Vector m = reference::movement(16 * i + 8, 16 * j + 8, w, h);
        bool uniform = true;   // a block whose surroundings move with it
        for (int dy = -20; dy <= 36; dy += 8) for (int dx = -20; dx <= 36; dx += 8) {
            const Vector n = reference::movement(16 * i + dx, 16 * j + dy, w, h);
            uniform = uniform && n.x == m.x && n.y == m.y;
        }
        if (uniform) {
            inside++;
            right += v[(size_t) (j * bx + i)].x == m.x && v[(size_t) (j * bx + i)].y == m.y;
        }
    }
    REQUIRE(inside > 200);
    REQUIRE(right == inside);
    hostcl::dispatch((uint32_t) (w / 4 + 63) / 64, (uint32_t) h, [&] {
        hostcl::between(a.data(), b.data(), reinterpret_cast<uint32_t *>(v.data()), out.words.data(), (uint32_t) w,
                        (uint32_t) w, (uint32_t) h, (uint32_t) w / 4, (uint32_t) bx, (uint32_t) by, 0);
    });
    double made = 0, mixed = 0;
    int used = 0;
    for (int y = 40; y < h - 40; y++) for (int x = 40; x < w - 40; x++) {
        const Vector m = reference::movement(x, y, w, h);
        if (m.x % 2 || m.y % 2) continue;   // the true picture is exact for even movements only
        const int t = truth.data()[y * w + x], mix = (a.data()[y * w + x] + b.data()[y * w + x] + 1) / 2;
        made += (out.data()[y * w + x] - t) * (out.data()[y * w + x] - t);
        mixed += (mix - t) * (mix - t);
        used++;
    }
    REQUIRE(made * 4 < mixed);   // (a quarter of plain blending's error, with the regions' borders included)
    printf("known movement: %d of %d inner blocks right; mean square error %.2f made, %.2f blended (%d pixels)\n",
           right, inside, made / used, mixed / used, used);
}

int main() {
    testSmall();
    testHalve();
    testSearch();
    testBetween();
    testMeaning();
    printf("%s %d checks, %d failures (kernels compiled as C++ on the PC; no GPU result)\n",
           failures ? "FAIL" : "PASS", checks, failures);
    return failures != 0;
}
