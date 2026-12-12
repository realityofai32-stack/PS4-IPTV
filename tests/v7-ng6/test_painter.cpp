// PC test of src/player/gpu/painter.*: the real packets are read and the real program (paint.cl as C++) is run by a
// simulated graphics processor with its own thread. It shows that the player's side is right and that every failure
// ends with the processor's picture. It proves nothing about the PS4's GPU.

#include "host_cl.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#include <vector>

// NG18: restore.cl as C++ for the simulated GPU, with the items of host_cl.h
namespace hostrestore {
    using hostcl::uchar;
    using hostcl::uint;
    using hostcl::current;
#define KERNEL inline
#define INLINE inline
#define __global
#define restrict __restrict
#define GROUP_X() (current.groupX)
#define GROUP_Y() (current.groupY)
#define ITEM() (current.item)
#include "../../src/player/gpu/restore.cl"
#undef KERNEL
#undef INLINE
#undef __global
#undef restrict
#undef GROUP_X
#undef GROUP_Y
#undef ITEM
#undef CELL
#undef ROLLED
}

#include "../../src/player/gpu/paint_kernel.h"
#include "../../src/player/gpu/restore_kernel.h"
#include "../../src/player/enhance/restoration.h"
#include "../../src/player/gpu/painter.h"
#include "../../src/player/bench/gpu_bench.h"
#include "../../src/player/enhance/pipeline.h"
#include "../../src/player/enhance/session.h"
#include "../../src/player/enhance/v7video_bridge.h"

using namespace enhance;
using gpu::PainterState;

static std::atomic<long> checks{0}, failures{0};
#define REQUIRE(x) do { checks++; if (!(x)) { if (failures++ < 20) \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

struct Simulated : gpu::Device {
    std::atomic<int> hangAt{0}, refuseAt{0}, wrongAt{0}, workUs{0}, submissions{0}, jumpAt{0};
    std::atomic<bool> noDriver{false}, keepMemory{false};
    std::atomic<double> jumped{0};
    int failMapAt = 0, maps = 0;
    std::string problem;
    std::mutex mutex;
    std::condition_variable changed;
    std::map<uint8_t *, size_t> blocks;
    std::deque<std::vector<uint32_t>> queue;
    bool quit = false, stuck = false, hasState = false;
    std::thread thread{[this] { run(); }};

    ~Simulated() override {
        {
            std::lock_guard<std::mutex> l(mutex);
            quit = true;
        }
        changed.notify_all();
        thread.join();
        for (auto &b: blocks) free(b.first);
    }

    void wrong(const std::string &what) {
        std::lock_guard<std::mutex> l(mutex);
        if (problem.empty()) problem = what;
    }

    std::string firstProblem() {
        std::lock_guard<std::mutex> l(mutex);
        return problem;
    }

    size_t inUse() {
        std::lock_guard<std::mutex> l(mutex);
        return blocks.size();
    }

    bool open(std::string &info, std::string &error) override {
        info = "simulated";
        error = noDriver ? "no driver" : "";
        return !noDriver;
    }

    // NG13-FIX1: the console's direct memory: about 255 MB free in one piece before anything is mapped (NG7, NG8
    // and NG13 reports). A block beyond it is refused as the console refuses it (0x80020023).
    std::atomic<long long> directBytes{255LL << 20};
    std::vector<size_t> mapOrder;   // the bytes of each map(), in order

    long long freeDirectBytes() override {
        std::lock_guard<std::mutex> l(mutex);
        long long used = 0;
        for (auto &b: blocks) used += (long long) b.second;
        return directBytes - used;
    }

    bool map(bool, size_t bytes, gpu::Memory &m, std::string &error) override {
        void *p = nullptr;
        if (++maps == failMapAt || (long long) bytes > freeDirectBytes() || posix_memalign(&p, 2u << 20, bytes) != 0) {
            error = "no memory";
            return false;
        }
        {
            std::lock_guard<std::mutex> l(mutex);
            mapOrder.push_back(bytes);
        }
        mappedBytes += (long long) bytes;
        memset(p, 0xaa, bytes);
        m.data = static_cast<uint8_t *>(p);
        m.bytes = bytes;
        std::lock_guard<std::mutex> l(mutex);
        blocks[m.data] = bytes;
        return true;
    }

    bool unmap(gpu::Memory &m) override {
        if (keepMemory) return false;
        std::lock_guard<std::mutex> l(mutex);
        blocks.erase(m.data);
        free(m.data);
        mappedBytes -= (long long) m.bytes;
        return true;
    }

    void fence() override {}   // the queue's mutex and the label order everything here (TSan knows no fences)

