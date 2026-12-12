// PC test of the motion search on the graphics processor (src/player/gpu/painter_motion.cpp): the real packets are read
// and the real programs (motion.cl and paint.cl as C++) run on a simulated graphics processor with its own thread and
// clock. It shows that the player's side is right (the order of the work, its memory, the processor's part between the
// halves, the checks, every failure ending with the processor's own vectors), not that the PS4's GPU computes the same.

#include "host_cl.h"

// motion.cl beside paint.cl (host_cl.h holds that one): the same words of the kernel language, its own namespace
namespace hostmotion {
    using hostcl::AVG4;
    using hostcl::BYTES;
    using hostcl::SAD4;
    using hostcl::current;
    using hostcl::uchar;
    using hostcl::uint;
#define KERNEL inline
#define INLINE inline
#define __global
#define restrict __restrict
#define GROUP_X() (current.groupX)
#define GROUP_Y() (current.groupY)
#define ITEM() (current.item)
#include "../../src/player/gpu/motion.cl"
#undef KERNEL
#undef INLINE
#undef __global
#undef restrict
#undef GROUP_X
#undef GROUP_Y
#undef ITEM
#undef ONE_AT_A_TIME
#undef INT_BIG
#undef FAR_AWAY
#undef GEN_LIST
#undef GEN_RING
#undef GEN_WIDE
#undef GEN_LITTLE
#undef GEN_NEAR
#undef PAN_VOTE
#undef LESS
#undef NOT_MORE
#undef RANK_CHECK
#undef NO_VALUE
#undef HANDOFF_LOAD
#undef HANDOFF_STORE
#undef HANDOFF_LOOKS
#undef PAUSE
#undef V7_HOST_PAUSE
#undef SAD_ROW16
#undef SAD_ROW8
#undef HALF_ROW
}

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

#include "../../src/player/bench/gpu_bench.h"
#include "../../src/player/enhance/pipeline.h"
#include "../../src/player/enhance/session.h"
#include "../../src/player/enhance/v7video_bridge.h"
#include "../../src/player/gpu/motion_kernel.h"
#include "../../src/player/gpu/paint_kernel.h"
#include "../../src/player/gpu/painter.h"
#include "../../src/player/gpu/warm_up.h"

using namespace enhance;
using gpu::MotionState;
using gpu::PainterState;
namespace mp = gpu::motionplan;

static std::atomic<long> checks{0}, failures{0};
#define REQUIRE(x) do { checks++; if (!(x)) { if (failures++ < 30) \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

struct Simulated : gpu::Device {
    std::atomic<int> hangAt{0}, refuseAt{0}, wrongAt{0}, workUs{0}, submissions{0}, jumpAt{0};
    std::atomic<int> wrongMotionAt{0};       // the n-th refine dispatch writes one wrong vector
    std::atomic<int> dispatchUs{0};          // the graphics processor's own time for each motion dispatch
    int paintExecuted = 0;                   // (its thread only) submissions with drawing: wrongAt counts these
    std::atomic<bool> noDriver{false}, keepMemory{false}, noClock{false};
    std::atomic<int> motionSubmissions{0}, refines{0}, mostInQueue{0};
    std::atomic<double> jumped{0};
    int failMapAt = 0, maps = 0;
    std::string problem;
    std::mutex mutex;
    std::condition_variable changed;
    std::map<uint8_t *, size_t> blocks;
    std::deque<std::vector<uint32_t>> queue;
    bool quit = false, stuck = false;
    const std::chrono::steady_clock::time_point born = std::chrono::steady_clock::now();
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

    bool map(bool, size_t bytes, gpu::Memory &m, std::string &error) override {
        void *p = nullptr;
        if (++maps == failMapAt || posix_memalign(&p, 2u << 20, bytes) != 0) {
            error = "no memory";
            return false;
        }
        memset(p, 0xaa, bytes);
        m.data = static_cast<uint8_t *>(p);
        m.bytes = bytes;
        std::lock_guard<std::mutex> l(mutex);
        blocks[m.data] = bytes;
        return true;
    }

    long long freeDirectBytes() override { return 1LL << 30; }   // NG13-FIX1: room for a pool of 24 slots

    bool unmap(gpu::Memory &m) override {
        if (keepMemory) return false;
        std::lock_guard<std::mutex> l(mutex);
        blocks.erase(m.data);
        free(m.data);
        return true;
    }

    void fence() override {}   // the queue's mutex and the label order everything here (TSan knows no fences)

