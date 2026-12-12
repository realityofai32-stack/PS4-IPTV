// NG18 Picture Restoration on the graphics processor (painter.h): restore.cl's programs on one source picture, in turn
// with the drawing. The result is the processor's twin's (restoration.cpp) byte for byte: sample rows of the first
// pictures, and of one in every RESTORE_RECHECK, are compared before it is shown.
//
// NG18-FIX1: one submission a picture (NG18: two, each waited for: about a millisecond of the graphics processor's round
// trip each on the console). In it: the fine stage (brightness and both colour planes, independent of each other), then,
// each after the one before has ended, the cells, the colour corrections and their application in place. A picture that
// is compared is sent in two parts, so the fine stage's colour rows can be compared before the coarse stage changes
// them; every stage is compared with the twin given the graphics processor's own input to it.
//
// NG18-FIX2 (painter.h): its own turn for a place, and slices again: the fine stage in RESTORE_SLICES submissions of
// rows, the coarse stage in one more (cells, corrections, both colour planes' application in one dispatch). The bytes
// are NG18-FIX1's.
#include <algorithm>
#include <cstring>

#include "../../platform/log.h"
#include "../../platform/thread_tuning.h"
#include "painter.h"
#include "restore_kernel.h"

namespace gpu {

    using enhance::Image;
    using enhance::Plane;

    namespace {
        uint64_t address(const uint8_t *p) { return (uint64_t) (uintptr_t) p; }

        // rows compared with the processor's twin: the edges (where reads are clamped) and three inside, one of them off
        // the 8-row grid of the cells
        void sampleRows(int height, int rows[5]) {
            // NG18-FIX2: the first row of each slice of the fine stage too (height / 2, and its colour row height / 4)
            static_assert(Painter::RESTORE_SLICES == 2, "a row of each slice's start is compared");
            rows[0] = 0;
            rows[1] = height / 3;
            rows[2] = height / 2;
            rows[3] = (2 * height) / 3 + 3;
            rows[4] = height - 1;
        }

        // where the coarse stage's grids lie in a job's block memory
        struct Grids {
            uint32_t *cells, *colours, *corr;
            int CW, CH;

            Grids(uint8_t *base, int W, int H) : CW(restoration::cellsX(W)), CH(restoration::cellsY(H)) {
                cells = reinterpret_cast<uint32_t *>(base);
                colours = cells + (size_t) CW * CH;
                corr = colours + (size_t) CW * CH;
            }
        };
    }

    size_t Painter::restoreGridBytes() {
        return (size_t) restoration::cellsX(enhance::MAX_WIDTH) * restoration::cellsY(enhance::MAX_HEIGHT) * 3
               * sizeof(uint32_t);
    }

    const char *restoreStateName(RestoreState s) {
        switch (s) {
            case RestoreState::Off: return "off";
            case RestoreState::Checking: return "checking";
            case RestoreState::Working: return "working";
            case RestoreState::Broken: return "broken";
        }
        return "?";
    }

    RestoreStats Painter::restoreStats() const {
        std::lock_guard<std::mutex> l(mutex);
        return rs;
    }

    bool Painter::usable() const {
        std::lock_guard<std::mutex> l(mutex);
        return (rs.state == RestoreState::Checking || rs.state == RestoreState::Working) && !device.stuck;
    }

    void Painter::restoreFail(const std::string &reason) {
        std::lock_guard<std::mutex> l(mutex);
        if (rs.state == RestoreState::Broken) {
            return;
        }
        rs.state = RestoreState::Broken;
        rs.reason = reason;
        changed.notify_all();
        LOG_W("gpu", "restoration is off: %s", reason.c_str());
    }

