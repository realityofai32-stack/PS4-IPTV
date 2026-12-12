#include "painter.h"

#include <algorithm>
#include <cstring>

#include "../../platform/log.h"
#include "../../platform/thread_tuning.h"
#include "paint_kernel.h"
#include "restore_kernel.h"

namespace gpu {

    using enhance::Image;
    using enhance::PaintJob;
    using enhance::Plane;

    namespace {
        constexpr size_t PAGE = 64 * 1024;

        size_t rounded(size_t n, size_t unit) { return (n + unit - 1) / unit * unit; }

        uint64_t address(const uint8_t *p) { return (uint64_t) (uintptr_t) p; }

    }

    // whole words in every plane, and colour planes of exactly half the size: what a frame (Layout) holds
    bool Painter::frameable(const Image &image, int w, int h) {
        if (w < enhance::MIN_WIDTH || h < enhance::MIN_HEIGHT || w > enhance::MAX_WIDTH || h > enhance::MAX_HEIGHT
            || w % 8 != 0 || h % 2 != 0) {
            return false;
        }
        for (int i = 0; i < 3; i++) {
            if (image.p[i].width != (i ? w / 2 : w) || image.p[i].height != (i ? h / 2 : h)) {
                return false;
            }
        }
        return true;
    }

    namespace {
        bool drawable(const PaintJob &j) {
            const int w = j.out.width(), h = j.out.height();
            if (!j.halfPixel || j.cols < (w + 7) / 8 || j.rows < (h + 7) / 8
                || j.cols > (enhance::MAX_WIDTH + 15) / 16 * 2 || j.rows > (enhance::MAX_HEIGHT + 15) / 16 * 2) {
                return false;
            }
            return Painter::frameable(j.from, w, h) && Painter::frameable(j.to, w, h) && Painter::frameable(j.out, w, h);
        }
    }

    namespace {
        std::atomic<bool> fix1{true};
    }

    void setFix1Scheduling(bool on) { fix1.store(on); }

    bool fix1Scheduling() { return fix1.load(); }

    Painter::~Painter() { close(); }

    bool Painter::open(std::string &error) {
        std::unique_lock<std::mutex> l(mutex);
        if (device.stuck && s.state != PainterState::Broken) {
            s.state = PainterState::Broken;
            s.reason = "earlier work did not end: start the console again";
        }
        if (s.state == PainterState::Broken) {
            error = s.reason;
            return false;
        }
        if (s.state == PainterState::Checking || s.state == PainterState::Working) {
            return true;
        }
        changed.wait(l, [this] { return running == 0; });
        static_assert(sizeof(gpukernels::CODE) >= gpukernels::CODE_BYTES && gpukernels::CODE_BYTES <= RESTORE_CODE_AT);
        static_assert(RESTORE_CODE_AT % 256 == 0 && RESTORE_CODE_AT + gpurestore::CODE_BYTES <= CODE_BYTES);
        static_assert(COMMAND_BYTES + ARGUMENT_BYTES + 3 * LABEL_BYTES <= JOB_BYTES);
        std::string info;
        frameBytes = rounded(Layout::of(enhance::MAX_WIDTH, enhance::MAX_HEIGHT).bytes, PAGE);
        blockBytes = rounded(std::max((size_t) ((enhance::MAX_WIDTH + 15) / 16 * 2) * ((enhance::MAX_HEIGHT + 15) / 16 * 2)
                                      * 8, restoreGridBytes()), PAGE);   // NG18-FIX1: the same 38 MB in all
        const size_t unit = 2u << 20;
        const size_t controlBytes = rounded(CODE_BYTES + JOBS * JOB_BYTES, unit);
        // NG9: the vectors of the motion search behind them (within the same 2 MB: 38 MB as in NG8)
        const size_t pictureBytes = (FRAMES + JOBS) * frameBytes + JOBS * blockBytes;
        const size_t sharedBytes = rounded(sharedBytesWithMotion(pictureBytes), unit);
        // NG13-FIX1: the frame pool first. Its block stays mapped while the app runs; mapped before this painter's
        // memory (which is given back at close()) it lies at one end of the free memory instead of splitting it
        // (NG13: 142 MB free in one piece after the first drawing, of 183 MB). Its size leaves room for this
        // painter, the motion search and the hardware decoder.
        if (control.data == nullptr && !device.open(info, error)) {   // the driver before any memory
            s.reason = error;
            return false;
        }
        std::string poolError;
        if (pool != nullptr && !poolEnabled) {
            const size_t reserve = controlBytes + sharedBytes + motionMemoryBytes() + FramePool::DECODER_RESERVE
                                   + FramePool::MARGIN;
            poolEnabled = pool->enable(device, reserve, poolError);
            if (!poolEnabled) {
                LOG_W("gpu", "frame pool not used (pictures are copied as before): %s", poolError.c_str());
            }
        }
        if (control.data == nullptr) {
            Memory fast, pictures;
            bool ok = device.map(true, controlBytes, fast, error);
            if (ok && !device.map(false, sharedBytes, pictures, error)) {
                device.unmap(fast);
                ok = false;
            }
            if (!ok) {
                s.reason = error;
                if (poolEnabled) {
                    pool->disable();
                    poolEnabled = false;
                }
                return false;
            }
            control = fast;
            shared = pictures;
            memset(control.data, 0, control.bytes);
            memcpy(control.data, gpukernels::CODE, gpukernels::CODE_BYTES);
            memcpy(control.data + RESTORE_CODE_AT, gpurestore::CODE, gpurestore::CODE_BYTES);   // NG18
            device.fence();
            LOG_I("gpu", "drawing: %s; %.1f MB for pictures, %.1f MB for commands", info.c_str(),
                  (double) shared.bytes / 1048576, (double) control.bytes / 1048576);
        }
        for (Frame &f: frames) {
            f = Frame();
        }
        s = PainterStats();
        s.state = PainterState::Checking;
        if (rs.state != RestoreState::Broken) {   // NG18: compared again from the first picture
            rs = RestoreStats();
            rs.state = RestoreState::Checking;
            restoreMade = 0;
        }
        std::string motionError;
        if (motionWanted.load() && ms.state != MotionState::Broken && !openMotion(motionError)) {
            ms = MotionStats();
            ms.reason = motionError;
            LOG_W("gpu", "motion search not used: %s", motionError.c_str());
        }
        average = 0.005;
        gpuAverage = 0;
        restoredAt = -1;
        wholeAverage = 0;
        wholeCount = 0;
        made = 0;
        return true;
    }

