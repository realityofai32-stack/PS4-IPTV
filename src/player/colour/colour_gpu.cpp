#include "colour_gpu.h"

#include <algorithm>
#include <cstring>

#include "../../platform/log.h"
#include "../gpu/pm4.h"
#include "colour_cpu.h"
#include "colour_kernel.h"

namespace colourgpu {

    namespace {
        // the graphics processor's own memory (commands, the program): written by the processor only
        constexpr size_t CONTROL_BYTES = 2u << 20, CODE_AT = 0, COMMANDS_AT = 64 * 1024, COMMAND_BYTES = 4 * 1024,
                         ARGUMENTS_AT = 72 * 1024, ARGUMENT_SLOT = 256, LABEL_AT = 76 * 1024, STAMPS_AT = LABEL_AT + 64;
        // memory both read quickly: the tables, the picture in, the picture out
        constexpr size_t TABLES_AT = 0, TABLE_BYTES = 128 * 1024, IN_AT = TABLES_AT + TABLE_BYTES,
                         IN_BYTES = (size_t) Converter::MAX_WIDTH * Converter::MAX_HEIGHT * 3,   // 16-bit 4:2:0
                         OUT_AT = IN_AT + IN_BYTES, OUT_BYTES = (size_t) Converter::MAX_WIDTH * Converter::MAX_HEIGHT * 3 / 2,
                         SHARED_BYTES = ((OUT_AT + OUT_BYTES) + (2u << 20) - 1) / (2u << 20) * (2u << 20);
        // NG28: a fit picture's: the picture in as large as it is (at 256 bytes), the result after it
        size_t fitOutAt(size_t inBytes) { return IN_AT + (inBytes + 255) / 256 * 256; }
        size_t sharedFor(size_t outAt) { return (outAt + OUT_BYTES + (2u << 20) - 1) / (2u << 20) * (2u << 20); }
        constexpr double GPU_TICKS_PER_MS = 100000.0;   // the console's GPU clock: 99.75 MHz (NG18-FIX4 reports)

        static_assert(CL_FLOATS * sizeof(float) <= TABLE_BYTES, "the tables fit");
        static_assert(gpucolour::CODE_BYTES <= COMMANDS_AT, "the program fits");
        static_assert(IN_AT % 256 == 0 && OUT_AT % 256 == 0, "pictures at 256 bytes");

        uint64_t address(const void *p) { return (uint64_t) (uintptr_t) p; }

        double percentile(std::vector<double> v, double p) {
            if (v.empty()) {
                return 0;
            }
            std::sort(v.begin(), v.end());
            return v[std::min(v.size() - 1, (size_t) (p * (double) (v.size() - 1) + 0.5))];
        }
    }

    const char *stateName(State s) {
        switch (s) {
            case State::Closed: return "closed";
            case State::Checking: return "checking";
            case State::Working: return "working";
            case State::Slow: return "slow";
            case State::Broken: return "broken";
        }
        return "?";
    }

    Converter::~Converter() {
        unmapMemory();
    }

    bool Converter::fits(int w, int h, int depth, std::string &why) {
        if (w <= 0 || h <= 0 || w % 8 != 0 || h % 2 != 0) {
            why = "width not a multiple of 8 or odd height";
            return false;
        }
        if (w > MAX_WIDTH || h > MAX_HEIGHT) {
            why = "larger than 1920x1088";
            return false;
        }
        if (depth < 8 || depth > 16) {
            why = "unusual depth";
            return false;
        }
        return true;
    }

    bool Converter::fitSize(int w, int h, int &ow, int &oh, std::string &why) {
        if (w <= MAX_WIDTH && h <= MAX_HEIGHT) {
            why = "not larger than 1920x1088";
            return false;
        }
        ow = w / 16 * 8;
        oh = h / 4 * 2;
        if (ow < 8 || oh < 2) {
            why = "too narrow to halve";
            return false;
        }
        if (ow > MAX_WIDTH || oh > MAX_HEIGHT) {
            why = "larger than 3840x2176";
            return false;
        }
        return true;
    }

    bool Converter::broken() {
        return everBroken || device == nullptr || device->stuck;
    }