    bool Painter::sendRestore(int job, const enhance::RestoreJob &r, const Layout &layout, int from, uint8_t *out,
                              unsigned stages, int slice, uint64_t &ticks, double &notice, std::string &error) {
        uint8_t *base = jobData(job), *arguments = base + COMMAND_BYTES, *label = arguments + ARGUMENT_BYTES;
        auto *words = reinterpret_cast<uint32_t *>(base);
        auto *stamps = reinterpret_cast<uint64_t *>(label + RESTORE_STAMPS_AT);
        const int W = r.from.width(), H = r.from.height();
        const restoration::Strength &st = r.strength;
        const Grids g(blockData(job), W, H);
        pm4::Commands c;
        // as the drawing's slices (painter.cpp sendSlice): only compute registers, dispatches, partial flushes
        c.start(words, COMMAND_BYTES / 4, false);
        c.registers(pm4::RESOURCE_LIMITS, {0});
        c.registers(pm4::THREAD_MGMT_SE0, {0xffffffffu, 0xffffffffu});
        c.registers(pm4::TMPRING_SIZE, {0});
        c.registers(pm4::START_X, {0, 0, 0});
        c.drop(pm4::DROP_L1 | pm4::DROP_L2 | pm4::DROP_CONSTANTS);
        c.clock(address(label + RESTORE_STAMPS_AT));
        int slots = 0;
        auto dispatch = [&](const gpurestore::Kernel &k, const void *args, size_t bytes, uint32_t groupsX,
                            uint32_t groupsY) {
            if (slots >= RESTORE_ARGUMENT_SLOTS || bytes > ARGUMENT_SLOT || k.argumentBytes > ARGUMENT_SLOT
                || k.userRegisters > 16 || k.argumentRegister + 2 > k.userRegisters) {
                error = "the restoration program's description is wrong";
                return false;
            }
            uint8_t *slot = arguments + (size_t) slots++ * ARGUMENT_SLOT;
            memset(slot, 0, ARGUMENT_SLOT);   // the hidden arguments behind its own are zero
            memcpy(slot, args, bytes);
            uint32_t user[16] = {};
            user[k.argumentRegister] = (uint32_t) address(slot);
            user[k.argumentRegister + 1] = (uint32_t) (address(slot) >> 32);
            const uint64_t code = address(control.data) + RESTORE_CODE_AT + k.start;
            c.registers(pm4::PGM_LO, {(uint32_t) (code >> 8), (uint32_t) (code >> 40)});
            c.registers(pm4::PGM_RSRC1, {k.rsrc1, k.rsrc2});
            c.registers(pm4::NUM_THREAD_X, {64, 1, 1});
            c.registers(pm4::USER_DATA_0, user, k.userRegisters);
            c.packet(pm4::DISPATCH_DIRECT, {groupsX, groupsY, 1, 1}, true);
            return true;
        };
        auto after = [&c] {   // what follows reads what came before
            c.packet(pm4::EVENT_WRITE, {pm4::CS_PARTIAL_FLUSH});
            c.drop(pm4::DROP_L1 | pm4::DROP_CONSTANTS);
        };
        const uint64_t source = address(frameData(from)), result = address(out);
        const uint32_t cellGroups = ((uint32_t) g.CW + 63) / 64;
        bool ok = true;
        if (stages & RESTORE_FINE) {
            for (int plane = 0; plane < 3 && ok; plane++) {
                const int w = plane ? W / 2 : W, h = plane ? H / 2 : H;
                int first = 0, end = 0;
                enhance::sliceRows(h, RESTORE_SLICES, slice, 1, first, end);
                if (end <= first) {
                    continue;
                }
                if (plane == 0) {
                    gpurestore::RestoreLumaArgs a;
                    a.src = source + layout.at[0];
                    a.out = result + layout.at[0];
                    a.pitch = layout.pitch[0];
                    a.width = (uint32_t) w;
                    a.height = (uint32_t) h;
                    a.outWords = (uint32_t) w / 4;
                    a.firstRow = (uint32_t) first;
                    a.threshold = st.threshold;
                    a.gate = st.gate;
                    a.radius = st.radius;
                    a.block = st.block;
                    a.side = st.side;
                    a.texture = st.texture;
                    ok = dispatch(gpurestore::restoreLuma, &a, sizeof a, ((uint32_t) w / 4 + 63) / 64,
                                  (uint32_t) (end - first));
                } else {
                    gpurestore::RestoreChromaArgs a;
                    a.src = source + layout.at[plane];
                    a.guide = source + layout.at[0];
                    a.out = result + layout.at[plane];
                    a.pitch = layout.pitch[plane];
                    a.guidePitch = layout.pitch[0];
                    a.width = (uint32_t) w;
                    a.height = (uint32_t) h;
                    a.outWords = (uint32_t) w / 4;
                    a.firstRow = (uint32_t) first;
                    a.threshold = st.colourThreshold;
                    a.guideThreshold = st.guide;
                    a.radius = st.colourRadius();
                    a.texture = st.colourTexture;
                    ok = dispatch(gpurestore::restoreChroma, &a, sizeof a, ((uint32_t) w / 4 + 63) / 64,
                                  (uint32_t) (end - first));
                }
            }
        }
        if (ok && (stages & RESTORE_GRIDS)) {
            if (stages & RESTORE_FINE) {
                after();
            }
            gpurestore::RestoreCellsArgs a;
            a.y = result + layout.at[0];
            a.u = result + layout.at[1];
            a.v = result + layout.at[2];
            a.cells = address(reinterpret_cast<uint8_t *>(g.cells));
            a.colours = address(reinterpret_cast<uint8_t *>(g.colours));
            a.pitch = layout.pitch[0];
            a.colourPitch = layout.pitch[1];
            a.width = (uint32_t) W;
            a.height = (uint32_t) H;
            a.cellsX = (uint32_t) g.CW;
            a.cellsY = (uint32_t) g.CH;
            ok = dispatch(gpurestore::restoreCells, &a, sizeof a, cellGroups, (uint32_t) g.CH);
            if (ok) {
                after();
                gpurestore::RestoreCoarseArgs b;
                b.cells = a.cells;
                b.colours = a.colours;
                b.corr = address(reinterpret_cast<uint8_t *>(g.corr));
                b.cellsX = a.cellsX;
                b.cellsY = a.cellsY;
                b.threshold = st.coarseColour;
                b.guide = st.coarseGuide;
                b.activity = st.activity;
                b.colourActivity = st.colourActivity;
                b.far = st.far;
                b.limit = st.limit;
                ok = dispatch(gpurestore::restoreCoarse, &b, sizeof b, cellGroups, (uint32_t) g.CH);
            }
        }
        if (ok && (stages & RESTORE_APPLY)) {
            if (stages & (RESTORE_FINE | RESTORE_GRIDS)) {
                after();
            }
            gpurestore::RestoreApplyArgs a;   // NG18-FIX2: both colour planes (the same pitch) in one dispatch
            a.u = result + layout.at[1];
            a.v = result + layout.at[2];
            a.cells = address(reinterpret_cast<uint8_t *>(g.cells));
            a.colours = address(reinterpret_cast<uint8_t *>(g.colours));
            a.corr = address(reinterpret_cast<uint8_t *>(g.corr));
            a.pitch = layout.pitch[1];
            a.height = (uint32_t) H / 2;
            a.outWords = (uint32_t) W / 8;
            a.cellsX = (uint32_t) g.CW;
            a.cellsY = (uint32_t) g.CH;
            a.activity = st.activity;
            a.colourActivity = st.colourActivity;
            if (layout.pitch[1] != layout.pitch[2]) {
                error = "the colour planes' rows differ";
                return false;
            }
            ok = dispatch(gpurestore::restoreApply, &a, sizeof a, ((uint32_t) W / 8 + 63) / 64, (uint32_t) H / 2);
        }
        if (!ok) {
            return false;
        }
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
                if (device.stuck || rs.state == RestoreState::Broken) {
                    error = rs.reason.empty() ? "earlier work did not end" : rs.reason;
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
        double look = start;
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
        notice += std::max(0.0, device.seconds() - look);
        device.fence();
        // the graphics processor's own time for it (both stamps written: a clock that counts on)
        const uint64_t t0 = __atomic_load_n(&stamps[0], __ATOMIC_ACQUIRE), t1 = __atomic_load_n(&stamps[1], __ATOMIC_ACQUIRE);
        if (t0 != 0 && t1 > t0) {
            ticks += t1 - t0;
        }
        if (r.waited) *r.waited += device.seconds() - start;
        return true;
    }

    bool Painter::restore(const enhance::RestoreJob &r, const enhance::Stop *stop) {
        auto stopped = [stop] { return stop != nullptr && stop->load(std::memory_order_relaxed); };
        const int W = r.from.width(), H = r.from.height();
        int at = -1;
        bool check = false;
        const double start = device.seconds();
        {
            std::unique_lock<std::mutex> l(mutex);
            auto restoring = [this] {
                return (rs.state == RestoreState::Checking || rs.state == RestoreState::Working)
                       && (s.state == PainterState::Checking || s.state == PainterState::Working
                           || s.state == PainterState::Slow);
            };
            if (!restoring()) {
                return false;
            }
            if (!frameable(r.from, W, H) || !frameable(r.out, W, H) || r.from.key == 0 || !r.strength.any()
                || W % 8 != 0) {   // whole words of colour pixels, whole cells
                rs.unsupported++;
                return false;
            }
            auto firstFree = [this] {
                for (int i = 0; i < JOBS; i++) {
                    if (!used[i]) return i;
                }
                return -1;
            };
            // NG18-FIX2: its own turn (painter.h): any free place. Only the feeder restores, one picture at a time, and
            // every pair waits for its sources: NG17's estimate of the drawing's work before it is not its limit.
            auto placeFree = [&] { return firstFree() >= 0; };
            double queued = 0;
            const bool turn = (placeFree() && restoreWaiting.empty())
                              || waitTurn(l, restoreWaiting, stop, restoring, placeFree, queued);
            if (queued > 0) {
                rs.queued.add(queued * 1000);
                if (turn && r.waited) *r.waited += queued;
            }
            if (!turn) {
                rs.stopped += stopped();
                return false;
            }
            at = firstFree();
            used[at] = true;
            restorePlace[at] = true;
            restoredAt = device.seconds();   // NG18-FIX4: the drawing leaves it a place meanwhile (painter.h)
            running++;
            check = rs.state == RestoreState::Checking || restoreMade % RESTORE_RECHECK == 0;
            restoreMade++;   // NG25: counted when it starts (painter.h)
        }
        Hold hold(*this, at);
        const Layout layout = Layout::of(W, H);
        hold.frame[0] = takeFrame(r.from, layout);
        if (hold.frame[0] < 0) {
            // all frames in use by pictures being drawn: wait a little for one, as a picture would for its place
            for (int tries = 0; tries < 50 && hold.frame[0] < 0 && !stopped(); tries++) {
                device.sleep(1000);
                hold.frame[0] = takeFrame(r.from, layout);
            }
            if (hold.frame[0] < 0) {
                std::lock_guard<std::mutex> l(mutex);
                rs.stopped++;
                return false;
            }
        }
        const bool inPlace = hold.frame[0] >= FRAMES;
        const int outSlot = pool != nullptr ? pool->find(r.out) : -1;
        uint8_t *const out = outSlot >= 0 ? pool->data(outSlot) : outData(at);
        const bool coarse = r.strength.coarseOn();
        std::string error, wrong;
        const double sent = device.seconds();
        double notice = 0;
        uint64_t fineTicks = 0, coarseTicks = 0;
        // the result's rows where the graphics processor wrote them
        auto row = [&](int c, int y) { return out + layout.at[c] + (size_t) y * layout.pitch[c]; };
        auto firstDifference = [](const uint8_t *a, const uint8_t *b, int n) {
            int x = 0;
            while (x < n && a[x] == b[x]) x++;
            return x;
        };
        int rows[5];
        sampleRows(H, rows);
        std::vector<uint8_t> line((size_t) W), fine;
        auto send = [&](unsigned stages, int slice) {
            if (stopped()) {
                std::lock_guard<std::mutex> l(mutex);
                rs.stopped++;
                return false;
            }
            if (!sendRestore(at, r, layout, hold.frame[0], out, stages, slice, stages & RESTORE_FINE ? fineTicks : coarseTicks,
                             notice, error)) {
                if (outSlot >= 0 && device.stuck) {
                    pool->quarantine(outSlot);
                }
                if (device.stuck) {
                    fail(PainterState::Broken, error);   // nothing more is sent to this graphics processor
                }
                restoreFail(error);
                return false;
            }
            return true;
        };
        {
            const threads::Prompt prompt(true);
            // NG18-FIX2: the fine stage's slices, then the coarse stage (a compared picture: its application later)
            for (int slice = 0; slice < RESTORE_SLICES; slice++) {
                if (!send(RESTORE_FINE, slice)) {
                    return false;
                }
            }
            if (coarse && !send(check ? RESTORE_GRIDS : RESTORE_GRIDS | RESTORE_APPLY, 0)) {
                return false;
            }
            if (check) {
                // the fine stage: sample rows against the processor's twin, from the same source pixels (r.from: the
                // processor's view of them). Brightness is final here; colour is before the coarse stage.
                for (int k = 0; k < 5 && wrong.empty(); k++) {
                    restoration::lumaRows(r.from.p[0].data, r.from.p[0].stride, W, H, line.data(), 0, r.strength,
                                          rows[k], rows[k] + 1);
                    const int x = firstDifference(line.data(), row(0, rows[k]), W);
                    if (x < W) {
                        wrong = diag::format("a wrong pixel: plane 0, %d x %d is %d, not %d", x, rows[k],
                                             row(0, rows[k])[x], line[x]);
                    }
                    for (int c = 1; c < 3 && wrong.empty(); c++) {
                        const int y = rows[k] / 2;
                        restoration::chromaRows(r.from.p[c].data, r.from.p[c].stride, W / 2, H / 2, r.from.p[0].data,
                                                r.from.p[0].stride, line.data(), 0, r.strength, y, y + 1);
                        const int xc = firstDifference(line.data(), row(c, y), W / 2);
                        if (xc < W / 2) {
                            wrong = diag::format("a wrong pixel: plane %d, %d x %d is %d, not %d", c, xc, y,
                                                 row(c, y)[xc], line[xc]);
                        }
                    }
                }
                if (coarse && wrong.empty()) {
                    // the cells of the sample rows from the graphics processor's fine result, and their corrections
                    // from its cells
                    const Grids g(blockData(at), W, H);
                    const restoration::Plane planes[3] = {{out + layout.at[0], (int) layout.pitch[0]},
                                                          {out + layout.at[1], (int) layout.pitch[1]},
                                                          {out + layout.at[2], (int) layout.pitch[2]}};
                    std::vector<uint32_t> cells((size_t) g.CW * g.CH), colours(cells.size()), corr(cells.size());
                    for (int k = 0; k < 5 && wrong.empty(); k++) {
                        const int cy = rows[k] / restoration::CELL;
                        restoration::cellRows(planes, W, H, cells.data(), colours.data(), cy, cy + 1);
                        const size_t at0 = (size_t) cy * g.CW;
                        for (int cx = 0; cx < g.CW && wrong.empty(); cx++) {
                            if (cells[at0 + cx] != g.cells[at0 + cx] || colours[at0 + cx] != g.colours[at0 + cx]) {
                                wrong = diag::format("a wrong cell: %d x %d", cx, cy);
                            }
                        }
                        restoration::coarseRows(g.cells, g.colours, W, H, r.strength, corr.data(), cy, cy + 1);
                        for (int cx = 0; cx < g.CW && wrong.empty(); cx++) {
                            if (corr[at0 + cx] != g.corr[at0 + cx]) {
                                wrong = diag::format("a wrong colour correction: cell %d x %d", cx, cy);
                            }
                        }
                    }
                    // the fine colour rows as they are now, for the twin of the correction's application
                    fine.resize((size_t) 10 * (W / 2));
                    for (int k = 0; k < 5; k++) {
                        for (int c = 1; c < 3; c++) {
                            memcpy(fine.data() + (size_t) (2 * k + c - 1) * (W / 2), row(c, rows[k] / 2), (size_t) W / 2);
                        }
                    }
                    if (wrong.empty() && !send(RESTORE_APPLY, 0)) {
                        return false;
                    }
                    for (int k = 0; k < 5 && wrong.empty(); k++) {
                        for (int c = 1; c < 3 && wrong.empty(); c++) {
                            const int y = rows[k] / 2;
                            uint8_t *mine = fine.data() + (size_t) (2 * k + c - 1) * (W / 2);
                            restoration::applyRows({mine, 0}, c, W, H, g.cells, g.colours, g.corr, r.strength, y, y + 1);
                            const int x = firstDifference(mine, row(c, y), W / 2);
                            if (x < W / 2) {
                                wrong = diag::format("a wrong pixel: plane %d, %d x %d is %d, not %d (colour blotches)",
                                                     c, x, y, row(c, y)[x], mine[x]);
                            }
                        }
                    }
                }
            }
        }
        if (!wrong.empty()) {
            restoreFail(wrong);
            return false;
        }
        const double ended = device.seconds();
        if (r.work) *r.work += ended - sent;
        if (outSlot < 0) {
            for (int i = 0; i < 3; i++) {
                const Plane &p = r.out.p[i];
                for (int y = 0; y < p.height; y++) {
                    memcpy(p.row(y), outData(at) + layout.at[i] + (size_t) y * layout.pitch[i], (size_t) p.width);
                }
            }
        }
        const double finished = device.seconds();
        std::lock_guard<std::mutex> l(mutex);
        if (rs.state == RestoreState::Broken) {
            return false;
        }
        rs.restored++;
        rs.inPlace += inPlace;
        rs.copied += !inPlace;
        rs.direct += outSlot >= 0;
        rs.work.add((ended - sent) * 1000);
        rs.whole.add((finished - start) * 1000);
        if (hz > 0 && fineTicks > 0 && !check) {   // the graphics processor's own ms (compared pictures: more parts)
            rs.gpu.add((double) (fineTicks + coarseTicks) * 1000 / hz);
            rs.gpuFine.add((double) fineTicks * 1000 / hz);
            if (coarseTicks > 0) {
                rs.gpuCoarse.add((double) coarseTicks * 1000 / hz);
            }
        }
        if (check) {
            rs.compared++;
            if (rs.state == RestoreState::Checking && rs.compared >= (uint64_t) RESTORE_CHECKS) {
                rs.state = RestoreState::Working;
                LOG_I("gpu", "restoration: %d pictures' sample rows equal the processor's, work ms p50 %.2f p95 %.2f: "
                             "checked once in %llu from now on", RESTORE_CHECKS, rs.work.percentile(0.5),
                      rs.work.percentile(0.95), (unsigned long long) RESTORE_RECHECK);
            }
        }
        (void) notice;
        return true;
    }
}
