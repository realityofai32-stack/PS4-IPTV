// NG20-FIX1: the colour mapping of pictures the console's renderer cannot draw (src/player/colour/):
//   - the description mpv gives -> the tables (colour_tables.h);
//   - colour.cl compiled as C++ against mpv 0.34.1's mapping in double precision (tests/v7-ng20fix1/colour_reference.h),
//     on made pictures that reach every part of it (the real films: tests/v7-ng20fix1/colour_check.cpp);
//   - the graphics processor's converter (colour_gpu.h) on a simulated device that reads its real packets and runs
//     colour.cl as the processor's twin: what it sends, its checks, Slow, Broken, its memory;
//   - the filter's bridge (colour_bridge.h) on the processor (the PC) and its capture;
//   - mpv's shader source lines (mpv_messages.h).
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <thread>

#include "check.h"
#include "../../src/player/colour/colour_bridge.h"
#include "../../src/player/colour/colour_cpu.h"
#include "../../src/player/colour/colour_gpu.h"
#include "../../src/player/colour/colour_kernel.h"
#include "../../src/player/colour/colour_tables.h"
#include "../../src/player/colour/v7colour_bridge.h"
#include "../../src/player/gpu/pm4.h"
#include "../../src/player/mpv_messages.h"
#include "../v7-ng20fix1/colour_reference.h"

extern "C" void *v7colour_open(const char *matrix, const char *levels, const char *primaries, const char *gamma,
                               double peak, int width, int height, int depth);
extern "C" int v7colour_convert(void *session, const uint8_t *const in[3], const int inStride[3], uint8_t *const out[3],
                                const int outStride[3], double time, double interval);
extern "C" void v7colour_close(void *session);
extern "C" void *v7colour_open2(const char *matrix, const char *levels, const char *primaries, const char *gamma,
                                double peak, int width, int height, int depth, int mode);

using namespace colourmap;

namespace {

    // a picture that reaches every part of the mapping: grey ramps, saturated and dark colours, highlights up to the
    // signal's top, out-of-range codes, noise (planar, 16-bit samples little-endian when deep)
    std::vector<uint8_t> madePicture(int w, int h, int depth, unsigned seed) {
        const int bytes = depth > 8 ? 2 : 1, top = (1 << depth) - 1;
        std::vector<uint8_t> f((size_t) w * h * 3 / 2 * bytes);
        std::mt19937 rng(seed);
        auto put = [&](size_t i, int v) {
            v = v < 0 ? 0 : v > top ? top : v;
            if (bytes == 2) {
                f[2 * i] = (uint8_t) v;
                f[2 * i + 1] = (uint8_t) (v >> 8);
            } else {
                f[i] = (uint8_t) v;
            }
        };
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const int band = y * 4 / h;
                int v = band == 0 ? x * top / (w - 1) : band == 1 ? (int) (rng() % (top + 1))
                      : band == 2 ? (x * top / (w - 1)) * (y % 7) / 6 : top - (x * top / (w - 1)) / 3;
                put((size_t) y * w + x, v);
            }
        }
        const size_t u = (size_t) w * h, v = u + (size_t) (w / 2) * (h / 2);
        for (int y = 0; y < h / 2; y++) {
            for (int x = 0; x < w / 2; x++) {
                const int band = y * 4 / (h / 2);
                const int a = band == 0 ? (1 << (depth - 1)) : (int) (rng() % (top + 1));
                const int b = band == 0 ? (1 << (depth - 1)) : band == 3 ? top - a : (int) (rng() % (top + 1));
                put(u + (size_t) y * (w / 2) + x, a);
                put(v + (size_t) y * (w / 2) + x, b);
            }
        }
        return f;
    }

    Planes planes(uint8_t *base, int w, int h, int bytes) {
        Planes p;
        p.base = base;
        p.pitchY = (uint32_t) (w * bytes);
        p.pitchC = (uint32_t) (w / 2 * bytes);
        p.offU = p.pitchY * (uint32_t) h;
        p.offV = p.offU + p.pitchC * (uint32_t) (h / 2);
        return p;
    }

    std::vector<uint8_t> twin(const Tables &t, const std::vector<uint8_t> &in, int w, int h, int depth) {
        std::vector<uint8_t> out((size_t) w * h * 3 / 2);
        convertRows(t.data.data(), t.flags, planes(const_cast<uint8_t *>(in.data()), w, h, depth > 8 ? 2 : 1),
                    planes(out.data(), w, h, 1), (uint32_t) w, 0, (uint32_t) h / 2);
        return out;
    }

    Source named(const char *matrix, const char *primaries, const char *gamma, double peak, int depth,
                 const char *levels = "limited") {
        Source s;
        std::string why;
        CHECK(describe(matrix, levels, primaries, gamma, peak, depth, s, why));
        return s;
    }
}

