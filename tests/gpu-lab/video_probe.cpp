// SPDX-License-Identifier: GPL-3.0-only
#include "video_probe.h"

#include "gpu.h"
#include "reference.h"
#include "../../src/player/enhance/kernels.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <new>
#include <vector>

namespace gpuprobe {
    namespace {
        constexpr unsigned WIDTH = 1920, HEIGHT = 1080, LANES = 64;
        constexpr size_t ALIGN = 256, GUARD = 64;
        constexpr uint8_t MARK = 0xa9;

        uint32_t groups(unsigned items) { return (items + LANES - 1) / LANES; }
        uint64_t address(const void *p) { return reinterpret_cast<uintptr_t>(p); }

        struct Slice {
            uint8_t *data = nullptr;
            size_t bytes = 0;

            void clear() const { memset(data - GUARD, MARK, bytes + 2 * GUARD); }

            bool check(const char *name, const void *expected, std::string &error) const {
                const auto *want = static_cast<const uint8_t *>(expected);
                for (size_t i = 0; i < GUARD; ++i) {
                    if (data[-static_cast<ptrdiff_t>(i + 1)] != MARK || data[bytes + i] != MARK) {
                        error = std::string(name) + ": guard changed at distance " + std::to_string(i + 1);
                        return false;
                    }
                }
                if (memcmp(want, data, bytes) != 0) {
                    const auto different = std::mismatch(want, want + bytes, data);
                    char detail[96];
                    snprintf(detail, sizeof(detail), " byte %zu: read %u, expected %u",
                             static_cast<size_t>(different.first - want), *different.second, *different.first);
                    error = name + std::string(detail);
                    return false;
                }
                return true;
            }
        };

        class Memory {
        public:
            bool open(bool garlic, size_t bytes, std::string &error) { return platform::map(garlic, bytes, mapped, error); }

            Slice take(size_t bytes) {
                const size_t body = (next + GUARD + ALIGN - 1) & ~(ALIGN - 1);
                if (body + bytes + GUARD > mapped.bytes) {
                    return {};
                }
                next = body + bytes + GUARD;
                Slice s{mapped.data + body, bytes};
                s.clear();
                return s;
            }

            bool finish(gpu::Gpu &gpu, bool passed, std::string &result) {
                if (gpu.stuck()) {
                    platform::trace("VIDEO mappings retained while GPU completion is uncertain");
                    return false;
                }
                if (!platform::unmap(mapped)) {
                    result += "; video memory cleanup failed";
                    return false;
                }
                return passed;
            }

        private:
            platform::Memory mapped;
            size_t next = 0;
        };

        void halve(gpu::Gpu &gpu, Slice from, Slice to, unsigned width, unsigned height) {
            gpukernels::HalveArgs args{};
            args.in = address(from.data);
            args.out = address(to.data);
            args.inPitch = width / 4;
            args.outPitch = args.width = width / 8;
            gpu.dispatch(gpukernels::halve, args, groups(args.width), height / 2);
        }

        template<size_t N>
        double p95(std::array<double, N> values) {
            std::sort(values.begin(), values.end());
            return values[(N * 95 + 99) / 100 - 1] * 1000;
        }