    double seconds() override {
        return jumped + std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void sleep(unsigned us) override { std::this_thread::sleep_for(std::chrono::microseconds(us)); }

    int submit(const uint32_t *words, uint32_t bytes) override {
        const int n = ++submissions;
        if (n == refuseAt) return (int) 0x80d11000;
        if (n == jumpAt) jumped = jumped + 100;   // rest mode: the clock jumps, the work ends as usual
        {
            std::lock_guard<std::mutex> l(mutex);
            if (n == hangAt) stuck = true;
            if (stuck) return 0;                  // this and everything after it never ends
            queue.emplace_back(words, words + bytes / 4);
        }
        changed.notify_all();
        return 0;
    }

    bool mapped(uint64_t at, size_t bytes) {
        std::lock_guard<std::mutex> l(mutex);
        const auto *p = reinterpret_cast<uint8_t *>((uintptr_t) at);
        for (auto &b: blocks) {
            if (p >= b.first && p + bytes <= b.first + b.second) return true;
        }
        return false;
    }

    void run() {
        int executed = 0;
        for (;;) {
            std::vector<uint32_t> list;
            {
                std::unique_lock<std::mutex> l(mutex);
                changed.wait(l, [&] { return quit || !queue.empty(); });
                if (queue.empty()) return;
                list = std::move(queue.front());
                queue.pop_front();
            }
            if (workUs) std::this_thread::sleep_for(std::chrono::microseconds(workUs));
            const std::string e = execute(list, ++executed == wrongAt);
            if (!e.empty()) wrong(e);
        }
    }

    // NG18: one restoration program's dispatch. NG18-FIX1: its stage is added to `unsettled` (dispatched since the last
    // wait and cache drop); a program that reads an earlier stage's results before they are settled is an error.
    std::string restore(const gpurestore::Kernel &k, const uint32_t *regs, const uint32_t *d, bool flip, int &unsettled);
    std::atomic<const gpurestore::Kernel *> wrongKernel{nullptr};   // NG18-FIX1: with wrongAt, only this program errs
    // the clock of its stamps: NG18-FIX4 100 MHz from its start, always counting on (the drawing learns its rate)
    std::atomic<uint64_t> ticks{1000};
    const std::chrono::steady_clock::time_point born = std::chrono::steady_clock::now();
    uint64_t stamp() {
        const uint64_t now = 1000000 + (uint64_t) (std::chrono::duration<double>(std::chrono::steady_clock::now() - born).count() * 1e8);
        uint64_t last = ticks.load();
        while (!ticks.compare_exchange_weak(last, std::max(last + 1, now))) {}
        return std::max(last + 1, now);
    }
    std::atomic<int> paintUs{0};   // NG18-FIX4: a drawing slice's own work (between its stamps; workUs: before them)

    std::string execute(const std::vector<uint32_t> &list, bool flip) {
        uint32_t regs[0x400] = {};
        bool dropped = false, waiting = false, labelled = false, waited = false;
        int unsettled = 0;
        const gpukernels::Kernel &k = gpukernels::paint;
        return pm4::walk(list.data(), list.size(), [&](uint32_t op, const uint32_t *d, size_t n, uint32_t h) -> std::string {
            if (labelled) return "work after the label";
            if (((h & 2) != 0) != (op == pm4::DISPATCH_DIRECT)) return "a wrong compute mark";
            switch (op) {
                case pm4::SET_SH_REG:
                    if (d[0] < 0x200 || d[0] + n - 1 > 0x250) return "a register that is not for compute";
                    for (size_t i = 1; i < n; i++) regs[d[0] + i - 1] = d[i];
                    return "";
                case pm4::ACQUIRE_MEM:
                    if ((d[0] & pm4::DROP_L2) && (d[0] & pm4::DROP_L1) && (d[0] & pm4::DROP_CONSTANTS)) dropped = true;
                    if (d[0] & pm4::DROP_PROGRAMS) return "not the packet that ran on the console";
                    if (waited && (d[0] & pm4::DROP_L1)) unsettled = 0;
                    waited = false;
                    return "";
                case pm4::EVENT_WRITE: waiting = false; waited = true; return "";
                case pm4::DISPATCH_DIRECT: {
                    if (!dropped) return "old cached data was not dropped";
                    const uint64_t code = (uint64_t) regs[pm4::PGM_LO + 1] << 40 | (uint64_t) regs[pm4::PGM_LO] << 8;
                    // NG18: one of the restoration programs (its own bytes from its start to the next one's)
                    for (const gpurestore::Kernel *r: gpurestore::ALL) {
                        uint32_t end = gpurestore::CODE_BYTES;
                        for (const gpurestore::Kernel *o: gpurestore::ALL) {
                            if (o->start > r->start) end = std::min(end, o->start);
                        }
                        if (mapped(code, end - r->start)
                            && memcmp(reinterpret_cast<void *>((uintptr_t) code), gpurestore::CODE + r->start,
                                      end - r->start) == 0) {
                            const gpurestore::Kernel *only = wrongKernel.load();
                            const std::string e = restore(*r, regs, d, flip && (only == nullptr || only == r),
                                                          unsettled);
                            if (e.empty()) waiting = true;
                            return e;
                        }
                    }
                    if (!mapped(code, gpukernels::CODE_BYTES)
                        || memcmp(reinterpret_cast<void *>((uintptr_t) code), gpukernels::CODE, gpukernels::CODE_BYTES) != 0) {
                        return "another program";
                    }
                    if (regs[pm4::PGM_RSRC1] != k.rsrc1 || regs[pm4::PGM_RSRC1 + 1] != k.rsrc2
                        || regs[pm4::NUM_THREAD_X] != 64 || regs[pm4::NUM_THREAD_X + 1] != 1
                        || regs[pm4::NUM_THREAD_X + 2] != 1 || regs[pm4::THREAD_MGMT_SE0] == 0
                        || regs[pm4::TMPRING_SIZE] != 0 || regs[pm4::START_X] != 0 || regs[pm4::START_X + 1] != 0) {
                        return "a wrong set-up";
                    }
                    const uint32_t r = pm4::USER_DATA_0 + k.argumentRegister;
                    const uint64_t at = (uint64_t) regs[r + 1] << 32 | regs[r];
                    if (at % 16 != 0 || !mapped(at, k.argumentBytes)) return "arguments outside of the memory";
                    gpukernels::PaintArgs a;
                    memcpy(&a, reinterpret_cast<void *>((uintptr_t) at), sizeof(a));
                    const size_t bytes = (size_t) a.pitch * a.height;
                    if (!mapped(a.from, bytes) || !mapped(a.to, bytes) || !mapped(a.out, bytes)
                        || !mapped(a.blocks, (size_t) a.blocksX * a.blocksY * 8) || a.firstRow + d[1] > a.height
                        || (a.from | a.to | a.out) % 256 != 0) {
                        return "pictures outside of the memory";
                    }
                    auto *out = reinterpret_cast<uint32_t *>((uintptr_t) a.out);
                    hostcl::dispatch(d[0], d[1], [&] {
                        hostcl::paint(reinterpret_cast<uint8_t *>((uintptr_t) a.from),
                                      reinterpret_cast<uint8_t *>((uintptr_t) a.to),
                                      reinterpret_cast<uint32_t *>((uintptr_t) a.blocks), out, a.pitch, a.width,
                                      a.height, a.outWords, a.blocksX, a.blocksY, a.shift, (int) a.phase,
                                      (int) a.farWeight, (int) a.toWeight, a.flags, a.firstRow);
                    });
                    if (flip) out[a.firstRow * (a.pitch / 4) + 1] ^= 0x100;
                    if (paintUs) std::this_thread::sleep_for(std::chrono::microseconds(paintUs / 3));   // per plane
                    waiting = true;
                    return "";
                }
                case pm4::EVENT_WRITE_EOP: {
                    const uint64_t to = (uint64_t) (d[2] & 0xffff) << 32 | d[1];
                    if (d[2] >> 29 == pm4::WRITE_CLOCK) {   // NG18-FIX1: a clock stamp
                        if (!mapped(to, 8) || to % 8 != 0) return "a clock stamp outside of the memory";
                        __atomic_store_n(reinterpret_cast<uint64_t *>((uintptr_t) to), stamp(), __ATOMIC_RELEASE);
                        return "";
                    }
                    if (waiting || !mapped(to, 4) || d[2] >> 29 != pm4::WRITE_32
                        || (d[0] & pm4::WRITE_BACK_CACHES) != pm4::WRITE_BACK_CACHES) {
                        return "a label that does not wait for the results";
                    }
                    labelled = true;
                    __atomic_store_n(reinterpret_cast<uint32_t *>((uintptr_t) to), d[3], __ATOMIC_RELEASE);
                    return "";
                }
                default: return "an unexpected packet";
            }
        });
    }
};

std::string Simulated::restore(const gpurestore::Kernel &k, const uint32_t *regs, const uint32_t *d, bool flip,
                               int &unsettled) {
    if (regs[pm4::PGM_RSRC1] != k.rsrc1 || regs[pm4::PGM_RSRC1 + 1] != k.rsrc2 || regs[pm4::NUM_THREAD_X] != 64
        || regs[pm4::NUM_THREAD_X + 1] != 1 || regs[pm4::NUM_THREAD_X + 2] != 1 || regs[pm4::TMPRING_SIZE] != 0) {
        return "a wrong set-up (restoration)";
    }
    const uint32_t r = pm4::USER_DATA_0 + k.argumentRegister;
    const uint64_t at = (uint64_t) regs[r + 1] << 32 | regs[r];
    if (at % 16 != 0 || !mapped(at, k.argumentBytes)) return "arguments outside of the memory (restoration)";
    auto ptr = [](uint64_t a) { return reinterpret_cast<uint8_t *>((uintptr_t) a); };
    auto words = [](uint64_t a) { return reinterpret_cast<uint32_t *>((uintptr_t) a); };
    // the stages: fine (1), cells (2), corrections (4), their application (8); what each reads
    const int stage = &k == &gpurestore::restoreCells ? 2 : &k == &gpurestore::restoreCoarse ? 4
                      : &k == &gpurestore::restoreApply ? 8 : 1;
    const int reads = stage == 2 ? 1 : stage == 4 ? 2 : stage == 8 ? 1 | 2 | 4 : 0;
    if (unsettled & reads) return "a restoration program read results that were not finished";
    unsettled |= stage;
    uint32_t *out = nullptr, firstRow = 0, pitch = 0;
    if (&k == &gpurestore::restoreLuma) {
        gpurestore::RestoreLumaArgs a;
        memcpy(&a, reinterpret_cast<void *>((uintptr_t) at), sizeof(a));
        const size_t bytes = (size_t) a.pitch * a.height;
        if (!mapped(a.src, bytes) || !mapped(a.out, bytes) || a.firstRow + d[1] > a.height || a.outWords * 4 != a.width
            || (d[0] - 1) * 64 >= a.outWords || (a.src | a.out) % 64 != 0) {
            return "pictures outside of the memory (restoration)";
        }
        out = words(a.out);
        firstRow = a.firstRow;
        pitch = a.pitch;
        hostcl::dispatch(d[0], d[1], [&] {
            hostrestore::restoreLuma(ptr(a.src), out, a.pitch, a.width, a.height, a.outWords, a.firstRow, a.threshold,
                                     a.gate, a.radius, a.block, a.side, a.texture);
        });
    } else if (&k == &gpurestore::restoreChroma) {
        gpurestore::RestoreChromaArgs a;
        memcpy(&a, reinterpret_cast<void *>((uintptr_t) at), sizeof(a));
        const size_t bytes = (size_t) a.pitch * a.height;
        if (!mapped(a.src, bytes) || !mapped(a.out, bytes) || !mapped(a.guide, (size_t) a.guidePitch * a.height * 2)
            || a.firstRow + d[1] > a.height || a.outWords * 4 != a.width || (a.src | a.out | a.guide) % 64 != 0) {
            return "pictures outside of the memory (restoration)";
        }
        out = words(a.out);
        firstRow = a.firstRow;
        pitch = a.pitch;
        hostcl::dispatch(d[0], d[1], [&] {
            hostrestore::restoreChroma(ptr(a.src), ptr(a.guide), out, a.pitch, a.guidePitch, a.width, a.height,
                                       a.outWords, a.firstRow, a.threshold, a.guideThreshold, a.radius, a.texture);
        });
    } else if (&k == &gpurestore::restoreCells) {
        gpurestore::RestoreCellsArgs a;
        memcpy(&a, reinterpret_cast<void *>((uintptr_t) at), sizeof(a));
        const size_t grid = (size_t) a.cellsX * a.cellsY * 4;
        if (!mapped(a.y, (size_t) a.pitch * a.height) || !mapped(a.u, (size_t) a.colourPitch * a.height / 2)
            || !mapped(a.v, (size_t) a.colourPitch * a.height / 2) || !mapped(a.cells, grid) || !mapped(a.colours, grid)
            || a.cellsX != (a.width + 7) / 8 || a.cellsY != (a.height + 7) / 8 || d[1] != a.cellsY
            || d[0] != (a.cellsX + 63) / 64) {
            return "pictures outside of the memory (restoration cells)";
        }
        hostcl::dispatch(d[0], d[1], [&] {
            hostrestore::restoreCells(ptr(a.y), ptr(a.u), ptr(a.v), words(a.cells), words(a.colours), a.pitch,
                                      a.colourPitch, a.width, a.height, a.cellsX, a.cellsY);
        });
        if (flip) words(a.cells)[1] ^= 0x100;
        return "";
    } else if (&k == &gpurestore::restoreCoarse) {
        gpurestore::RestoreCoarseArgs a;
        memcpy(&a, reinterpret_cast<void *>((uintptr_t) at), sizeof(a));
        const size_t grid = (size_t) a.cellsX * a.cellsY * 4;
        if (!mapped(a.cells, grid) || !mapped(a.colours, grid) || !mapped(a.corr, grid) || d[1] != a.cellsY
            || d[0] != (a.cellsX + 63) / 64) {
            return "grids outside of the memory (restoration)";
        }
        hostcl::dispatch(d[0], d[1], [&] {
            hostrestore::restoreCoarse(words(a.cells), words(a.colours), words(a.corr), a.cellsX, a.cellsY,
                                       a.threshold, a.guide, a.activity, a.colourActivity, a.far, a.limit);
        });
        if (flip) words(a.corr)[1] ^= 0x100;
        return "";
    } else {
        gpurestore::RestoreApplyArgs a;
        memcpy(&a, reinterpret_cast<void *>((uintptr_t) at), sizeof(a));
        const size_t grid = (size_t) a.cellsX * a.cellsY * 4;
        // NG18-FIX2: both colour planes in one dispatch
        if (!mapped(a.u, (size_t) a.pitch * a.height) || !mapped(a.v, (size_t) a.pitch * a.height)
            || !mapped(a.cells, grid) || !mapped(a.colours, grid) || !mapped(a.corr, grid) || d[1] != a.height
            || a.outWords != a.cellsX || (a.u | a.v) % 64 != 0) {
            return "pictures outside of the memory (restoration apply)";
        }
        out = words(a.u);
        pitch = a.pitch;
        hostcl::dispatch(d[0], d[1], [&] {
            hostrestore::restoreApply(out, words(a.v), words(a.cells), words(a.colours), words(a.corr), a.pitch,
                                      a.height, a.outWords, a.cellsX, a.cellsY, a.activity, a.colourActivity);
        });
    }
    if (flip) out[firstRow * (pitch / 4) + 1] ^= 0x100;
    return "";
}

struct Frame {
    Buffer buffer;
    Image image;

