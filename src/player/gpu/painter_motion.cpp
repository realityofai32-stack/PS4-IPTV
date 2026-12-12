// NG9: PairMotion's motion search (enhance/motion.cpp) on the graphics processor, as motion.cl runs it in the order of
// motion_plan.cpp. See painter.h for its states. NG10: 16 dispatches a pair instead of 707 (a level's dependent blocks
// in one dispatch of rows that hand their vectors on), every level in the graphics processor's own memory.
//
// One pair uses one place: the search's own memory (both pyramids, every level's vectors) in the graphics processor's
// memory, commands for two submissions, and in the shared memory the vectors the processor reads. Between the two
// halves of the work the processor reads the half size vectors back and chooses the movements the picture follows
// (PairMotion::choose, exactly its own code); everything else stays in the graphics processor's memory.
//
// The work is sent in submissions of about CHUNK_SECONDS, because the app's own drawing waits behind them in the same
// queue. Two may wait in the queue while this is the only pair being searched. Clock stamps (end of pipe, the packet
// the GPU lab measured with on the console) mark the start of each submission and the end of each run of one program:
// they tell the graphics processor's own time apart from copies, the processor's part and waiting.

#include "painter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../../platform/log.h"
#include "../../platform/thread_tuning.h"
#include "motion_kernel.h"

namespace gpu {

    using enhance::Image;
    using enhance::MotionMaker;
    namespace mp = motionplan;

    namespace {
        constexpr size_t PAGE = 64 * 1024;

        size_t rounded(size_t n, size_t unit) { return (n + unit - 1) / unit * unit; }

        uint64_t address(const uint8_t *p) { return (uint64_t) (uintptr_t) p; }

        const gpumotion::Kernel &programOf(mp::Kernel k) {
            static const gpumotion::Kernel *const all[mp::KERNELS] = {
                    &gpumotion::pad, &gpumotion::halve, &gpumotion::wide, &gpumotion::nearbyFirst, &gpumotion::nearbyRows,
                    &gpumotion::pan, &gpumotion::quarterFirst, &gpumotion::quarterRows, &gpumotion::halfFirst,
                    &gpumotion::halfRows, &gpumotion::reverseRows, &gpumotion::lonely, &gpumotion::refine};
            return *all[k < mp::KERNELS ? k : 0];
        }

        // the work of a program grows with its groups (else: one dispatch costs about the same, whatever its size)
        bool perGroup(mp::Kernel k) {
            return k == mp::PAD || k == mp::HALVE || k == mp::WIDE || k == mp::NEARBY_FIRST || k == mp::QUARTER_FIRST
                   || k == mp::HALF_FIRST || k == mp::LONELY || k == mp::REFINE;
        }

        // First guesses (µs) until the clock's times replace them: per group, or per dispatch (the rows). From NG9's
        // console times per group and the work NG10 left in each program, not measured. They only decide how the work
        // is split into submissions.
        constexpr double FIRST_UNIT_US[mp::KERNELS] = {0.02, 0.05, 1.1, 0.4, 600, 500, 0.3, 1000, 0.1, 1500, 1000,
                                                       0.4, 8};
        constexpr double DISPATCH_US = 10;   // starting a dispatch and waiting for its end, beside its groups
        constexpr double LEARN = 0.25;       // weight of a new measurement
        constexpr int AVERAGED = 32;         // pairs in the averages that decide Slow
        constexpr int ROUND_TRIPS = 9;       // empty submissions measureClock() times (the median is kept)

        struct Arguments {                   // of every program in motion.cl: (ctx, t)
            uint64_t ctx;
            uint32_t t, zero;
        };
        static_assert(sizeof(Arguments) == 16, "two words of address, the number, and nothing between");
    }

    const char *motionStateName(MotionState s) {
        // i18n-exempt-begin: log and report words
        switch (s) {
            case MotionState::Off: return "off";
            case MotionState::Checking: return "checking";
            case MotionState::Working: return "working";
            case MotionState::Slow: return "slow";
            default: return "broken";
        }
        // i18n-exempt-end
    }

    size_t Painter::sharedBytesWithMotion(size_t pictureBytes) {
        mp::Sizes most;
        if (!mp::sizesOf(enhance::MAX_WIDTH, enhance::MAX_HEIGHT,
                         (int) Layout::of(enhance::MAX_WIDTH, enhance::MAX_HEIGHT).pitch[0], most)) {
            return pictureBytes;
        }
        return pictureBytes + MOTION_JOBS * rounded(mp::layoutOf(most).sharedBytes, PAGE);
    }

    uint8_t *Painter::placeShared(int place) const {
        return shared.data + (FRAMES + JOBS) * frameBytes + JOBS * blockBytes + (size_t) place * placeSharedBytes;
    }

    namespace {
        // one place's area for one submission: commands, arguments, clock stamps, label
        constexpr size_t areaBytes(size_t commands, size_t arguments, size_t stamps, size_t label) {
            return commands + arguments + stamps + label;
        }
    }