TEST(colour_map_descriptions) {
    Source s;
    std::string why;
    CHECK(describe("bt.2020-ncl", "limited", "bt.2020", "hlg", 1000 / 203.0, 10, s, why));
    CHECK(s.trc == Trc::Hlg && s.depth == 10 && !s.fullRange && std::fabs(s.kr - 0.2627) < 1e-9);
    CHECK(std::fabs(s.peak - 1000 / 203.0) < 1e-9);
    CHECK(describe("bt.709", "full", "display-p3", "bt.1886", 1, 8, s, why));
    CHECK(s.fullRange && s.trc == Trc::Bt1886 && s.peak == 0 && s.prim[0] == 0.680);
    CHECK(describe("bt.709", "limited", "bt.709", "pq", 0, 10, s, why) && s.trc == Trc::Pq && s.peak == 0);
    CHECK(describe("bt.601", "limited", "bt.601-525", "srgb", 1, 8, s, why) && s.kr == 0.299);
    CHECK(describe("smpte-240m", "limited", "dci-p3", "gamma2.2", 1, 8, s, why) && s.prim[6] == 0.314);
    CHECK(describe("bt.2020-cl", "limited", "bt.470m", "linear", 1, 8, s, why));   // constant luminance: as ncl
    CHECK(!describe("ycgco", "limited", "bt.709", "bt.1886", 1, 8, s, why) && why == "matrix ycgco");
    CHECK(!describe("bt.709", "limited", "prophoto", "bt.1886", 1, 8, s, why) && why == "primaries prophoto");
    CHECK(!describe("bt.709", "limited", "bt.709", "s-log1", 1, 8, s, why) && why == "transfer s-log1");
    Tables t;
    CHECK(build(named("bt.2020-ncl", "bt.2020", "hlg", 0, 10), t, why));
    CHECK(t.flags == (CL_DEEP | CL_DITHER | CL_HDR | CL_HLG) && std::fabs(t.peak - 1000 / 203.0) < 1e-9);
    CHECK(t.data.size() == (size_t) CL_FLOATS);
    CHECK(build(named("bt.2020-ncl", "bt.2020", "pq", 0, 10), t, why) && std::fabs(t.peak - 10000 / 203.0) < 1e-9);
    CHECK(build(named("bt.709", "display-p3", "bt.1886", 0, 8), t, why) && t.flags == 0 && t.peak == 0);
    // mpv's constants: BT.2390 maps the peak to 1 (203 nit), HLG's OOTF factor at a luma of 1 is 1.000749
    CHECK(std::fabs(bt2390(1000 / 203.0, 1000 / 203.0) - 1.0) < 1e-6);
    CHECK(std::fabs(bt2390(0.05, 1000 / 203.0) - 0.05) < 1e-9);   // dark: untouched
    CHECK(std::fabs(pqOetf(pqEotf(0.5)) - 0.5) < 1e-9);
}

