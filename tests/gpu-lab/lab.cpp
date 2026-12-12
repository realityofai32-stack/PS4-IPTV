// SPDX-License-Identifier: GPL-3.0-only

#include "lab.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#include <vector>

#include "../../src/app/console_test.h"
#include "../../src/platform/fs.h"
#include "gpu.h"
#include "reference.h"

using consoletest::State;
using reference::Vector;

namespace {

#ifndef LAB_WIDTH
#define LAB_WIDTH 1920
#define LAB_HEIGHT 1080
#endif
    constexpr int W = LAB_WIDTH, H = LAB_HEIGHT;   // (the PC tests also use a smaller one)
    constexpr size_t PAD = reference::PICTURE_PAD;

    std::string format(const char *f, ...) __attribute__((format(printf, 1, 2)));

    std::string format(const char *f, ...) {
        char text[1200];
        va_list args;
        va_start(args, f);
        vsnprintf(text, sizeof(text), f, args);
        va_end(args);
        return text;
    }

    uint64_t at(const void *p) { return (uint64_t) (uintptr_t) p; }

    uint32_t groups(uint32_t items) { return (items + 63) / 64; }

    int rounds(int n) { return std::max(1, n * lab::percent / 100); }

    // ---- the log: every line is on disk before the next thing happens ------------------------------------------

    void say(const std::string &line) {
        const std::string text = format("%9.3f  ", platform::seconds()) + line + "\n";
        const int fd = open((platform::dataDir() + "gpulab.log").c_str(), O_WRONLY | O_CREAT | O_APPEND, 0666);
        if (fd >= 0) {
            if (write(fd, text.data(), text.size()) == (ssize_t) text.size()) {
                fsync(fd);
            }
            close(fd);
        }
    }

    void copyToUsb() {
        std::string text;
        if (!fs::readFile(platform::dataDir() + "gpulab.log", text, 4 * 1024 * 1024)) {
            return;
        }
        for (const std::string &drive: platform::usbDrives()) {
            if (fs::writeFileReplace(drive + "V7-GPULAB-results.txt", text)) {
                return;
            }
        }
    }

    // ---- helpers of the steps ----------------------------------------------------------------------------------

    struct Times {
        std::vector<double> values;   // seconds

        void add(double v) { values.push_back(v); }

        double at(double part) const {
            if (values.empty()) {
                return 0;
            }
            std::vector<double> v = values;
            std::sort(v.begin(), v.end());
            return v[std::min(v.size() - 1, (size_t) (part * (double) v.size()))];
        }

        std::string text() const {
            return format("p50 %.3f, p95 %.3f, worst %.3f ms (%u)", at(0.5) * 1e3, at(0.95) * 1e3, at(1) * 1e3,
                          (unsigned) values.size());
        }
    };

    struct Arena {
        const char *name = "";
        platform::Memory memory;
        size_t used = 0;

        template<typename T>
        T *take(size_t count) {
            const size_t bytes = (count * sizeof(T) + 255) / 256 * 256;
            if (memory.data == nullptr || used + bytes > memory.bytes) {
                return nullptr;
            }
            auto *p = reinterpret_cast<T *>(memory.data + used);
            used += bytes;
            return p;
        }
    };

    // a picture with two colour planes of half the size
    struct Frame {
        uint8_t *plane[3] = {};

        static constexpr size_t bytes() { return (size_t) W * H * 3 / 2 + 3 * PAD + 3 * 256; }

        bool take(Arena &a) {
            plane[0] = a.take<uint8_t>((size_t) W * H + PAD);
            plane[1] = a.take<uint8_t>((size_t) W * H / 4 + PAD);
            plane[2] = a.take<uint8_t>((size_t) W * H / 4 + PAD);
            return plane[0] && plane[1] && plane[2];
        }
    };

    constexpr int BX0 = W / 16, BY0 = H / 16, BX1 = W / 2 / 16, BY1 = H / 2 / 16, BX2 = W / 4 / 16, BY2 = H / 4 / 16;
    constexpr int RANGE2 = 4, RANGE1 = 2, RANGE0 = 1;
    constexpr uint32_t LAMBDA = 4;

    // all that one created picture needs
    struct Job {
        Frame first, second, out;
        uint8_t *half[2] = {}, *quarter[2] = {};
        Vector *zero = nullptr, *v2 = nullptr, *v1 = nullptr, *v0 = nullptr;

        bool take(Arena &a) {
            for (int i = 0; i < 2; i++) {
                half[i] = a.take<uint8_t>((size_t) W * H / 4 + PAD);
                quarter[i] = a.take<uint8_t>((size_t) W * H / 16 + PAD);
            }
            zero = a.take<Vector>((size_t) BX2 * BY2);
            v2 = a.take<Vector>((size_t) BX2 * BY2);
            v1 = a.take<Vector>((size_t) BX1 * BY1);
            v0 = a.take<Vector>((size_t) BX0 * BY0);
            return first.take(a) && second.take(a) && out.take(a) && half[1] && quarter[1] && v0;
        }
    };