    // the same sizes as openMotion()
    size_t Painter::motionMemoryBytes() {
        mp::Sizes most;
        if (!mp::sizesOf(enhance::MAX_WIDTH, enhance::MAX_HEIGHT,
                         (int) Layout::of(enhance::MAX_WIDTH, enhance::MAX_HEIGHT).pitch[0], most)) {
            return 0;
        }
        const mp::Layout l = mp::layoutOf(most);
        const size_t place = rounded(rounded(l.fastBytes, PAGE) + 2 * areaBytes(MOTION_COMMAND_BYTES,
                                     MAX_DISPATCHES * MOTION_ARGUMENT_SLOT, MOTION_STAMP_BYTES, MOTION_LABEL_BYTES), PAGE);
        return rounded(MOTION_CODE_BYTES + MOTION_JOBS * place, 2u << 20);
    }

    bool Painter::openMotion(std::string &error) {
        static_assert(sizeof(gpumotion::CODE) >= gpumotion::CODE_BYTES && gpumotion::CODE_BYTES <= MOTION_CODE_BYTES,
                      "the motion program fits its place");
        static_assert((MAX_DISPATCHES + 2) * 8 <= MOTION_STAMP_BYTES, "a stamp for every run");
        for (const gpumotion::Kernel *k: gpumotion::ALL) {
            if (k->argumentBytes > MOTION_ARGUMENT_SLOT || k->userRegisters > 16 || k->argumentRegister + 2 > k->userRegisters
                || k->start % 256 != 0) {
                error = "the motion program's description is wrong";
                return false;
            }
        }
        mp::Sizes most;
        if (!mp::sizesOf(enhance::MAX_WIDTH, enhance::MAX_HEIGHT,
                         (int) Layout::of(enhance::MAX_WIDTH, enhance::MAX_HEIGHT).pitch[0], most)) {
            error = "no plan for the largest pictures";
            return false;
        }
        const mp::Layout l = mp::layoutOf(most);
        placeFastBytes = rounded(l.fastBytes, PAGE);
        placeSharedBytes = rounded(l.sharedBytes, PAGE);
        placeBytes = rounded(placeFastBytes + 2 * areaBytes(MOTION_COMMAND_BYTES, MAX_DISPATCHES * MOTION_ARGUMENT_SLOT,
                                                            MOTION_STAMP_BYTES, MOTION_LABEL_BYTES), PAGE);
        const size_t pictureBytes = (FRAMES + JOBS) * frameBytes + JOBS * blockBytes;
        if (shared.data == nullptr || shared.bytes < pictureBytes + MOTION_JOBS * placeSharedBytes) {
            error = "no room for its vectors";
            return false;
        }
        const size_t blocks = (size_t) most.blocks(0);
        try {
            for (Place &p: places) {
                p.last.resize(2 * blocks);
                p.small.resize(2 * blocks);
                p.before.reserve(1024);
                p.after.reserve(4);
                p.work.reserve(1024);
            }
        } catch (const std::bad_alloc &) {
            error = "no memory";
            return false;
        }
        if (motionMemory.data == nullptr) {
            Memory m;
            const size_t bytes = rounded(MOTION_CODE_BYTES + MOTION_JOBS * placeBytes, 2u << 20);
            if (bytes != motionMemoryBytes()) {   // the frame pool's budget counted on motionMemoryBytes()
                error = "its memory is not what the frame pool left room for";
                return false;
            }
            if (!device.map(true, bytes, m, error)) {
                return false;
            }
            motionMemory = m;
            memset(motionMemory.data, 0, motionMemory.bytes);
            memcpy(motionMemory.data, gpumotion::CODE, gpumotion::CODE_BYTES);
            device.fence();
            LOG_I("gpu", "motion search: %.1f MB for its program and %d pairs, %.2f MB of shared memory for vectors",
                  (double) motionMemory.bytes / 1048576, MOTION_JOBS,
                  (double) (MOTION_JOBS * placeSharedBytes) / 1048576);
        }
        ms = MotionStats();
        ms.state = MotionState::Checking;
        ms.clockHz = hz;
        motionDone = 0;
        std::copy(std::begin(FIRST_UNIT_US), std::end(FIRST_UNIT_US), unitUs);
        motionGpuAverage = motionWholeAverage = 0;
        motionAveraged = 0;
        return true;
    }

    MotionStats Painter::motionStats() const {
        std::lock_guard<std::mutex> l(mutex);
        return ms;
    }

    bool Painter::motionUsable() const {
        return (ms.state == MotionState::Checking || ms.state == MotionState::Working) && motionMemory.data != nullptr
               && (s.state == PainterState::Checking || s.state == PainterState::Working || s.state == PainterState::Slow)
               && !device.stuck;
    }

    void Painter::motionFail(MotionState state, const std::string &reason) {
        std::lock_guard<std::mutex> l(mutex);
        if (ms.state == MotionState::Broken || ms.state == MotionState::Off
            || (state == MotionState::Slow && ms.state != MotionState::Checking && ms.state != MotionState::Working)) {
            return;
        }
        ms.state = state;
        ms.reason = reason;
        changed.notify_all();          // NG17-FIX1: pairs waiting for a place see it at once
        LOG_W("gpu", "motion search is off: %s", reason.c_str());
    }