    bool Painter::close() {
        std::unique_lock<std::mutex> l(mutex);
        if (s.state != PainterState::Broken) {
            s.state = PainterState::Closed;   // no new pictures
        }
        changed.wait(l, [this] { return running == 0; });
        if (ms.state != MotionState::Broken) {
            ms.state = MotionState::Off;
        }
        if (rs.state != RestoreState::Broken) {
            rs.state = RestoreState::Off;
        }
        if (poolEnabled) {
            pool->disable();   // no new frames of the pool; those that exist stay valid (its memory is kept)
            poolEnabled = false;
        }
        if (hung) {
            return false;
        }
        const bool a = control.data == nullptr || device.unmap(control);
        const bool b = shared.data == nullptr || device.unmap(shared);
        const bool c = motionMemory.data == nullptr || device.unmap(motionMemory);
        control = a ? Memory() : control;
        shared = b ? Memory() : shared;
        motionMemory = c ? Memory() : motionMemory;
        if (!a || !b || !c) {
            s.state = PainterState::Broken;
            s.reason = "its memory could not be given back";
            ms.state = MotionState::Broken;
            ms.reason = s.reason;
        }
        return a && b && c;
    }

    PainterStats Painter::stats() const {
        std::lock_guard<std::mutex> l(mutex);
        return s;
    }

    bool Painter::drawing() const {
        std::lock_guard<std::mutex> l(mutex);
        return s.state == PainterState::Checking || s.state == PainterState::Working;
    }

    bool Painter::checking() const {
        std::lock_guard<std::mutex> l(mutex);
        return s.state == PainterState::Checking || ms.state == MotionState::Checking;
    }

    void Painter::fail(PainterState state, const std::string &reason) {
        std::lock_guard<std::mutex> l(mutex);
        if (s.state == PainterState::Broken || (state == PainterState::Slow && s.state == PainterState::Closed)) {
            return;
        }
        s.state = state;
        s.reason = reason;
        changed.notify_all();          // NG17-FIX1: pictures and pairs waiting for a place see it at once
        LOG_W("gpu", "drawing is off: %s", reason.c_str());
        if (state == PainterState::Broken && ms.state != MotionState::Broken && ms.state != MotionState::Off) {
            ms.state = MotionState::Broken;   // the same graphics processor and memory
            ms.reason = "drawing: " + reason;
        }
        if (state == PainterState::Broken && rs.state != RestoreState::Broken) {
            rs.state = RestoreState::Broken;   // NG18: the same graphics processor and memory
            rs.reason = "drawing: " + reason;
        }
    }