    void Converter::fail(State s, const std::string &why) {
        st = s;
        reason = why;
        if (s == State::Broken) {
            everBroken = true;
        }
        LOG_W("colour", "the graphics processor's colour conversion is %s: %s", s == State::Broken ? "off until V7 starts "
              "again" : "not used for this file", why.c_str());
        publish();
    }

    bool Converter::mapMemory(size_t sharedBytes, std::string &why) {
        if (control.data != nullptr && shared.data != nullptr && shared.bytes >= sharedBytes) {
            return true;
        }
        if (keepMemory) {
            why = "earlier work of the graphics processor did not end";
            return false;
        }
        unmapMemory();   // too small for this file's pictures (NG28: a 4K file after a 1080p one)
        if (control.data != nullptr || shared.data != nullptr) {
            why = "its memory could not be given back";
            return false;
        }
        std::string info;
        if (!device->open(info, why)) {
            return false;
        }
        gpu::Memory fast, both;
        if (!device->map(true, CONTROL_BYTES, fast, why)) {
            return false;
        }
        if (!device->map(false, sharedBytes, both, why)) {
            device->unmap(fast);
            return false;
        }
        control = fast;
        shared = both;
        memset(control.data, 0, COMMANDS_AT);
        memcpy(control.data + CODE_AT, gpucolour::CODE, gpucolour::CODE_BYTES);
        LOG_I("colour", "graphics processor: %.1f MB for pictures and tables, %.1f MB for its program and commands",
              (double) shared.bytes / 1048576, (double) control.bytes / 1048576);
        return true;
    }

    void Converter::unmapMemory() {
        if (keepMemory || device == nullptr) {
            return;
        }
        if (control.data != nullptr && device->unmap(control)) {
            control = gpu::Memory();
        }
        if (shared.data != nullptr && device->unmap(shared)) {
            shared = gpu::Memory();
        }
    }

    bool Converter::begin(const colourmap::Tables &t, int w, int h, std::string &why, bool halve) {
        std::lock_guard<std::mutex> l(mutex);
        if (device == nullptr) {
            why = "no graphics processor";
            return false;
        }
        if (everBroken || device->stuck) {
            why = reason.empty() ? "the graphics processor stopped working earlier" : reason;
            return false;
        }
        const int depth = (t.flags & CL_DEEP) ? 16 : 8;
        int ow = w, oh = h;
        if (halve ? !fitSize(w, h, ow, oh, why) : !fits(w, h, depth, why)) {
            return false;
        }
        if (t.data.size() != (size_t) CL_FLOATS || (!halve && (t.flags & CL_PLAIN))) {
            why = "tables of another layout";
            return false;
        }
        const int b = (t.flags & CL_DEEP) ? 2 : 1;
        const size_t at = halve ? fitOutAt((size_t) (2 * ow) * (2 * oh) * 3 / 2 * b) : OUT_AT;
        if (!mapMemory(halve ? sharedFor(at) : SHARED_BYTES, why)) {
            return false;
        }
        tables = t.data;
        flags = t.flags;
        width = ow;
        height = oh;
        fit = halve;
        srcWidth = halve ? 2 * ow : w;
        srcHeight = halve ? 2 * oh : h;
        outAt = at;
        bytes = b;
        memcpy(shared.data + TABLES_AT, tables.data(), tables.size() * sizeof(float));
        device->fence();
        st = State::Checking;
        reason.clear();
        pictures = checked = 0;
        overShare = 0;
        overWorst = 0;
        largest = 0;
        walls.clear();
        window.clear();
        copyIn = copyOut = waited = gpuMs = intervals = 0;
        intervalCount = 0;
        twin.assign((size_t) ow * oh * 3 / 2, 0);
        publish();
        return true;
    }

    void Converter::end() {
        std::lock_guard<std::mutex> l(mutex);
        if (st != State::Broken) {
            st = State::Closed;
        }
        unmapMemory();
        twin.clear();
        twin.shrink_to_fit();
        publish();
    }

    State Converter::state() {
        std::lock_guard<std::mutex> l(published);
        return snapshot.state;
    }

    Stats Converter::stats() {
        std::lock_guard<std::mutex> l(published);
        return snapshot;
    }

