// SPDX-License-Identifier: GPL-3.0-only

#include "fake_gpu.h"

#include "host_cl.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unistd.h>

#include "gpu.h"

namespace fake {
    Faults faults;
    std::string data, usb, problem;
    int submissions = 0, dispatches = 0, queueSubmissions = 0, pictures = 0;

    static std::map<uint8_t *, size_t> blocks;   // mapped memory
    static std::mutex mutex;
    static uint32_t *ring = nullptr, *readPointer = nullptr;
    static uint32_t ringWords = 0, ringRead = 0;
    static bool window = false, driverOpen = false;

    void reset() {
        faults = Faults();
        problem.clear();
        submissions = dispatches = queueSubmissions = pictures = 0;
        ring = nullptr;
        window = false;
        driverOpen = false;
        for (const auto &b: blocks) {   // memory that was kept because of unfinished work: a restart ends that
            free(b.first);
        }
        blocks.clear();
    }

    int memoryInUse() { return (int) blocks.size(); }

    static void wrong(const std::string &what) {
        if (problem.empty()) {
            problem = what;
        }
    }

    static bool mapped(uint64_t address, size_t bytes) {
        const auto *p = reinterpret_cast<uint8_t *>((uintptr_t) address);
        for (const auto &b: blocks) {
            if (p >= b.first && p + bytes <= b.first + b.second) {
                return true;
            }
        }
        return false;
    }

    template<typename T>
    static T *pointer(uint64_t address, const char *what) {
        if (!mapped(address, 4) || address % 4 != 0) {
            wrong(std::string("an address outside of the GPU's memory: ") + what);
            return nullptr;
        }
        return reinterpret_cast<T *>((uintptr_t) address);
    }

    static void runKernel(const gpukernels::Kernel &k, uint64_t argumentsAt, uint32_t gx, uint32_t gy, int inList) {
        using hostcl::uint;
        dispatches++;
        if (!mapped(argumentsAt, k.argumentBytes) || argumentsAt % 16 != 0) {
            return wrong("the arguments are not in the GPU's memory");
        }
        const auto *raw = reinterpret_cast<const uint8_t *>((uintptr_t) argumentsAt);
        const std::string name = k.name;
        uint32_t *result = nullptr;
        if (name == "fill") {
            gpukernels::FillArgs a;
            memcpy(&a, raw, sizeof(a));
            result = pointer<uint32_t>(a.out, "fill.out");
            if (result) {
                hostcl::dispatch(gx, gy, [&] { hostcl::fill(result, a.n, a.seed); });
                if (faults.writeOutside) {
                    result[a.n] ^= 1;
                }
            }
        } else if (name == "copy16") {
            gpukernels::Copy16Args a;
            memcpy(&a, raw, sizeof(a));
            auto *in = pointer<hostcl::uint4>(a.in, "copy16.in"), *out = pointer<hostcl::uint4>(a.out, "copy16.out");
            result = reinterpret_cast<uint32_t *>(out);
            if (in && out) {
                hostcl::dispatch(gx, gy, [&] { hostcl::copy16(in, out, a.n); });
            }
        } else if (name == "halve") {
            gpukernels::HalveArgs a;
            memcpy(&a, raw, sizeof(a));
            auto *in = pointer<uint>(a.in, "halve.in");
            result = pointer<uint32_t>(a.out, "halve.out");
            if (in && result) {
                hostcl::dispatch(gx, gy, [&] { hostcl::halve(in, result, a.inPitch, a.outPitch, a.width); });
            }
        } else if (name == "search") {
            gpukernels::SearchArgs a;
            memcpy(&a, raw, sizeof(a));
            auto *cur = pointer<uint>(a.cur, "search.cur"), *ref = pointer<uint>(a.ref, "search.ref"),
                    *pred = pointer<uint>(a.pred, "search.pred");
            result = pointer<uint32_t>(a.out, "search.out");
            if (cur && ref && pred && result) {
                hostcl::dispatch(gx, gy, [&] {
                    hostcl::search(cur, ref, pred, result, a.pitch, a.width, a.height, a.blocksX, a.predPitch,
                                   a.predRows, a.predShift, (int) a.range, a.lambda);
                });
            }
        } else if (name == "between") {
            gpukernels::BetweenArgs a;
            memcpy(&a, raw, sizeof(a));
            auto *first = pointer<uint8_t>(a.first, "between.first"),
                    *second = pointer<uint8_t>(a.second, "between.second");
            auto *vectors = pointer<uint>(a.vectors, "between.vectors");
            result = pointer<uint32_t>(a.out, "between.out");
            if (first && second && vectors && result) {
                hostcl::dispatch(gx, gy, [&] {
                    hostcl::between(first, second, vectors, result, a.pitch, a.width, a.height, a.outWords, a.blocksX,
                                    a.blocksY, a.shift);
                });
            }
        } else {
            return wrong("a kernel the simulation does not know: " + name);
        }
        if (result && (faults.wrongKernel == name || faults.wrongDispatch == inList)) {
            result[0] ^= 1;
        }
    }