    Painter::MotionHold::~MotionHold() {
        std::lock_guard<std::mutex> l(painter.mutex);
        for (int f: frame) {
            if (f >= 0 && f < FRAMES) {   // NG11: FRAMES + n: a slot of the pool, read where it is
                painter.frames[f].users--;
            }
        }
        painter.motionUsed[place] = false;
        painter.running--;
        painter.changed.notify_all();
    }

    void Painter::learnClock(double seen, uint64_t ticks) {
        if (clockAt < 0 || seen < clockAt || ticks < ticksAt) {
            clockAt = seen;
            ticksAt = ticks;
            return;
        }
        const double span = seen - clockAt;
        if (span < 0.25) {
            return;
        }
        const double rate = (double) (ticks - ticksAt) / span;
        if (!(rate >= 1e6 && rate <= 2e9) || (hz > 0 && std::fabs(rate - hz) > 0.05 * hz)) {
            clockAt = seen;            // the processor's clock jumped (rest mode), or nonsense: again from here
            ticksAt = ticks;
            return;
        }
        hz = rate;
        ms.clockHz = rate;
    }

    double Painter::estimateUs(const mp::Op &op, const double *unit) const {
        return perGroup(op.kernel) ? DISPATCH_US + unit[op.kernel] * op.groupsX * op.groupsY : unit[op.kernel];
    }

    bool Painter::buildChunk(int place, Chunk &c, const std::vector<mp::Op> &work, std::string &error) {
        uint8_t *area = placeData(place) + placeFastBytes
                        + (size_t) c.buffer * areaBytes(MOTION_COMMAND_BYTES, MAX_DISPATCHES * MOTION_ARGUMENT_SLOT,
                                                        MOTION_STAMP_BYTES, MOTION_LABEL_BYTES);
        uint8_t *arguments = area + MOTION_COMMAND_BYTES, *stamps = arguments + MAX_DISPATCHES * MOTION_ARGUMENT_SLOT;
        uint8_t *label = stamps + MOTION_STAMP_BYTES;
        auto *words = reinterpret_cast<uint32_t *>(area);
        if (c.end - c.first > (size_t) MAX_DISPATCHES) {
            error = "too many dispatches";
            return false;
        }
        pm4::Commands cmd;
        // As the drawing's slices (painter.cpp), which ran on the console: only compute registers, the same cache
        // drops, a partial flush after every dispatch (each may read what the one before wrote), the same label. And
        // the GPU lab's clock stamps.
        cmd.start(words, MOTION_COMMAND_BYTES / 4, false);
        cmd.registers(pm4::RESOURCE_LIMITS, {0});
        cmd.registers(pm4::THREAD_MGMT_SE0, {0xffffffffu, 0xffffffffu});
        cmd.registers(pm4::TMPRING_SIZE, {0});
        cmd.registers(pm4::START_X, {0, 0, 0});
        cmd.drop(pm4::DROP_L1 | pm4::DROP_L2 | pm4::DROP_CONSTANTS);
        cmd.clock(address(stamps));
        int runs = 0;
        const gpumotion::Kernel *last = nullptr;
        for (size_t j = c.first; j < c.end; j++) {
            const mp::Op &op = work[j];
            const gpumotion::Kernel &k = programOf(op.kernel);
            uint8_t *slot = arguments + (j - c.first) * MOTION_ARGUMENT_SLOT;
            const Arguments a{c.context, op.t, 0};
            memset(slot, 0, MOTION_ARGUMENT_SLOT);   // the hidden arguments behind its own are zero
            memcpy(slot, &a, sizeof(a));
            uint32_t user[16] = {};
            user[k.argumentRegister] = (uint32_t) address(slot);
            user[k.argumentRegister + 1] = (uint32_t) (address(slot) >> 32);
            if (&k != last) {          // the registers stay within one submission
                const uint64_t code = address(motionMemory.data) + k.start;
                cmd.registers(pm4::PGM_LO, {(uint32_t) (code >> 8), (uint32_t) (code >> 40)});
                cmd.registers(pm4::PGM_RSRC1, {k.rsrc1, k.rsrc2});
                cmd.registers(pm4::NUM_THREAD_X, {64, 1, 1});
                last = &k;
            }
            cmd.registers(pm4::USER_DATA_0, user, k.userRegisters);
            cmd.packet(pm4::DISPATCH_DIRECT, {op.groupsX, op.groupsY, 1, 1}, true);
            cmd.packet(pm4::EVENT_WRITE, {pm4::CS_PARTIAL_FLUSH});
            cmd.drop(pm4::DROP_L1 | pm4::DROP_CONSTANTS);
            if (j + 1 == c.end || work[j + 1].kernel != op.kernel) {
                if (runs >= MAX_RUNS) {
                    error = "too many runs";
                    return false;
                }
                c.runEnd[runs++] = j + 1;
                cmd.clock(address(stamps + 8 * (size_t) runs));
            }
        }
        c.stamps = runs + 1;
        {
            std::lock_guard<std::mutex> l(mutex);
            serial = serial == UINT32_MAX ? 1 : serial + 1;
            c.label = serial;
        }
        cmd.label(address(label), c.label);
        while (!cmd.overflow() && cmd.size() % 8 != 0) {
            cmd.put(0x80000000u);
        }
        const std::string wrong = cmd.overflow() ? "they do not fit" : pm4::checkOwn(words, cmd.size());
        if (!wrong.empty()) {
            error = "bad commands: " + wrong;
            return false;
        }
        c.words = words;
        c.size = cmd.size();
        c.stampData = stamps;
        c.labelData = reinterpret_cast<uint32_t *>(label);
        memset(stamps, 0, 8 * (size_t) c.stamps);
        __atomic_store_n(c.labelData, 0u, __ATOMIC_RELEASE);
        device.fence();
        return true;
    }