        bool transferRounds(gpu::Gpu &gpu, Memory &memory, std::string &result) {
            const size_t pixels = WIDTH * HEIGHT;
            const Slice input = memory.take(pixels), copy = memory.take(pixels), half = memory.take(pixels / 4),
                        quarter = memory.take(pixels / 16);
            if (quarter.data == nullptr) {
                result = "video transfer buffers did not fit";
                return false;
            }
            std::vector<uint8_t> source(pixels), wantHalf(half.bytes), wantQuarter(quarter.bytes);
            std::vector<uint8_t> cpuCopy(copy.bytes), cpuHalf(half.bytes), cpuQuarter(quarter.bytes);
            auto prepare = [&](unsigned round) {
                // Each entire source changes even though the GPU addresses stay the same.
                for (unsigned y = 0; y < HEIGHT; ++y) {
                    for (unsigned x = 0; x < WIDTH; ++x) {
                        source[y * WIDTH + x] = static_cast<uint8_t>(reference::noise(x + round * 67, y));
                    }
                }
                reference::halve(source.data(), WIDTH, wantHalf.data(), WIDTH / 2, WIDTH / 2, HEIGHT / 2);
                reference::halve(wantHalf.data(), WIDTH / 2, wantQuarter.data(), WIDTH / 4, WIDTH / 4, HEIGHT / 4);
            };
            auto submit = [&](bool trace) {
                gpu::Options options;
                options.trace = trace;
                gpu.begin(options);
                gpukernels::Copy16Args args{};
                args.in = address(input.data);
                args.out = address(copy.data);
                args.n = pixels / 16;
                gpu.dispatch(gpukernels::copy16, args, groups(args.n));
                halve(gpu, copy, half, WIDTH, HEIGHT);
                halve(gpu, half, quarter, WIDTH / 2, HEIGHT / 2);
                return gpu.run(result);
            };
            auto check = [&] {
                return copy.check("1080p copy", source.data(), result) && half.check("half", wantHalf.data(), result)
                       && quarter.check("quarter", wantQuarter.data(), result)
                       && input.check("read-only luma", source.data(), result);
            };
            prepare(0);
            memcpy(input.data, source.data(), source.size());
            if (!platform::trace("BEFORE 1080p copy and two dependent GPU downsamples") || !submit(true)
                || !platform::trace("BEFORE compare all luma pixels, guard bytes, and read-only input") || !check()) {
                return false;
            }
            platform::trace("AFTER compare luma PASS");
            constexpr size_t ROUNDS = 12;
            std::array<double, ROUNDS> gpuTime{}, service{}, upload{}, readback{}, total{}, cpu{};
            if (!platform::trace("BEFORE timed batch (%zu byte-verified inputs, same GPU addresses)", ROUNDS)) {
                return false;
            }
            for (unsigned round = 0; round < ROUNDS; ++round) {
                prepare(round + 1);
                const double start = platform::seconds();
                memcpy(input.data, source.data(), source.size());
                const double sent = platform::seconds();
                if (!submit(false)) {
                    result = "transfer round " + std::to_string(round + 1) + ": " + result;
                    return false;
                }
                const double fenced = platform::seconds();
                memcpy(cpuCopy.data(), copy.data, copy.bytes);
                memcpy(cpuHalf.data(), half.data, half.bytes);
                memcpy(cpuQuarter.data(), quarter.data, quarter.bytes);
                const double read = platform::seconds();
                upload[round] = sent - start;
                readback[round] = read - fenced;
                total[round] = read - start;
                if (cpuCopy != source || cpuHalf != wantHalf || cpuQuarter != wantQuarter || !check()) {
                    if (result.empty()) result = "transfer readback differed outside the direct mapping";
                    return false;
                }
                // Same luma work using the player's normal vectorized CPU implementation and WB memory.
                const enhance::Plane big{cpuCopy.data(), WIDTH, WIDTH, HEIGHT};
                const enhance::Plane mid{cpuHalf.data(), WIDTH / 2, WIDTH / 2, HEIGHT / 2};
                const enhance::Plane small{cpuQuarter.data(), WIDTH / 4, WIDTH / 4, HEIGHT / 4};
                const double cpuStart = platform::seconds();
                memcpy(cpuCopy.data(), source.data(), source.size());
                enhance::kernel::half(big, mid, 0, mid.height);
                enhance::kernel::half(mid, small, 0, small.height);
                cpu[round] = platform::seconds() - cpuStart;
                if (cpuCopy != source || cpuHalf != wantHalf || cpuQuarter != wantQuarter) {
                    result = "player CPU resize path differed from the scalar reference";
                    return false;
                }
                gpuTime[round] = gpu.gpuSeconds();
                service[round] = gpu.waited();
            }
            const double kernelMs = p95(gpuTime);
            const double bytes = 2 * copy.bytes + (pixels + half.bytes) + (half.bytes + quarter.bytes);
            platform::trace("Luma p95 upload %.3f ms, mapped-to-CPU memcpy %.3f ms, complete %.3f ms, "
                            "vectorized CPU copy + resize %.3f ms; %.2f effective GPU GB/s including cache",
                            p95(upload), p95(readback), p95(total), p95(cpu), kernelMs > 0 ? bytes / kernelMs / 1e6 : 0);
            char line[240];
            snprintf(line, sizeof(line), "%zu inputs matched all %zu luma output bytes each; GPU p95 %.3f ms, "
                     "submit-to-fence p95 %.3f ms (upload and CPU comparison outside these timings)", ROUNDS + 1,
                     copy.bytes + half.bytes + quarter.bytes, p95(gpuTime), p95(service));
            result = line;
            return true;
        }