    // Runs a list of packets like the GPU would. It must drop old cached data first, wait for each dispatch before the
    // next one, and write its caches back before the last label.
    static void execute(const uint32_t *words, size_t count, bool queue, size_t stateWords) {
        uint32_t regs[0x400] = {};
        bool dropped = false, waiting = false, l1Dropped = true;
        int inList = 0;
        size_t seen = 0;
        const std::string error = pm4::walk(words, count, [&](uint32_t op, const uint32_t *d, size_t n, uint32_t h)
                -> std::string {
            const size_t at = seen;
            seen += n + 1;
            if (at < stateWords) {
                return "";   // the driver's default state
            }
            const bool marked = (h & 2) != 0;
            if (queue && !marked) {
                return "a packet on the compute queue is not marked as compute";
            }
            if (!queue && marked != (op == pm4::DISPATCH_DIRECT)) {
                return "only a dispatch is marked as compute on the graphics queue";
            }
            switch (op) {
                case pm4::NOP: return "";
                case pm4::SET_SH_REG:
                    for (size_t i = 1; i < n; i++) {
                        regs[(d[0] + i - 1) & 0x3ff] = d[i];
                    }
                    return "";
                case pm4::ACQUIRE_MEM:
#ifdef V7_GPU_RECOVERY
                    if ((d[0] & pm4::DROP_L2) && (d[0] & pm4::DROP_CONSTANTS)) {
#else
                    if ((d[0] & pm4::DROP_L2) && (d[0] & pm4::DROP_PROGRAMS)) {
#endif
                        dropped = true;
                    }
                    if ((d[0] & pm4::DROP_L1) && (d[0] & pm4::DROP_CONSTANTS) && !waiting) {
                        l1Dropped = true;
                    }
                    return "";
                case pm4::EVENT_WRITE: waiting = false; return "";
                case pm4::DISPATCH_DIRECT: {
                    if (!dropped) {
                        return "a dispatch before old cached data was dropped";
                    }
                    if (waiting || !l1Dropped) {
                        return "a dispatch that may not see the earlier one's results";
                    }
                    if (regs[pm4::NUM_THREAD_X] != 64 || regs[pm4::NUM_THREAD_X + 1] != 1
                        || regs[pm4::NUM_THREAD_X + 2] != 1 || d[3] != 1 || regs[pm4::TMPRING_SIZE] != 0
                        || regs[pm4::THREAD_MGMT_SE0] == 0 || regs[pm4::START_X] != 0) {
                        return "wrong set-up of a dispatch";
                    }
                    const uint64_t code = (uint64_t) regs[pm4::PGM_LO + 1] << 40 | (uint64_t) regs[pm4::PGM_LO] << 8;
#ifdef V7_GPU_RECOVERY
                    if (mapped(code, sizeof(uint32_t))
                        && *reinterpret_cast<const uint32_t *>(code) == 0xbf810000u) {
                        if (regs[pm4::PGM_RSRC1 + 1] || d[0] != 1 || d[1] != 1 || d[2] != 1) {
                            return "wrong no-op dispatch geometry";
                        }
                        dispatches++;
                        waiting = true;
                        l1Dropped = false;
                        return "";
                    }
#endif
                    for (const gpukernels::Kernel *k: gpukernels::ALL) {
                        if (!mapped(code, 256)
                            || memcmp(reinterpret_cast<void *>((uintptr_t) code), gpukernels::CODE + k->start, 64) != 0) {
                            continue;
                        }
                        if (regs[pm4::PGM_RSRC1] != k->rsrc1 || regs[pm4::PGM_RSRC1 + 1] != k->rsrc2) {
                            return "another kernel's settings";
                        }
                        const uint32_t r = pm4::USER_DATA_0 + k->argumentRegister;
                        runKernel(*k, (uint64_t) regs[r + 1] << 32 | regs[r], d[0], d[1], ++inList);
                        waiting = true;
                        l1Dropped = false;
                        return "";
                    }
                    return "a dispatch of unknown code";
                }
                case pm4::EVENT_WRITE_EOP:
                case pm4::RELEASE_MEM: {
                    if ((op == pm4::RELEASE_MEM) != queue) {
                        return "the other queue's end-of-work packet";
                    }
                    const uint32_t what = (queue ? d[1] : d[2]) >> 29;
                    const uint64_t to = queue ? (uint64_t) d[3] << 32 | d[2] : (uint64_t) (d[2] & 0xffff) << 32 | d[1];
                    auto *target = pointer<uint32_t>(to, "a label or clock");
                    if (!target) {
                        return "a label outside of the memory";
                    }
                    if (what == pm4::WRITE_CLOCK) {
                        if (!faults.noClock) {
                            const uint64_t now = (uint64_t) (platform::seconds() * 1e8);   // 100 MHz
                            memcpy(target, &now, 8);
                        }
                    } else if (what == pm4::WRITE_32) {
                        if (waiting || (d[0] & pm4::WRITE_BACK_CACHES) != pm4::WRITE_BACK_CACHES) {
                            return "the label does not wait for the results to be in memory";
                        }
                        __atomic_store_n(target, queue ? d[4] : d[3], __ATOMIC_RELEASE);
                    } else {
                        return "an unknown kind of end-of-work write";
                    }
                    return "";
                }
                default: return "an unknown packet";
            }
        });
        if (!error.empty()) {
            wrong(error);
        }
    }

    // a fault of the running submission, whichever queue it uses. True: nothing of it runs.
    static bool fault() {
        submissions++;
        if (submissions == faults.exitAt) {
            _exit(9);
        }
        return submissions == faults.hangAt;
    }
}

namespace platform {