    bool Painter::sendChunk(Chunk &c, std::string &error) {
        std::lock_guard<std::mutex> l(sending);
        {
            std::lock_guard<std::mutex> m(mutex);
            if (device.stuck || ms.state == MotionState::Broken || s.state == PainterState::Broken) {
                error = !ms.reason.empty() ? ms.reason : !s.reason.empty() ? s.reason : "earlier work did not end";
                return false;
            }
        }
        const int rc = device.submit(c.words, (uint32_t) c.size * 4);
        if (rc != 0) {
            error = diag::format("the driver refused a command (0x%08x)", (unsigned) rc);
            return false;
        }
        c.sent = device.seconds();
        return true;
    }

    bool Painter::waitChunk(Chunk &c, const std::vector<mp::Op> &work, Measure &m, std::string &error) {
        const double start = device.seconds();
        double look = start;           // NG17-FIX1: the last look that saw it running
        for (int looks = 0; __atomic_load_n(c.labelData, __ATOMIC_ACQUIRE) != c.label; looks++) {
            look = device.seconds();
            if (looks >= TIMEOUT_LOOKS && look - c.sent > TIMEOUT) {
                std::lock_guard<std::mutex> l(mutex);
                device.stuck = hung = true;
                error = "work did not end in time";
                return false;
            }
            device.sleep(200);
        }
        c.seen = device.seconds();
        m.notice += std::max(0.0, c.seen - look);
        m.waited += c.seen - start;
        m.flight += std::max(0.0, c.seen - std::max(c.sent, m.lastSeen));
        m.lastSeen = std::max(m.lastSeen, c.seen);
        device.fence();
        uint64_t stamp[MAX_RUNS + 1] = {};
        memcpy(stamp, c.stampData, 8 * (size_t) c.stamps);
        bool clocked = stamp[0] != 0;
        for (int i = 1; i < c.stamps; i++) {
            clocked = clocked && stamp[i] >= stamp[i - 1];
        }
        m.submissions++;
        m.dispatches += (int) (c.end - c.first);
        if (!clocked) {
            m.unclocked = true;        // measured nothing; the vectors are still checked as always
            return true;
        }
        c.endTicks = stamp[c.stamps - 1];
        m.ticks += stamp[c.stamps - 1] - stamp[0];
        std::lock_guard<std::mutex> l(mutex);
        learnClock(c.seen, c.endTicks);
        size_t first = c.first;
        for (int r = 0; r + 1 < c.stamps; r++) {
            const mp::Kernel k = work[first].kernel;
            const uint64_t ticks = stamp[r + 1] - stamp[r];
            uint64_t groups = 0;
            const size_t dispatches = c.runEnd[r] - first;
            for (size_t j = first; j < c.runEnd[r]; j++) {
                groups += (uint64_t) work[j].groupsX * work[j].groupsY;
            }
            m.stageTicks[work[first].stage] += ticks;
            m.kernelTicks[k] += ticks;
            m.kernelDispatches[k] += dispatches;
            if (hz > 0) {
                const double us = (double) ticks / hz * 1e6;
                double sample = perGroup(k) ? std::max(0.001, (us - DISPATCH_US * (double) dispatches) / (double) groups)
                                            : us / (double) dispatches;
                // one odd run (the queue taken from it for a moment) moves the estimate a little only
                sample = std::min(unitUs[k] * 4, std::max(unitUs[k] / 4, sample));
                unitUs[k] = std::min(1e5, std::max(0.001, unitUs[k] + LEARN * (sample - unitUs[k])));
            }
            first = c.runEnd[r];
        }
        return true;
    }