    Frame(int w, int h) {
        REQUIRE(buffer.resize(w, h));
        image = buffer.image();
    }

    bool operator==(const Frame &o) const {
        for (int i = 0; i < 3; i++) {
            for (int y = 0; y < image.p[i].height; y++) {
                if (memcmp(image.p[i].row(y), o.image.p[i].row(y), (size_t) image.p[i].width) != 0) return false;
            }
        }
        return true;
    }
};

// a moving texture and an object of its own, number t
static void scene(Frame &f, int t) {
    static std::atomic<uint64_t> keys{0};
    for (int i = 0; i < 3; i++) {
        const Plane &p = f.image.p[i];
        const int s = i ? 2 : 1;
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.width; x++) {
                const double X = x * s - 3.0 * t, Y = y * s - t, ox = x * s - 120 - 9.0 * t, oy = y * s - 80 + 5.0 * t;
                double v = 120 + 50 * std::sin(X * 0.21 + i) * std::cos(Y * 0.17) + 30 * std::sin((X + 2 * Y) * 0.05);
                if (ox * ox + oy * oy < 700) v = 200 + 40 * std::sin(ox * 0.6) * std::sin(oy * 0.5);
                p.row(y)[x] = (uint8_t) v;
            }
        }
    }
    f.image.key = ++keys;
}

constexpr int W = 320, H = 184, PICTURES = 7;

struct Material {
    std::vector<std::unique_ptr<Frame>> frames;
    std::vector<std::unique_ptr<Pyramid>> small;

    explicit Material(int w = W, int h = H) {
        for (int t = 0; t < PICTURES; t++) {
            frames.emplace_back(new Frame(w, h));
            scene(*frames.back(), t);
            small.emplace_back(new Pyramid);
            REQUIRE(small.back()->resize(w, h));
            small.back()->build(frames.back()->image.p[0]);
        }
    }
};

// pictures between pair n: with `maker` (null: the processor alone). Returns how many came from the maker.
static int make(const Material &m, int n, PictureMaker *maker, Frame &out, const Frame *want = nullptr,
                double phase = 0.4, const Stop *stop = nullptr, bool *ok = nullptr, double *waited = nullptr) {
    const int w = out.image.width(), h = out.image.height();
    PairMotion motion;
    REQUIRE(motion.resize(w, h));
    const size_t a = (size_t) (n % (PICTURES - 1));
    Effort effort = effortOf(Quality::High);
    REQUIRE(motion.analyse(m.frames[a]->image, *m.small[a], m.frames[a + 1]->image, *m.small[a + 1], effort));
    const bool made = motion.render(m.frames[a]->image, m.frames[a + 1]->image, phase, out.image, stop, maker);
    if (ok) *ok = made; else REQUIRE(made);
    if (want) REQUIRE(out == *want);
    if (waited) *waited = motion.waitedSeconds();
    REQUIRE(motion.waitedSeconds() >= 0 && (maker || motion.waitedSeconds() == 0));
    return motion.madeElsewhere();
}

static std::vector<std::unique_ptr<Frame>> wanted(const Material &m) {
    std::vector<std::unique_ptr<Frame>> all;
    for (int n = 0; n < PICTURES - 1; n++) {
        all.emplace_back(new Frame(W, H));
        make(m, n, nullptr, *all.back());
    }
    return all;
}

// ------------------------------------------------------------------ the whole session, as mpv's filter thread drives it
// Frames as the bridge sees them: shared pixels, a time of their own.
struct Pixels {
    std::vector<uint8_t> plane[3];
    int w, h;
    Pixels(int w_, int h_) : w(w_), h(h_) {
        plane[0].resize((size_t) w * h);
        plane[1].resize((size_t) (w / 2) * (h / 2));
        plane[2].resize((size_t) (w / 2) * (h / 2));
    }
};
struct Held {
    std::shared_ptr<Pixels> pixels;
    double time;
};
static const V7VideoFrames FRAMES = {
    nullptr,
    [](void *, void *like) -> void * {
        const Held *l = static_cast<Held *>(like);
        return new (std::nothrow) Held{std::make_shared<Pixels>(l->pixels->w, l->pixels->h), l->time};
    },
    [](void *f) -> void * { return new (std::nothrow) Held(*static_cast<Held *>(f)); },
    [](void *f) { delete static_cast<Held *>(f); },
    [](void *, void *f, V7VideoPicture *p) -> int {
        Pixels &x = *static_cast<Held *>(f)->pixels;
        for (int i = 0; i < 3; i++) {
            p->data[i] = x.plane[i].data();
            p->stride[i] = i ? x.w / 2 : x.w;
        }
        p->width = x.w;
        p->height = x.h;
        return 1;
    },
    [](void *f) { return static_cast<Held *>(f)->time; },
    [](void *f, double t) { if (!std::isnan(t)) static_cast<Held *>(f)->time = t; },
    [](void *) { return 0; },
};

struct Shown {
    double time;
    uint64_t hash;
    bool operator==(const Shown &o) const { return time == o.time && hash == o.hash; }
};

// count source pictures 0.04 s apart (NG26-FIX2: 25 fps at 50 FPS; NG15-NG26: 0.19 s, Match screen; one fixed quality, so both runs make the
// same pictures), with a seek back
// after `seekAt`. Returns what the session gave back, in order.
static std::vector<Shown> playSession(int w, int h, int count, int seekAt, Stats *stats) {
    Settings settings;
    settings.smooth = Smooth::Fixed50;   // one picture between two (NG26-FIX2: 50 FPS from 25 fps; was Match screen)
    Control::get().setScreenHz(0);
    Control::get().setSettings(settings);
    Control::get().newVideo();
    void *session = v7video_open(&FRAMES, w, h, 1);
    REQUIRE(session != nullptr);
    std::vector<Shown> shown;
    auto take = [&](void *f) {
        const Held *held = static_cast<Held *>(f);
        uint64_t hash = 1469598103934665603ull;
        for (const auto &plane: held->pixels->plane)
            for (uint8_t b: plane) hash = (hash ^ b) * 1099511628211ull;
        shown.push_back({held->time, hash});
        FRAMES.release(f);
    };
    Frame picture(w, h);
    for (int i = 0; i < count; i++) {
        const int t = i < seekAt ? i : i - seekAt + 3;          // the seek: pictures and times from earlier on
        scene(picture, t);
        auto *f = new Held{std::make_shared<Pixels>(w, h), 10.0 + 0.04 * t};
        for (int p = 0; p < 3; p++) {
            const Plane &from = picture.image.p[p];
            const int pw = p ? w / 2 : w;
            for (int y = 0; y < from.height; y++) memcpy(f->pixels->plane[p].data() + (size_t) y * pw, from.row(y), (size_t) pw);
        }
        v7video_push(session, f);
        void *out = nullptr;
        while (v7video_pull(session, 0, &out) == V7VIDEO_FRAME) take(out);
    }
    void *out = nullptr;
    for (int r; (r = v7video_pull(session, 1, &out)) != V7VIDEO_END;) {
        if (r == V7VIDEO_FRAME) take(out);
    }
    v7video_close(session);
    if (stats) *stats = Control::get().stats();
    return shown;
}

// NG27: what the painter must decide for the simulated GPU of this build. The simulated GPU is a C++ program, so its own
// time a picture depends on the build: ~3-5 ms plain, ~10 ms with ASan, ~37 ms with TSan at 320x184. A picture whose
// own time is beyond TOO_SLOW must make the painter Slow (the processor draws again: NG18-FIX4 judges a picture's own
// time); one well within it must leave it Working. In between, either is right. (NG18-FIX4 to NG26-FIX2 expected
// Working in every build, so the TSan session check failed: the painter was right, the expectation was not.)
enum class SimSpeed { Fast, Slow, Between };

static SimSpeed simulatedSpeed(const gpu::PainterStats &s) {
    const double own = s.gpu.count() > 0 ? s.gpu.percentile(0.5) : 0, limit = 1000 * gpu::Painter::TOO_SLOW;
    return own > limit ? SimSpeed::Slow : own > 0 && own * 1.5 < limit ? SimSpeed::Fast : SimSpeed::Between;
}

static bool slowVerdict(const gpu::PainterStats &s) {
    return s.state == PainterState::Slow && s.reason.find("a picture takes") == 0;
}