        bool motionRounds(gpu::Gpu &gpu, Memory &memory, std::string &result) {
            constexpr unsigned BX = WIDTH / 16, BY = HEIGHT / 16;
            constexpr size_t BLOCKS = BX * BY;
            constexpr size_t VECTOR_BYTES = BLOCKS * sizeof(reference::Vector);
            Slice input[2][3], output[3];
            std::vector<uint8_t> source[2][3], expected[3];
            for (int plane = 0; plane < 3; ++plane) {
                const size_t bytes = ((plane == 0) ? WIDTH * HEIGHT : WIDTH * HEIGHT / 4);
                for (int n = 0; n < 2; ++n) {
                    input[n][plane] = memory.take(bytes);
                    source[n][plane].resize(bytes);
                }
                output[plane] = memory.take(bytes);
                expected[plane].resize(bytes);
            }
            const Slice predictors = memory.take(VECTOR_BYTES), vectors = memory.take(VECTOR_BYTES);
            if (vectors.data == nullptr) {
                result = "video motion buffers did not fit";
                return false;
            }
            std::vector<reference::Vector> pred(BLOCKS), want(BLOCKS);
            if (!platform::trace("BEFORE build independent CPU motion and pixel reference")) {
                return false;
            }
            for (size_t i = 0; i < BLOCKS; ++i) {
                pred[i] = reference::movement(static_cast<int>(i % BX * 16 + 8), static_cast<int>(i / BX * 16 + 8),
                                               WIDTH, HEIGHT);
                pred[i].x += static_cast<int>(i % 3) - 1;
                pred[i].y += static_cast<int>(i % 5) - 2;
            }
            memcpy(predictors.data, pred.data(), VECTOR_BYTES);
            for (int plane = 0; plane < 3; ++plane) {
                const unsigned shift = plane != 0, width = WIDTH >> shift, height = HEIGHT >> shift;
                for (int n = 0; n < 2; ++n) {
                    reference::draw(source[n][plane].data(), width, width, height, 2 * n);
                    memcpy(input[n][plane].data, source[n][plane].data(), input[n][plane].bytes);
                }
            }
            reference::search(source[0][0].data(), source[1][0].data(), pred.data(), want.data(), WIDTH, WIDTH, HEIGHT,
                              BX, BY, BX, BY, 0, 1, 4);
            for (int plane = 0; plane < 3; ++plane) {
                const unsigned shift = plane != 0, width = WIDTH >> shift, height = HEIGHT >> shift;
                reference::between(source[0][plane].data(), source[1][plane].data(), want.data(), expected[plane].data(),
                                   width, width, height, BX, BY, shift);
            }

            auto submit = [&](bool trace) {
                gpu::Options options;
                options.trace = trace;
                gpu.begin(options);
                gpukernels::SearchArgs s{};
                s.cur = address(input[0][0].data);
                s.ref = address(input[1][0].data);
                s.pred = address(predictors.data);
                s.out = address(vectors.data);
                s.pitch = WIDTH / 4;
                s.width = WIDTH;
                s.height = HEIGHT;
                s.blocksX = s.predPitch = BX;
                s.predRows = BY;
                s.range = 1;
                s.lambda = 4;
                gpu.dispatch(gpukernels::search, s, groups(BX), BY);
                for (int plane = 0; plane < 3; ++plane) {
                    gpukernels::BetweenArgs b{};
                    b.shift = plane != 0;
                    b.first = address(input[0][plane].data);
                    b.second = address(input[1][plane].data);
                    b.vectors = address(vectors.data);
                    b.out = address(output[plane].data);
                    b.pitch = b.width = WIDTH >> b.shift;
                    b.height = HEIGHT >> b.shift;
                    b.outWords = b.width / 4;
                    b.blocksX = BX;
                    b.blocksY = BY;
                    gpu.dispatch(gpukernels::between, b, groups(b.outWords), b.height);
                }
                return gpu.run(result);
            };
            auto check = [&] {
                if (!vectors.check("motion vectors", want.data(), result) || !predictors.check("predictors", pred.data(), result)) {
                    return false;
                }
                for (int plane = 0; plane < 3; ++plane) {
                    if (!output[plane].check("reconstructed plane", expected[plane].data(), result)) {
                        return false;
                    }
                    for (int n = 0; n < 2; ++n) {
                        if (!input[n][plane].check("read-only plane", source[n][plane].data(), result)) {
                            return false;
                        }
                    }
                }
                return true;
            };
            if (!platform::trace("BEFORE 1080p block search and YUV reconstruction") || !submit(true)
                || !platform::trace("BEFORE check every vector, pixel, and guard") || !check()) {
                return false;
            }
            platform::trace("AFTER compare 1080p vectors, pixels, and guards PASS");

#ifdef __PS4__
            constexpr size_t ROUNDS = 240;
#else
            constexpr size_t ROUNDS = 6;
#endif
            constexpr double PERIOD = 1.001 / 60;
            std::array<double, ROUNDS> gpuTime{}, service{}, upload{}, readback{}, total{};
            std::vector<uint8_t> returned[3];
            for (int plane = 0; plane < 3; ++plane) returned[plane].resize(output[plane].bytes);
            unsigned missed = 0;
            if (!platform::trace("BEFORE periodic motion workload (%zu submissions at 59.94 Hz)", ROUNDS)) {
                return false;
            }
            const double start = platform::seconds();
            for (unsigned round = 0; round < ROUNDS; ++round) {
                const double due = start + round * PERIOD;
                const double delay = due - platform::seconds();
                if (delay > 0) platform::sleep(static_cast<unsigned>(delay * 1e6));
                const double uploading = platform::seconds();
                // Playback has one retained source and one new source per pair.
                for (int plane = 0; plane < 3; ++plane) {
                    memcpy(input[1][plane].data, source[1][plane].data(), input[1][plane].bytes);
                }
                const double uploaded = platform::seconds();
                // Force a new write in both stages each round. Check full outputs before and after the trial.
                const size_t byte = (round * 7919u) % output[0].bytes;
                const size_t block = (round * 97u) % BLOCKS;
                output[0].data[byte] = expected[0][byte] ^ 0xff;
                auto *field = reinterpret_cast<reference::Vector *>(vectors.data);
                field[block].cost = want[block].cost ^ 0xffffffffu;
                if (!submit(false) || output[0].data[byte] != expected[0][byte] || field[block].cost != want[block].cost) {
                    result = "motion round " + std::to_string(round + 1) + ": "
                             + (result.empty() ? "GPU did not replace the sentinels" : result);
                    return false;
                }
                const double fenced = platform::seconds();
                for (int plane = 0; plane < 3; ++plane) memcpy(returned[plane].data(), output[plane].data, output[plane].bytes);
                const double end = platform::seconds();
                if (returned[0][byte] != expected[0][byte]) {
                    result = "motion transfer copied an incorrect result";
                    return false;
                }
                missed += end > due + PERIOD;
                upload[round] = uploaded - uploading;
                readback[round] = end - fenced;
                total[round] = end - uploading;
                gpuTime[round] = gpu.gpuSeconds();
                service[round] = gpu.waited();
            }
            if (!platform::trace("BEFORE check final periodic motion outputs") || !check()) {
                return false;
            }
            for (int plane = 0; plane < 3; ++plane) {
                if (returned[plane] != expected[plane]) {
                    result = "final CPU copy of reconstructed plane differed";
                    return false;
                }
            }
            platform::trace("Motion end to end p95 %.3f ms including 3.11 MB upload (%.3f ms) and "
                            "3.11 MB readback (%.3f ms); includes the fence and CPU command construction",
                            p95(total), p95(upload), p95(readback));
            char line[300];
            snprintf(line, sizeof(line), "%zu vectors and %u YUV bytes matched at each end; %zu submitted at 59.94 Hz, "
                     "%u deadlines missed; GPU p95 %.3f ms, submit-to-fence p95 %.3f ms", BLOCKS,
                     WIDTH * HEIGHT * 3 / 2, ROUNDS, missed, p95(gpuTime), p95(service));
            result = line;
            return true;
        }
    }

    bool transfers(gpu::Gpu &gpu, bool garlic, std::string &result) {
        Memory memory;
        if (!memory.open(garlic, 8u << 20, result)) return false;
        bool passed = false;
        try {
            passed = transferRounds(gpu, memory, result);
        } catch (const std::bad_alloc &) {
            result = "CPU reference allocation failed";
        }
        return memory.finish(gpu, passed, result);
    }

    bool motion(gpu::Gpu &gpu, std::string &result) {
        Memory memory;
        if (!memory.open(false, 16u << 20, result)) return false;
        bool passed = false;
        try {
            passed = motionRounds(gpu, memory, result);
        } catch (const std::bad_alloc &) {
            result = "CPU reference allocation failed";
        }
        return memory.finish(gpu, passed, result);
    }
}