    void Painter::releaseJob(int job) {
        std::lock_guard<std::mutex> l(mutex);
        used[job] = false;
        restorePlace[job] = false;
        running--;
        changed.notify_all();
    }

    void Painter::Hold::releaseFrames() {
        std::lock_guard<std::mutex> l(painter.mutex);
        for (int &f: frame) {
            if (f >= 0 && f < FRAMES) {
                painter.frames[f].users--;
            }
            f = -1;
        }
    }

    Painter::Hold::~Hold() {
        releaseFrames();
        if (!keepJob) {
            painter.releaseJob(job);
        }
    }

    void Painter::copyIn(const Image &image, const Layout &layout, uint8_t *to) {
        for (int i = 0; i < 3; i++) {
            const Plane &p = image.p[i];
            for (int y = 0; y < p.height; y++) {
                memcpy(to + layout.at[i] + (size_t) y * layout.pitch[i], p.row(y), (size_t) p.width);
            }
        }
    }

    int Painter::takeFrame(const Image &image, const Layout &layout) {
        // NG11: a frame of the pool is read where it is. Its owner keeps it while the picture is made.
        const int slot = pool != nullptr ? pool->find(image) : -1;
        if (slot >= 0) {
            std::lock_guard<std::mutex> l(mutex);
            s.inPlace++;
            return FRAMES + slot;
        }
        int at = -1;
        {
            std::unique_lock<std::mutex> l(mutex);
            for (int i = 0; i < FRAMES && image.key != 0; i++) {
                if (frames[i].key == image.key) {
                    frames[i].users++;       // stays here while this thread waits for the one that copies it
                    frames[i].lastUse = ++clock;
                    s.reused++;
                    changed.wait(l, [&] { return frames[i].ready; });
                    return i;
                }
            }
            for (int i = 0; i < FRAMES; i++) {
                if (frames[i].users == 0 && (at < 0 || frames[i].lastUse < frames[at].lastUse)) {
                    at = i;
                }
            }
            if (at < 0) {
                return -1;
            }
            frames[at].key = image.key;
            frames[at].users = 1;
            frames[at].ready = false;
            frames[at].lastUse = ++clock;
            s.copied++;
        }
        const double start = device.seconds();
        copyIn(image, layout, frameData(at));
        const double ms = (device.seconds() - start) * 1000;
        std::lock_guard<std::mutex> l(mutex);
        frames[at].ready = true;
        s.upload.add(ms);
        changed.notify_all();
        return at;
    }