    void Converter::publish() {
        Stats s;
        s.state = st;
        s.reason = reason;
        s.pictures = pictures;
        s.checked = checked;
        s.largestDifference = largest;
        if (!walls.empty()) {
            double sum = 0;
            for (double v: walls) sum += v;
            s.wallMeanMs = sum / (double) walls.size();
            s.wallP95Ms = percentile(walls, 0.95);
            s.wallWorstMs = *std::max_element(walls.begin(), walls.end());
            s.copyInMs = copyIn / (double) walls.size();
            s.copyOutMs = copyOut / (double) walls.size();
            s.waitMs = waited / (double) walls.size();
            s.gpuMeanMs = gpuMs / (double) walls.size();
        }
        s.intervalMs = intervalCount > 0 ? intervals / (double) intervalCount * 1000 : 0;
        s.overShare = overShare;
        s.overWorstMs = overWorst;
        std::lock_guard<std::mutex> l(published);
        snapshot = s;
    }

    bool Converter::send(uint64_t &ticks, std::string &error) {
        auto *words = reinterpret_cast<uint32_t *>(control.data + COMMANDS_AT);
        uint8_t *args = control.data + ARGUMENTS_AT, *label = control.data + LABEL_AT;
        auto *stamps = reinterpret_cast<uint64_t *>(control.data + STAMPS_AT);
        const gpucolour::Kernel &k = fit ? gpucolour::colourFit : gpucolour::colourConvert;
        if (k.argumentBytes > ARGUMENT_SLOT || k.userRegisters > 16 || k.argumentRegister + 2 > k.userRegisters) {
            error = "the colour program's description is wrong";
            return false;
        }
        // NG28: colourFit takes colourConvert's arguments (the output's width; the source's pitches)
        static_assert(sizeof(gpucolour::ColourFitArgs) == sizeof(gpucolour::ColourConvertArgs)
                      && __builtin_offsetof(gpucolour::ColourFitArgs, flags)
                         == __builtin_offsetof(gpucolour::ColourConvertArgs, flags), "the same arguments");
        gpucolour::ColourConvertArgs a;
        const uint8_t *in = shared.data + IN_AT, *out = shared.data + outAt;
        a.src = address(in);
        a.dst = address(out);
        a.tables = address(shared.data + TABLES_AT);
        a.pitchY = (uint32_t) (srcWidth * bytes);
        a.pitchC = (uint32_t) (srcWidth / 2 * bytes);
        a.offU = a.pitchY * (uint32_t) srcHeight;
        a.offV = a.offU + a.pitchC * (uint32_t) (srcHeight / 2);
        a.dpitchY = (uint32_t) width;
        a.dpitchC = (uint32_t) width / 2;
        a.doffU = a.dpitchY * (uint32_t) height;
        a.doffV = a.doffU + a.dpitchC * (uint32_t) (height / 2);
        a.width = (uint32_t) width;
        a.flags = flags;
        memset(args, 0, ARGUMENT_SLOT);   // the hidden arguments behind its own are zero
        memcpy(args, &a, sizeof(a));

        pm4::Commands c;
        // as the restoration's (gpu/painter_restore.cpp): only compute registers, one dispatch, a partial flush
        c.start(words, COMMAND_BYTES / 4, false);
        c.registers(pm4::RESOURCE_LIMITS, {0});
        c.registers(pm4::THREAD_MGMT_SE0, {0xffffffffu, 0xffffffffu});
        c.registers(pm4::TMPRING_SIZE, {0});
        c.registers(pm4::START_X, {0, 0, 0});
        c.drop(pm4::DROP_L1 | pm4::DROP_L2 | pm4::DROP_CONSTANTS);
        c.clock(address(stamps));
        uint32_t user[16] = {};
        user[k.argumentRegister] = (uint32_t) address(args);
        user[k.argumentRegister + 1] = (uint32_t) (address(args) >> 32);
        const uint64_t code = address(control.data + CODE_AT) + k.start;
        c.registers(pm4::PGM_LO, {(uint32_t) (code >> 8), (uint32_t) (code >> 40)});
        c.registers(pm4::PGM_RSRC1, {k.rsrc1, k.rsrc2});
        c.registers(pm4::NUM_THREAD_X, {64, 1, 1});
        c.registers(pm4::USER_DATA_0, user, k.userRegisters);
        // an item converts 8 x 2 pixels (of the output): groups of 64 items along a row of blocks
        const uint32_t groupsX = ((uint32_t) width / 8 + 63) / 64;
        c.packet(pm4::DISPATCH_DIRECT, {groupsX, (uint32_t) height / 2, 1, 1}, true);
        c.packet(pm4::EVENT_WRITE, {pm4::CS_PARTIAL_FLUSH});
        c.clock(address(stamps + 1));
        c.drop(pm4::DROP_L1 | pm4::DROP_CONSTANTS);
        serial = serial == UINT32_MAX ? 1 : serial + 1;
        const uint32_t wanted = serial;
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
        device->fence();
        if (device->stuck) {
            error = "earlier work of the graphics processor did not end";
            return false;
        }
        const int rc = device->submit(words, (uint32_t) c.size() * 4);
        if (rc != 0) {
            error = diag::format("the driver refused a command (0x%08x)", (unsigned) rc);
            return false;
        }
        const double start = device->seconds();
        for (int looks = 0; __atomic_load_n(done, __ATOMIC_ACQUIRE) != wanted; looks++) {
            const double look = device->seconds();
            if (looks >= TIMEOUT_LOOKS && look - start > TIMEOUT) {
                device->stuck = true;
                keepMemory = true;   // the graphics processor may still write there
                error = "work did not end in time";
                return false;
            }
            device->sleep(200);
        }
        device->fence();
        const uint64_t t0 = __atomic_load_n(&stamps[0], __ATOMIC_ACQUIRE), t1 = __atomic_load_n(&stamps[1], __ATOMIC_ACQUIRE);
        ticks = t0 != 0 && t1 > t0 ? t1 - t0 : 0;
        return true;
    }