    // the first and second test picture (colour planes: another part of the same texture)
    void drawInputs(Frame &first, Frame &second) {
        for (int i = 0; i < 3; i++) {
            const int s = i > 0 ? 1 : 0;
            reference::draw(first.plane[i], W >> s, W >> s, H >> s, 0);
            reference::draw(second.plane[i], W >> s, W >> s, H >> s, 2);
        }
    }

    void addJob(gpu::Gpu &g, const Job &j) {
        for (int i = 0; i < 2; i++) {
            gpukernels::HalveArgs a;
            a.in = at(i == 0 ? j.first.plane[0] : j.second.plane[0]);
            a.out = at(j.half[i]);
            a.inPitch = W / 4;
            a.outPitch = a.width = W / 2 / 4;
            g.dispatch(gpukernels::halve, a, groups(a.width), H / 2);
            a.in = at(j.half[i]);
            a.out = at(j.quarter[i]);
            a.inPitch = W / 2 / 4;
            a.outPitch = a.width = W / 4 / 4;
            g.dispatch(gpukernels::halve, a, groups(a.width), H / 4);
        }
        gpukernels::SearchArgs s;
        s.lambda = LAMBDA;
        s.cur = at(j.quarter[0]);
        s.ref = at(j.quarter[1]);
        s.pred = at(j.zero);
        s.out = at(j.v2);
        s.pitch = W / 4 / 4;
        s.width = W / 4;
        s.height = H / 4;
        s.blocksX = s.predPitch = BX2;
        s.predRows = BY2;
        s.range = RANGE2;
        g.dispatch(gpukernels::search, s, groups(BX2), BY2);
        s.cur = at(j.half[0]);
        s.ref = at(j.half[1]);
        s.pred = at(j.v2);
        s.out = at(j.v1);
        s.pitch = W / 2 / 4;
        s.width = W / 2;
        s.height = H / 2;
        s.blocksX = BX1;
        s.predShift = 1;
        s.range = RANGE1;
        g.dispatch(gpukernels::search, s, groups(BX1), BY1);
        s.cur = at(j.first.plane[0]);
        s.ref = at(j.second.plane[0]);
        s.pred = at(j.v1);
        s.out = at(j.v0);
        s.pitch = W / 4;
        s.width = W;
        s.height = H;
        s.blocksX = BX0;
        s.predPitch = BX1;
        s.predRows = BY1;
        s.range = RANGE0;
        g.dispatch(gpukernels::search, s, groups(BX0), BY0);
        for (int i = 0; i < 3; i++) {
            const uint32_t shift = i > 0 ? 1 : 0;
            gpukernels::BetweenArgs b;
            b.first = at(j.first.plane[i]);
            b.second = at(j.second.plane[i]);
            b.vectors = at(j.v0);
            b.out = at(j.out.plane[i]);
            b.pitch = b.width = (uint32_t) W >> shift;
            b.height = (uint32_t) H >> shift;
            b.outWords = b.width / 4;
            b.blocksX = BX0;
            b.blocksY = BY0;
            b.shift = shift;
            g.dispatch(gpukernels::between, b, groups(b.outWords), b.height);
        }
    }

    // the same on the processor, with the independent code
    struct Expected {
        std::vector<uint8_t> plane[3];
        std::vector<Vector> vectors;

        void make(const Job &j) {
            std::vector<uint8_t> first(j.first.plane[0], j.first.plane[0] + (size_t) W * H + PAD);
            std::vector<uint8_t> second(j.second.plane[0], j.second.plane[0] + (size_t) W * H + PAD);
            std::vector<uint8_t> half[2], quarter[2];
            for (int i = 0; i < 2; i++) {
                half[i].resize((size_t) W * H / 4);
                quarter[i].resize((size_t) W * H / 16);
                reference::halve((i == 0 ? first : second).data(), W, half[i].data(), W / 2, W / 2, H / 2);
                reference::halve(half[i].data(), W / 2, quarter[i].data(), W / 4, W / 4, H / 4);
            }
            std::vector<Vector> zero((size_t) BX2 * BY2), v2(zero.size()), v1((size_t) BX1 * BY1);
            vectors.resize((size_t) BX0 * BY0);
            reference::search(quarter[0].data(), quarter[1].data(), zero.data(), v2.data(), W / 4, W / 4, H / 4, BX2,
                              BY2, BX2, BY2, 0, RANGE2, LAMBDA);
            reference::search(half[0].data(), half[1].data(), v2.data(), v1.data(), W / 2, W / 2, H / 2, BX1, BY1,
                              BX2, BY2, 1, RANGE1, LAMBDA);
            reference::search(first.data(), second.data(), v1.data(), vectors.data(), W, W, H, BX0, BY0, BX1, BY1, 1,
                              RANGE0, LAMBDA);
            for (int i = 0; i < 3; i++) {
                const int s = i > 0 ? 1 : 0;
                const size_t size = (size_t) (W >> s) * (size_t) (H >> s);
                plane[i].resize(size);
                std::vector<uint8_t> a(j.first.plane[i], j.first.plane[i] + size);
                std::vector<uint8_t> b(j.second.plane[i], j.second.plane[i] + size);
                reference::between(a.data(), b.data(), vectors.data(), plane[i].data(), W >> s, W >> s, H >> s, BX0,
                                   BY0, s);
            }
        }