    bool Painter::sendSlice(int job, const PaintJob &p, const Layout &layout, int from, int to, uint8_t *out,
                            int slice, double &notice, uint64_t &ticks, std::string &error) {
        uint8_t *base = jobData(job), *arguments = base + COMMAND_BYTES, *label = arguments + ARGUMENT_BYTES;
        auto *stamps = reinterpret_cast<uint64_t *>(label + RESTORE_STAMPS_AT);
        auto *words = reinterpret_cast<uint32_t *>(base);
        pm4::Commands c;
        // The packet kinds, cache-drop masks and label of the GPU lab, which ran on the console. Unlike the lab this
        // sends no driver default state (it would change what the app's own drawing has set; only registers for compute
        // work are written), three dispatches (one per plane) before one partial flush, and another program in slices.
        // NG18-FIX4: the clock at its start and after its flush, as the restoration's slices (console-proven in NG18-FIX2).
        c.start(words, COMMAND_BYTES / 4, false);
        c.registers(pm4::RESOURCE_LIMITS, {0});
        c.registers(pm4::THREAD_MGMT_SE0, {0xffffffffu, 0xffffffffu});
        c.registers(pm4::TMPRING_SIZE, {0});
        c.registers(pm4::START_X, {0, 0, 0});
        c.drop(pm4::DROP_L1 | pm4::DROP_L2 | pm4::DROP_CONSTANTS);
        c.clock(address(label + RESTORE_STAMPS_AT));
        const gpukernels::Kernel &k = gpukernels::paint;
        for (int plane = 0; plane < 3; plane++) {
            const Plane &o = p.out.p[plane];
            // whole rows of blocks: nothing else needs it, but slices then do not share a block's work
            int first = 0, end = 0;
            enhance::sliceRows(o.height, SLICES, slice, plane ? 4 : 8, first, end);
            if (first >= end) {
                continue;
            }
            gpukernels::PaintArgs a;
            a.from = address(frameData(from)) + layout.at[plane];
            a.to = address(frameData(to)) + layout.at[plane];
            a.blocks = address(blockData(job));
            a.out = address(out) + layout.at[plane];
            a.pitch = layout.pitch[plane];
            a.width = (uint32_t) o.width;
            a.height = (uint32_t) o.height;
            a.outWords = (uint32_t) o.width / 4;
            a.blocksX = (uint32_t) p.cols;
            a.blocksY = (uint32_t) p.rows;
            a.shift = plane ? 1 : 0;
            a.phase = (uint32_t) p.phase;
            a.farWeight = (uint32_t) p.farWeight;
            a.toWeight = (uint32_t) p.toWeight;
            a.flags = (p.nearIsFrom ? 1u : 0u) | (p.overlap ? 2u : 0u) | (p.broadcast ? 4u : 0u);
            a.firstRow = (uint32_t) first;
            uint8_t *slot = arguments + (size_t) plane * ARGUMENT_SLOT;
            static_assert(sizeof(a) <= ARGUMENT_SLOT);
            if (k.argumentBytes > ARGUMENT_SLOT || k.userRegisters > 16 || k.argumentRegister + 2 > k.userRegisters) {
                error = "the program's description is wrong";
                return false;
            }
            memset(slot, 0, ARGUMENT_SLOT);   // the hidden arguments behind its own are zero
            memcpy(slot, &a, sizeof(a));
            uint32_t user[16] = {};
            user[k.argumentRegister] = (uint32_t) address(slot);
            user[k.argumentRegister + 1] = (uint32_t) (address(slot) >> 32);
            const uint64_t code = address(control.data) + k.start;
            c.registers(pm4::PGM_LO, {(uint32_t) (code >> 8), (uint32_t) (code >> 40)});
            c.registers(pm4::PGM_RSRC1, {k.rsrc1, k.rsrc2});
            c.registers(pm4::NUM_THREAD_X, {64, 1, 1});
            c.registers(pm4::USER_DATA_0, user, k.userRegisters);
            c.packet(pm4::DISPATCH_DIRECT, {(a.outWords + 63) / 64, (uint32_t) (end - first), 1, 1}, true);
        }
        // the planes do not depend on each other: one wait for all
        c.packet(pm4::EVENT_WRITE, {pm4::CS_PARTIAL_FLUSH});
        c.clock(address(label + RESTORE_STAMPS_AT + 8));
        c.drop(pm4::DROP_L1 | pm4::DROP_CONSTANTS);
        uint32_t wanted;
        {
            std::lock_guard<std::mutex> l(mutex);
            serial = serial == UINT32_MAX ? 1 : serial + 1;
            wanted = serial;
        }
        c.label(address(label), wanted);
        while (!c.overflow() && c.size() % 8 != 0) {
            c.put(0x80000000u);
        }
        const std::string wrong = c.overflow() ? "they do not fit" : pm4::checkOwn(words, c.size());
        if (!wrong.empty()) {
            error = "bad commands: " + wrong;
            return false;
        }
        auto *done = reinterpret_cast<uint32_t *>(label);
        __atomic_store_n(done, 0u, __ATOMIC_RELEASE);
        stamps[0] = stamps[1] = 0;
        device.fence();
        {
            std::lock_guard<std::mutex> l(sending);
            {
                std::lock_guard<std::mutex> m(mutex);
                if (device.stuck || s.state == PainterState::Broken) {
                    error = s.reason.empty() ? "earlier work did not end" : s.reason;   // the first reason stays (fail())
                    return false;
                }
            }
            const int rc = device.submit(words, (uint32_t) c.size() * 4);
            if (rc != 0) {
                error = diag::format("the driver refused a command (0x%08x)", (unsigned) rc);
                return false;
            }
        }
        const double start = device.seconds();
        double look = start;           // NG17-FIX1: the last look that saw it running
        for (int looks = 0; __atomic_load_n(done, __ATOMIC_ACQUIRE) != wanted; looks++) {
            look = device.seconds();
            if (looks >= TIMEOUT_LOOKS && look - start > TIMEOUT) {
                std::lock_guard<std::mutex> l(mutex);
                device.stuck = hung = true;
                error = "work did not end in time";
                return false;
            }
            device.sleep(200);
        }
        const double seen = device.seconds();
        notice += std::max(0.0, seen - look);
        device.fence();
        const uint64_t t0 = __atomic_load_n(&stamps[0], __ATOMIC_ACQUIRE), t1 = __atomic_load_n(&stamps[1], __ATOMIC_ACQUIRE);
        ticks = t0 != 0 && t1 > t0 && ticks != UINT64_MAX ? ticks + (t1 - t0) : UINT64_MAX;   // UINT64_MAX: not known
        if (t0 != 0 && t1 > t0) {      // NG18-FIX4: the clock's rate also from the drawing (the motion search may be off)
            std::lock_guard<std::mutex> l(mutex);
            learnClock(seen, t1);
        }
        if (p.waited) *p.waited += device.seconds() - start;   // submitted until done: the GPU's time, not this thread's
        return true;
    }