    bool Painter::runMotion(int place, const std::vector<mp::Op> &ops, uint64_t context, const enhance::Stop *stop,
                            Measure &m, std::string &error) {
        Place &p = places[place];
        double unit[mp::KERNELS];
        bool alone;
        {
            std::lock_guard<std::mutex> l(mutex);
            std::copy(std::begin(unitUs), std::end(unitUs), unit);
            alone = std::count(std::begin(motionUsed), std::end(motionUsed), true) == 1;
        }
        const double budget = CHUNK_SECONDS * 1e6;
        p.work.clear();
        for (const mp::Op &op: ops) {
            uint32_t parts = 1;
            if (op.bulk) {
                parts = (uint32_t) std::min<double>(op.groupsX, std::max(1.0, std::ceil(estimateUs(op, unit) / budget)));
            }
            for (uint32_t k = 0; k < parts; k++) {
                p.work.push_back(mp::partOf(op, k, parts));
            }
        }
        const int depth = alone ? 2 : 1;   // with other pairs in the queue as well, one submission at a time
        Chunk chunks[2];
        int oldest = 0, inFlight = 0;
        size_t next = 0;
        bool stopping = false;
        auto drain = [&] {               // the memory is not given back while anything of it may run
            std::string ignored;
            while (inFlight > 0) {
                if (!waitChunk(chunks[oldest], p.work, m, ignored)) {
                    if (error.empty()) error = ignored;
                    return;
                }
                oldest = (oldest + 1) % 2;
                inFlight--;
            }
        };
        while (next < p.work.size() || inFlight > 0) {
            while (!stopping && next < p.work.size() && inFlight < depth) {
                if (stop != nullptr && stop->load(std::memory_order_relaxed)) {
                    stopping = true;
                    break;
                }
                const double buildStart = device.seconds();
                const bool hidden = inFlight > 0;   // the graphics processor works meanwhile
                Chunk &c = chunks[(oldest + inFlight) % 2];
                c = Chunk();
                c.buffer = (oldest + inFlight) % 2;
                c.context = context;
                c.first = next;
                double sum = 0;
                size_t end = next, runs = 0;
                while (end < p.work.size() && end - next < (size_t) MAX_DISPATCHES) {
                    const double e = estimateUs(p.work[end], unit);
                    const bool newRun = end == next || p.work[end].kernel != p.work[end - 1].kernel;
                    if (end > next && (sum + e > budget || (newRun && runs >= (size_t) MAX_RUNS))) {
                        break;
                    }
                    sum += e;
                    runs += newRun;
                    end++;
                }
                c.end = end;
                next = end;
                const bool built = buildChunk(place, c, p.work, error);
                const double took = device.seconds() - buildStart;
                m.processor += took;
                m.hidden += hidden ? took : 0;
                if (!built || !sendChunk(c, error)) {
                    drain();
                    return false;
                }
                inFlight++;
            }
            if (inFlight == 0) {
                break;
            }
            if (!waitChunk(chunks[oldest], p.work, m, error)) {
                return false;          // it did not end: nothing more is sent, the memory stays
            }
            oldest = (oldest + 1) % 2;
            inFlight--;
        }
        if (stopping) {
            error.clear();
            return false;
        }
        return true;
    }