        // "" = identical
        std::string compare(const Job &j) const {
            if (memcmp(vectors.data(), j.v0, vectors.size() * sizeof(Vector)) != 0) {
                return "the vectors differ";
            }
            for (int i = 0; i < 3; i++) {
                if (memcmp(plane[i].data(), j.out.plane[i], plane[i].size()) != 0) {
                    return format("plane %d differs", i);
                }
            }
            return "";
        }
    };

    struct Result {
        State state = State::Failed;
        std::string text;
    };

    Result failed(const std::string &why) { return {State::Failed, why}; }

    Result passed(const std::string &text) { return {State::Passed, text}; }

    struct Lab {
        gpu::Gpu gpu;
        Arena garlic, onion;
        Expected expected;
        bool ready = false;

        // memory, and the kernels' code: nothing is sent to the GPU
        bool prepare(std::string &error) {
            if (ready) {
                return true;
            }
            if (platform::proConsole()) {
                error = "a PS4 Pro: this lab is made for the base PS4 only";
                return false;
            }
            garlic.name = "Garlic";
            onion.name = "Onion";
            constexpr size_t BYTES = 80u << 20;
            if (!gpu.open(error) || !platform::map(true, BYTES, garlic.memory, error)
                || !platform::map(false, BYTES, onion.memory, error)) {
                return false;
            }
            ready = true;
            return true;
        }

        ~Lab() {
            gpu.close();
            if (!gpu.isOpen()) {   // otherwise the GPU may still use it: the system takes it back at the end
                platform::unmap(garlic.memory);
                platform::unmap(onion.memory);
            }
        }

        Arena &fresh(Arena &a) {
            a.used = 0;
            return a;
        }

        // a whole job with the known pictures, in one kind of memory; the results are the processor's
        bool takeJob(Arena &a, Job &j) {
            if (!j.take(fresh(a))) {
                return false;
            }
            memset(j.zero, 0, sizeof(Vector) * BX2 * BY2);
            drawInputs(j.first, j.second);
            platform::fence();
            if (expected.vectors.empty()) {
                expected.make(j);
            }
            return true;
        }
    };

    // ---- the steps -----------------------------------------------------------------------------------------------

    // Loads the driver and finds its functions. Nothing of it is linked, so whatever is missing is a message in the log.
    Result driverStep(Lab &) {
        std::string info, error;
        if (!platform::openDriver(info, error)) {
            return failed(error);
        }
        return passed(info);
    }

    Result memoryStep(Lab &l) {
        for (Arena *a: {&l.garlic, &l.onion}) {
            auto *w = reinterpret_cast<volatile uint32_t *>(a->memory.data);
            const size_t words = a->memory.bytes / 4;
            for (size_t i = 0; i < words; i += 4099) {
                w[i] = (uint32_t) i ^ 0x1357u;
            }
            platform::fence();
            for (size_t i = 0; i < words; i += 4099) {
                if (w[i] != ((uint32_t) i ^ 0x1357u)) {
                    return failed(format("%s memory: word %u is wrong", a->name, (unsigned) i));
                }
            }
        }
        return passed(format("%u MB of each kind; %s", (unsigned) (l.garlic.memory.bytes >> 20),
                             l.gpu.stateInfo().c_str()));
    }

    // the first work that is sent: no program runs, only the clock and a label are written
    Result labelStep(Lab &l) {
        std::string error;
        l.gpu.begin();
        if (!l.gpu.run(error) || !l.gpu.calibrate(error)) {
            return failed(error);
        }
        Times wait;
        for (int i = 0; i < rounds(200); i++) {
            l.gpu.begin();
            if (!l.gpu.run(error)) {
                return failed(error);
            }
            wait.add(l.gpu.waited());
        }
        return passed(format("GPU clock %.3f MHz; empty work, sent to seen: %s", l.gpu.clock() / 1e6,
                             wait.text().c_str()));
    }