// faults: 1 also with a wrong pixel and a hang. full: the simulated GPU is quick enough at this size to be used after
// its checks in a plain or ASan build (on the PC it is a C++ program, far slower than the processor's code at 1080p);
// with TSan it is not (simulatedSpeed above).
static void sessionChecks(int w, int h, int count, bool faults, bool full) {
    Stats alone{}, with{};
    const std::vector<Shown> want = playSession(w, h, count, count / 2, &alone);
    if ((long) w * h > MAX_PROCESSOR_PIXELS) {
        // NG15: above 720p the processor alone makes nothing (Idle::NeedsGpu), so there is nothing to compare with.
        // (NG15-NG17-FIX4 still compared here and failed, which also stopped check_paint.sh before its TSan run.)
        REQUIRE(alone.generated == 0 && alone.idle == Idle::NeedsGpu);
        printf("session %dx%d: %zu pictures out, none made by the processor alone (NG15: it needs the GPU)\n", w, h,
               want.size());
        return;
    }
    REQUIRE(alone.generated > (uint64_t) gpu::Painter::CHECKS && alone.generatedElsewhere == 0);
    for (int fault = 0; fault < (faults ? 3 : 1); fault++) {   // none, a wrong pixel while compared, a hang while used
        Simulated d;
        gpu::Painter painter(d);
        std::string error;
        REQUIRE(painter.open(error));
        if (fault == 1) d.wrongAt = 9;
        if (fault == 2) d.hangAt = (gpu::Painter::CHECKS + 5) * gpu::Painter::SLICES;
        Control::get().setMaker(&painter);
        const std::vector<Shown> got = playSession(w, h, count, count / 2, &with);
        Control::get().setMaker(nullptr);
        REQUIRE(got == want);                                 // the same pictures at the same times, whoever drew them
        REQUIRE(with.generated == alone.generated && with.quality == PLAYBACK_QUALITY);
        const gpu::PainterStats s = painter.stats();
        if (fault == 0) {
            // pictures already on their way when the last check passed are compared as well
            REQUIRE(with.generatedElsewhere == s.drawn && s.compared + s.drawn + s.busy <= with.generated);
            printf("session %dx%d with the GPU: state %d (%s), %llu compared, %llu drawn, %llu busy, whole p50 %.1f ms, "
                   "GPU's own p50 %.2f ms\n", w, h, (int) s.state, s.reason.c_str(), (unsigned long long) s.compared,
                   (unsigned long long) s.drawn, (unsigned long long) s.busy, s.whole.percentile(0.5),
                   s.gpu.percentile(0.5));
            const SimSpeed speed = simulatedSpeed(s);
            const bool working = s.state == PainterState::Working && s.compared >= (uint64_t) gpu::Painter::CHECKS
                                 && with.generatedElsewhere > 0;
            if (full && speed == SimSpeed::Slow) {
                // checked (every compared picture equal), then too slow for playback: Slow, never Broken
                REQUIRE(slowVerdict(s) && s.compared >= (uint64_t) gpu::Painter::CHECKS && with.generatedElsewhere > 0);
            } else if (full && speed == SimSpeed::Between) {
                REQUIRE(working || (slowVerdict(s) && s.compared >= (uint64_t) gpu::Painter::CHECKS));
            } else {
                REQUIRE(full ? working
                             : (s.state == PainterState::Working || s.state == PainterState::Checking) && s.compared > 0);
            }
            REQUIRE(painter.close() && d.inUse() == 0);
        } else {
            REQUIRE(s.state == PainterState::Broken && with.generatedElsewhere == s.drawn);
            REQUIRE(fault == 1 ? with.generatedElsewhere == 0 : with.generatedElsewhere > 0);
            REQUIRE(painter.close() == (fault == 1));
        }
        REQUIRE(d.firstProblem().empty());
        if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
    }
    printf("session %dx%d: %zu pictures out, %llu made between, the same with the GPU\n", w, h, want.size(),
           (unsigned long long) alone.generated);
}

// ------------------------------------------------------------------ NG11: the frame pool
using gpu::FramePool;

static bool sameImage(const Image &a, const Image &b) {
    for (int i = 0; i < 3; i++) {
        for (int y = 0; y < a.p[i].height; y++) {
            if (memcmp(a.p[i].row(y), b.p[i].row(y), (size_t) a.p[i].width) != 0) return false;
        }
    }
    return true;
}

// a frame of the pool, laid out as the decoder's and the processing's frames are (frame_pool_av.cpp)
static Image poolImage(FramePool &pool, FramePool::Kind kind, int w, int h, int &slot) {
    Image img;
    uint8_t *base = nullptr;
    slot = pool.take(kind, w, h, &base);
    REQUIRE(slot >= 0);
    if (slot < 0) return img;
    const gpu::FrameLayout l = gpu::FrameLayout::of(w, h);
    for (int i = 0; i < 3; i++) img.p[i] = {base + l.at[i], (int) l.pitch[i], i ? w / 2 : w, i ? h / 2 : h};
    return img;
}

static void ng11(const Material &m, const std::vector<std::unique_ptr<Frame>> &want) {
    std::string error;
    {   // slots, the limits of each kind, sizes, quarantine; on while any enable() has no disable()
        Simulated d;
        FramePool pool;
        uint8_t *base = nullptr;
        REQUIRE(pool.take(FramePool::SOURCE, W, H, &base) < 0 && !pool.counts().mapped);   // not enabled yet
        d.directBytes = 1LL << 30;                                              // room for all 24 slots
        REQUIRE(pool.enable(d, 0, error) && pool.enable(d, 0, error) && d.inUse() == 1);     // mapped once
        const int limit[2] = {pool.counts().limit[FramePool::SOURCE], pool.counts().limit[FramePool::OUTPUT]};
        REQUIRE(pool.counts().slots == FramePool::MAX_SLOTS && limit[0] == 10 && limit[1] == 14);   // as NG11
        std::vector<int> sources;
        for (int i = 0; i < limit[FramePool::SOURCE]; i++) {
            sources.push_back(pool.take(FramePool::SOURCE, W, H, &base));
            REQUIRE(sources.back() >= 0 && base == pool.data(sources.back()) && pool.slotAt(base) == sources.back());
        }
        REQUIRE(pool.take(FramePool::SOURCE, W, H, &base) < 0);                 // its kind's limit
        const int out = pool.take(FramePool::OUTPUT, W, H, &base);
        REQUIRE(out >= 0 && std::find(sources.begin(), sources.end(), out) == sources.end());
        REQUIRE(pool.take(FramePool::OUTPUT, W + 4, H, &base) < 0 && pool.take(FramePool::OUTPUT, 1928, H, &base) < 0);
        int slot = -1;
        Image img = poolImage(pool, FramePool::OUTPUT, W, H, slot);
        REQUIRE(pool.find(img) == slot);
        Image moved = img;
        moved.p[1].stride += 64;
        REQUIRE(pool.find(moved) < 0);                                          // not as the layout puts it
        Frame heap(W, H);
        REQUIRE(pool.find(heap.image) < 0);
        pool.give(slot);
        pool.quarantine(sources[1]);
        pool.give(sources[1]);
        pool.give(sources[0]);
        std::vector<int> again;
        for (int s; (s = pool.take(FramePool::OUTPUT, W, H, &base)) >= 0;) again.push_back(s);
        REQUIRE(std::find(again.begin(), again.end(), sources[1]) == again.end());   // never handed out again
        REQUIRE((int) again.size() == limit[FramePool::OUTPUT] - 1);
        const FramePool::Counts c = pool.counts();
        REQUIRE(c.quarantined == 1 && c.peak[FramePool::SOURCE] == limit[FramePool::SOURCE]
                && c.inUse[FramePool::OUTPUT] == limit[FramePool::OUTPUT] && c.refused[FramePool::SOURCE] >= 1);
        for (int s: again) pool.give(s);
        pool.give(out);
        pool.disable();
        REQUIRE(pool.take(FramePool::OUTPUT, W, H, &base) >= 0);                // one enable() left
        pool.give(pool.slotAt(base));
        pool.disable();
        REQUIRE(pool.take(FramePool::OUTPUT, W, H, &base) < 0 && !pool.counts().enabled);
    }
    for (int fault = 0; fault < 2; fault++) {   // drawing with frames of the pool, then a hang while drawing into one
        Simulated d;
        d.directBytes = 1LL << 30;   // room for all 24 slots: PICTURES sources at once
        FramePool pool;
        gpu::Painter p(d);
        p.setFramePool(&pool);
        REQUIRE(p.open(error) && pool.counts().enabled);
        std::vector<Image> sources(PICTURES);
        std::vector<int> slots(PICTURES);
        for (int t = 0; t < PICTURES; t++) {
            sources[t] = poolImage(pool, FramePool::SOURCE, W, H, slots[t]);
            for (int i = 0; i < 3; i++) copyPlane(m.frames[t]->image.p[i], sources[t].p[i], 0, sources[t].p[i].height);
            sources[t].key = m.frames[t]->image.key;
        }
        if (fault) d.hangAt = (gpu::Painter::CHECKS + 3) * gpu::Painter::SLICES + 2;   // in a picture after the checks
        int shown = 0, heapOut = 0;
        for (int n = 0; n < gpu::Painter::CHECKS + 20 && p.stats().state != PainterState::Broken; n++) {
            const size_t a = (size_t) (n % (PICTURES - 1));
            PairMotion motion;
            REQUIRE(motion.resize(W, H));
            REQUIRE(motion.analyse(sources[a], *m.small[a], sources[a + 1], *m.small[a + 1], effortOf(Quality::High)));
            int slot = -1;
            Frame heap(W, H);
            const bool inPool = n % 5 != 4;   // every fifth picture into ordinary memory: copied out as before
            Image out = inPool ? poolImage(pool, FramePool::OUTPUT, W, H, slot) : heap.image;
            heapOut += inPool ? 0 : 1;
            REQUIRE(motion.render(sources[a], sources[a + 1], 0.4, out, nullptr, &p));
            REQUIRE(sameImage(out, want[a]->image));                       // whoever drew it, wherever
            shown += motion.madeElsewhere();
            if (slot >= 0) pool.give(slot);
        }
        const gpu::PainterStats s = p.stats();
        if (!fault) {
            REQUIRE(s.state == PainterState::Working && s.copied == 0 && s.inPlace == 2 * (s.drawn + s.compared));
            REQUIRE(s.direct > 0 && s.direct + s.download.count() == s.drawn && (int) s.drawn == shown);
            REQUIRE(s.download.count() > 0 && (int) s.download.count() <= heapOut + 1);   // + a picture compared again
            REQUIRE(p.close() && d.inUse() == 1 && !pool.counts().enabled);              // the pool's memory stays
        } else {
            REQUIRE(s.state == PainterState::Broken && pool.counts().quarantined == 1 && !p.close());
        }
        for (int t = 0; t < PICTURES; t++) pool.give(slots[t]);
        REQUIRE(pool.counts().inUse[FramePool::SOURCE] == 0 && pool.counts().inUse[FramePool::OUTPUT] == 0);
        REQUIRE(d.firstProblem().empty());
    }
    {   // the console test's measurement in place
        Simulated d;
        FramePool pool;
        bench::Pictures pictures;
        for (auto &f: m.frames) {
            pictures.emplace_back(new Buffer);
            REQUIRE(pictures.back()->resize(W, H));
            pictures.back()->copyFrom(f->image);
        }
        gpu::Painter painter(d);
        painter.setFramePool(&pool);
        REQUIRE(painter.open(error));
        std::atomic<bool> cancel{false};
        const bench::GpuSpeed s = bench::measureGpu(pictures, painter, 30, 2, 0.2, cancel);
        const bench::InPlaceSpeed ip = bench::measureInPlace(pictures, painter, 20, cancel);
        REQUIRE(s.problem.empty() && ip.problem.empty() && ip.pictures >= 20 && ip.direct > 0 && ip.inPlace > 0);
        REQUIRE(ip.graphics.count() == (uint64_t) ip.pictures && pool.counts().inUse[FramePool::OUTPUT] == 0);
        REQUIRE(painter.close() && d.firstProblem().empty());
        printf("NG11 in place: %d pictures, %llu drawn into their frame, %llu sources in place; GPU p50 %.2f ms, "
               "with copies %.2f ms (simulated)\n", ip.pictures, (unsigned long long) ip.direct,
               (unsigned long long) ip.inPlace, ip.graphics.percentile(0.5), s.graphics.percentile(0.5));
    }
}