    // some rows of the picture just converted, again on the processor
    bool Converter::check(std::string &error) {
        colourmap::Planes src, dst;
        src.base = shared.data + IN_AT;
        src.pitchY = (uint32_t) (srcWidth * bytes);
        src.pitchC = (uint32_t) (srcWidth / 2 * bytes);
        src.offU = src.pitchY * (uint32_t) srcHeight;
        src.offV = src.offU + src.pitchC * (uint32_t) (srcHeight / 2);
        dst.base = twin.data();
        dst.pitchY = (uint32_t) width;
        dst.pitchC = (uint32_t) width / 2;
        dst.offU = dst.pitchY * (uint32_t) height;
        dst.offV = dst.offU + dst.pitchC * (uint32_t) (height / 2);
        const uint8_t *gpuOut = shared.data + outAt;
        const int chromaRows = height / 2;
        for (int k = 0; k < CHECK_ROWS; k++) {
            // spread over the picture, a different row each time
            const int cy = (int) (((long) (2 * k + 1) * chromaRows / (2 * CHECK_ROWS) + checked) % chromaRows);
            if (fit) {
                colourmap::fitRows(tables.data(), flags, src, dst, (uint32_t) width, (uint32_t) cy, (uint32_t) cy + 1);
            } else {
                colourmap::convertRows(tables.data(), flags, src, dst, (uint32_t) width, (uint32_t) cy,
                                       (uint32_t) cy + 1);
            }
            struct Row { size_t at, n; };
            const Row rows[4] = {{(size_t) (2 * cy) * dst.pitchY, (size_t) width},
                                 {(size_t) (2 * cy + 1) * dst.pitchY, (size_t) width},
                                 {dst.offU + (size_t) cy * dst.pitchC, (size_t) width / 2},
                                 {dst.offV + (size_t) cy * dst.pitchC, (size_t) width / 2}};
            for (const Row &r: rows) {
                for (size_t i = 0; i < r.n; i++) {
                    const int d = std::abs((int) gpuOut[r.at + i] - (int) twin[r.at + i]);
                    largest = std::max(largest, d);
                    if (d > MAX_DIFFERENCE) {
                        error = diag::format("a wrong pixel at byte %zu: %d, the processor's %d", r.at + i,
                                             (int) gpuOut[r.at + i], (int) twin[r.at + i]);
                        return false;
                    }
                }
            }
        }
        checked++;
        return true;
    }