    Result fillWith(Lab &l, const gpu::Options &options, int count) {
        constexpr uint32_t N = 65536, GUARD = 64, SENTINEL = 0x5a5a5a5au;   // 1024 groups: all compute units get some
        std::vector<uint32_t> want(N);
        Times time;
        std::string error;
        for (Arena *a: {&l.garlic, &l.onion}) {
            auto *block = l.fresh(*a).take<uint32_t>(N + 2 * GUARD);
            if (block == nullptr) {
                return failed("no memory");
            }
            for (int round = 0; round < count; round++) {
                const uint32_t n = round % 2 ? N - 13 : N, seed = 0x01234567u * (uint32_t) (round + 1);
                for (uint32_t i = 0; i < N + 2 * GUARD; i++) {
                    block[i] = SENTINEL;
                }
                gpukernels::FillArgs args;
                args.out = at(block + GUARD);
                args.n = n;
                args.seed = seed;
                l.gpu.begin(options);
                l.gpu.dispatch(gpukernels::fill, args, groups(N));
                if (!l.gpu.run(error)) {
                    return failed(error);
                }
                time.add(l.gpu.gpuSeconds());
                reference::fill(want.data(), n, seed);
                for (uint32_t i = 0; i < N + 2 * GUARD; i++) {
                    const bool inside = i >= GUARD && i < GUARD + n;
                    if (block[i] != (inside ? want[i - GUARD] : SENTINEL)) {
                        return failed(format("%s memory, round %d: word %d is 0x%08x%s", a->name, round,
                                             (int) i - (int) GUARD, (unsigned) block[i],
                                             inside ? "" : " (outside of the result)"));
                    }
                }
            }
        }
        return passed(format("%d x 65536 numbers right, nothing else changed; GPU %s", 2 * count, time.text().c_str()));
    }

    Result fillStep(Lab &l) { return fillWith(l, gpu::Options(), rounds(20)); }

    Result noStateStep(Lab &l) {
        gpu::Options options;
        options.state = false;
        return fillWith(l, options, rounds(20));
    }

    Result copyStep(Lab &l) {
        constexpr uint32_t ITEMS = 1u << 20;   // 16 MB
        constexpr size_t BYTES = (size_t) ITEMS * 16;
        std::string text, error;
        for (Arena *from: {&l.garlic, &l.onion}) {
            for (Arena *to: {&l.garlic, &l.onion}) {
                l.fresh(*from);
                l.fresh(*to);
                auto *in = from->take<uint32_t>(BYTES / 4), *out = to->take<uint32_t>(BYTES / 4);
                if (in == nullptr || out == nullptr) {
                    return failed("no memory");
                }
                for (size_t i = 0; i < BYTES / 4; i++) {
                    in[i] = (uint32_t) i * 0x9e3779b1u;
                }
                Times time;
                for (int round = 0; round < rounds(12); round++) {
                    gpukernels::Copy16Args args;
                    args.in = at(in);
                    args.out = at(out);
                    args.n = ITEMS;
                    l.gpu.begin();
                    l.gpu.dispatch(gpukernels::copy16, args, groups(ITEMS));
                    if (!l.gpu.run(error)) {
                        return failed(error);
                    }
                    time.add(l.gpu.gpuSeconds());
                }
                for (size_t i = 0; i < BYTES / 4; i += i % 4096 == 0 ? 1 : 61) {   // a sample: reading Garlic is slow
                    if (out[i] != (uint32_t) i * 0x9e3779b1u) {
                        return failed(format("%s to %s: word %u is wrong", from->name, to->name, (unsigned) i));
                    }
                }
                const double best = time.at(0.5);
                text += format("%s%s to %s %.1f GB/s", text.empty() ? "" : ", ", from->name, to->name,
                               best > 0 ? (double) BYTES / best / 1e9 : 0.0);
            }
        }
        return passed("copied (each byte read and written once): " + text);
    }

    // The processor writes new numbers to the same place again and again, the GPU copies them, the processor reads the
    // copy: a cache that keeps old data on either side shows.
    Result cacheStep(Lab &l) {
        constexpr uint32_t ITEMS = 4096, WORDS = ITEMS * 4;
        std::string error;
        int done = 0;
        for (Arena *from: {&l.garlic, &l.onion}) {
            for (Arena *to: {&l.garlic, &l.onion}) {
                l.fresh(*from);
                l.fresh(*to);
                auto *in = from->take<uint32_t>(WORDS), *out = to->take<uint32_t>(WORDS);
                if (in == nullptr || out == nullptr) {
                    return failed("no memory");
                }
                for (uint32_t round = 1; round <= (uint32_t) rounds(100); round++, done++) {
                    for (uint32_t i = 0; i < WORDS; i++) {
                        in[i] = i * 31u ^ round * 0x9e3779b1u;
                    }
                    gpukernels::Copy16Args args;
                    args.in = at(in);
                    args.out = at(out);
                    args.n = ITEMS;
                    l.gpu.begin();
                    l.gpu.dispatch(gpukernels::copy16, args, groups(ITEMS));
                    if (!l.gpu.run(error)) {
                        return failed(error);
                    }
                    for (uint32_t i = 0; i < WORDS; i++) {
                        if (out[i] != (i * 31u ^ round * 0x9e3779b1u)) {
                            return failed(format("%s to %s, round %u: word %u is old or wrong", from->name, to->name,
                                                 (unsigned) round, (unsigned) i));
                        }
                    }
                }
            }
        }
        return passed(format("%d rounds, always the new numbers", done));
    }