    using namespace fake;

    bool map(bool, size_t bytes, Memory &memory, std::string &error) {
        void *p = nullptr;
        if (posix_memalign(&p, 2u << 20, bytes) != 0) {
            error = "no memory";
            return false;
        }
        memset(p, 0xaa, bytes);   // never zero by chance
        memory.data = static_cast<uint8_t *>(p);
        memory.bytes = bytes;
        memory.physical = 1;
        std::lock_guard<std::mutex> g(mutex);
        blocks[memory.data] = bytes;
        return true;
    }

    bool unmap(Memory &memory) {
        if (memory.data == nullptr) {
            return true;
        }
        std::lock_guard<std::mutex> g(mutex);
        blocks.erase(memory.data);
        free(memory.data);
        memory = Memory();
        return true;
    }

    void fence() {}

    void breadcrumb(const char *) {}
#ifdef V7_GPU_RECOVERY
    void exitToMenu() {}
#endif

    bool openDriver(std::string &info, std::string &error) {
        if (faults.noDriver) {
            error = "sceKernelLoadStartModule(libSceGnmDriver): 0x80020002";
            return false;
        }
        info = "a simulated driver";
        driverOpen = true;
        return true;
    }

    bool hasQueueFunctions() { return !faults.noQueueFunctions; }

    int defaultState(uint32_t *words, uint32_t count) {
        if (!driverOpen) {
            wrong("the driver was used before it was opened");
        }
        memset(words, 0, count * 4);
        if (faults.state != 1) {
            words[0] = pm4::header(pm4::NOP, count - (faults.state == 2 ? 0 : 1), 0);
        }
        return static_cast<int>(count);
    }

    int submit(const uint32_t *words, uint32_t bytes) {
        std::lock_guard<std::mutex> g(mutex);
        if (submissions + 1 == faults.submitErrorAt) {
            submissions++;
            return (int) 0x80d11000;
        }
        if (fault()) {
            return 0;
        }
        const bool state = words[0] == pm4::header(pm4::NOP, 255, 0);
        execute(words, bytes / 4, false, state ? 256 : 0);
        return 0;
    }

    int submitDone() { return 0; }

    int mapQueue(uint32_t, uint32_t, void *base, uint32_t words, uint32_t *pointer) {
        if (faults.noQueue) {
            return (int) 0x80d17000;
        }
        if ((uintptr_t) base % 256 != 0 || (words & (words - 1)) != 0 || (uintptr_t) pointer % 4 != 0) {
            wrong("the queue's memory is not aligned");
        }
        ring = static_cast<uint32_t *>(base);
        ringWords = words;
        ringRead = 0;
        readPointer = pointer;
        return 5;
    }

    void doorbell(uint32_t queue, uint32_t next) {
        std::lock_guard<std::mutex> g(mutex);
        if (queue != 5 || ring == nullptr || next <= ringRead || next > ringWords || next % 16 != 0) {
            return wrong("a wrong doorbell");
        }
        queueSubmissions++;
        if (fault()) {
            return;
        }
        execute(ring + ringRead, next - ringRead, true, 0);
        ringRead = next;
        *readPointer = next;
    }

    int unmapQueue(uint32_t queue) {
        if (queue != 5 || ring == nullptr) {
            return -1;
        }
        ring = nullptr;
        return 0;
    }

    double seconds() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void sleep(unsigned microseconds) { std::this_thread::sleep_for(std::chrono::microseconds(microseconds)); }

    bool proConsole() { return faults.pro; }

    std::string system() { return "a simulated GPU on a PC"; }

    std::string dataDir() { return data; }

    std::vector<std::string> usbDrives() {
        return usb.empty() ? std::vector<std::string>() : std::vector<std::string>{usb};
    }

    bool notify(const std::string &) { return true; }

    bool openWindow(std::string &error) {
        if (faults.noWindow) {
            error = "no window";
            return false;
        }
        window = true;
        return true;
    }

    bool windowOpen() { return window; }

    bool drawPicture(int, void (*beforeShow)(void *), void *user, std::string &error) {
        if (++pictures == faults.drawErrorAt) {
            error = "the pixels are wrong";
            return false;
        }
        if (beforeShow) {
            beforeShow(user);
        }
        sleep(16000);   // a screen's pace: the second thread needs real time beside it
        return true;
    }
}