    double seconds() override {
        return jumped + std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void sleep(unsigned us) override { std::this_thread::sleep_for(std::chrono::microseconds(us)); }

    // its own clock: 100 MHz from its start (the processor's clock may jump, this one does not)
    uint64_t ticks() const {
        return 1000000 + (uint64_t) (std::chrono::duration<double>(std::chrono::steady_clock::now() - born).count() * 1e8);
    }

    int submit(const uint32_t *words, uint32_t bytes) override {
        const int n = ++submissions;
        if (n == refuseAt) return (int) 0x80d11000;
        if (n == jumpAt) jumped = jumped + 100;   // rest mode: the clock jumps, the work ends as usual
        {
            std::lock_guard<std::mutex> l(mutex);
            if (n == hangAt) stuck = true;
            if (stuck) return 0;                  // this and everything after it never ends
            queue.emplace_back(words, words + bytes / 4);
            mostInQueue = std::max<int>(mostInQueue, (int) queue.size());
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

    // the block that holds `at`, and where it starts
    uint8_t *blockOf(uint64_t at) {
        std::lock_guard<std::mutex> l(mutex);
        const auto *p = reinterpret_cast<uint8_t *>((uintptr_t) at);
        for (auto &b: blocks) {
            if (p >= b.first && p < b.first + b.second) return b.first;
        }
        return nullptr;
    }

    void run() {
        for (;;) {
            std::vector<uint32_t> list;
            {
                std::unique_lock<std::mutex> l(mutex);
                changed.wait(l, [&] { return quit || !queue.empty(); });
                if (queue.empty()) return;
                list = std::move(queue.front());
                queue.pop_front();
            }
            if (workUs) std::this_thread::sleep_for(std::chrono::microseconds(workUs));   // in the queue
            const std::string e = execute(list);
            if (!e.empty()) wrong(e);
        }
    }

    // every address of the context lies in memory that is there
    std::string checkContext(const uint32_t *ctx) {
        for (int p = 0; p < 2; p++) {
            for (int level = 0; level < mp::LEVELS; level++) {
                // NG10: each level with its border; the address is that of its pixel (0, 0)
                const uint32_t *w = ctx + MC_PLANE(p, level);
                const uint64_t pad = (uint64_t) mp::padOf(level), at = (uint64_t) w[1] << 32 | w[0];
                if (w[2] < w[3] + 2 * pad || w[3] == 0 || w[4] == 0 || at < pad * w[2] + pad
                    || !mapped(at - pad * w[2] - pad, (size_t) w[2] * (w[4] + 2 * pad) + mp::SLACK)) {
                    return "a plane outside of the memory";
                }
            }
            const uint32_t *f = ctx + MC_FRAME(p);
            const uint64_t frame = (uint64_t) f[1] << 32 | f[0];
            const uint32_t *full = ctx + MC_PLANE(p, 0);
            if (f[2] < full[3] || f[2] % 4 != 0 || frame % 4 != 0 || !mapped(frame, (size_t) f[2] * full[4])) {
                return "a frame outside of the memory";
            }
        }
        if (ctx[MC_EPOCH] < 1 || ctx[MC_EPOCH] > MC_EPOCHS) return "no epoch";
        const int blocks = (int) (ctx[MC_GRID] * ctx[MC_GRID + 1]);
        for (uint32_t d = 0; d < ctx[MC_DIRECTIONS]; d++) {
            for (int b = 0; b < MB_COUNT; b++) {
                const uint32_t *w = ctx + MC_BUFFER(d, b);
                const uint64_t at = (uint64_t) w[1] << 32 | w[0];
                const size_t words = b == MB_OUT || b == MB_HALF_L ? 2 * (size_t) blocks : b == MB_PARAMS ? 4 : 1;
                if (!mapped(at, words * 4) || at % 4 != 0) return "a buffer outside of the memory";
            }
        }
        return "";
    }

    std::string execute(const std::vector<uint32_t> &list) {
        uint32_t regs[0x400] = {};
        bool dropped = false, waiting = false, needDrop = false, labelled = false, motion = false, painted = false;
        bool flip = false;
        const gpukernels::Kernel &paint = gpukernels::paint;
        const std::string e = pm4::walk(list.data(), list.size(), [&](uint32_t op, const uint32_t *d, size_t n, uint32_t h) -> std::string {
            if (labelled) return "work after the label";
            if (((h & 2) != 0) != (op == pm4::DISPATCH_DIRECT)) return "a wrong compute mark";
            switch (op) {
                case pm4::SET_SH_REG:
                    if (d[0] < 0x200 || d[0] + n - 1 > 0x250) return "a register that is not for compute";
                    for (size_t i = 1; i < n; i++) regs[d[0] + i - 1] = d[i];
                    return "";
                case pm4::ACQUIRE_MEM:
                    if ((d[0] & pm4::DROP_L2) && (d[0] & pm4::DROP_L1) && (d[0] & pm4::DROP_CONSTANTS)) dropped = true;
                    if ((d[0] & pm4::DROP_L1) && (d[0] & pm4::DROP_CONSTANTS) && !waiting) needDrop = false;
                    if (d[0] & pm4::DROP_PROGRAMS) return "not the packet that ran on the console";
                    return "";
                case pm4::EVENT_WRITE: waiting = false; return "";
                case pm4::DISPATCH_DIRECT: {
                    if (!dropped) return "old cached data was not dropped";
                    const uint64_t code = (uint64_t) regs[pm4::PGM_LO + 1] << 40 | (uint64_t) regs[pm4::PGM_LO] << 8;
                    uint8_t *block = blockOf(code);
                    if (regs[pm4::NUM_THREAD_X] != 64 || regs[pm4::NUM_THREAD_X + 1] != 1
                        || regs[pm4::NUM_THREAD_X + 2] != 1 || regs[pm4::THREAD_MGMT_SE0] == 0
                        || regs[pm4::TMPRING_SIZE] != 0 || regs[pm4::START_X] != 0 || regs[pm4::START_X + 1] != 0
                        || block == nullptr) {
                        return "a wrong set-up";
                    }
                    // which program: by the first words of the block (only its program's own place is read: other
                    // threads write commands behind it)
                    if (mapped((uint64_t) (uintptr_t) block, gpumotion::CODE_BYTES) && memcmp(block, gpumotion::CODE, 64) == 0) {
                        if (memcmp(block, gpumotion::CODE, gpumotion::CODE_BYTES) != 0) return "another program";
                        motion = true;
                        return dispatchMotion(regs, code - (uint64_t) (uintptr_t) block, d, waiting, needDrop);
                    }
                    if (!mapped(code, gpukernels::CODE_BYTES)
                        || memcmp(reinterpret_cast<void *>((uintptr_t) code), gpukernels::CODE, gpukernels::CODE_BYTES) != 0) {
                        return "another program";
                    }
                    if (regs[pm4::PGM_RSRC1] != paint.rsrc1 || regs[pm4::PGM_RSRC1 + 1] != paint.rsrc2) return "a wrong set-up";
                    if (!painted) {
                        painted = true;
                        flip = ++paintExecuted == wrongAt;
                    }
                    const uint32_t r = pm4::USER_DATA_0 + paint.argumentRegister;
                    const uint64_t at = (uint64_t) regs[r + 1] << 32 | regs[r];
                    if (at % 16 != 0 || !mapped(at, paint.argumentBytes)) return "arguments outside of the memory";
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
                    waiting = true;
                    return "";
                }
                case pm4::EVENT_WRITE_EOP: {
                    const uint64_t to = (uint64_t) (d[2] & 0xffff) << 32 | d[1];
                    if (d[2] >> 29 == pm4::WRITE_CLOCK) {
                        if (d[0] != pm4::BOTTOM_OF_PIPE_TS || !mapped(to, 8) || to % 8 != 0) return "a wrong clock stamp";
                        if (waiting) return "a clock stamp before the work ended";
                        if (!noClock) {
                            const uint64_t t = ticks();
                            memcpy(reinterpret_cast<void *>((uintptr_t) to), &t, 8);
                        }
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
        if (motion) motionSubmissions++;
        return e;
    }

    std::string dispatchMotion(const uint32_t *regs, uint64_t offset, const uint32_t *d, bool &waiting, bool &needDrop) {
        if (waiting) return "a motion dispatch that does not wait for the one before";
        if (needDrop) return "a motion dispatch after a flush without dropping the caches";
        const gpumotion::Kernel *k = nullptr;
        for (const gpumotion::Kernel *x: gpumotion::ALL) {
            if (x->start == offset) k = x;
        }
        if (k == nullptr || regs[pm4::PGM_RSRC1] != k->rsrc1 || regs[pm4::PGM_RSRC1 + 1] != k->rsrc2) {
            return "not the start of a motion program";
        }
        const uint32_t r = pm4::USER_DATA_0 + k->argumentRegister;
        const uint64_t at = (uint64_t) regs[r + 1] << 32 | regs[r];
        if (at % 16 != 0 || !mapped(at, k->argumentBytes)) return "arguments outside of the memory";
        uint64_t ctxAt;
        uint32_t t;
        memcpy(&ctxAt, reinterpret_cast<void *>((uintptr_t) at), 8);
        memcpy(&t, reinterpret_cast<uint8_t *>((uintptr_t) at) + 8, 4);
        for (uint32_t i = 12; i < k->argumentBytes; i++) {
            if (reinterpret_cast<uint8_t *>((uintptr_t) at)[i] != 0) return "hidden arguments that are not zero";
        }
        if (!mapped(ctxAt, MC_WORDS * 4) || ctxAt % 4 != 0) return "a context outside of the memory";
        const auto *ctx = reinterpret_cast<const uint32_t *>((uintptr_t) ctxAt);
        const std::string where = checkContext(ctx);
        if (!where.empty()) return where;
        const std::string name = k->name;
        if (d[1] != ctx[MC_DIRECTIONS] && name != "halve" && name != "pad") return "not one group row per direction";
        const bool perItem = name == "pad" || name == "halve" || name == "lonely" || name == "refine";
        if (dispatchUs) std::this_thread::sleep_for(std::chrono::microseconds(dispatchUs));
        for (uint32_t y = 0; y < d[1]; y++) {
            for (uint32_t x = 0; x < d[0]; x++) {
                for (uint32_t i = 0; i < (perItem ? 64u : 1u); i++) {
                    hostcl::current = hostcl::Item{x, y, i};
                    if (name == "pad") hostmotion::pad(ctx, t);
                    else if (name == "halve") hostmotion::halve(ctx, t);
                    else if (name == "wide") hostmotion::wide(ctx, t);
                    else if (name == "nearbyFirst") hostmotion::nearbyFirst(ctx, t);
                    else if (name == "nearbyRows") hostmotion::nearbyRows(ctx, t);
                    else if (name == "pan") hostmotion::pan(ctx, t);
                    else if (name == "quarterFirst") hostmotion::quarterFirst(ctx, t);
                    else if (name == "quarterRows") hostmotion::quarterRows(ctx, t);
                    else if (name == "halfFirst") hostmotion::halfFirst(ctx, t);
                    else if (name == "halfRows") hostmotion::halfRows(ctx, t);
                    else if (name == "reverseRows") hostmotion::reverseRows(ctx, t);
                    else if (name == "lonely") hostmotion::lonely(ctx, t);
                    else hostmotion::refine(ctx, t);
                }
            }
        }
        if (name == "refine" && ++refines == wrongMotionAt) {
            const uint32_t *w = ctx + MC_BUFFER(0, MB_OUT);
            auto *out = reinterpret_cast<uint32_t *>((uintptr_t) ((uint64_t) w[1] << 32 | w[0]));
            out[2 * (t * 64 + 3)] ^= 2;   // one vector, half a pixel off
        }
        waiting = true;
        needDrop = true;
        return "";
    }
};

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

// a moving texture, stripes (a pattern that repeats) and an object of its own, number t
static void scene(Frame &f, int t) {
    static std::atomic<uint64_t> keys{0};
    for (int i = 0; i < 3; i++) {
        const Plane &p = f.image.p[i];
        const int s = i ? 2 : 1;
        for (int y = 0; y < p.height; y++) {
            for (int x = 0; x < p.width; x++) {
                const double X = x * s - 3.0 * t, Y = y * s - t, ox = x * s - 120 - 9.0 * t, oy = y * s - 80 + 5.0 * t;
                double v = 120 + 50 * std::sin(X * 0.21 + i) * std::cos(Y * 0.17) + 30 * std::sin((X + 2 * Y) * 0.05);
                if (y * s > p.height * s * 3 / 4) v = ((x * s + 2 * t) / 6) % 2 ? 60 : 180;   // stripes, moving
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

struct Result {
    bool scene = false, made = false, elsewhere = false, drawnElsewhere = false;
    std::vector<Vector> v[2];
    std::vector<uint16_t> cost[2];
    double waited = 0;
};

// pair n (both directions at High, one direction at Medium): the motion search with `maker` (null: the processor's),
// then a picture (drawn by `painter` when given)
static Result pair(const Material &m, int n, Quality q, MotionMaker *maker, PictureMaker *painter, Frame &out,
                   const Stop *stop = nullptr) {
    const int w = out.image.width(), h = out.image.height();
    PairMotion motion;
    Result r;
    REQUIRE(motion.resize(w, h));
    const size_t a = (size_t) (n % (PICTURES - 1));
    Effort effort = effortOf(q);
    effort.broadcast = n % 3 == 1;
    r.scene = motion.analyse(m.frames[a]->image, *m.small[a], m.frames[a + 1]->image, *m.small[a + 1], effort, stop, maker);
    r.elsewhere = motion.searchedElsewhere();
    for (int d = 0; d < 2; d++) {
        const size_t blocks = (size_t) motion.blockColumns() * (size_t) motion.blockRows();
        r.v[d].assign(motion.vectors(d), motion.vectors(d) + blocks);
        r.cost[d].assign(motion.costs(d), motion.costs(d) + blocks);
    }
    if (r.scene) {
        r.made = motion.render(m.frames[a]->image, m.frames[a + 1]->image, 0.4, out.image, stop, painter);
        r.drawnElsewhere = motion.madeElsewhere();
    }
    r.waited = motion.waitedSeconds();
    return r;
}

static bool same(const Result &a, const Result &b) {
    return a.scene == b.scene && a.v[0] == b.v[0] && a.v[1] == b.v[1] && a.cost[0] == b.cost[0] && a.cost[1] == b.cost[1];
}

struct Wanted {
    std::vector<Result> result[QUALITIES];
    std::vector<std::unique_ptr<Frame>> picture[QUALITIES];

    explicit Wanted(const Material &m, int w = W, int h = H) {
        for (int q = 0; q < QUALITIES; q++) {
            for (int n = 0; n < PICTURES - 1; n++) {
                picture[q].emplace_back(new Frame(w, h));
                result[q].push_back(pair(m, n, (Quality) q, nullptr, nullptr, *picture[q].back()));
                REQUIRE(result[q].back().scene && result[q].back().made);
            }
        }
    }
};

// `count` pairs with the GPU's search (and its drawing): every one must equal the processor's. Returns how many of
// them used the GPU's vectors.
static int run(gpu::Painter &p, const Material &m, const Wanted &want, int count, int first = 0, bool draw = false) {
    int used = 0;
    for (int n = first; n < first + count; n++) {
        const auto q = (Quality) (n % QUALITIES);
        const size_t k = (size_t) (n % (PICTURES - 1));
        Frame out(m.frames[0]->image.width(), m.frames[0]->image.height());
        const Result r = pair(m, n, q, p.motion(), draw ? &p : nullptr, out);
        REQUIRE(same(r, want.result[(int) q][k]));
        REQUIRE(r.made && out == *want.picture[(int) q][k]);
        used += r.elsewhere;
    }
    return used;
}

// ------------------------------------------------------------------ the whole session, as mpv's filter thread drives it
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

static std::vector<Shown> playSession(int w, int h, int count, int seekAt, Stats *stats) {
    Settings settings;
    // one picture between two (NG15-NG26: Match screen with the screen's rate not known, 0.19 s apart; NG26-FIX2:
    // 50 FPS from 25 fps). The quality is fixed in playback now, however slow the simulated GPU is (TSan): the same
    // pictures
    settings.smooth = Smooth::Fixed50;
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
        const int t = i < seekAt ? i : i - seekAt + 3;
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

// The session with the GPU's search and drawing: the same pictures as without, at the same times. fault 1: a wrong
// vector while compared, 2: work that never ends while used.
static void sessionChecks(int w, int h, int count) {
    Stats alone{}, with{};
    const std::vector<Shown> want = playSession(w, h, count, count / 2, &alone);
    REQUIRE(alone.generated > 0 && alone.searchedElsewhere == 0 && alone.searched > 0);
    for (int fault = 0; fault < 3; fault++) {
        Simulated d;
        gpu::Painter painter(d);
        painter.setMotionLimits(1e9, 1e9);
        painter.setMotionSearch(true);
        std::string error;
        REQUIRE(painter.open(error));
        if (fault == 1) d.wrongMotionAt = 3;
        if (fault == 2) d.hangAt = 160;
        Control::get().setMaker(&painter);
        const std::vector<Shown> got = playSession(w, h, count, count / 2, &with);
        Control::get().setMaker(nullptr);
        REQUIRE(got == want);
        REQUIRE(with.generated == alone.generated && with.quality == PLAYBACK_QUALITY && with.searched == alone.searched);
        const gpu::MotionStats ms = painter.motionStats();
        const gpu::PainterStats ps = painter.stats();
        if (fault == 0) {
            REQUIRE(ms.state == MotionState::Working && ms.compared >= (uint64_t) gpu::Painter::MOTION_CHECKS);
            REQUIRE(with.searchedElsewhere <= ms.used && with.searchedElsewhere > 0);   // (a seek drops some)
            REQUIRE(painter.close() && d.inUse() == 0);
        } else if (fault == 1) {
            REQUIRE(ms.state == MotionState::Broken && ms.reason.find("a wrong vector") == 0);
            REQUIRE(with.searchedElsewhere == 0 && ps.state != PainterState::Broken);
            REQUIRE(painter.close() && d.inUse() == 0);
        } else {
            REQUIRE(ms.state == MotionState::Broken && ps.state == PainterState::Broken);
            REQUIRE(!painter.close() && d.inUse() == 3);
        }
        REQUIRE(d.firstProblem().empty());
        if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
        printf("session %dx%d, fault %d: %zu pictures, %llu of %llu pairs searched by the GPU, %llu compared; %s%s%s\n",
               w, h, fault, got.size(), (unsigned long long) with.searchedElsewhere, (unsigned long long) with.searched,
               (unsigned long long) ms.compared, gpu::motionStateName(ms.state), ms.reason.empty() ? "" : ": ",
               ms.reason.c_str());
    }
}

// NG17-FIX2: the painter's first comparisons on made-up pictures while a file opens (warm_up.h). fault 1: a wrong
// vector during them; 2: stopped at once; 3: switched off.
static void warmUp(int w, int h, int count) {
    Stats alone{};
    const std::vector<Shown> want = playSession(w, h, count, count / 2, &alone);
    for (int fault = 0; fault < 4; fault++) {
        Simulated d;
        gpu::Painter painter(d);
        painter.setMotionLimits(1e9, 1e9);
        painter.setMotionSearch(true);
        std::string error;
        REQUIRE(painter.open(error) && painter.checking());
        if (fault == 1) d.wrongMotionAt = 5;
        gpu::warmup::setEnabled(fault != 3);
        gpu::warmup::start(painter, 640, 360);
        if (fault == 2) gpu::warmup::stop();
        for (int i = 0; i < 120000 && fault != 2 && fault != 3 && painter.checking(); i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        gpu::warmup::stop();
        gpu::warmup::stop();   // again: nothing
        const gpu::PainterStats ps = painter.stats();
        const gpu::MotionStats ms = painter.motionStats();
        const int pairs = gpu::warmup::pairsDone();
        if (fault == 0) {
            REQUIRE(ps.state == PainterState::Working && ps.compared >= (uint64_t) gpu::Painter::CHECKS);
            REQUIRE(ms.state == MotionState::Working && ms.compared >= (uint64_t) gpu::Painter::MOTION_CHECKS);
            REQUIRE(pairs >= gpu::Painter::MOTION_CHECKS && pairs <= 24 && ps.drawn == 0 && !painter.checking());
        } else if (fault == 1) {
            REQUIRE(ms.state == MotionState::Broken && ms.reason.find("a wrong vector") == 0);
            REQUIRE(ps.state == PainterState::Working);
        } else if (fault == 3) {
            REQUIRE(pairs == 0 && painter.checking() && ps.compared == 0 && ms.compared == 0 && d.submissions == 0);
        }
        // the video that follows: the same pictures; after a full warm-up the GPU's from its first pair on
        Stats with{};
        Control::get().setMaker(&painter);
        const std::vector<Shown> got = playSession(w, h, count, count / 2, &with);
        Control::get().setMaker(nullptr);
        REQUIRE(got == want && with.generated == alone.generated && with.searched == alone.searched);
        const gpu::PainterStats after = painter.stats();
        const gpu::MotionStats searched = painter.motionStats();
        if (fault == 0) {
            // nothing of the first checks again: the drawing compares nothing (its re-check is one in 240), and the
            // search only its periodic re-checks. NG25: those are counted by start, one in MOTION_RECHECK started
            // pairs exactly (before, a start read the FINISHED pairs: a re-check was skipped or doubled by chance).
            auto multiples = [](uint64_t from, uint64_t to) {   // n in [from, to) with n % MOTION_RECHECK == 0
                auto upTo = [](uint64_t n) { return n == 0 ? 0 : (n - 1) / gpu::Painter::MOTION_RECHECK + 1; };
                return upTo(to) - upTo(from);
            };
            REQUIRE(after.compared == ps.compared);
            REQUIRE(searched.state == MotionState::Working && ms.started >= (uint64_t) gpu::Painter::MOTION_CHECKS);
            REQUIRE(searched.rechecks - ms.rechecks == multiples(ms.started, searched.started));
            REQUIRE(searched.compared - ms.compared == searched.rechecked - ms.rechecked);
            REQUIRE(searched.rechecked <= searched.rechecks);
            REQUIRE(with.searchedElsewhere > 0 && with.generatedElsewhere > 0);
        }
        if (fault == 3) {
            REQUIRE(after.compared >= (uint64_t) gpu::Painter::CHECKS && searched.compared >= (uint64_t) gpu::Painter::MOTION_CHECKS);
        }
        REQUIRE(painter.close() && d.inUse() == 0);
        REQUIRE(d.firstProblem().empty());
        if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
        printf("NG17-FIX2 warm-up, fault %d: %d made-up pairs; before the video: drawing %llu, search %llu compared "
               "(%s); the video: %llu of %llu pictures and %llu of %llu pairs by the GPU, then %llu / %llu compared "
               "(pairs started %llu -> %llu, periodic re-checks %llu -> %llu, %llu -> %llu equal)\n",
               fault, pairs, (unsigned long long) ps.compared, (unsigned long long) ms.compared,
               gpu::motionStateName(ms.state), (unsigned long long) with.generatedElsewhere,
               (unsigned long long) with.generated, (unsigned long long) with.searchedElsewhere,
               (unsigned long long) with.searched, (unsigned long long) after.compared,
               (unsigned long long) searched.compared, (unsigned long long) ms.started,
               (unsigned long long) searched.started, (unsigned long long) ms.rechecks,
               (unsigned long long) searched.rechecks, (unsigned long long) ms.rechecked,
               (unsigned long long) searched.rechecked);
    }
    gpu::warmup::setEnabled(true);
}

int main() {
    const Material m;
    const Wanted want(m);
    {   // NG11: sources in the frame pool are searched (and drawn from) where they are: nothing is copied in
        Simulated d;
        gpu::FramePool pool;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        p.setMotionSearch(true);
        p.setFramePool(&pool);
        std::string error;
        REQUIRE(p.open(error));
        Material inPool;                                    // the same pixels, its pictures moved into slots
        std::vector<int> slots;
        const gpu::FrameLayout l = gpu::FrameLayout::of(W, H);
        for (auto &f: inPool.frames) {
            uint8_t *base = nullptr;
            slots.push_back(pool.take(gpu::FramePool::SOURCE, W, H, &base));
            REQUIRE(slots.back() >= 0);
            if (slots.back() < 0) break;
            Image img = f->image;
            for (int i = 0; i < 3; i++) {
                img.p[i] = {base + l.at[i], (int) l.pitch[i], i ? W / 2 : W, i ? H / 2 : H};
                copyPlane(f->image.p[i], img.p[i], 0, img.p[i].height);
            }
            f->image = img;
        }
        REQUIRE(run(p, inPool, want, gpu::Painter::MOTION_CHECKS + 12, 0, true) == 12);
        const gpu::PainterStats s = p.stats();
        REQUIRE(s.copied == 0 && s.inPlace > 0 && p.motionStats().used == 12);
        REQUIRE(p.close());
        for (int slot: slots) pool.give(slot);
        REQUIRE(d.firstProblem().empty());
    }
    {   // off unless asked for; the normal way: compared, then used; the drawing beside it
        Simulated d;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        std::string error;
        REQUIRE(p.motion() == nullptr);
        REQUIRE(p.open(error) && p.motionStats().state == MotionState::Off);
        REQUIRE(p.close());
        p.setMotionSearch(true);
        REQUIRE(run(p, m, want, 1) == 0 && d.submissions == 0);   // not open: nothing is sent
        REQUIRE(p.open(error) && p.motionStats().state == MotionState::Checking && d.submissions == 0);
        REQUIRE(run(p, m, want, gpu::Painter::MOTION_CHECKS) == 0);
        gpu::MotionStats s = p.motionStats();
        REQUIRE(s.state == MotionState::Working && s.compared == (uint64_t) gpu::Painter::MOTION_CHECKS);
        REQUIRE(run(p, m, want, 30, 8, true) == 30);
        s = p.motionStats();
        REQUIRE(s.used == 30 && s.whole.count() == 38 && s.submissions >= 38 * 2 && d.motionSubmissions == (int) s.submissions);
        REQUIRE(p.stats().copied <= (uint64_t) PICTURES);   // the sources the search copied are drawn from as well
        Material other(324, H);                             // colour rows that are not whole words
        Frame out324(324, H);
        REQUIRE(!pair(other, 0, Quality::High, p.motion(), nullptr, out324).elsewhere);
        REQUIRE(p.motionStats().unsupported == 1);
        REQUIRE(run(p, m, want, (int) gpu::Painter::MOTION_RECHECK, 38) == (int) gpu::Painter::MOTION_RECHECK - 1);
        REQUIRE(p.motionStats().compared == (uint64_t) gpu::Painter::MOTION_CHECKS + 1);
        REQUIRE(p.motionStats().clockHz > 0.95e8 && p.motionStats().clockHz < 1.05e8);
        REQUIRE(p.close() && d.inUse() == 0 && p.motionStats().state == MotionState::Off);
        REQUIRE(run(p, m, want, 2) == 0);
        REQUIRE(p.open(error) && run(p, m, want, 1) == 0 && p.motionStats().state == MotionState::Checking);
        REQUIRE(p.close());
        REQUIRE(d.firstProblem().empty());
        if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
    }
    {   // the clock: measured on request, and its times add up
        Simulated d;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        p.setMotionSearch(true);
        std::string error;
        REQUIRE(p.open(error) && p.measureClock(0.2, error));
        REQUIRE(std::fabs(p.motionStats().clockHz - 1e8) < 3e6);
        run(p, m, want, 12);
        const gpu::MotionStats s = p.motionStats();
        double stages = 0, kernels = 0;
        for (double x: s.stageMs) stages += x;
        for (double x: s.kernelMs) kernels += x;
        REQUIRE(s.measured == 12 && std::fabs(stages - kernels) < 1e-6 && stages > 0);
        REQUIRE(s.gpu.count() == 12 && s.rest.count() == 12 && s.copies.count() == 12);
        REQUIRE(p.close());
        Simulated e;                                         // no clock stamps: no times, the same vectors
        e.noClock = true;
        gpu::Painter q(e);
        q.setMotionLimits(1e9, 1e9);
        q.setMotionSearch(true);
        REQUIRE(q.open(error) && !q.measureClock(0.05, error));
        REQUIRE(run(q, m, want, 12) == 12 - gpu::Painter::MOTION_CHECKS && q.motionStats().measured == 0);
        REQUIRE(q.close() && e.firstProblem().empty());
    }
    for (int at: {1, 3, 30}) {
        {   // refused: the processor's vectors from then on; the drawing goes on
            Simulated d;
            d.refuseAt = at;
            gpu::Painter p(d);
            p.setMotionLimits(1e9, 1e9);
            p.setMotionSearch(true);
            std::string error;
            REQUIRE(p.open(error));
            run(p, m, want, 24, 0, true);
            REQUIRE(p.motionStats().state == MotionState::Broken);
            REQUIRE(p.close() && d.inUse() == 0 && d.firstProblem().empty());
        }
        {   // never ends: nothing more is sent, and the memory stays
            Simulated d;
            d.hangAt = at;
            gpu::Painter p(d);
            p.setMotionLimits(1e9, 1e9);
            p.setMotionSearch(true);
            std::string error;
            REQUIRE(p.open(error));
            run(p, m, want, 24, 0, true);
            REQUIRE(p.motionStats().state == MotionState::Broken && p.stats().state == PainterState::Broken);
            REQUIRE(d.submissions >= at && d.submissions <= at + 1 && !p.open(error) && !p.close() && d.inUse() == 3);
        }
        {   // the processor's clock jumps while work runs: not a failure
            Simulated d;
            d.jumpAt = at;
            gpu::Painter p(d);
            p.setMotionLimits(1e9, 1e9);
            p.setMotionSearch(true);
            std::string error;
            REQUIRE(p.open(error));
            run(p, m, want, 24);
            REQUIRE(p.motionStats().state == MotionState::Working && p.close());
        }
    }
    for (int at: {1, 4, 8}) {   // one wrong vector in what is compared
        Simulated d;
        d.wrongMotionAt = at;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        p.setMotionSearch(true);
        std::string error;
        REQUIRE(p.open(error));
        REQUIRE(run(p, m, want, 30, 0, true) == 0);
        REQUIRE(p.motionStats().state == MotionState::Broken && p.motionStats().reason.find("a wrong vector") == 0);
        REQUIRE(p.stats().state != PainterState::Broken && p.close() && d.inUse() == 0);
    }
    {   // a wrong pixel of the drawing stops the search as well; no memory for it: the drawing alone
        Simulated d;
        d.wrongAt = 2;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        p.setMotionSearch(true);
        std::string error;
        REQUIRE(p.open(error));
        run(p, m, want, 12, 0, true);
        REQUIRE(p.stats().state == PainterState::Broken && p.motionStats().state == MotionState::Broken);
        REQUIRE(p.close() && d.inUse() == 0);
        Simulated e;
        e.failMapAt = 3;                                     // the drawing's two blocks, then the search's
        gpu::Painter q(e);
        q.setMotionLimits(1e9, 1e9);
        q.setMotionSearch(true);
        REQUIRE(q.open(error) && q.motionStats().state == MotionState::Off && q.motionStats().reason == "no memory");
        REQUIRE(run(q, m, want, 2, 0, true) == 0 && q.stats().state == PainterState::Checking && q.close());
    }
    {   // too slow: the processor searches again (until the next open)
        Simulated d;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        p.setMotionSearch(true);
        p.setMotionLimits(gpu::Painter::MOTION_TOO_SLOW, 1e9);
        std::string error;
        REQUIRE(p.open(error));
        run(p, m, want, gpu::Painter::MOTION_CHECKS);
        d.dispatchUs = 3500;                                 // about 60 ms of GPU work a pair (NG10: 17 dispatches)
        run(p, m, want, 40);
        REQUIRE(p.motionStats().state == MotionState::Slow && p.motionStats().used >= 20);
        d.dispatchUs = 0;
        REQUIRE(p.open(error) && p.motionStats().state == MotionState::Slow);   // open: nothing changes
        REQUIRE(p.close() && p.open(error) && p.motionStats().state == MotionState::Checking && p.close());
    }
    {   // the time only waited for the GPU is counted apart (the load the ladder sees)
        Simulated d;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        p.setMotionSearch(true);
        std::string error;
        REQUIRE(p.open(error));
        run(p, m, want, gpu::Painter::MOTION_CHECKS);
        d.workUs = 3000;
        Frame out(W, H);
        const Result r = pair(m, 2, Quality::High, p.motion(), nullptr, out);
        REQUIRE(r.elsewhere && r.waited >= 0.003 * 2 && r.waited < 2);
        REQUIRE(p.close());
    }
    {   // stopped at any time: nothing is kept, nothing runs on
        Simulated d;
        d.workUs = 700;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        p.setMotionSearch(true);
        std::string error;
        REQUIRE(p.open(error));
        for (int n = 0; n < 50; n++) {
            Stop stop{false};
            std::thread t([&] {
                std::this_thread::sleep_for(std::chrono::microseconds(500 * (n % 25)));
                stop = true;
            });
            Frame out(W, H);
            const Result r = pair(m, n, Quality::High, p.motion(), &p, out, &stop);
            if (r.made) {
                REQUIRE(same(r, want.result[(int) Quality::High][(size_t) (n % (PICTURES - 1))]));
            }
            t.join();
        }
        REQUIRE(p.motionStats().stopped > 0);
        REQUIRE(p.close() && d.inUse() == 0 && d.firstProblem().empty());
    }
    for (int fault = 0; fault < 4; fault++) {   // five workers, like the player, and close() while they run
        for (int us: {0, 1200}) {
            Simulated d;
            d.workUs = us;
            gpu::Painter p(d);
            p.setMotionLimits(1e9, 1e9);
            p.setMotionSearch(true);
            std::string error;
            REQUIRE(p.open(error));
            (fault == 1 ? d.hangAt : fault == 2 ? d.refuseAt : d.wrongMotionAt) = fault == 3 ? 2 : fault ? 20 : 0;
            std::vector<std::thread> workers;
            for (int t = 0; t < 5; t++) {
                workers.emplace_back([&, t] { run(p, m, want, 16, t * 7, true); });
            }
            if (fault == 0 && us == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                REQUIRE(p.close() && d.inUse() == 0);
                REQUIRE(p.open(error));
            }
            for (auto &w: workers) w.join();
            const gpu::MotionStats s = p.motionStats();
            REQUIRE(fault == 0 ? s.state == MotionState::Working || s.state == MotionState::Checking
                               : s.state == MotionState::Broken);
            REQUIRE(d.mostInQueue <= 2 * gpu::Painter::MOTION_JOBS + gpu::Painter::JOBS);
            // NG17-FIX1: five workers, two places: the others wait for their turn, none searches on the processor
            REQUIRE(fault != 0 || (s.busy == 0 && p.stats().busy == 0));
            REQUIRE(fault != 0 || us == 0 || (s.queued.count() > 0 && s.notice.count() > 0));
            if (fault == 0) {
                printf("five workers, GPU %d us a submission: %llu pairs by the GPU, %llu waited for a place (p95 %.1f ms), "
                       "ends seen late p95 %.2f ms\n", us, (unsigned long long) s.used, (unsigned long long) s.queued.count(),
                       s.queued.percentile(0.95), s.notice.percentile(0.95));
            }
            REQUIRE(p.close() == (fault != 1));
            REQUIRE(d.firstProblem().empty());
            if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
        }
    }
    {   // NG17-FIX1 off (the Validation's before steps): NG17's way, a pair without a place is searched by the processor
        gpu::setFix1Scheduling(false);
        Simulated d;
        d.workUs = 1200;
        gpu::Painter p(d);
        p.setMotionLimits(1e9, 1e9);
        p.setMotionSearch(true);
        std::string error;
        REQUIRE(p.open(error));
        std::vector<std::thread> workers;
        for (int t = 0; t < 5; t++) {
            workers.emplace_back([&, t] { run(p, m, want, 12, t * 7, false); });
        }
        for (auto &w: workers) w.join();
        const gpu::MotionStats s = p.motionStats();
        REQUIRE(s.busy > 0 && s.queued.count() == 0);
        printf("NG17 scheduling, five workers: %llu pairs by the GPU, %llu left to the processor\n",
               (unsigned long long) s.used, (unsigned long long) s.busy);
        REQUIRE(p.close() && d.firstProblem().empty());
        gpu::setFix1Scheduling(true);
    }
    {   // larger pictures: 1280x720 and 1920x1080 (more groups than one submission holds)
        const int sizes[2][2] = {{1280, 720}, {1920, 1080}};
        for (const auto &wh: sizes) {
            const Material big(wh[0], wh[1]);
            Simulated d;
            gpu::Painter p(d);
            p.setMotionLimits(1e9, 1e9);
            p.setMotionSearch(true);
            std::string error;
            REQUIRE(p.open(error));
            for (int n = 0; n < gpu::Painter::MOTION_CHECKS + 3; n++) {
                Frame a(wh[0], wh[1]), b(wh[0], wh[1]);
                const Result cpu = pair(big, n, Quality::High, nullptr, nullptr, a);
                const Result gpu = pair(big, n, Quality::High, p.motion(), &p, b);
                REQUIRE(same(cpu, gpu) && cpu.made && gpu.made && a == b);
                REQUIRE(gpu.elsewhere == (n >= gpu::Painter::MOTION_CHECKS));
            }
            const gpu::MotionStats s = p.motionStats();
            REQUIRE(s.state == MotionState::Working && s.dispatches > 0);
            printf("%dx%d: %llu pairs, %.1f submissions and %.0f dispatches a pair\n", wh[0], wh[1],
                   (unsigned long long) s.whole.count(), (double) s.submissions / (double) s.whole.count(),
                   (double) s.dispatches / (double) s.whole.count());
            REQUIRE(p.close() && d.firstProblem().empty());
            if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
        }
    }
    for (int fault = 0; fault < 3; fault++) {   // the console test's measurement
        Simulated d;
        bench::Pictures pictures, other;
        for (size_t i = 0; i < m.frames.size(); i++) {
            auto &list = i < 4 ? pictures : other;
            list.emplace_back(new Buffer);
            REQUIRE(list.back()->resize(W, H));
            list.back()->copyFrom(m.frames[i]->image);
        }
        gpu::Painter painter(d);
        painter.setMotionSearch(true);
        painter.setMotionLimits(1e9, 1e9);
        std::string error;
        REQUIRE(painter.open(error) && painter.measureClock(0.1, error));
        REQUIRE(painter.motionStats().roundTripMs > 0);
        (fault == 1 ? d.hangAt : d.wrongMotionAt) = fault == 1 ? d.submissions + 40 : fault == 2 ? 12 : 0;
        std::atomic<bool> cancel{false};
        const bench::GpuMotionSpeed s = bench::measureGpuMotion({&pictures, &other}, painter, 3, 0.4, cancel);
        REQUIRE(s.problem.empty() == (fault == 0));
        if (fault == 0) {
            REQUIRE(s.pairs >= 24 && s.fromGpu >= 16 && s.pictures >= 2 * s.fromGpu - 2);
            REQUIRE(s.processorSearch.count() > 0 && s.graphicsSearch.count() > 0 && s.graphicsWork.count() > 0);
            REQUIRE(s.processorPairs > 0 && s.graphicsPairs > 0 && s.graphicsShare > 0 && s.processorPairWork > 0);
            REQUIRE(s.stats.state == MotionState::Working && s.stats.measured > 0 && s.stats.queue.count() > 0);
        } else if (fault == 2) {
            REQUIRE(s.problem.find("a wrong vector") != std::string::npos);
        }
        printf("measurement, fault %d: %d pairs (%d by the GPU), %d pictures; %s%s\n", fault, s.pairs, s.fromGpu,
               s.pictures, s.problem.empty() ? "" : "problem: ", s.problem.c_str());
        if (fault == 0) {
            printf("  %s\n  %s\n", gpu::motionSummary(s.stats).c_str(), gpu::motionStages(s.stats).c_str());
        }
        REQUIRE(painter.close() == (fault != 1));
        REQUIRE(d.firstProblem().empty());
        if (!d.firstProblem().empty()) printf("%s\n", d.firstProblem().c_str());
    }
    sessionChecks(W, H, 120);
    warmUp(W, H, 120);
    printf("%s motion engine: %ld checks, %ld failures\n", failures ? "FAIL" : "PASS", checks.load(), failures.load());
    return failures != 0;
}