    Result halveStep(Lab &l) {
        std::string text, error;
        for (Arena *a: {&l.garlic, &l.onion}) {
            l.fresh(*a);
            auto *in = a->take<uint8_t>((size_t) W * H + PAD), *out = a->take<uint8_t>((size_t) W * H / 4 + PAD);
            if (in == nullptr || out == nullptr) {
                return failed("no memory");
            }
            std::vector<uint8_t> source((size_t) W * H), want((size_t) W * H / 4);
            reference::draw(source.data(), W, W, H, 0);
            memcpy(in, source.data(), source.size());
            reference::halve(source.data(), W, want.data(), W / 2, W / 2, H / 2);
            Times time;
            for (int round = 0; round < rounds(50); round++) {
                gpukernels::HalveArgs args;
                args.in = at(in);
                args.out = at(out);
                args.inPitch = W / 4;
                args.outPitch = args.width = W / 2 / 4;
                l.gpu.begin();
                l.gpu.dispatch(gpukernels::halve, args, groups(args.width), H / 2);
                if (!l.gpu.run(error)) {
                    return failed(error);
                }
                time.add(l.gpu.gpuSeconds());
            }
            if (memcmp(out, want.data(), want.size()) != 0) {
                return failed(format("%s memory: the picture differs", a->name));
            }
            text += format("%s%s %s", text.empty() ? "" : "; ", a->name, time.text().c_str());
        }
        return passed("1080p to half size identical; GPU: " + text);
    }

    Result searchStep(Lab &l) {
        std::string text, error;
        std::vector<uint8_t> first((size_t) W * H), second((size_t) W * H);
        reference::draw(first.data(), W, W, H, 0);
        reference::draw(second.data(), W, W, H, 2);
        std::vector<Vector> pred((size_t) BX0 * BY0), want(pred.size());
        for (size_t i = 0; i < pred.size(); i++) {   // near the movement, or far off and beyond the picture
            const int x = (int) (i % BX0) * 16 + 8, y = (int) (i / BX0) * 16 + 8;
            pred[i] = reference::movement(x, y, W, H);
            pred[i].x = (int16_t) (pred[i].x + (int) (i % 5) - 2);
            if (i % 11 == 0) {
                pred[i].x = (int16_t) (i % 2 ? 3000 : -3000);
                pred[i].y = (int16_t) (i % 3 ? 2000 : -2000);
            }
        }
        for (Arena *a: {&l.garlic, &l.onion}) {
            l.fresh(*a);
            auto *cur = a->take<uint8_t>((size_t) W * H + PAD), *ref = a->take<uint8_t>((size_t) W * H + PAD);
            auto *from = a->take<Vector>(pred.size()), *out = a->take<Vector>(pred.size());
            if (out == nullptr) {
                return failed("no memory");
            }
            memcpy(cur, first.data(), first.size());
            memcpy(ref, second.data(), second.size());
            memcpy(from, pred.data(), pred.size() * sizeof(Vector));
            for (int range: {1, 4}) {
                Times time;
                for (int round = 0; round < rounds(20); round++) {
                    gpukernels::SearchArgs args;
                    args.cur = at(cur);
                    args.ref = at(ref);
                    args.pred = at(from);
                    args.out = at(out);
                    args.pitch = W / 4;
                    args.width = W;
                    args.height = H;
                    args.blocksX = args.predPitch = BX0;
                    args.predRows = BY0;
                    args.range = (uint32_t) range;
                    args.lambda = LAMBDA;
                    l.gpu.begin();
                    l.gpu.dispatch(gpukernels::search, args, groups(BX0), BY0);
                    if (!l.gpu.run(error)) {
                        return failed(error);
                    }
                    time.add(l.gpu.gpuSeconds());
                }
                reference::search(first.data(), second.data(), pred.data(), want.data(), W, W, H, BX0, BY0, BX0, BY0,
                                  0, range, LAMBDA);
                if (memcmp(out, want.data(), want.size() * sizeof(Vector)) != 0) {
                    return failed(format("%s memory, range %d: the vectors differ", a->name, range));
                }
                text += format("%s%s, %d positions: %s", text.empty() ? "" : "; ", a->name,
                               (2 * range + 1) * (2 * range + 1), time.text().c_str());
            }
        }
        return passed(format("%d blocks of 1080p identical; GPU: ", BX0 * BY0) + text);
    }