    Painter::Made Painter::paint(const PaintJob &job, const enhance::Stop *stop, int &token) {
        token = -1;
        auto stopped = [stop] { return stop != nullptr && stop->load(std::memory_order_relaxed); };
        const bool possible = drawable(job);
        int at = -1;
        bool check = false;
        const bool fix1Way = fix1Scheduling();
        {
            std::unique_lock<std::mutex> l(mutex);
            auto usable = [this] { return s.state == PainterState::Checking || s.state == PainterState::Working; };
            if (!usable()) {
                return Made::No;
            }
            if (!possible) {
                s.unsupported++;
                return Made::No;
            }
            auto firstFree = [this] {
                for (int i = 0; i < JOBS; i++) {
                    if (!used[i]) return i;
                }
                return -1;
            };
            // NG17's limit: a free place, and no more work before it than LONGEST_WAIT (the first always may go).
            // More pictures at once would not end sooner (the graphics processor runs one after the other), each
            // would only take longer, and TOO_SLOW judges a picture's own time.
            // NG18-FIX2: a restoration's place is not drawing work before it (its turn is its own)
            // NG18-FIX4: the estimate on the graphics processor's own clock, a place left for the restoration (painter.h)
            auto admitted = [&] { return drawingAdmitted(); };
            if (fix1Way) {
                // NG17-FIX1: in turn, until NG17's limit lets it go (see painter.h)
                double queued = 0;
                const bool turn = (admitted() && drawWaiting.empty())
                                  || waitTurn(l, drawWaiting, stop, usable, admitted, queued);
                if (queued > 0) {
                    s.queued.add(queued * 1000);
                    if (turn && job.waited) *job.waited += queued;   // this thread only waited
                }
                if (!turn) {
                    s.stopped += stopped();
                    return Made::No;   // a seek or the end, or it stopped drawing meanwhile: the processor then
                }
                at = firstFree();
            } else {
                // NG17: the processor draws it when the place, or the time the others take first, is not there
                const int busy = drawingBusy();
                for (int i = 0; i < JOBS; i++) {
                    at = at < 0 && !used[i] ? i : at;
                }
                if (at < 0 || busy * average > LONGEST_WAIT) {
                    s.busy++;
                    return Made::No;
                }
            }
            used[at] = true;
            running++;
            check = s.state == PainterState::Checking || made % RECHECK == 0;
            made++;   // NG25: counted when it starts (painter.h)
        }
        Hold hold(*this, at);
        const double start = device.seconds();
        const Layout layout = Layout::of(job.out.width(), job.out.height());
        hold.frame[0] = takeFrame(job.from, layout);
        hold.frame[1] = hold.frame[0] < 0 ? -1 : takeFrame(job.to, layout);
        if (hold.frame[1] < 0) {
            std::lock_guard<std::mutex> l(mutex);
            s.busy++;
            return Made::No;
        }
        auto *blocks = reinterpret_cast<uint32_t *>(blockData(at));
        const size_t count = (size_t) job.cols * (size_t) job.rows;
        for (size_t i = 0; i < count; i++) {
            const enhance::Vector v = job.vectors[i];
            blocks[2 * i] = (uint32_t) (uint16_t) v.x | (uint32_t) (uint16_t) v.y << 16;
            blocks[2 * i + 1] = job.trust[i] | (job.stationary[i] ? 256u : 0u);
        }
        // NG11: a frame of the pool is drawn into where it is, except a picture that is compared (the processor draws
        // that one into the frame). If the GPU stops early, the processor draws the whole picture there itself.
        const int outSlot = !check && pool != nullptr ? pool->find(job.out) : -1;
        uint8_t *const out = outSlot >= 0 ? pool->data(outSlot) : outData(at);
        std::string error;
        const double sent = device.seconds();
        double notice = 0;
        uint64_t ticks = 0;            // NG18-FIX4: the graphics processor's clock for all slices
        {
            const threads::Prompt prompt(fix1Way);   // NG17-FIX1: only sends and waits here
            for (int slice = 0; slice < SLICES; slice++) {
                if (stopped()) {      // between two slices nothing of this picture runs
                    std::lock_guard<std::mutex> l(mutex);
                    s.stopped++;
                    return Made::No;
                }
                if (!sendSlice(at, job, layout, hold.frame[0], hold.frame[1], out, slice, notice, ticks, error)) {
                    if (outSlot >= 0 && device.stuck) {
                        pool->quarantine(outSlot);   // the GPU may still write it, after the frame was given back
                    }
                    fail(PainterState::Broken, error);
                    return Made::No;
                }
            }
        }
        const double ended = device.seconds();
        hold.releaseFrames();          // the sources are not needed any more, the result is
        double others = 0;             // NG18-FIX4: seconds of others' work its slices were queued behind
        {
            std::lock_guard<std::mutex> l(mutex);
            s.work.add((ended - sent) * 1000);
            s.notice.add(notice * 1000);
            average += ((ended - sent) - average) / 8;
            if (hz > 0 && ticks != UINT64_MAX && ticks > 0) {
                const double own = (double) ticks / hz;
                s.gpu.add(own * 1000);
                gpuAverage = gpuAverage > 0 ? gpuAverage + (own - gpuAverage) / 8 : own;
                others = std::max(0.0, (ended - sent) - notice - own);
            }
            if (check) {
                token = at;
                hold.keepJob = true;
                return Made::Check;
            }
        }
        if (outSlot < 0) {
            for (int i = 0; i < 3; i++) {
                const Plane &p = job.out.p[i];
                for (int y = 0; y < p.height; y++) {
                    memcpy(p.row(y), outData(at) + layout.at[i] + (size_t) y * layout.pitch[i], (size_t) p.width);
                }
            }
        }
        const double finished = device.seconds();
        bool slow = false;
        double mean = 0;
        {
            std::lock_guard<std::mutex> l(mutex);
            if (s.state == PainterState::Broken) {
                return Made::No;       // another picture was wrong meanwhile: this one is not shown either
            }
            s.drawn++;
            if (outSlot >= 0) {
                s.direct++;
            } else {
                s.download.add((finished - ended) * 1000);
            }
            s.whole.add((finished - start) * 1000);
            // NG18-FIX4: its own time (TOO_SLOW judges the picture, not the work queued before it)
            wholeAverage += (finished - start - others - wholeAverage) / std::min(++wholeCount, 32);
            mean = wholeAverage;
            slow = wholeCount >= 32 && mean > TOO_SLOW;
        }
        if (slow) {
            fail(PainterState::Slow, diag::format("a picture takes %.1f ms", mean * 1000));
        }
        return Made::Yes;
    }