    MotionMaker::Found Painter::estimate(MotionMaker::Job &job, const enhance::Stop *stop, int &token) {
        using Found = MotionMaker::Found;
        token = -1;
        const double start = device.seconds();
        const int w = job.from.width(), h = job.from.height(), directions = job.effort.backward ? 2 : 1;
        const Layout layout = Layout::of(w, h);
        mp::Sizes sizes;
        bool possible = frameable(job.from, w, h) && frameable(job.to, w, h)
                        && mp::sizesOf(w, h, (int) layout.pitch[0], sizes) && sizes.cols[0] == job.cols
                        && sizes.rows[0] == job.rows && job.choose != nullptr && job.effort.steps >= 0
                        && job.effort.steps <= 8;
        for (int d = 0; d < directions; d++) {
            possible = possible && job.vectors[d] != nullptr && job.costs[d] != nullptr;
        }
        int at = -1;
        bool check = false, periodic = false;
        const bool fix1Way = fix1Scheduling();
        double queued = 0;
        {
            std::unique_lock<std::mutex> l(mutex);
            if (!motionUsable()) {
                return Found::No;
            }
            if (!possible) {
                ms.unsupported++;
                return Found::No;
            }
            auto firstFree = [this] {
                for (int i = 0; i < MOTION_JOBS; i++) {
                    if (!motionUsed[i]) return i;
                }
                return -1;
            };
            // NG17-FIX1: in turn, for a place of its own (see painter.h); NG17 searched on the processor
            if (fix1Way && (firstFree() < 0 || !motionWaiting.empty())
                && !waitTurn(l, motionWaiting, stop, [this] { return motionUsable(); },
                             [&] { return firstFree() >= 0; }, queued)) {
                if (queued > 0) ms.queued.add(queued * 1000);
                ms.stopped += stop != nullptr && stop->load(std::memory_order_relaxed);
                return Found::No;      // a seek or the end, or the search stopped meanwhile: the processor then
            }
            at = firstFree();
            if (at < 0) {
                ms.busy++;
                return Found::No;
            }
            if (queued > 0) {
                ms.queued.add(queued * 1000);
            }
            motionUsed[at] = true;
            running++;
            periodic = ms.state != MotionState::Checking && motionDone % MOTION_RECHECK == 0;
            check = ms.state == MotionState::Checking || periodic;
            motionDone++;   // NG25: counted when it starts (painter.h)
            ms.started++;
            ms.rechecks += periodic;
        }
        MotionHold hold(*this, at);
        Place &p = places[at];
        Measure m;
        // the sources' copies to the shared memory (none when the drawing has them already)
        const double uploadStart = device.seconds();
        hold.frame[0] = takeFrame(job.from, layout);
        hold.frame[1] = hold.frame[0] < 0 ? -1 : takeFrame(job.to, layout);
        const double upload = device.seconds() - uploadStart;
        double copies = upload;
        if (hold.frame[1] < 0) {
            std::lock_guard<std::mutex> l(mutex);
            ms.busy++;
            return Found::No;
        }
        const double planStart = device.seconds();
        try {
            mp::planOf(sizes, directions, job.effort.reverse, p.before, p.after);
        } catch (const std::bad_alloc &) {
            std::lock_guard<std::mutex> l(mutex);
            ms.busy++;
            return Found::No;
        }
        const mp::Layout ml = mp::layoutOf(sizes);
        const size_t blocks = (size_t) sizes.blocks(0);
        if (ml.fastBytes > placeFastBytes || ml.sharedBytes > placeSharedBytes || blocks * 2 > p.last.size()) {
            std::lock_guard<std::mutex> l(mutex);
            ms.unsupported++;
            return Found::No;
        }
        uint8_t *fast = placeData(at), *mine = placeShared(at);
        uint32_t ctx[MC_WORDS];
        const uint64_t frameY[2] = {address(frameData(hold.frame[0])) + layout.at[0],
                                    address(frameData(hold.frame[1])) + layout.at[0]};
        mp::fillContext(ctx, sizes, ml, directions, job.effort, frameY, address(fast), address(mine));
        // NG10: the mark of this pair's handed on words. A word keeps its mark until a later pair writes it again, and
        // not every pair writes every word (one direction, no second pass, rows that gave up): when the marks start
        // again at 1, or another size puts the words elsewhere, they are cleared. So every mark found is of this
        // pair or of an earlier one with a smaller mark. (Nothing of this place runs now; each submission drops the
        // level 2 cache first, and the last one wrote it back.)
        if (p.width != w || p.height != h) {
            p.width = w;
            p.height = h;
            p.epoch = 0;
        }
        p.epoch = mp::nextEpoch(p.epoch);
        if (p.epoch == 1) {
            for (int d = 0; d < 2; d++) {
                memset(fast + ml.buffer[d][MB_HANDOFF], 0, mp::handoffWords(sizes) * 4);
            }
        }
        mp::setEpoch(ctx, p.epoch);
        for (int d = 0; d < 2; d++) {
            memset(mine + ml.buffer[d][MB_STATUS], 0, 16);
        }
        memcpy(fast + ml.context, ctx, sizeof(ctx));
        device.fence();
        m.processor += device.seconds() - planStart;
        std::string error;
        auto failed = [&]() -> Found {
            if (error.empty()) {
                std::lock_guard<std::mutex> l(mutex);
                ms.stopped++;
            } else if (device.stuck) {
                fail(PainterState::Broken, "motion search: " + error);   // the same queue: nothing is sent any more
            } else {
                motionFail(MotionState::Broken, error);
            }
            return Found::No;
        };
        bool ran;
        {
            const threads::Prompt prompt(fix1Way);   // NG17-FIX1: only sends and waits here
            ran = runMotion(at, p.before, address(fast) + ml.context, stop, m, error);
        }
        if (!ran) {
            return failed();
        }
        // a row that gave up waiting for the one before it (or met a vector too long to hand on): the vectors are not
        // the processor's. It should never happen: the groups of a dispatch start in order.
        for (int d = 0; d < directions; d++) {
            const uint32_t mark = __atomic_load_n(reinterpret_cast<const uint32_t *>(mine + ml.buffer[d][MB_STATUS]),
                                                  __ATOMIC_ACQUIRE);
            if (mark != 0) {
                motionFail(MotionState::Broken, diag::format("a row of the search gave up (direction %d, mark %u of %u)",
                                                             d, (unsigned) mark, (unsigned) p.epoch));
                return Found::No;
            }
        }
        // the processor's part: the movements the picture follows, from the half size vectors
        const double readStart = device.seconds();
        for (int d = 0; d < directions; d++) {
            auto *last = reinterpret_cast<const uint32_t *>(mine + ml.buffer[d][MB_FINAL_V]);
            auto *small = reinterpret_cast<const uint32_t *>(mine + ml.buffer[d][MB_LAST_SMALL]);
            for (size_t i = 0; i < blocks; i++) {
                p.last[(size_t) d * blocks + i] = mp::unpacked(last[i]);
                p.small[(size_t) d * blocks + i] = mp::unpacked(small[i]);
            }
        }
        const double chooseStart = device.seconds();
        copies += chooseStart - readStart;
        for (int d = 0; d < directions; d++) {
            enhance::Vector common, main;
            bool shorter = true;
            job.choose(job.context, d, &p.last[(size_t) d * blocks], &p.small[(size_t) d * blocks], common, main, shorter);
            mp::setChoice(ctx, d, common, main, shorter);
        }
        memcpy(fast + ml.context + MC_CHOICE * 4, ctx + MC_CHOICE, (MC_WORDS - MC_CHOICE) * 4);
        device.fence();
        m.processor += device.seconds() - chooseStart;
        {
            const threads::Prompt prompt(fix1Way);
            ran = runMotion(at, p.after, address(fast) + ml.context, stop, m, error);
        }
        if (!ran) {
            return failed();
        }
        // the result
        const double outStart = device.seconds();
        bool sane = true;
        for (int d = 0; d < directions; d++) {
            auto *out = reinterpret_cast<const uint32_t *>(mine + ml.buffer[d][MB_OUT]);
            for (size_t i = 0; i < blocks; i++) {
                const uint32_t cost = out[2 * i + 1];
                sane = sane && cost <= 65535;
                job.vectors[d][i] = mp::unpacked(out[2 * i]);
                job.costs[d][i] = (uint16_t) cost;
            }
        }
        const double end = device.seconds();
        copies += end - outStart;
        if (!sane) {
            motionFail(MotionState::Broken, "a cost that cannot be");
            return Found::No;
        }
        const double whole = end - start - queued;   // NG17-FIX1: from its place on, as before (the wait: ms.queued)
        bool slow = false;
        double slowMs = 0;
        {
            std::lock_guard<std::mutex> l(mutex);
            if (ms.state != MotionState::Checking && ms.state != MotionState::Working) {
                return Found::No;      // broken meanwhile (another pair, or the drawing): not used
            }
            ms.used += check ? 0 : 1;
            ms.submissions += (uint64_t) m.submissions;
            ms.dispatches += (uint64_t) m.dispatches;
            ms.whole.add(whole * 1000);
            ms.copies.add(copies * 1000);
            ms.processor.add(m.processor * 1000);
            ms.notice.add(m.notice * 1000);
            motionAveraged = std::min(motionAveraged + 1, AVERAGED);
            motionWholeAverage += (whole - motionWholeAverage) / motionAveraged;
            if (hz > 0 && !m.unclocked) {
                const double gpuSeconds = (double) m.ticks / hz, flight = std::max(m.flight, gpuSeconds);
                ms.gpu.add(gpuSeconds * 1000);
                ms.queue.add((flight - gpuSeconds) * 1000);
                ms.rest.add(std::max(0.0, whole - flight - copies - (m.processor - m.hidden)) * 1000);
                ms.measured++;
                for (int i = 0; i < mp::STAGES; i++) {
                    ms.stageMs[i] += (double) m.stageTicks[i] / hz * 1000;
                }
                for (int i = 0; i < mp::KERNELS; i++) {
                    ms.kernelMs[i] += (double) m.kernelTicks[i] / hz * 1000;
                    ms.kernelDispatches[i] += m.kernelDispatches[i];
                }
                motionGpuAverage += (gpuSeconds - motionGpuAverage) / (double) std::min<uint64_t>(ms.measured, AVERAGED);
            }
            if (motionAveraged >= AVERAGED && motionWholeAverage > tooLate) {
                slow = true;
                slowMs = motionWholeAverage * 1000;
            } else if (ms.measured >= (uint64_t) AVERAGED && motionGpuAverage > tooSlow) {
                slow = true;
                slowMs = -motionGpuAverage * 1000;
            }
        }
        // the time of the steps: the copies of the sources to the first, the processor's part and the copies of
        // vectors to the last, the rest as the clock shares it among the stages
        job.waited = m.waited + queued;   // NG17-FIX1: its turn as well: this thread only waited
        std::fill(std::begin(job.stepSeconds), std::end(job.stepSeconds), 0.0);
        uint64_t ticks = 0;
        for (uint64_t t: m.stageTicks) {
            ticks += t;
        }
        const double alone = std::max(0.0, whole - copies - m.processor);
        job.stepSeconds[enhance::STEP_WIDE] += upload;
        job.stepSeconds[enhance::STEP_REFINE] += (copies - upload) + m.processor;
        for (int i = 0; i < mp::STAGES; i++) {
            job.stepSeconds[mp::stepOf((mp::Stage) i)] += ticks > 0 ? alone * (double) m.stageTicks[i] / (double) ticks : 0;
        }
        if (ticks == 0) {
            job.stepSeconds[enhance::STEP_REFINE] += alone;
        }
        if (slow) {
            motionFail(MotionState::Slow, slowMs > 0 ? diag::format("a pair takes %.1f ms in all", slowMs)
                                                     : diag::format("a pair takes %.1f ms of GPU work", -slowMs));
        }
        token = at | (periodic ? PERIODIC_TOKEN : 0);
        return check ? Found::Check : Found::Yes;
    }