    Result betweenStep(Lab &l) {
        std::string text, error;
        for (Arena *a: {&l.garlic, &l.onion}) {
            Job j;
            if (!l.takeJob(*a, j)) {
                return failed("no memory");
            }
            std::vector<Vector> v((size_t) BX0 * BY0);
            for (size_t i = 0; i < v.size(); i++) {   // odd, even, and far beyond the picture
                v[i].x = (int16_t) ((int) (i * 7919 % 97) - 48);
                v[i].y = (int16_t) ((int) (i * 104729 % 61) - 30);
            }
            memcpy(j.v0, v.data(), v.size() * sizeof(Vector));
            Times time;
            for (int round = 0; round < rounds(30); round++) {
                l.gpu.begin();
                for (int i = 0; i < 3; i++) {
                    const uint32_t shift = i > 0 ? 1 : 0;
                    gpukernels::BetweenArgs b;
                    b.first = at(j.first.plane[i]);
                    b.second = at(j.second.plane[i]);
                    b.vectors = at(j.v0);
                    b.out = at(j.out.plane[i]);
                    b.pitch = b.width = (uint32_t) W >> shift;
                    b.height = (uint32_t) H >> shift;
                    b.outWords = b.width / 4;
                    b.blocksX = BX0;
                    b.blocksY = BY0;
                    b.shift = shift;
                    l.gpu.dispatch(gpukernels::between, b, groups(b.outWords), b.height);
                }
                if (!l.gpu.run(error)) {
                    return failed(error);
                }
                time.add(l.gpu.gpuSeconds());
            }
            for (int i = 0; i < 3; i++) {
                const int s = i > 0 ? 1 : 0;
                const size_t size = (size_t) (W >> s) * (size_t) (H >> s);
                std::vector<uint8_t> x(j.first.plane[i], j.first.plane[i] + size),
                        y(j.second.plane[i], j.second.plane[i] + size), want(size);
                reference::between(x.data(), y.data(), v.data(), want.data(), W >> s, W >> s, H >> s, BX0, BY0, s);
                if (memcmp(want.data(), j.out.plane[i], size) != 0) {
                    return failed(format("%s memory: plane %d differs", a->name, i));
                }
            }
            text += format("%s%s %s", text.empty() ? "" : "; ", a->name, time.text().c_str());
        }
        return passed("a 1080p picture with its colours identical; GPU: " + text);
    }

    // Everything one created picture needs, in one list of work. How long it takes, and whether it is identical.
    Result jobStep(Lab &l) {
        std::string text, error;
        for (Arena *a: {&l.garlic, &l.onion}) {
            Job j;
            if (!l.takeJob(*a, j)) {
                return failed("no memory");
            }
            Times work, wait;
            for (int round = 0; round < rounds(60); round++) {
                memset(j.v0, 0xee, sizeof(Vector) * BX0 * BY0);
                l.gpu.begin();
                addJob(l.gpu, j);
                if (!l.gpu.run(error)) {
                    return failed(error);
                }
                work.add(l.gpu.gpuSeconds());
                wait.add(l.gpu.waited());
            }
            const std::string wrong = l.expected.compare(j);
            if (!wrong.empty()) {
                return failed(format("%s memory: %s", a->name, wrong.c_str()));
            }
            text += format("%s%s: GPU %s; sent to seen p95 %.3f ms", text.empty() ? "" : "; ", a->name,
                           work.text().c_str(), wait.at(0.95) * 1e3);
        }
        return passed("search at 3 sizes and one created 1080p picture identical. " + text);
    }

    Result sustainedStep(Lab &l) {
        Job j;
        if (!l.takeJob(l.onion, j)) {
            return failed("no memory");
        }
        Times work, wait;
        int late = 0;
        std::string error;
        const double start = platform::seconds();
        const int count = rounds(500);
        for (int i = 0; i < count; i++) {   // 50 a second, 10 seconds
            const double due = start + i * 0.02;
            const double now = platform::seconds();
            if (due > now) {
                platform::sleep((unsigned) ((due - now) * 1e6));
            }
            memset(j.out.plane[0] + (size_t) (i % H) * W, i & 255, W);   // what is there must be written anew
            l.gpu.begin();
            addJob(l.gpu, j);
            if (!l.gpu.run(error)) {
                return failed(format("picture %d: %s", i, error.c_str()));
            }
            work.add(l.gpu.gpuSeconds());
            wait.add(l.gpu.waited());
            late += platform::seconds() > due + 0.02;
            const std::string wrong = l.expected.compare(j);
            if (!wrong.empty()) {
                return failed(format("picture %d: %s", i, wrong.c_str()));
            }
        }
        return passed(format("%d pictures, 50 a second, all identical, %d late; GPU %s; sent to seen %s", count, late,
                             work.text().c_str(), wait.text().c_str()));
    }