    void Painter::checked(const PaintJob &job, int token, bool complete) {
        if (token < 0 || token >= JOBS) {
            return;
        }
        Hold hold(*this, token);       // paint() kept the place
        std::string wrong;
        if (complete) {
            const Layout layout = Layout::of(job.out.width(), job.out.height());
            for (int i = 0; i < 3 && wrong.empty(); i++) {
                const Plane &p = job.out.p[i];
                for (int y = 0; y < p.height && wrong.empty(); y++) {
                    const uint8_t *got = outData(token) + layout.at[i] + (size_t) y * layout.pitch[i];
                    if (memcmp(p.row(y), got, (size_t) p.width) != 0) {
                        int x = 0;
                        while (p.row(y)[x] == got[x]) {
                            x++;
                        }
                        wrong = diag::format("a wrong pixel: plane %d, %d x %d is %d, not %d", i, x, y, got[x], p.row(y)[x]);
                    }
                }
            }
        }
        if (!wrong.empty()) {
            fail(PainterState::Broken, wrong);
        } else if (complete) {
            std::lock_guard<std::mutex> l(mutex);
            s.compared++;
            if (s.state == PainterState::Checking && s.compared >= (uint64_t) CHECKS) {
                s.state = PainterState::Working;
                LOG_I("gpu", "drawing: %d pictures equal the processor's, work ms p50 %.2f p95 %.2f: used from now on",
                      CHECKS, s.work.percentile(0.5), s.work.percentile(0.95));
            }
        }
    }
}