    void Painter::motionChecked(const MotionMaker::Job &, int token, bool same, const std::string &difference) {
        if (token < 0) {
            return;
        }
        if (!same) {
            if (!difference.empty()) {
                motionFail(MotionState::Broken, "a wrong vector: " + difference);
            }
            return;
        }
        std::lock_guard<std::mutex> l(mutex);
        ms.compared++;
        ms.rechecked += (token & PERIODIC_TOKEN) != 0;
        if (ms.state == MotionState::Checking && ms.compared >= (uint64_t) MOTION_CHECKS) {
            ms.state = MotionState::Working;
            LOG_I("gpu", "motion search: %d pairs equal the processor's, all of a pair ms p50 %.2f p95 %.2f: used from now on",
                  MOTION_CHECKS, ms.whole.percentile(0.5), ms.whole.percentile(0.95));
        }
    }

    bool Painter::measureClock(double seconds, std::string &error) {
        int at = -1;
        {
            std::lock_guard<std::mutex> l(mutex);
            if (!motionUsable()) {
                error = ms.reason.empty() ? "the motion search is not open" : ms.reason;
                return false;
            }
            for (int i = 0; i < MOTION_JOBS && at < 0; i++) {
                at = motionUsed[i] ? -1 : i;
            }
            if (at < 0) {
                error = "busy";
                return false;
            }
            motionUsed[at] = true;
            running++;
        }
        MotionHold hold(*this, at);
        const std::vector<mp::Op> none;
        double seen[2] = {};
        uint64_t ticks[2] = {};
        for (int i = 0; i < 2; i++) {
            Chunk c;
            Measure m;
            if (!buildChunk(at, c, none, error) || !sendChunk(c, error) || !waitChunk(c, none, m, error)) {
                if (device.stuck) {
                    fail(PainterState::Broken, "motion search: " + error);
                } else {
                    motionFail(MotionState::Broken, error);
                }
                return false;
            }
            if (m.unclocked) {
                error = "the clock was not written";
                return false;
            }
            seen[i] = c.seen;
            ticks[i] = c.endTicks;
            if (i == 0) {
                device.sleep((unsigned) (std::max(0.05, std::min(seconds, 2.0)) * 1e6));
            }
        }
        const double rate = seen[1] > seen[0] && ticks[1] > ticks[0] ? (double) (ticks[1] - ticks[0]) / (seen[1] - seen[0]) : 0;
        if (!(rate >= 1e6 && rate <= 2e9)) {
            error = diag::format("the GPU's clock runs at %.0f Hz?", rate);
            return false;
        }
        // what one submission costs without any work in it: sent until its end was seen, one after the other
        enhance::Timings trips;
        for (int i = 0; i < ROUND_TRIPS; i++) {
            Chunk c;
            Measure m;
            if (!buildChunk(at, c, none, error) || !sendChunk(c, error) || !waitChunk(c, none, m, error)) {
                if (device.stuck) {
                    fail(PainterState::Broken, "motion search: " + error);
                } else {
                    motionFail(MotionState::Broken, error);
                }
                return false;
            }
            trips.add((c.seen - c.sent) * 1000);
        }
        std::lock_guard<std::mutex> l(mutex);
        hz = rate;
        ms.clockHz = rate;
        ms.roundTripMs = trips.percentile(0.5);
        clockAt = seen[0];
        ticksAt = ticks[0];
        return true;
    }