    Result queueStep(Lab &l) {
        std::string error;
        if (!l.gpu.openQueue(error)) {
            return failed(error);
        }
        gpu::Options options;
        options.queue = true;
        Result r = fillWith(l, options, rounds(10));
        if (r.state != State::Passed) {
            return r;   // (with unfinished work the queue stays: the console has to be restarted)
        }
        Job j;
        Times work, wait;
        if (!l.takeJob(l.onion, j)) {
            return failed("no memory");
        }
        for (int i = 0; i < rounds(60); i++) {
            memset(j.v0, 0xee, sizeof(Vector) * BX0 * BY0);
            l.gpu.begin(options);
            addJob(l.gpu, j);
            if (!l.gpu.run(error)) {
                return failed(error);
            }
            work.add(l.gpu.gpuSeconds());
            wait.add(l.gpu.waited());
        }
        const std::string wrong = l.expected.compare(j);
        if (!wrong.empty()) {
            return failed(wrong);
        }
        if (!l.gpu.closeQueue(error)) {
            return failed(error);
        }
        return passed(r.text + "; whole pictures identical: GPU " + work.text() + "; sent to seen " + wait.text());
    }

    // ---- together with Piglet, the console's OpenGL library that draws V7 -------------------------------------------

    enum class Where { SameThread, OtherThread, OtherThreadQueue };

    struct Beside {
        Lab &lab;
        Job job;
        gpu::Options options;
        std::string error;
        Times work, wait;
        int made = 0;
        std::atomic<bool> stop{false};

        explicit Beside(Lab &l) : lab(l) {}

        void one() {
            if (!error.empty()) {
                return;
            }
            memset(job.v0, 0xee, sizeof(Vector) * BX0 * BY0);
            lab.gpu.begin(options);
            addJob(lab.gpu, job);
            if (!lab.gpu.run(error)) {
                return;
            }
            work.add(lab.gpu.gpuSeconds());
            wait.add(lab.gpu.waited());
            error = lab.expected.compare(job);
            made++;
        }
    };

    Result besidePiglet(Lab &l, Where where) {
        std::string error;
        if (!platform::openWindow(error)) {
            return failed(error);
        }
        Beside b(l);
        b.options.state = false;   // Piglet keeps its own state
        b.options.done = false;    // and ends its pictures itself
        b.options.queue = where == Where::OtherThreadQueue;
        if (!l.takeJob(l.onion, b.job)) {
            return failed("no memory");
        }
        Times alone, frames;
        double last = 0;
        const int before = rounds(120), shown = rounds(600);
        for (int i = 0; i < before; i++) {   // what Piglet does without any of it
            if (!platform::drawPicture(i, nullptr, nullptr, error)) {
                return failed("before any work: " + error);
            }
            const double now = platform::seconds();
            if (i > 10) {
                alone.add(now - last);
            }
            last = now;
        }
        if (b.options.queue && !l.gpu.openQueue(error)) {
            return failed(error);
        }
        pthread_t thread{};
        bool started = false;
        if (where != Where::SameThread) {
            pthread_attr_t attributes;   // the PS4's default stack can be very small
            pthread_attr_init(&attributes);
            pthread_attr_setstacksize(&attributes, 512 * 1024);
            started = pthread_create(&thread, &attributes, [](void *p) -> void * {
                auto &beside = *static_cast<Beside *>(p);
                while (!beside.stop && beside.error.empty()) {
                    beside.one();
                    platform::sleep(2000);
                }
                return nullptr;
            }, &b) == 0;
            // (not destroyed: it is a small local object, and nothing that is proven on the console imports that)
            if (!started) {
                return failed("no thread");
            }
        }
        last = platform::seconds();
        for (int i = 0; i < shown && error.empty(); i++) {
            const bool own = where == Where::SameThread;
            platform::drawPicture(before + i, own ? [](void *p) { static_cast<Beside *>(p)->one(); } : nullptr,
                                  own ? &b : nullptr, error);
            const double now = platform::seconds();
            if (i > 10) {
                frames.add(now - last);
            }
            last = now;
            if (own && !b.error.empty()) {
                break;
            }
        }
        b.stop = true;
        if (started) {
            pthread_join(thread, nullptr);
        }
        if (!error.empty()) {
            return failed("Piglet: " + error);
        }
        if (!b.error.empty()) {
            return failed("the GPU work: " + b.error);
        }
        if (b.options.queue && !l.gpu.closeQueue(error)) {
            return failed(error);
        }
        if (b.made < rounds(50)) {
            return failed(format("only %d pictures were made", b.made));
        }
        int slow = 0;
        for (double v: frames.values) {
            slow += v > 0.025;
        }
        return passed(format("%d pictures made beside %d shown, all identical, pixels read back right; shown every %s "
                             "(alone %s), %d late; GPU %s; sent to seen %s", b.made, shown, frames.text().c_str(),
                             alone.text().c_str(), slow, b.work.text().c_str(), b.wait.text().c_str()));
    }