// NG13-FIX1: the frame pool's budget in the console's direct memory. NG13 on the console: in every session with the GPU
// the hardware decoder found too little (sceKernelAllocateDirectMemory 0x80020023, set-up code -3006) and the video
// was decoded in software. 255 MB free; NG11's 24 slots (72 MB) + drawing 40 + motion search 16 + decoder 142.25.
static void ng13fix1() {
    std::string error;
    constexpr long long MB = 1LL << 20;
    constexpr size_t DECODER = 149159936;   // the largest decoder session the console measured (1080p, depth 4)
    const size_t slot = FramePool::slotSize(), motion = gpu::Painter::motionMemoryBytes();
    auto unit = [](size_t n) { return (n + FramePool::UNIT - 1) / FramePool::UNIT * FramePool::UNIT; };
    REQUIRE(slot == (size_t) (3 * MB) && motion > 0 && FramePool::DECODER_RESERVE >= DECODER);
    REQUIRE(FramePool::budget(-1, 0, slot) == 0);                                   // not known: no pool
    REQUIRE(FramePool::budget(1LL << 30, 0, slot) == FramePool::MAX_SLOTS);
    REQUIRE(FramePool::budget(255 * MB, 208 * MB, slot) == 15);                     // 46 MB (2 MB units) of 47
    REQUIRE(FramePool::budget(225 * MB, 208 * MB, slot) == 0);                      // 5: fewer than MIN_SLOTS
    REQUIRE(FramePool::budget(226 * MB, 208 * MB, slot) == FramePool::MIN_SLOTS);
    REQUIRE(FramePool::budget(100 * MB, 208 * MB, slot) == 0);
    for (int n = FramePool::MIN_SLOTS; n <= FramePool::MAX_SLOTS; n++) {
        const int a = FramePool::limitOf(FramePool::SOURCE, n), b = FramePool::limitOf(FramePool::OUTPUT, n);
        REQUIRE(a >= 2 && b >= 2 && a + b == n);                                    // each kind finds some
    }
    {   // the console: the pool first, then the drawing; the motion search and a 1080p decoder still fit
        Simulated d;
        FramePool pool;
        gpu::Painter p(d);
        p.setFramePool(&pool);
        REQUIRE(p.open(error));
        const FramePool::Counts k = pool.counts();
        const size_t poolBytes = unit((size_t) k.slots * slot);
        REQUIRE(k.mapped && k.enabled && k.slots == 15 && k.freeBefore == 255 * MB && k.limit[0] == 6 && k.limit[1] == 9);
        REQUIRE(d.mapOrder.size() == 3 && d.mapOrder[0] == poolBytes);              // the pool before the drawing
        const size_t drawing = d.mapOrder[1] + d.mapOrder[2];
        REQUIRE(k.reserved == drawing + motion + FramePool::DECODER_RESERVE + FramePool::MARGIN);
        REQUIRE(d.freeDirectBytes() >= (long long) (motion + DECODER));             // what NG13 lacked
        REQUIRE((long long) (unit(24 * slot) + drawing + motion + DECODER) > 255 * MB);   // NG13's 24 slots: too much
        REQUIRE(p.close() && d.inUse() == 1);                                       // the drawing's memory back, the pool stays
        REQUIRE(p.open(error) && d.inUse() == 3 && d.mapOrder.size() == 5 && pool.counts().slots == 15);   // not again
        const std::string note = pool.memoryNote(&d);
        REQUIRE(note.find("15 slots") != std::string::npos && note.find("frame pool 46.0 MB") != std::string::npos
                && note.find("holds 86.0 MB") != std::string::npos && note.find("free in one piece 169 MB") != std::string::npos);
        printf("NG13-FIX1 budget: %d slots (%.0f MB) of %lld MB, drawing %.0f MB, motion search %.0f MB, then %lld MB "
               "free for the decoder (needs %.2f); %s\n", k.slots, (double) poolBytes / MB, k.freeBefore / MB,
               (double) drawing / MB, (double) motion / MB, d.freeDirectBytes() / MB, (double) DECODER / MB, note.c_str());
        REQUIRE(p.close());
    }
    {   // too little for a useful pool: the drawing works without it (copies as before), the decoder keeps its room
        Simulated d;
        d.directBytes = 220 * MB;
        FramePool pool;
        gpu::Painter p(d);
        p.setFramePool(&pool);
        REQUIRE(p.open(error) && !pool.counts().mapped && !pool.counts().enabled && d.mapOrder.size() == 2);
        REQUIRE(d.freeDirectBytes() >= (long long) (motion + DECODER));
        uint8_t *base = nullptr;
        REQUIRE(pool.take(FramePool::OUTPUT, W, H, &base) < 0);
        REQUIRE(p.close() && d.inUse() == 0);
    }
    {   // a driver that is not there: no memory at all, the pool included
        Simulated d;
        d.noDriver = true;
        FramePool pool;
        gpu::Painter p(d);
        p.setFramePool(&pool);
        REQUIRE(!p.open(error) && d.inUse() == 0 && !pool.counts().mapped);
    }
}

// NG18: Picture Restoration on the simulated GPU: whole pictures as the processor's twin, its checks, its faults, frames of
// the pool, beside the drawing, and the console test's measurement
static void restoreTwin(const Image &in, const Image &out, const restoration::Strength &s) {
    restoration::Plane i[3], o[3];
    for (int c = 0; c < 3; c++) {
        i[c] = {in.p[c].data, in.p[c].stride};
        o[c] = {out.p[c].data, out.p[c].stride};
    }
    restoration::restorePicture(i, o, in.width(), in.height(), s);   // NG18-FIX1: with the coarse stage
}