    bool Converter::convert(const Picture &in, const Output &out, double interval, std::string &error) {
        std::lock_guard<std::mutex> l(mutex);
        if (st != State::Checking && st != State::Working) {
            error = reason.empty() ? std::string("not ready (") + stateName(st) + ")" : reason;
            return false;
        }
        const double t0 = device->seconds();
        uint8_t *staging = shared.data + IN_AT;
        const size_t pitchY = (size_t) srcWidth * bytes, pitchC = (size_t) srcWidth / 2 * bytes;
        for (int y = 0; y < srcHeight; y++) {
            memcpy(staging + (size_t) y * pitchY, in.plane[0] + (size_t) y * in.stride[0], pitchY);
        }
        uint8_t *u = staging + pitchY * srcHeight, *v = u + pitchC * (srcHeight / 2);
        for (int y = 0; y < srcHeight / 2; y++) {
            memcpy(u + (size_t) y * pitchC, in.plane[1] + (size_t) y * in.stride[1], pitchC);
            memcpy(v + (size_t) y * pitchC, in.plane[2] + (size_t) y * in.stride[2], pitchC);
        }
        const double t1 = device->seconds();
        uint64_t ticks = 0;
        if (!send(ticks, error)) {
            fail(State::Broken, error);
            return false;
        }
        const double t2 = device->seconds();
        const State before = st;
        const bool checking = st == State::Checking || (pictures + 1) % RECHECK == 0;
        if (checking) {
            if (!check(error)) {
                fail(State::Broken, error);
                return false;
            }
            if (st == State::Checking && checked >= CHECKS) {
                st = State::Working;   // published with this picture's numbers
                LOG_I("colour", "graphics processor: %ld pictures equal the processor's (largest difference %d): used "
                                "from now on", checked, largest);
            }
        }
        const double t3 = device->seconds();
        const uint8_t *result = shared.data + outAt;
        const uint8_t *ru = result + (size_t) width * height, *rv = ru + (size_t) (width / 2) * (height / 2);
        for (int y = 0; y < height; y++) {
            memcpy(out.plane[0] + (size_t) y * out.stride[0], result + (size_t) y * width, (size_t) width);
        }
        for (int y = 0; y < height / 2; y++) {
            memcpy(out.plane[1] + (size_t) y * out.stride[1], ru + (size_t) y * (width / 2), (size_t) width / 2);
            memcpy(out.plane[2] + (size_t) y * out.stride[2], rv + (size_t) y * (width / 2), (size_t) width / 2);
        }
        const double t4 = device->seconds();
        pictures++;
        // the check's own time is not the conversion's (it is a few pictures of a file)
        const double wall = ((t4 - t0) - (t3 - t2)) * 1000;
        walls.push_back(wall);
        if (walls.size() > 2048) {
            walls.erase(walls.begin(), walls.begin() + 1024);
        }
        copyIn += (t1 - t0) * 1000;
        copyOut += (t4 - t3) * 1000;
        waited += (t2 - t1) * 1000;
        gpuMs += (double) ticks / GPU_TICKS_PER_MS;
        if (interval > 0 && interval < 1) {
            intervals += interval;
            intervalCount++;
        }
        window.push_back(wall);
        if ((int) window.size() > WINDOW) {
            window.erase(window.begin());
        }
        const double own = intervalCount > 0 ? intervals / (double) intervalCount : 1.0 / 30;
        if ((int) window.size() == WINDOW) {
            double sum = 0;
            for (double w: window) sum += w;
            const double mean = sum / WINDOW;
            if (mean > SLOW_SHARE * own * 1000 && !fit) {
                fail(State::Slow, diag::format("%.1f ms a picture of %.1f ms", mean, own * 1000));
            } else if (mean > SLOW_SHARE * own * 1000) {
                // NG28FIX1K2: a halved picture stays here (colour_gpu.h, Slow), counted; told once a file
                if (overShare++ == 0) {
                    LOG_W("colour", "graphics processor: %.1f ms a halved picture of %.1f ms (over %.0f %% of its time): "
                                    "kept, the processor's ways are slower at this size", mean, own * 1000,
                          SLOW_SHARE * 100);
                }
                if (mean > overWorst) overWorst = mean;
            }
        }
        if (st != before || pictures % PUBLISH_EVERY == 0) {   // the numbers' sort is not for every picture
            publish();
        }
        return true;
    }

    Converter *console() {
        static gpu::Device *d = gpu::systemDevice();
        if (d == nullptr) {
            return nullptr;
        }
        static Converter c(d);
        return &c;
    }
}