    Result pigletStep(Lab &l) { return besidePiglet(l, Where::SameThread); }

    Result pigletThreadStep(Lab &l) { return besidePiglet(l, Where::OtherThread); }

    Result pigletQueueStep(Lab &l) { return besidePiglet(l, Where::OtherThreadQueue); }

    // ---- their order -----------------------------------------------------------------------------------------------

    struct Step {
        const char *id;
        std::vector<const char *> needs;   // these must have passed
        Result (*run)(Lab &);
    };

    const std::vector<Step> &steps() {
        static const std::vector<Step> all = {
                {"driver",        {},                                  driverStep},
                {"memory",        {"driver"},                          memoryStep},
                {"label",         {"memory"},                          labelStep},
                {"fill",          {"label"},                           fillStep},
                {"copy",          {"fill"},                            copyStep},
                {"caches",        {"fill"},                            cacheStep},
                {"halve",         {"fill"},                            halveStep},
                {"search",        {"fill"},                            searchStep},
                {"between",       {"fill"},                            betweenStep},
                {"job",           {"caches", "halve", "search", "between"}, jobStep},
                {"sustained",     {"job"},                             sustainedStep},
                {"no-state",      {"fill"},                            noStateStep},
                {"queue",         {"job"},                             queueStep},
                {"piglet",        {"job", "no-state"},                 pigletStep},
                {"piglet-thread", {"piglet"},                          pigletThreadStep},
                {"piglet-queue",  {"piglet", "queue"},                 pigletQueueStep},
        };
        return all;
    }
}

namespace lab {

    int percent = 100;

    End run(const std::string &build) {
        std::vector<std::string> ids;
        for (const Step &s: steps()) {
            ids.emplace_back(s.id);
        }
        consoletest::Journal journal(platform::dataDir() + "journal.txt", build, ids);
        const bool again = journal.load();
        say(format("=== V7 GPU lab, build %s, %s%s", build.c_str(), platform::system().c_str(),
                   again ? ", continued" : ""));
        for (const Step &s: steps()) {
            if (again && journal.state(s.id) == State::Crashed) {
                say(format("%s: closed the lab (not run again)", s.id));
            }
        }
        copyToUsb();
        Lab l;
        std::string error;
        bool prepared = false, tried = false;
        for (std::string id = journal.next(); !id.empty(); id = journal.next()) {
            const Step &s = *std::find_if(steps().begin(), steps().end(), [&](const Step &o) { return id == o.id; });
            Result r;
            const char *missing = nullptr;
            for (const char *need: s.needs) {
                if (journal.state(need) != State::Passed) {
                    missing = need;
                    break;
                }
            }
            if (missing != nullptr) {
                r = {State::Skipped, format("needs %s: %s", missing, consoletest::stateName(journal.state(missing)))};
            } else {
                if (!journal.begin(s.id)) {   // not on disk: a crash could not be noticed
                    say("the journal could not be written: stopped");
                    platform::notify("V7 GPU lab: stopped (cannot save its progress)");
                    return End::Finished;
                }
                say(format("--- %s", s.id));
                copyToUsb();
                if (strcmp(s.id, "driver") == 0) {
                    r = s.run(l);   // (nothing else may happen before it)
                } else {
                    if (!tried) {
                        // After a restart the driver was found in an earlier run, but not in this one.
                        tried = true;
                        std::string info;
                        prepared = platform::openDriver(info, error) && l.prepare(error);
                    }
                    r = prepared ? s.run(l) : failed(error);
                }
            }
            journal.finish(s.id, r.state, r.text);
            say(format("%s: %s - %s", s.id, consoletest::stateName(r.state), r.text.c_str()));
            copyToUsb();
            if (l.gpu.stuck()) {
                say("the GPU did not finish this work. Restart the console, then start the lab again: it goes on "
                    "with the next step");
                copyToUsb();
                return End::RestartConsole;
            }
        }
        say(format("=== finished: %d passed, %d failed, %d closed the lab, %d skipped", journal.count(State::Passed),
                   journal.count(State::Failed), journal.count(State::Crashed), journal.count(State::Skipped)));
        copyToUsb();
        return End::Finished;
    }
}