    std::string motionSummary(const MotionStats &s) {
        auto pair = [](const enhance::Timings &t) {
            return diag::format("%.2f/%.2f", t.percentile(0.5), t.percentile(0.95));
        };
        // i18n-exempt-begin: log text
        std::string out = diag::format("%s%s%s; %llu pairs by the GPU, %llu compared (all equal), %llu left to the "
                                       "processor (busy), %llu not possible, %llu stopped; %llu submissions, %llu "
                                       "dispatches", motionStateName(s.state), s.reason.empty() ? "" : ": ",
                                       s.reason.c_str(), (unsigned long long) s.used, (unsigned long long) s.compared,
                                       (unsigned long long) s.busy, (unsigned long long) s.unsupported,
                                       (unsigned long long) s.stopped, (unsigned long long) s.submissions,
                                       (unsigned long long) s.dispatches);
        if (s.whole.count() > 0) {
            out += diag::format("; ms a pair p50/p95: all %s, copies %s, processor %s", pair(s.whole).c_str(),
                                pair(s.copies).c_str(), pair(s.processor).c_str());
        }
        if (s.measured > 0) {
            out += diag::format("; GPU clock (%llu pairs, %.2f MHz): compute %s, queue and notice %s, rest %s",
                                (unsigned long long) s.measured, s.clockHz / 1e6, pair(s.gpu).c_str(),
                                pair(s.queue).c_str(), pair(s.rest).c_str());
        }
        if (s.notice.count() > 0) {
            out += diag::format("; NG17-FIX1 ends seen late %s", pair(s.notice).c_str());
        }
        if (s.queued.count() > 0) {
            out += diag::format(", %llu pairs waited for a place %s", (unsigned long long) s.queued.count(),
                                pair(s.queued).c_str());
        }
        if (s.roundTripMs > 0) {
            out += diag::format("; empty submission %.3f ms", s.roundTripMs);
        }
        // i18n-exempt-end
        return out;
    }

    std::string motionStages(const MotionStats &s) {
        if (s.measured == 0) {
            return "no GPU times";   // i18n-exempt: log text
        }
        const double n = (double) s.measured;
        std::string out = "GPU ms a pair by stage:";   // i18n-exempt: log text
        for (int i = 0; i < motionplan::STAGES; i++) {
            out += diag::format(" %s %.2f", motionplan::stageName((motionplan::Stage) i), s.stageMs[i] / n);
        }
        out += "; by program (dispatches a pair):";   // i18n-exempt: log text
        for (int i = 0; i < motionplan::KERNELS; i++) {
            if (s.kernelDispatches[i] > 0) {
                out += diag::format(" %s %.2f (%.0f)", motionplan::kernelName((motionplan::Kernel) i), s.kernelMs[i] / n,
                                    (double) s.kernelDispatches[i] / n);
            }
        }
        return out;
    }
}