TEST(colour_map_kernel_against_mpv) {
    // colour.cl on the processor against the double-precision reference (mpv's GLSL), in the console's view
    struct Case { const char *name; Source s; };
    const Case cases[] = {
        {"HLG 1000 nit", named("bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, 10)},
        {"HDR10 1000 nit", named("bt.2020-ncl", "bt.2020", "pq", 1000 / 203.0, 10)},
        {"HDR10 4000 nit", named("bt.2020-ncl", "bt.2020", "pq", 4000 / 203.0, 10)},
        {"HDR10 no peak", named("bt.709", "bt.709", "pq", 0, 10)},
        {"BT.2020 SDR 10-bit", named("bt.2020-ncl", "bt.2020", "bt.1886", 0, 10)},
        {"Display P3 8-bit", named("bt.709", "display-p3", "bt.1886", 0, 8)},
        {"DCI-P3 8-bit full", named("bt.709", "dci-p3", "bt.1886", 0, 8, "full")},
        {"BT.470M 8-bit", named("bt.601", "bt.470m", "bt.1886", 0, 8)},
        {"linear 8-bit", named("bt.709", "bt.709", "linear", 0, 8)},
        {"sRGB P3 12-bit", named("bt.709", "display-p3", "srgb", 0, 12)},
    };
    const int w = 256, h = 64;
    for (const Case &c: cases) {
        Tables t;
        std::string why;
        CHECK(build(c.s, t, why));
        const std::vector<uint8_t> in = madePicture(w, h, c.s.depth, 7);
        const std::vector<uint8_t> out = twin(t, in, w, h, c.s.depth);
        if (c.s.fullRange) {
            continue;   // the reference reads limited range only; full range: the tables' scale (below)
        }
        colourref::W = w;
        colourref::H = h;
        colourref::D = c.s.depth;
        std::vector<uint8_t> ref(out.size());
        colourref::reference(c.s, t, in.data(), ref.data());
        colourref::Err e;
        e.add(ref.data(), out.data());
        if (!(e.psnr() >= 45 && e.p999() <= 4 && e.mx <= 8)) {
            fprintf(stderr, "  %s: PSNR %.1f p99.9 %.1f max %.1f\n", c.name, e.psnr(), e.p999(), e.mx);
        }
        CHECK(e.psnr() >= 45);
        CHECK(e.p999() <= 4);
        CHECK(e.mx <= 8);
    }
    // full range: the same picture read as full range is the limited one's codes, rescaled
    Tables lim, full;
    std::string why;
    CHECK(build(named("bt.709", "display-p3", "bt.1886", 0, 8), lim, why));
    CHECK(build(named("bt.709", "display-p3", "bt.1886", 0, 8, "full"), full, why));
    CHECK(std::fabs(full.data[CL_YSCALE] - 1 / 255.0) < 1e-7 && std::fabs(full.data[CL_COFF] + 128 / 255.0) < 1e-7);
    CHECK(std::fabs(lim.data[CL_YOFF] + 16 / 219.0) < 1e-7);
    // BT.709 SDR in, mapped: nothing changes beyond rounding (the identity of the whole chain)
    Tables same;
    CHECK(build(named("bt.709", "bt.709", "bt.1886", 0, 8), same, why));
    std::vector<uint8_t> in = madePicture(w, h, 8, 3);
    for (size_t i = 0; i < (size_t) w * h; i++) in[i] = (uint8_t) (64 + in[i] * 136 / 255);   // no channel clipped
    for (size_t i = (size_t) w * h; i < in.size(); i++) in[i] = (uint8_t) (128 + ((int) in[i] - 128) / 8);   // in gamut
    const std::vector<uint8_t> out = twin(same, in, w, h, 8);
    int worstY = 0;
    for (size_t i = 0; i < (size_t) w * h; i++) worstY = std::max(worstY, std::abs((int) in[i] - (int) out[i]));
    CHECK(worstY <= 1);
}

namespace {

    // the console's graphics processor as far as the converter sees it: it reads the real packets and runs colour.cl
    // as the processor's twin; it can refuse, hang, be slow or compute a wrong pixel
    struct FakeGpu : gpu::Device {
        std::map<uint8_t *, size_t> blocks;
        int maps = 0, failMapAt = 0, refuseAt = 0, hangAt = 0, wrongAt = 0, submissions = 0, workUs = 0, halvings = 0;
        bool keepMemory = false;
        std::string problem;
        uint64_t ticks = 1000;

        ~FakeGpu() override {
            for (auto &b: blocks) free(b.first);
        }

        bool open(std::string &info, std::string &error) override {
            info = "fake";
            error.clear();
            return true;
        }

        bool map(bool, size_t bytes, gpu::Memory &m, std::string &error) override {
            void *p = nullptr;
            if (++maps == failMapAt || posix_memalign(&p, 2u << 20, bytes) != 0) {
                error = "no memory";
                return false;
            }
            memset(p, 0xaa, bytes);
            m.data = static_cast<uint8_t *>(p);
            m.bytes = bytes;
            blocks[m.data] = bytes;
            mappedBytes += (long long) bytes;
            return true;
        }

        bool unmap(gpu::Memory &m) override {
            if (keepMemory) return false;
            blocks.erase(m.data);
            free(m.data);
            mappedBytes -= (long long) m.bytes;
            return true;
        }

        void fence() override {}

        double seconds() override {
            return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        void sleep(unsigned us) override { std::this_thread::sleep_for(std::chrono::microseconds(us)); }

        bool mapped(uint64_t at, size_t bytes) {
            const auto *p = reinterpret_cast<uint8_t *>((uintptr_t) at);
            for (auto &b: blocks) {
                if (p >= b.first && p + bytes <= b.first + b.second) return true;
            }
            return false;
        }

        void wrong(const std::string &what) {
            if (problem.empty()) problem = what;
        }

        int submit(const uint32_t *words, uint32_t bytes) override {
            const int n = ++submissions;
            if (n == refuseAt) return (int) 0x80d11000;
            const std::string own = pm4::checkOwn(words, bytes / 4);
            if (!own.empty()) wrong(own);
            if (workUs) std::this_thread::sleep_for(std::chrono::microseconds(workUs));
            uint32_t regs[0x400] = {};
            bool dispatched = false;
            const std::string e = pm4::walk(words, bytes / 4, [&](uint32_t op, const uint32_t *d, size_t c,
                                                                 uint32_t) -> std::string {
                switch (op) {
                    case pm4::SET_SH_REG:
                        for (size_t i = 1; i < c; i++) regs[d[0] + i - 1] = d[i];
                        return "";
                    case pm4::DISPATCH_DIRECT: {
                        const uint64_t code = (uint64_t) regs[pm4::PGM_LO + 1] << 40 | (uint64_t) regs[pm4::PGM_LO] << 8;
                        // NG28: colourFit (halved) or colourConvert, by where the program starts
                        const bool halving = mapped(code, 1) && code >= gpucolour::colourFit.start
                                             && mapped(code - gpucolour::colourFit.start, gpucolour::CODE_BYTES)
                                             && memcmp(reinterpret_cast<void *>((uintptr_t) (code - gpucolour::colourFit.start)),
                                                       gpucolour::CODE, gpucolour::CODE_BYTES) == 0;
                        const gpucolour::Kernel &k = halving ? gpucolour::colourFit : gpucolour::colourConvert;
                        halvings += halving ? 1 : 0;
                        if (!mapped(code, gpucolour::CODE_BYTES - k.start)
                            || memcmp(reinterpret_cast<void *>((uintptr_t) code), gpucolour::CODE + k.start,
                                      gpucolour::CODE_BYTES - k.start) != 0) {
                            return "another program";
                        }
                        if (regs[pm4::PGM_RSRC1] != k.rsrc1 || regs[pm4::PGM_RSRC1 + 1] != k.rsrc2
                            || regs[pm4::NUM_THREAD_X] != 64 || regs[pm4::TMPRING_SIZE] != 0) {
                            return "a wrong set-up";
                        }
                        const uint32_t r = pm4::USER_DATA_0 + k.argumentRegister;
                        const uint64_t at = (uint64_t) regs[r + 1] << 32 | regs[r];
                        if (!mapped(at, k.argumentBytes)) return "arguments outside of the memory";
                        gpucolour::ColourConvertArgs a;
                        memcpy(&a, reinterpret_cast<void *>((uintptr_t) at), sizeof(a));
                        const uint32_t height = d[1] * 2 * (halving ? 2 : 1);   // the source's
                        const size_t inBytes = (size_t) a.offV + a.pitchC * (height / 2);
                        const size_t outBytes = (size_t) a.doffV + a.dpitchC * (d[1]);
                        if (!mapped(a.src, inBytes) || !mapped(a.dst, outBytes) || !mapped(a.tables, CL_FLOATS * 4)
                            || d[0] * 64 * 4 < a.width / 2) {
                            return "pictures outside of the memory or too few groups";
                        }
                        // every item of every group, as the hardware runs them
                        for (uint32_t gy = 0; gy < d[1]; gy++) {
                            for (uint32_t gx = 0; gx < d[0]; gx++) {
                                for (uint32_t item = 0; item < 64; item++) {
                                    const uint32_t cx0 = 4 * (gx * 64 + item);
                                    if (cx0 >= a.width / 2) continue;
                                    (halving ? colourcl::fitBlock : colourcl::colourBlock)(
                                            reinterpret_cast<uint8_t *>((uintptr_t) a.src),
                                            reinterpret_cast<uint8_t *>((uintptr_t) a.dst),
                                            reinterpret_cast<float *>((uintptr_t) a.tables), a.pitchY, a.pitchC, a.offU,
                                            a.offV, a.dpitchY, a.dpitchC, a.doffU, a.doffV, cx0, gy, a.flags);
                                }
                            }
                        }
                        if (n == wrongAt) {   // a few pixels everywhere
                            for (size_t i = 0; i < outBytes; i += 97) {
                                reinterpret_cast<uint8_t *>((uintptr_t) a.dst)[i] ^= 0x40;
                            }
                        }
                        dispatched = true;
                        return "";
                    }
                    case pm4::EVENT_WRITE_EOP: {
                        const uint64_t to = (uint64_t) (d[2] & 0xffff) << 32 | d[1];
                        if (!mapped(to, 4)) return "a write outside of the memory";
                        if (d[2] >> 29 == pm4::WRITE_CLOCK) {
                            ticks += 300000;   // 3 ms of its own clock
                            *reinterpret_cast<uint64_t *>((uintptr_t) to) = ticks;
                            return "";
                        }
                        if (!dispatched) return "a label before the work";
                        if (n != hangAt && (hangAt == 0 || n < hangAt)) {
                            __atomic_store_n(reinterpret_cast<uint32_t *>((uintptr_t) to), d[3], __ATOMIC_RELEASE);
                        }
                        return "";
                    }
                    default: return "";
                }
            });
            if (!e.empty()) wrong(e);
            return 0;
        }
    };

    struct Frame {
        int w, h, depth;
        std::vector<uint8_t> in, out;
        colourgpu::Picture pic;
        colourgpu::Output o;

        Frame(int w, int h, int depth, unsigned seed) : w(w), h(h), depth(depth) {
            // padded strides, as FFmpeg's
            const int b = depth > 8 ? 2 : 1, sy = w * b + 64, sc = w / 2 * b + 32;
            const std::vector<uint8_t> made = madePicture(w, h, depth, seed);
            in.assign((size_t) sy * h + 2 * (size_t) sc * (h / 2), 0);
            const size_t U = (size_t) sy * h, V = U + (size_t) sc * (h / 2);
            for (int y = 0; y < h; y++) memcpy(&in[(size_t) y * sy], &made[(size_t) y * w * b], (size_t) w * b);
            const size_t mu = (size_t) w * h * b, mv = mu + (size_t) (w / 2) * (h / 2) * b;
            for (int y = 0; y < h / 2; y++) {
                memcpy(&in[U + (size_t) y * sc], &made[mu + (size_t) y * (w / 2) * b], (size_t) (w / 2) * b);
                memcpy(&in[V + (size_t) y * sc], &made[mv + (size_t) y * (w / 2) * b], (size_t) (w / 2) * b);
            }
            pic.plane[0] = in.data();
            pic.plane[1] = in.data() + U;
            pic.plane[2] = in.data() + V;
            pic.stride[0] = sy;
            pic.stride[1] = pic.stride[2] = sc;
            const int oy = w + 32, oc = w / 2 + 16;
            out.assign((size_t) oy * h + 2 * (size_t) oc * (h / 2), 0);
            o.plane[0] = out.data();
            o.plane[1] = out.data() + (size_t) oy * h;
            o.plane[2] = o.plane[1] + (size_t) oc * (h / 2);
            o.stride[0] = oy;
            o.stride[1] = o.stride[2] = oc;
            made_ = made;
        }

        std::vector<uint8_t> made_;

        // the result without the strides' padding
        std::vector<uint8_t> packed() const {
            std::vector<uint8_t> p((size_t) w * h * 3 / 2);
            for (int y = 0; y < h; y++) memcpy(&p[(size_t) y * w], o.plane[0] + (size_t) y * o.stride[0], (size_t) w);
            for (int y = 0; y < h / 2; y++) {
                memcpy(&p[(size_t) w * h + (size_t) y * (w / 2)], o.plane[1] + (size_t) y * o.stride[1], (size_t) w / 2);
                memcpy(&p[(size_t) w * h * 5 / 4 + (size_t) y * (w / 2)], o.plane[2] + (size_t) y * o.stride[2],
                       (size_t) w / 2);
            }
            return p;
        }
    };
}

TEST(colour_map_gpu_converter) {
    using colourgpu::Converter;
    using colourgpu::State;
    Tables hlg;
    std::string why, error;
    CHECK(build(named("bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, 10), hlg, why));
    {
        FakeGpu d;
        Converter c(&d);
        CHECK(c.state() == State::Closed);
        CHECK(!c.begin(hlg, 1916, 1080, why) && why.find("multiple of 8") != std::string::npos);
        CHECK(!c.begin(hlg, 3840, 2160, why) && d.blocks.empty());
        CHECK(c.begin(hlg, 640, 360, why));
        CHECK(c.state() == State::Checking && d.blocks.size() == 2);
        for (int i = 0; i < Converter::PUBLISH_EVERY; i++) {   // its numbers are published every so many pictures
            Frame f(640, 360, 10, 11 + i);
            CHECK(c.convert(f.pic, f.o, 1 / 24.0, error));
            // exactly the processor's result (the fake runs colour.cl's twin), the strides kept
            CHECK(f.packed() == twin(hlg, f.made_, 640, 360, 10));
            CHECK(f.o.plane[0][640] == 0 && f.o.plane[1][320] == 0);   // nothing written into the padding
        }
        const colourgpu::Stats s = c.stats();
        CHECK(c.state() == State::Working && s.pictures == Converter::PUBLISH_EVERY
              && s.checked == Converter::CHECKS);
        CHECK(s.largestDifference == 0 && s.gpuMeanMs > 2.9 && s.gpuMeanMs < 3.1 && s.intervalMs > 41 && s.intervalMs < 42);
        CHECK(d.problem.empty());
        if (!d.problem.empty()) fprintf(stderr, "  %s\n", d.problem.c_str());
        c.end();
        CHECK(c.state() == State::Closed && d.blocks.empty() && d.mappedBytes == 0);
        // 8-bit, another size: the same memory layout, no deep flag
        Tables p3;
        CHECK(build(named("bt.709", "display-p3", "bt.1886", 0, 8), p3, why));
        CHECK(c.begin(p3, 1920, 1080, why));
        Frame f(1920, 1080, 8, 5);
        CHECK(c.convert(f.pic, f.o, 0, error) && f.packed() == twin(p3, f.made_, 1920, 1080, 8));
        c.end();
        CHECK(d.problem.empty() && !c.broken());
    }
    {
        // a wrong pixel while it is checked: broken until the app ends, its memory given back
        FakeGpu d;
        d.wrongAt = 2;
        Converter c(&d);
        CHECK(c.begin(hlg, 640, 360, why));
        Frame f(640, 360, 10, 1);
        CHECK(c.convert(f.pic, f.o, 0, error));
        CHECK(!c.convert(f.pic, f.o, 0, error) && error.find("wrong pixel") != std::string::npos);
        CHECK(c.state() == State::Broken && c.broken());
        CHECK(!c.convert(f.pic, f.o, 0, error));
        c.end();
        CHECK(d.blocks.empty() && c.state() == State::Broken);
        CHECK(!c.begin(hlg, 640, 360, why) && why.find("wrong pixel") != std::string::npos && d.blocks.empty());
    }
    {
        // a refused command
        FakeGpu d;
        d.refuseAt = 1;
        Converter c(&d);
        CHECK(c.begin(hlg, 640, 360, why));
        Frame f(640, 360, 10, 1);
        CHECK(!c.convert(f.pic, f.o, 0, error) && error.find("refused") != std::string::npos && c.broken());
    }
    {
        // work that never ends: after the time-out the device is stuck, the memory kept (it may still be written)
        FakeGpu d;
        d.hangAt = 2;
        Converter c(&d);
        CHECK(c.begin(hlg, 640, 360, why));
        Frame f(640, 360, 10, 1);
        CHECK(c.convert(f.pic, f.o, 0, error));
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(!c.convert(f.pic, f.o, 0, error) && error == "work did not end in time");
        CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() >= Converter::TIMEOUT);
        CHECK(d.stuck && c.broken());
        c.end();
        CHECK(d.blocks.size() == 2);   // kept
        const int sent = d.submissions;
        Converter other(&d);           // nothing is sent to a stuck device any more
        CHECK(!other.begin(hlg, 640, 360, why) && d.submissions == sent);
    }
    {
        // slower than half the pictures' time: Slow for this file, not broken; the next file may try again
        FakeGpu d;
        d.workUs = 25000;   // 25 ms a picture of 1/50 s
        Converter c(&d);
        CHECK(c.begin(hlg, 64, 16, why));
        Frame f(64, 16, 10, 1);
        int done = 0;
        for (int i = 0; i < Converter::WINDOW + 2; i++) done += c.convert(f.pic, f.o, 1 / 50.0, error) ? 1 : 0;
        CHECK(c.state() == State::Slow && !c.broken() && done == Converter::WINDOW);
        CHECK(c.stats().reason.find("ms a picture of 20.0 ms") != std::string::npos);
        c.end();
        d.workUs = 0;
        CHECK(c.begin(hlg, 64, 16, why) && c.state() == State::Checking);
        CHECK(c.convert(f.pic, f.o, 1 / 50.0, error));
        c.end();
    }
    {
        // no memory: nothing kept
        FakeGpu d;
        d.failMapAt = 2;
        Converter c(&d);
        CHECK(!c.begin(hlg, 640, 360, why) && why == "no memory" && d.blocks.empty() && !c.broken());
    }
}

namespace {
    // NG28: the processor's halved picture (fitRows) of a made source sw x sh, packed (sw / 2 x sh / 2)
    std::vector<uint8_t> fitTwin(const Tables &t, const std::vector<uint8_t> &in, int sw, int sh, int depth) {
        const int ow = sw / 2, oh = sh / 2;
        std::vector<uint8_t> out((size_t) ow * oh * 3 / 2);
        fitRows(t.data.data(), t.flags, planes(const_cast<uint8_t *>(in.data()), sw, sh, depth > 8 ? 2 : 1),
                planes(out.data(), ow, oh, 1), (uint32_t) ow, 0, (uint32_t) oh / 2);
        return out;
    }

    // a made picture w x h shown twice as large: every sample repeated 2 x 2 (luma and chroma)
    std::vector<uint8_t> doubled(const std::vector<uint8_t> &half, int w, int h, int depth) {
        const int b = depth > 8 ? 2 : 1, W = 2 * w, H = 2 * h;
        std::vector<uint8_t> f((size_t) W * H * 3 / 2 * b);
        auto copy = [&](size_t to, size_t from) { memcpy(&f[to * b], &half[from * b], (size_t) b); };
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) copy((size_t) y * W + x, (size_t) (y / 2) * w + x / 2);
        for (int p = 0; p < 2; p++) {
            const size_t to0 = (size_t) W * H + (size_t) p * (W / 2) * (H / 2), from0 = (size_t) w * h + (size_t) p * (w / 2) * (h / 2);
            for (int y = 0; y < H / 2; y++)
                for (int x = 0; x < W / 2; x++) copy(to0 + (size_t) y * (W / 2) + x, from0 + (size_t) (y / 2) * (w / 2) + x / 2);
        }
        return f;
    }

    int sampleAt(const std::vector<uint8_t> &f, size_t i, int depth) {
        return depth > 8 ? (int) (f[2 * i] | f[2 * i + 1] << 8) : (int) f[i];
    }
}

// NG28: colour.cl's fitBlock (pictures larger than 1920x1088 halved on the way) on the processor
TEST(colour_map_fit_kernel) {
    std::string why;
    // a picture made twice as large (every sample 2 x 2): halved, exactly the converted original, HDR and 8-bit P3
    struct Case { const char *m, *p, *g; double peak; int depth; };
    for (const Case &c: {Case{"bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, 10}, Case{"bt.2020-ncl", "bt.2020", "pq", 4.926, 10},
                         Case{"bt.709", "display-p3", "bt.1886", 0, 8}}) {
        Tables t;
        CHECK(build(named(c.m, c.p, c.g, c.peak, c.depth), t, why));
        const std::vector<uint8_t> half = madePicture(64, 16, c.depth, 3);
        CHECK(fitTwin(t, doubled(half, 64, 16, c.depth), 128, 32, c.depth) == twin(t, half, 64, 16, c.depth));
    }
    // plain (no colour mapping): the means of 2 x 2 samples, in 8 bits (10-bit: dithered, within a level)
    for (int depth: {8, 10}) {
        Tables t;
        CHECK(build(named("bt.709", "bt.709", "bt.1886", 0, depth), t, why));
        t.flags |= CL_PLAIN;
        const int W = 128, H = 32, w = 64, h = 16;
        const std::vector<uint8_t> src = madePicture(W, H, depth, 7);
        const std::vector<uint8_t> out = fitTwin(t, src, W, H, depth);
        const double scale = depth > 8 ? 4.0 : 1.0;
        double worst = 0;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const double mean = (sampleAt(src, (size_t) (2 * y) * W + 2 * x, depth) + sampleAt(src, (size_t) (2 * y) * W + 2 * x + 1, depth)
                                     + sampleAt(src, (size_t) (2 * y + 1) * W + 2 * x, depth)
                                     + sampleAt(src, (size_t) (2 * y + 1) * W + 2 * x + 1, depth)) / 4.0 / scale;
                worst = std::max(worst, std::fabs(out[(size_t) y * w + x] - std::min(255.0, mean)));
            }
        }
        for (int p = 0; p < 2; p++) {
            const size_t s0 = (size_t) W * H + (size_t) p * (W / 2) * (H / 2), o0 = (size_t) w * h + (size_t) p * (w / 2) * (h / 2);
            for (int y = 0; y < h / 2; y++) {
                for (int x = 0; x < w / 2; x++) {
                    double sum = 0;
                    for (int k = 0; k < 4; k++) sum += sampleAt(src, s0 + (size_t) (2 * y + k / 2) * (W / 2) + 2 * x + k % 2, depth);
                    worst = std::max(worst, std::fabs(out[o0 + (size_t) y * (w / 2) + x] - std::min(255.0, sum / 4 / scale)));
                }
            }
        }
        CHECK(worst <= (depth > 8 ? 1.0 : 0.5 + 1e-3));
        if (worst > (depth > 8 ? 1.0 : 0.5 + 1e-3)) fprintf(stderr, "  plain %d-bit: worst %.3f\n", depth, worst);
    }
}

TEST(colour_map_fit_converter) {
    using colourgpu::Converter;
    using colourgpu::State;
    int ow = 0, oh = 0;
    std::string why, error;
    CHECK(Converter::fitSize(3840, 2160, ow, oh, why) && ow == 1920 && oh == 1080);
    CHECK(Converter::fitSize(3840, 1606, ow, oh, why) && ow == 1920 && oh == 802);   // the last 2 rows left out
    CHECK(Converter::fitSize(2560, 1440, ow, oh, why) && ow == 1280 && oh == 720);
    CHECK(!Converter::fitSize(1920, 1080, ow, oh, why) && why.find("not larger") != std::string::npos);
    CHECK(!Converter::fitSize(4096, 2160, ow, oh, why) && why.find("3840x2176") != std::string::npos);
    Tables hlg, plain;
    CHECK(build(named("bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, 10), hlg, why));
    CHECK(build(named("bt.709", "bt.709", "bt.1886", 0, 8), plain, why));
    plain.flags |= CL_PLAIN;
    FakeGpu d;
    Converter c(&d);
    CHECK(!c.begin(hlg, 1280, 720, why, true) && why.find("not larger") != std::string::npos && d.blocks.empty());
    CHECK(!c.begin(plain, 1280, 720, why) && why.find("another layout") != std::string::npos && d.blocks.empty());
    // 10-bit HLG, 2048 x 32 -> 1024 x 16: the fake runs colourFit, its result exactly the processor's
    CHECK(c.begin(hlg, 2048, 32, why, true));
    Frame dst(1024, 16, 8, 0);
    for (int i = 0; i < Converter::PUBLISH_EVERY; i++) {
        Frame f(2048, 32, 10, 20 + i);
        CHECK(c.convert(f.pic, dst.o, 1 / 24.0, error));
        CHECK(dst.packed() == fitTwin(hlg, f.made_, 2048, 32, 10));
        CHECK(dst.o.plane[0][1024] == 0 && dst.o.plane[1][512] == 0);   // nothing written into the padding
    }
    CHECK(d.halvings == Converter::PUBLISH_EVERY && c.state() == State::Working && c.stats().checked == Converter::CHECKS);
    CHECK(d.problem.empty());
    if (!d.problem.empty()) fprintf(stderr, "  %s\n", d.problem.c_str());
    c.end();
    CHECK(d.blocks.empty() && d.mappedBytes == 0);
    // a source width that leaves columns out (2056 -> 1024: 8 left), 8-bit plain
    CHECK(c.begin(plain, 2056, 34, why, true));
    {
        Frame f(2056, 34, 8, 5);
        Frame o(1024, 16, 8, 0);
        CHECK(c.convert(f.pic, o.o, 0, error));
        // the first 2048 x 32 of the source, halved
        std::vector<uint8_t> crop((size_t) 2048 * 32 * 3 / 2);
        for (int y = 0; y < 32; y++) memcpy(&crop[(size_t) y * 2048], &f.made_[(size_t) y * 2056], 2048);
        for (int p = 0; p < 2; p++)
            for (int y = 0; y < 16; y++)
                memcpy(&crop[(size_t) 2048 * 32 + (size_t) p * 1024 * 16 + (size_t) y * 1024],
                       &f.made_[(size_t) 2056 * 34 + (size_t) p * 1028 * 17 + (size_t) y * 1028], 1024);
        CHECK(o.packed() == fitTwin(plain, crop, 2048, 32, 8));
    }
    c.end();
    // the memory is sized for the picture: 10-bit 3840 x 2160 in, 1920 x 1080 out (~28 MB); a 1080p file after it
    // maps the usual size again
    CHECK(c.begin(hlg, 3840, 2160, why, true));
    CHECK(d.mappedBytes > 3840LL * 2160 * 3 + 1920 * 1080 * 3 / 2 && d.mappedBytes < 34LL << 20);
    c.end();
    CHECK(c.begin(hlg, 1920, 1080, why));
    CHECK(d.mappedBytes < 14LL << 20);
    c.end();
    // no memory for a 4K picture: refused, nothing kept, not broken (the file plays as before NG28)
    d.failMapAt = d.maps + 2;
    CHECK(!c.begin(hlg, 3840, 2160, why, true) && why == "no memory" && d.blocks.empty() && !c.broken());
}

TEST(colour_map_bridge_on_the_processor) {
    colourbridge::setProcessorForTests(false);
    CHECK(!colourbridge::usable());   // the PC has no graphics processor
    Frame f(64, 16, 10, 9);
    const uint8_t *const in[3] = {f.pic.plane[0], f.pic.plane[1], f.pic.plane[2]};
    uint8_t *const out[3] = {f.o.plane[0], f.o.plane[1], f.o.plane[2]};
    // without the processor allowed: the session only describes
    void *s = v7colour_open("bt.2020-ncl", "limited", "bt.2020", "hlg", 4.926108, 64, 16, 10);
    CHECK(s != nullptr && v7colour_convert(s, in, f.pic.stride, out, f.o.stride, 0.0, 0) == 0);
    colourbridge::Status st = colourbridge::status();
    CHECK(st.open && st.converted == 0 && st.described == 1 && st.refused == "no graphics processor");
    v7colour_close(s);
    CHECK(!colourbridge::status().open);

    colourbridge::setProcessorForTests(true);
    CHECK(colourbridge::usable());
    CHECK(colourbridge::armCapture(0.5, 1.0, 64, 16, 1));
    s = v7colour_open("bt.2020-ncl", "limited", "bt.2020", "hlg", 4.926108, 64, 16, 10);
    for (int i = 0; i < 3; i++) {
        CHECK(v7colour_convert(s, in, f.pic.stride, out, f.o.stride, 0.4 + 0.25 * i, 0.25) == 1);
    }
    Tables t;
    std::string why;
    CHECK(build(named("bt.2020-ncl", "bt.2020", "hlg", 4.926108, 10), t, why));
    CHECK(f.packed() == twin(t, f.made_, 64, 16, 10));
    st = colourbridge::status();
    CHECK(st.converted == 3 && st.described == 0 && st.refused.empty() && st.onProcessor);
    CHECK(colourbridge::summary(st).find("3 converted") != std::string::npos);
    // a second session takes over; the first converts no more
    void *s2 = v7colour_open("bt.709", "limited", "display-p3", "bt.1886", 0, 64, 16, 8);
    CHECK(v7colour_convert(s, in, f.pic.stride, out, f.o.stride, NAN, 0) == 0);
    v7colour_close(s);
    CHECK(colourbridge::status().open);   // the second one's
    v7colour_close(s2);
    CHECK(!colourbridge::status().open);
    // an unknown description, an odd size: only described
    s = v7colour_open("bt.709", "limited", "prophoto", "bt.1886", 0, 64, 16, 8);
    CHECK(colourbridge::status().refused == "primaries prophoto");
    v7colour_close(s);
    s = v7colour_open("bt.709", "limited", "display-p3", "bt.1886", 0, 60, 16, 8);
    CHECK(colourbridge::status().refused.find("multiple of 8") != std::string::npos);
    v7colour_close(s);
    // the capture: the pictures at media 0.65 and 0.9 s (the window and its room), each as NG20 showed it and converted
    const std::vector<colourbridge::Captured> c = colourbridge::takeCapture();
    CHECK(c.size() == 2 && !c[0].converted && c[1].converted && std::fabs(c[0].time - 0.65) < 1e-9);
    CHECK(c[1].yuv == f.packed());
    CHECK(c[0].yuv[0] == (uint8_t) ((((int) f.made_[0] | (int) f.made_[1] << 8) + 2) >> 2));   // 10 -> 8 bits, rounded
    CHECK(colourbridge::takeCapture().empty());
    // NG28: halved (fit) on the processor: 2048 x 32 -> 1024 x 16, exactly fitRows'
    {
        Frame big(2048, 32, 10, 4);
        Frame small(1024, 16, 8, 0);
        const uint8_t *const bin[3] = {big.pic.plane[0], big.pic.plane[1], big.pic.plane[2]};
        uint8_t *const sout[3] = {small.o.plane[0], small.o.plane[1], small.o.plane[2]};
        void *h = v7colour_open2("bt.2020-ncl", "limited", "bt.2020", "hlg", 4.926108, 2048, 32, 10, V7COLOUR_FIT);
        CHECK(v7colour_convert(h, bin, big.pic.stride, sout, small.o.stride, 0.0, 0) == 1);
        Tables th;
        CHECK(build(named("bt.2020-ncl", "bt.2020", "hlg", 4.926108, 10), th, why));
        CHECK(small.packed() == fitTwin(th, big.made_, 2048, 32, 10));
        st = colourbridge::status();
        CHECK(st.fit && st.outWidth == 1024 && st.outHeight == 16 && st.converted == 1 && st.refused.empty());
        CHECK(st.description.find("halved to 1024x16") != std::string::npos);
        v7colour_close(h);
        // plain without fit, fit of a picture that is not larger: only described (the filter halves it itself)
        h = v7colour_open2("bt.709", "limited", "bt.709", "bt.1886", 0, 2048, 32, 8, V7COLOUR_PLAIN);
        CHECK(colourbridge::status().refused.find("only for halved") != std::string::npos);
        v7colour_close(h);
        h = v7colour_open2("bt.709", "limited", "bt.709", "bt.1886", 0, 1280, 720, 8, V7COLOUR_FIT | V7COLOUR_PLAIN);
        st = colourbridge::status();
        CHECK(st.refused.find("not larger") != std::string::npos && st.outWidth == 640 && st.outHeight == 360);
        v7colour_close(h);
    }
    CHECK(!colourbridge::modesAvailable());   // the PC's tests have no FFmpeg filter
    colourbridge::setModesForTests(true);
    CHECK(colourbridge::modesAvailable());
    colourbridge::setModesForTests(false);
    colourbridge::setProcessorForTests(false);
}

TEST(colour_map_mpv_shader_source_lines) {
    CHECK(mpvmsg::shaderSourceLine("[  1] #version 100"));
    CHECK(mpvmsg::shaderSourceLine("[123] }"));
    CHECK(mpvmsg::shaderSourceLine("[1234] x"));
    CHECK(!mpvmsg::shaderSourceLine("fragment shader source:"));
    CHECK(!mpvmsg::shaderSourceLine("[ffmpeg] x"));
    CHECK(!mpvmsg::shaderSourceLine("[   ] x"));
    CHECK(!mpvmsg::shaderSourceLine("[ 12 x"));
    CHECK(!mpvmsg::shaderSourceLine(""));
}

// NG20-FIX2: the source of a missing shader, read before the miss is judged (Playback::judgeMiss). The sources are
// the ones the console's renderer (PacBrew's mpv 0.34.1) asked for and did not have, dumped by the shader oracle for
// the NG20 files' unconverted pictures; their line counts are the console's ("mpv's shader source: 60 lines not
// written" for P3 in NG20-FIX1's capture-colour-p3, 104 HLG, 103 HDR10, 46 RGB). The lines arrive as the console
// printed them: the renderer's header, "[%3d] <line>" each, the link log; another thread's line in between.
TEST(colour_map_missed_shader_source) {
    const char *src = getenv("PS4IPTV_SOURCE_DIR");
    if (src == nullptr) {
        std::printf("  (skipped: PS4IPTV_SOURCE_DIR not set)\n");
        return;
    }
    struct Case {
        const char *file;
        int lines;
        bool primaries;
    };
    for (const Case &c: {Case{"p3-raw.glsl", 60, true}, Case{"hlg-raw.glsl", 104, true},
                         Case{"hdr10-raw.glsl", 103, true}, Case{"rgb-raw.glsl", 46, false}}) {
        const std::string path = std::string(src) + "/../tests/v7-ng20fix2/missed-shaders/" + c.file;
        FILE *f = fopen(path.c_str(), "r");
        CHECK(f != nullptr);
        if (f == nullptr) {
            continue;
        }
        std::vector<std::string> lines;
        char buf[4096];
        while (fgets(buf, sizeof buf, f)) {
            std::string l = buf;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            lines.push_back(l);
        }
        fclose(f);
        CHECK_EQ((int) lines.size(), c.lines);
        mpvmsg::MissSource m;
        CHECK(!m.feed("libmpv_render", "shader link log (status=0): "));   // not reading: nothing
        m.start();
        CHECK(!m.feed("libmpv_render", "fragment shader source:"));
        for (size_t i = 0; i < lines.size(); i++) {
            char numbered[4200];
            snprintf(numbered, sizeof numbered, "[%3d] %s", (int) i + 1, lines[i].c_str());
            CHECK(!m.feed("libmpv_render", numbered));
            if (i == lines.size() / 2) {
                CHECK(!m.feed("cplayer", "AO: [sdl] 48000Hz stereo 2ch float"));   // another thread's line
            }
        }
        CHECK(m.reading);
        CHECK(m.feed("libmpv_render", "shader link log (status=0): "));
        CHECK(!m.reading);
        CHECK_EQ(m.primaries, c.primaries);
    }
    // a source cut short: the renderer's next line ends it all the same
    mpvmsg::MissSource m;
    m.start();
    CHECK(!m.feed("libmpv_render", "[  1] #version 100"));
    CHECK(m.feed("libmpv_render", "compile_attach_shader: type: vertex, sha: 0343CB3E"));
    CHECK(!m.primaries);
}