static void ng18(const Material &m) {
    std::string error;
    restoration::Levels most;
    most.smooth = 3;
    most.block = 2;
    const restoration::Strength strengths[2] = {restoration::strengthOf(restoration::Levels(), W, H),
                                                restoration::strengthOf(most, W, H)};
    auto job = [&](int n, const Image &out) {
        RestoreJob j;
        j.from = m.frames[(size_t) (n % PICTURES)]->image;
        j.out = out;
        j.strength = strengths[n % 2];
        return j;
    };
    {   // its checks, then its pictures: every one the same as the processor's
        Simulated d;
        gpu::Painter p(d);
        REQUIRE(!p.usable() && p.open(error) && p.usable());
        int same = 0;
        for (int n = 0; n < gpu::Painter::RESTORE_CHECKS + 30; n++) {
            Frame out(W, H), twin(W, H);
            const RestoreJob j = job(n, out.image);
            REQUIRE(p.restore(j, nullptr));
            restoreTwin(j.from, twin.image, j.strength);
            same += out == twin;
        }
        const gpu::RestoreStats s = p.restoreStats();
        REQUIRE(same == gpu::Painter::RESTORE_CHECKS + 30 && s.state == gpu::RestoreState::Working);
        REQUIRE(s.restored == (uint64_t) same && s.compared == (uint64_t) gpu::Painter::RESTORE_CHECKS);
        REQUIRE(s.work.count() == (uint64_t) same && p.stats().drawn == 0);   // the drawing's numbers stay its own
        Frame spare(W, H);
        RestoreJob none = job(0, spare.image);
        none.strength = restoration::Strength();
        REQUIRE(!p.restore(none, nullptr) && p.restoreStats().unsupported == 1);
        REQUIRE(p.close() && !p.usable() && d.inUse() == 0 && d.firstProblem().empty());
        REQUIRE(p.open(error) && p.restoreStats().state == gpu::RestoreState::Checking && p.close());
    }
    REQUIRE(!strengths[0].coarseOn() && strengths[1].coarseOn());   // both kinds of submission
    // NG18-FIX1: a wrong result of any stage: off. NG18-FIX2: the fine stage in two row slices, then (with the coarse
    // stage) the grids and, for a compared picture, the application on their own: pictures 1 and 3 are submissions
    // 1-2 and 7-8, pictures 2 and 4 are 3-6 and 9-12 (fine, fine, grids, application).
    struct Wrong {
        int at, restored;
        const gpurestore::Kernel *kernel;
        const char *reason;
    };
    const Wrong wrongs[] = {{7, 2, nullptr, "a wrong pixel: plane 0"},
                            {8, 2, nullptr, "a wrong pixel: plane 0"},   // the second slice's first row
                            {7, 2, &gpurestore::restoreChroma, "a wrong pixel: plane 1"},
                            {8, 2, &gpurestore::restoreChroma, "a wrong pixel: plane 1"},
                            {11, 3, &gpurestore::restoreCells, "a wrong cell"},
                            {11, 3, &gpurestore::restoreCoarse, "a wrong colour correction"},
                            {12, 3, &gpurestore::restoreApply, "a wrong pixel: plane 1"}};
    for (const Wrong &w: wrongs) {
        Simulated d;
        gpu::Painter p(d);
        REQUIRE(p.open(error));
        d.wrongAt = w.at;
        d.wrongKernel = w.kernel;
        int restored = 0;
        for (int n = 0; n < 6; n++) {
            Frame out(W, H);
            restored += p.restore(job(n, out.image), nullptr);
        }
        const gpu::RestoreStats s = p.restoreStats();
        if (!(restored == w.restored && s.reason.find(w.reason) == 0)) {
            printf("wrong at %d (%s): %d restored, \"%s\"\n", w.at, w.kernel ? w.kernel->name : "all", restored,
                   s.reason.c_str());
        }
        REQUIRE(restored == w.restored && s.state == gpu::RestoreState::Broken && s.reason.find(w.reason) == 0);
        REQUIRE(!p.usable() && p.stats().state == PainterState::Checking);   // the drawing goes on
        REQUIRE(p.close() && d.firstProblem().empty());
        REQUIRE(p.open(error) && !p.usable() && p.close());   // off for this run of the app
    }
    {   // NG18-FIX1: a colour blotch in the dark, at the strongest: the coarse stage really corrects, as the twin
        Simulated d;
        gpu::Painter p(d);
        REQUIRE(p.open(error));
        Frame in(W, H), out(W, H), twin(W, H), fineOnly(W, H);
        for (int y = 0; y < H; y++) memset(in.image.p[0].row(y), 40, (size_t) W);
        for (int c = 1; c < 3; c++) {
            const Plane &pl = in.image.p[c];
            for (int y = 0; y < pl.height; y++) {
                for (int x = 0; x < pl.width; x++) {
                    const double r2 = (x - pl.width / 2.0) * (x - pl.width / 2.0) + (y - pl.height / 2.0) * (y - pl.height / 2.0);
                    pl.row(y)[x] = (uint8_t) std::lround(128 + (c == 1 ? 4 : -3) * std::exp(-r2 / (2 * 10.0 * 10.0)));
                }
            }
        }
        for (int n = 0; n < gpu::Painter::RESTORE_CHECKS + 2; n++) {   // compared, then not
            RestoreJob j;
            j.from = in.image;
            j.from.key = 5000;
            j.out = out.image;
            j.strength = strengths[1];
            REQUIRE(p.restore(j, nullptr));
            restoreTwin(j.from, twin.image, j.strength);
            REQUIRE(out == twin);
        }
        restoration::Strength fine = strengths[1];
        fine.coarseColour = 0;
        restoreTwin(in.image, fineOnly.image, fine);
        REQUIRE(!(twin == fineOnly));   // the coarse stage changed colour pixels
        REQUIRE(p.close() && d.firstProblem().empty());
    }
    {   // work that never ends: nothing more is sent, its memory stays
        Simulated d;
        gpu::Painter p(d);
        REQUIRE(p.open(error));
        d.hangAt = 3;
        int restored = 0;
        for (int n = 0; n < 4; n++) {
            Frame out(W, H);
            restored += p.restore(job(n, out.image), nullptr);
        }
        REQUIRE(restored == 1 && p.restoreStats().state == gpu::RestoreState::Broken);
        REQUIRE(p.stats().state == PainterState::Broken && !p.close());
    }
    {   // NG18-FIX2: its own turn. Two threads draw without a pause on a slow GPU (each picture's slices 4 x 12 ms:
        // the drawing's average soon above LONGEST_WAIT, so a second drawing picture waits for the first): a
        // restoration still takes a free place at once (NG18-FIX1: in the drawing's line, under its estimate).
        // NG18-FIX4: the 12 ms are the drawing's own work (between its clock stamps), as its estimate now counts.
        Simulated d;
        gpu::Painter p(d);
        REQUIRE(p.open(error));
        std::vector<std::unique_ptr<Frame>> all = wanted(m);
        for (int n = 0; n < gpu::Painter::CHECKS; n++) {   // the drawing's checks first, quickly
            Frame out(W, H);
            make(m, n, &p, out, all[(size_t) (n % (PICTURES - 1))].get());
        }
        for (int n = 0; n < gpu::Painter::RESTORE_CHECKS; n++) {
            Frame out(W, H);
            REQUIRE(p.restore(job(n, out.image), nullptr));
        }
        d.paintUs = 12000;
        std::atomic<bool> drawing{true};
        std::atomic<int> drawn{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 2; t++) {
            threads.emplace_back([&, t] {
                for (int n = t; drawing.load(); n += 2) {
                    Frame out(W, H);
                    bool ok = false;
                    make(m, n, &p, out, nullptr, 0.4, nullptr, &ok);
                    drawn += ok;
                }
            });
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        const gpu::RestoreStats before = p.restoreStats();
        int restored = 0;
        for (int n = 0; n < 6; n++) {
            Frame out(W, H);
            restored += p.restore(job(n, out.image), nullptr);
        }
        drawing = false;
        for (auto &t: threads) t.join();
        const gpu::RestoreStats after = p.restoreStats();
        const gpu::PainterStats ds = p.stats();
        if (after.queued.count() != before.queued.count()) {
            printf("restoration waited for a place %llu times beside the drawing\n",
                   (unsigned long long) (after.queued.count() - before.queued.count()));
        }
        REQUIRE(restored == 6 && after.queued.count() == before.queued.count() && drawn > 0);
        REQUIRE(ds.queued.count() > 0);   // the drawing's own limit still holds: its second picture waited
        REQUIRE(p.close() && d.firstProblem().empty());
    }
    {   // NG18-FIX4: the drawing's estimate on the GPU's own clock. Each submission waits 12 ms before it runs (other
        // work queued on the GPU: the restoration's, the motion search's) but the drawing's own work is short. Three
        // threads draw while pictures are restored: they seldom wait for a place (NG18-FIX2 counted the 12 ms waits as
        // drawing work, so a second picture waited for the first), the restoration still never waits (one place stays
        // its own while it restores), and TOO_SLOW judges a picture's own time (no Slow with ~150 ms per picture).
        Simulated d;
        gpu::Painter p(d);
        REQUIRE(p.open(error));
        std::vector<std::unique_ptr<Frame>> all = wanted(m);
        for (int n = 0; n < gpu::Painter::CHECKS; n++) {
            Frame out(W, H);
            make(m, n, &p, out, all[(size_t) (n % (PICTURES - 1))].get());
        }
        for (int n = 0; n < gpu::Painter::RESTORE_CHECKS; n++) {
            Frame out(W, H);
            REQUIRE(p.restore(job(n, out.image), nullptr));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        for (int n = 0; n < 2; n++) {   // the clock's rate: two ends 0.3 s apart
            Frame out(W, H);
            make(m, n, &p, out, nullptr);
        }
        d.workUs = 12000;
        std::atomic<bool> drawing{true};
        std::atomic<int> drawn{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 3; t++) {
            threads.emplace_back([&, t] {
                for (int n = t; drawing.load(); n += 3) {
                    Frame out(W, H);
                    bool ok = false;
                    make(m, n, &p, out, nullptr, 0.4, nullptr, &ok);
                    drawn += ok;
                }
            });
        }
        const gpu::PainterStats first = p.stats();
        const gpu::RestoreStats before = p.restoreStats();
        int restored = 0;
        for (int n = 0; n < 40; n++) {   // the feeder: one after the other, several seconds
            Frame out(W, H);
            restored += p.restore(job(n, out.image), nullptr);
        }
        drawing = false;
        for (auto &t: threads) t.join();
        const gpu::RestoreStats after = p.restoreStats();
        const gpu::PainterStats ds = p.stats();
        printf("NG18-FIX4: %d drawn beside 40 restorations; drawing waited %llu times, restoration %llu; work p50 %.1f ms, "
               "the GPU's own p50 %.2f ms; whole p50 %.1f ms\n", drawn.load(),
               (unsigned long long) (ds.queued.count() - first.queued.count()),
               (unsigned long long) (after.queued.count() - before.queued.count()), ds.work.percentile(0.5),
               ds.gpu.percentile(0.5), ds.whole.percentile(0.5));
        REQUIRE(restored == 40 && drawn > 0);
        // the GPU's own clock leaves out the 12 ms each submission waited before it ran (every picture's work is at
        // least its own time + 12 ms, so the medians are too; 9 ms leaves room for the percentiles' rounding). NG27:
        // this holds in every build; the ratio below only where the simulated GPU is quick (not TSan's ~21 ms)
        REQUIRE(ds.gpu.count() > 0 && ds.gpu.percentile(0.5) + 9 < ds.work.percentile(0.5));
        REQUIRE(after.queued.count() == before.queued.count());      // the restoration never waits
        // The simulated GPU's own drawing is C++ on this processor: a few ms (ASan), far more under TSan, where the
        // timing checks say nothing (the third picture waits whenever two pictures' own work exceeds LONGEST_WAIT).
        // NG27: judged on what the painter itself goes by (its average of the GPU's own time, drawingAdmitted()), with a
        // margin: ASan's simulated GPU takes ~9.8 ms a picture, right at the edge where two pictures' own work reaches
        // LONGEST_WAIT, so whether the third waits was chance there (33 of 60 once, 0-11 in other runs). The plain build
        // (check_paint.sh) runs these checks with ~3 ms a picture.
        if (ds.gpu.mean() * 2 < 0.8 * 1000 * gpu::Painter::LONGEST_WAIT) {
            REQUIRE(ds.gpu.percentile(0.5) * 4 < ds.work.percentile(0.5));
            // the drawing: rarely a wait for a place (NG18-FIX2's estimate made most of them wait), and not Slow
            REQUIRE((ds.queued.count() - first.queued.count()) * 4 < (uint64_t) drawn.load());
            REQUIRE(ds.state == PainterState::Working && ds.whole.percentile(0.5) > 1000 * gpu::Painter::TOO_SLOW);
        } else {
            printf("NG18-FIX4: the simulated GPU's own drawing is too slow in this build for the timing checks\n");
        }
        REQUIRE(p.close() && d.firstProblem().empty());
    }
    {   // NG18-FIX4: the restoration's place. Four threads draw (the GPU's own work short): while pictures are
        // restored, at most three draw at once and the restoration finds its place at once; without restoration all four
        // places draw (normal playback keeps NG17's four).
        Simulated d;
        gpu::Painter p(d);
        REQUIRE(p.open(error));
        std::vector<std::unique_ptr<Frame>> all = wanted(m);
        for (int n = 0; n < gpu::Painter::CHECKS; n++) {
            Frame out(W, H);
            make(m, n, &p, out, all[(size_t) (n % (PICTURES - 1))].get());
        }
        for (int n = 0; n < gpu::Painter::RESTORE_CHECKS; n++) {
            Frame out(W, H);
            REQUIRE(p.restore(job(n, out.image), nullptr));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(600));   // RESTORING_SPAN over, and the clock's rate
        for (int n = 0; n < 2; n++) {
            Frame out(W, H);
            make(m, n, &p, out, nullptr);
        }
        d.workUs = 8000;
        std::atomic<int> phase{0};     // 0: drawing only, 1: with restoration, 2: stop
        std::atomic<int> drawn{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; t++) {
            threads.emplace_back([&, t] {
                for (int n = t; phase.load() < 2; n += 4) {
                    Frame out(W, H);
                    bool ok = false;
                    make(m, n, &p, out, nullptr, 0.4, nullptr, &ok);
                    drawn += ok;
                }
            });
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        const gpu::PainterStats alone = p.stats();
        phase = 1;
        {   // the first may wait: all four places drew until now
            Frame out(W, H);
            REQUIRE(p.restore(job(0, out.image), nullptr));
        }
        const gpu::RestoreStats before = p.restoreStats();
        int restored = 0;
        for (int n = 0; n < 20; n++) {
            Frame out(W, H);
            restored += p.restore(job(n, out.image), nullptr);
        }
        const gpu::RestoreStats after = p.restoreStats();
        const gpu::PainterStats withRestoration = p.stats();
        phase = 2;
        for (auto &t: threads) t.join();
        printf("NG18-FIX4: four drawing threads, waits for a place: %llu alone, %llu beside restoration (restoration %llu)\n",
               (unsigned long long) alone.queued.count(),
               (unsigned long long) (withRestoration.queued.count() - alone.queued.count()),
               (unsigned long long) (after.queued.count() - before.queued.count()));
        REQUIRE(restored == 20 && drawn > 0);
        REQUIRE(after.queued.count() == before.queued.count());              // its place was there each time
        REQUIRE(withRestoration.queued.count() > alone.queued.count());      // a fourth drawing picture waited for it
        REQUIRE(p.close() && d.firstProblem().empty());
    }
    {   // frames of the pool: sources read where they are, results written straight into their frames
        Simulated d;
        d.directBytes = 1LL << 30;
        FramePool pool;
        gpu::Painter p(d);
        p.setFramePool(&pool);
        REQUIRE(p.open(error));
        for (int n = 0; n < gpu::Painter::RESTORE_CHECKS + 4; n++) {
            int from = -1, to = -1;
            Image source = poolImage(pool, FramePool::SOURCE, W, H, from), out = poolImage(pool, FramePool::OUTPUT, W, H, to);
            for (int i = 0; i < 3; i++) copyPlane(m.frames[(size_t) (n % PICTURES)]->image.p[i], source.p[i], 0, source.p[i].height);
            source.key = 1000 + (uint64_t) n;
            RestoreJob j = job(n, out);
            j.from = source;
            Frame twin(W, H);
            REQUIRE(p.restore(j, nullptr));
            restoreTwin(source, twin.image, j.strength);
            REQUIRE(sameImage(out, twin.image));
            pool.give(from);
            pool.give(to);
        }
        const gpu::RestoreStats s = p.restoreStats();
        REQUIRE(s.inPlace == s.restored && s.direct == s.restored && s.copied == 0);
        REQUIRE(p.close() && d.firstProblem().empty());
    }
    {   // beside the drawing, from other threads (TSan), and given up at a seek
        Simulated d;
        gpu::Painter p(d);
        REQUIRE(p.open(error));
        const auto want = wanted(m);
        std::atomic<int> wrong{0}, restored{0};
        Stop stop{false};
        std::thread drawer([&] {
            for (int n = 0; n < 30; n++) {
                Frame out(W, H);
                bool ok = false;
                make(m, n, &p, out, nullptr, 0.4, nullptr, &ok);
                wrong += !(out == *want[(size_t) (n % (PICTURES - 1))]);
            }
        });
        std::thread restorer([&] {
            for (int n = 0; n < 30; n++) {
                Frame out(W, H), twin(W, H);
                const RestoreJob j = job(n, out.image);
                if (p.restore(j, &stop)) {
                    restoreTwin(j.from, twin.image, j.strength);
                    wrong += !(out == twin);
                    restored++;
                }
            }
        });
        drawer.join();
        restorer.join();
        REQUIRE(wrong == 0 && restored == 30 && p.stats().drawn > 0);
        stop = true;   // a seek: given up before anything is sent
        Frame out(W, H);
        const int before = d.submissions;
        REQUIRE(!p.restore(job(1, out.image), &stop) && d.submissions == before);
        REQUIRE(p.close() && d.firstProblem().empty());
    }
    {   // the console test's measurement (gpu-restore)
        Simulated d;
        bench::Pictures pictures;
        for (auto &f: m.frames) {
            pictures.emplace_back(new Buffer);
            REQUIRE(pictures.back()->resize(W, H));
            pictures.back()->copyFrom(f->image);
        }
        gpu::Painter p(d);
        REQUIRE(p.open(error));
        std::atomic<bool> cancel{false};
        const bench::GpuRestoreSpeed s = bench::measureGpuRestore(pictures, p, 5, cancel);
        // NG18-FIX1: the test pictures measure clean: nothing chosen, no GPU work for them
        const int kinds = s.measured.any() ? 3 : 2;
        REQUIRE(s.problem.empty() && s.compared == 2 * kinds && s.weakest.count() == 5 && s.strongest.count() == 5
                && s.chosen.count() == (kinds == 3 ? 5u : 0u) && s.measure.count() == 4);
        printf("NG18 restoration on the simulated GPU: %d whole pictures the same, %llu restored; chosen: %s\n",
               s.compared, (unsigned long long) s.stats.restored,
               restoration::describe(s.defects, s.measured).c_str());
        // NG18-FIX1: a second set of other pictures on the same painter, as gpu-restore measures the dark film, then
        // the clean film. The console's "clean film: plane 0, 0 x 0: 63, not 16": both sets had the same keys, so the
        // painter read the first set's copy it still kept.
        bench::Pictures others;
        for (auto &f: m.frames) {
            others.emplace_back(new Buffer);
            REQUIRE(others.back()->resize(W, H));
            others.back()->copyFrom(f->image);
            for (int c = 0; c < 3; c++) {
                const enhance::Plane &pl = others.back()->image().p[c];
                for (int y = 0; y < pl.height; y++) {
                    for (int x = 0; x < pl.width; x++) pl.row(y)[x] = (uint8_t) (255 - pl.row(y)[x]);
                }
            }
        }
        const bench::GpuRestoreSpeed o = bench::measureGpuRestore(others, p, 5, cancel);
        printf("NG18-FIX1 second set on the same painter: %s, %d the same\n",
               o.problem.empty() ? "right" : o.problem.c_str(), o.compared);
        REQUIRE(o.problem.empty() && o.compared == 2 * (o.measured.any() ? 3 : 2));
        REQUIRE(p.close() && d.firstProblem().empty());
        Simulated bad;
        gpu::Painter q(bad);
        REQUIRE(q.open(error));
        bad.wrongAt = 1;
        const bench::GpuRestoreSpeed f = bench::measureGpuRestore(pictures, q, 5, cancel);
        REQUIRE(!f.problem.empty());
        REQUIRE(q.close());
    }
}

int main() {
    // NG8: 220, not 150. The simulated GPU (the kernel as C++) is slower since the overlapped brightness; under TSan
    // only about 30 of 142 pictures reached it, and the hang after 29 was not always reached.
    sessionChecks(W, H, 220, true, true);
    sessionChecks(1920, 1080, 44, false, false);
    const Material m;
    const auto want = wanted(m);
    auto run = [&](gpu::Painter &p, int count) {
        int shown = 0;
        for (int n = 0; n < count; n++) {
            Frame out(W, H);
            shown += make(m, n, &p, out, want[(size_t) (n % (PICTURES - 1))].get());
        }
        return shown;
    };
    {   // the normal way: compared, then shown; sources copied once; memory given back; opened again
        Simulated d;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(run(p, 1) == 0 && d.submissions == 0);       // not open: nothing is sent
        REQUIRE(p.open(error) && p.open(error) && d.submissions == 0);
        REQUIRE(run(p, gpu::Painter::CHECKS) == 0);
        REQUIRE(p.stats().state == PainterState::Working && p.stats().compared == (uint64_t) gpu::Painter::CHECKS);
        REQUIRE(run(p, 30) == 30);
        gpu::PainterStats s = p.stats();
        REQUIRE(s.drawn == 30 && s.copied == PICTURES && s.reused == 2 * 54 - PICTURES && s.busy == 0);
        REQUIRE(d.submissions == 54 * gpu::Painter::SLICES && s.work.count() == 54 && s.whole.count() == 30);
        Frame odd(324, H);                                    // not whole words in colour
        Material other(324, H);
        REQUIRE(make(other, 0, &p, odd) == 0 && p.stats().unsupported == 1);
        REQUIRE(run(p, (int) gpu::Painter::RECHECK) == (int) gpu::Painter::RECHECK - 1);   // one compared again
        REQUIRE(p.stats().compared == (uint64_t) gpu::Painter::CHECKS + 1);
        REQUIRE(p.close() && d.inUse() == 0 && p.stats().state == PainterState::Closed);
        REQUIRE(run(p, 2) == 0);
        REQUIRE(p.open(error) && run(p, 1) == 0 && p.stats().state == PainterState::Checking);
        REQUIRE(d.firstProblem().empty());
        if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
    }
    for (int at: {1, 5, gpu::Painter::CHECKS * gpu::Painter::SLICES + 2}) {
        {   // refused
            Simulated d;
            d.refuseAt = at;
            gpu::Painter p(d);
            std::string error;
            REQUIRE(p.open(error));
            run(p, 40);                                       // every picture is right all the same
            REQUIRE(p.stats().state == PainterState::Broken && d.submissions == at);
            REQUIRE(!p.open(error) && !error.empty() && p.close() && d.inUse() == 0);
        }
        {   // never ends: nothing more is sent, and the memory stays
            Simulated d;
            d.hangAt = at;
            gpu::Painter p(d);
            std::string error;
            REQUIRE(p.open(error));
            run(p, 40);
            REQUIRE(p.stats().state == PainterState::Broken && d.submissions == at);
            REQUIRE(!p.open(error) && !p.close() && d.inUse() == 2);
        }
        {   // the clock jumps while work runs: not a failure
            Simulated d;
            d.jumpAt = at;
            gpu::Painter p(d);
            std::string error;
            REQUIRE(p.open(error));
            run(p, 40);
            REQUIRE(p.stats().state == PainterState::Working && p.close());
        }
    }
    for (int at: {1, 3, 80}) {   // one wrong pixel in what is compared
        Simulated d;
        d.wrongAt = at;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(p.open(error));
        REQUIRE(run(p, 40) == 0);
        REQUIRE(p.stats().state == PainterState::Broken && p.stats().reason.find("a wrong pixel") == 0);
        REQUIRE(p.close() && d.inUse() == 0);
    }
    for (int at: {1, 2}) {   // no memory, then memory
        Simulated d;
        d.failMapAt = at;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(!p.open(error) && error == "no memory" && d.inUse() == 0 && run(p, 1) == 0);
        REQUIRE(p.open(error) && run(p, 1) == 0 && p.close() && d.inUse() == 0);
    }
    {
        Simulated d;
        d.noDriver = true;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(!p.open(error) && error == "no driver" && run(p, 1) == 0 && d.submissions == 0);
        d.noDriver = false;
        REQUIRE(p.open(error));
        d.keepMemory = true;                                  // cannot be given back: off for good
        REQUIRE(!p.close() && p.stats().state == PainterState::Broken && !p.open(error));
        d.keepMemory = false;
    }
    {   // the time a worker only waits for the GPU is counted apart from its own work (the load the ladder sees)
        Simulated d;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(p.open(error));
        run(p, gpu::Painter::CHECKS);
        d.workUs = 4000;                                      // per slice
        Frame out(W, H);
        double waited = -1;
        REQUIRE(make(m, 3, &p, out, want[3].get(), 0.4, nullptr, nullptr, &waited) == 1);
        REQUIRE(waited >= gpu::Painter::SLICES * 0.004 && waited < 1);
        d.workUs = 0;
        REQUIRE(make(m, 4, nullptr, out, want[4].get(), 0.4, nullptr, nullptr, &waited) == 0 && waited == 0);
        REQUIRE(p.close());
    }
    {   // too slow (NG18-FIX4: its own work, between its clock stamps; work queued before it is not its time)
        Simulated d;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(p.open(error));
        run(p, gpu::Painter::CHECKS);
        d.paintUs = 9000;
        run(p, 40);
        REQUIRE(p.stats().state == PainterState::Slow && p.stats().drawn >= 32);
        d.paintUs = 0;
        REQUIRE(p.open(error) && p.stats().state == PainterState::Checking && p.close());
    }
    {   // stopped at any time: nothing is kept
        Simulated d;
        d.workUs = 1000;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(p.open(error));
        for (int n = 0; n < 60; n++) {
            Stop stop{false};
            std::thread t([&] {
                std::this_thread::sleep_for(std::chrono::microseconds(700 * (n % 30)));
                stop = true;
            });
            Frame out(W, H);
            bool ok = false;
            make(m, n, &p, out, nullptr, 0.4, &stop, &ok);
            if (ok) REQUIRE(out == *want[(size_t) (n % (PICTURES - 1))]);
            t.join();
        }
        REQUIRE(p.close() && d.inUse() == 0 && d.firstProblem().empty());
    }
    for (int fault = 0; fault < 4; fault++) {   // five workers, like the player, and close() while they run
        for (int us: {0, 1500}) {
            Simulated d;
            d.workUs = us;
            gpu::Painter p(d);
            std::string error;
            REQUIRE(p.open(error));
            // (NG8: 24, not 60. The simulated GPU, the kernel as C++ under ASan, takes longer per picture since the
            // overlapped brightness; with it busy for most pictures, runs ended near 60 submissions and missed the fault)
            (fault == 1 ? d.hangAt : fault == 2 ? d.refuseAt : d.wrongAt) = fault ? 24 : 0;
            std::atomic<int> shown{0};
            std::vector<std::thread> workers;
            for (int t = 0; t < 5; t++) {
                workers.emplace_back([&, t] {
                    for (int n = 0; n < 24; n++) {
                        Frame out(W, H);
                        shown += make(m, t + n, &p, out, want[(size_t) ((t + n) % (PICTURES - 1))].get());
                    }
                });
            }
            if (fault == 0 && us == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
                REQUIRE(p.close() && d.inUse() == 0);
                REQUIRE(p.open(error));
            }
            for (auto &w: workers) w.join();
            const gpu::PainterStats s = p.stats();
            REQUIRE(fault ? s.state == PainterState::Broken
                          : s.state == PainterState::Working || s.state == PainterState::Checking);
            // NG17-FIX1: a picture that finds every place in use waits for its turn: none goes to the processor
            REQUIRE(fault != 0 || s.busy == 0);
            REQUIRE(fault != 0 || us == 0 || (s.queued.count() > 0 && s.notice.count() > 0));
            REQUIRE(p.close() == (fault != 1) && d.inUse() == (fault == 1 ? 2u : 0u));
            REQUIRE(d.firstProblem().empty());
            if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
        }
    }
    {   // NG17-FIX1 off (the Validation's before steps): NG17's way, the processor draws what finds no place
        gpu::setFix1Scheduling(false);
        Simulated d;
        d.workUs = 3000;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(p.open(error));
        std::vector<std::thread> workers;
        for (int t = 0; t < 5; t++) {
            workers.emplace_back([&, t] {
                for (int n = 0; n < 16; n++) {
                    Frame out(W, H);
                    make(m, t + n, &p, out, want[(size_t) ((t + n) % (PICTURES - 1))].get());
                }
            });
        }
        for (auto &w: workers) w.join();
        const gpu::PainterStats s = p.stats();
        REQUIRE(s.busy > 0 && s.queued.count() == 0);
        printf("NG17 scheduling, 5 workers: %llu drawn, %llu compared, %llu left to the processor\n",
               (unsigned long long) s.drawn, (unsigned long long) s.compared, (unsigned long long) s.busy);
        REQUIRE(p.close() && d.firstProblem().empty());
        gpu::setFix1Scheduling(true);
    }
    {   // NG17-FIX1: a seek while pictures wait for their turn: they give up at once, the processor draws nothing
        Simulated d;
        gpu::Painter p(d);
        std::string error;
        REQUIRE(p.open(error));
        run(p, gpu::Painter::CHECKS);
        d.workUs = 6000;                                      // 24 ms a picture: the others wait in line
        Stop stop{false};
        std::atomic<int> made{0}, given{0};
        std::vector<std::thread> workers;
        for (int t = 0; t < 8; t++) {
            workers.emplace_back([&, t] {
                for (int n = 0; n < 40 && !stop; n++) {
                    Frame out(W, H);
                    bool ok = false;
                    make(m, t + n, &p, out, nullptr, 0.4, &stop, &ok);
                    if (ok) {
                        made++;
                        REQUIRE(out == *want[(size_t) ((t + n) % (PICTURES - 1))]);
                    } else {
                        given++;
                    }
                }
            });
        }
        for (int i = 0; i < 5000 && p.stats().drawn < 2; i++) {   // pictures in flight, others in line
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const double from = d.seconds();
        stop = true;
        for (auto &w: workers) w.join();
        const gpu::PainterStats s = p.stats();
        REQUIRE(d.seconds() - from < 0.5 && given > 0 && s.stopped > 0 && s.busy == 0 && s.queued.count() > 0);
        printf("NG17-FIX1 seek with 8 workers: %d made, %d given up, %llu waited for a place (worst %.1f ms)\n",
               made.load(), given.load(), (unsigned long long) s.queued.count(), s.queued.worst());
        REQUIRE(p.close() && d.inUse() == 0 && d.firstProblem().empty());
    }
    for (int fault = 0; fault < 3; fault++) {   // the console test's measurement
        Simulated d;
        bench::Pictures p;
        for (auto &f: m.frames) {
            p.emplace_back(new Buffer);
            REQUIRE(p.back()->resize(W, H));
            p.back()->copyFrom(f->image);
        }
        gpu::Painter painter(d);
        std::string error;
        REQUIRE(painter.open(error));
        (fault == 1 ? d.hangAt : d.wrongAt) = fault ? 30 : 0;
        std::atomic<bool> cancel{false};
        const bench::GpuSpeed s = bench::measureGpu(p, painter, 60, 3, 0.5, cancel);
        const SimSpeed speed = simulatedSpeed(s.stats);
        if (fault == 0 && speed != SimSpeed::Fast && !s.problem.empty()) {
            // NG27: the simulated GPU of this build is too slow for playback (TSan): the measurement says so, by name,
            // after the checked pictures, and nothing was wrong
            REQUIRE(slowVerdict(s.stats) && s.problem == s.stats.reason && s.compared >= gpu::Painter::CHECKS);
            printf("console test measurement: the simulated GPU is too slow in this build (%s)\n", s.problem.c_str());
        } else {
            REQUIRE(s.problem.empty() == (fault == 0));
            REQUIRE(fault != 0 || (s.compared == 60 && s.processorPairs > 0 && s.graphicsPairs > 0
                                   && s.graphics.count() == 60u - (unsigned) gpu::Painter::CHECKS));
        }
        REQUIRE(painter.close() == (fault != 1));
        if (fault == 1) {   // another one on the same device sends nothing either
            const int before = d.submissions;
            gpu::Painter second(d);
            REQUIRE(!second.open(error) && run(second, 2) == 0 && d.submissions == before);
        }
        REQUIRE(d.firstProblem().empty());
    }
    ng11(m, want);
    ng13fix1();
    ng18(m);
    printf("%s painter: %ld checks, %ld failures\n", failures ? "FAIL" : "PASS", checks.load(), failures.load());
    return failures != 0;
}
