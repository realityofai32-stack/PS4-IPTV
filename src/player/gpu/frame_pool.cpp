#include "frame_pool.h"

#include <algorithm>

#include "../../platform/log.h"

namespace gpu {

    namespace {
        size_t rounded(size_t n, size_t unit) { return (n + unit - 1) / unit * unit; }

        constexpr size_t PAGE = 64 * 1024;
    }

    int FramePool::budget(long long freeBytes, size_t reserveBytes, size_t slotBytes) {
        if (freeBytes < 0 || slotBytes == 0 || (size_t) freeBytes <= reserveBytes) {
            return 0;
        }
        const size_t room = (size_t) freeBytes - reserveBytes;
        int n = MAX_SLOTS;
        while (n > 0 && rounded((size_t) n * slotBytes, UNIT) > room) {
            n--;
        }
        return n >= MIN_SLOTS ? n : 0;
    }

    int FramePool::limitOf(Kind kind, int slots) {
        const int sources = std::max(1, slots * 10 / MAX_SLOTS);   // 10 + 14 of 24, as NG11
        return kind == SOURCE ? sources : std::max(1, slots - sources);
    }

    size_t FramePool::slotSize() {
        return rounded(FrameLayout::of(enhance::MAX_WIDTH, enhance::MAX_HEIGHT).bytes + SLACK, PAGE);
    }

    FrameLayout FrameLayout::of(int width, int height) {
        FrameLayout l;
        for (int i = 0; i < 3; i++) {
            l.pitch[i] = (uint32_t) rounded((size_t) (i ? width / 2 : width), 64);
            l.at[i] = l.bytes;
            l.bytes = rounded(l.bytes + (size_t) l.pitch[i] * (size_t) (i ? height / 2 : height), 256);
        }
        return l;
    }

    FramePool &FramePool::shared() {
        static FramePool *pool = new FramePool;   // never destroyed: frames may be released while the app ends
        return *pool;
    }

    bool FramePool::enable(Device &device, size_t reserveBytes, std::string &error) {
        std::lock_guard<std::mutex> l(mutex);
        if (memory.data == nullptr) {
            const size_t bytes = slotSize();
            const long long free = device.freeDirectBytes();
            const int n = budget(free, reserveBytes, bytes);
            c.freeBefore = free;
            c.reserved = reserveBytes;
            if (n == 0) {
                error = free < 0 ? "the free direct memory is not known"
                                 : diag::format("%lld MB of direct memory free in one piece, %.0f MB kept for drawing, "
                                                "motion search and the decoder: room for fewer than %d slots",
                                                free >> 20, (double) reserveBytes / 1048576, MIN_SLOTS);
                LOG_W("gpu", "frame pool: %s", error.c_str());
                return false;
            }
            Memory m;
            if (!device.map(false, rounded((size_t) n * bytes, UNIT), m, error)) {
                LOG_W("gpu", "frame pool: %d slots not mapped: %s", n, error.c_str());
                return false;
            }
            memory = m;
            slotBytes = bytes;
            slots = n;
            c.slots = n;
            c.limit[SOURCE] = limitOf(SOURCE, n);
            c.limit[OUTPUT] = limitOf(OUTPUT, n);
            c.mapped = true;
            LOG_I("gpu", "frame pool: %d slots of %.2f MB the GPU reads and writes in place (%d decoded, %d made); "
                         "%.1f MB of %lld MB free in one piece, %.1f MB left for drawing, motion search and the "
                         "decoder (%.0f MB)", n, (double) slotBytes / 1048576, c.limit[SOURCE], c.limit[OUTPUT],
                  (double) m.bytes / 1048576, free >> 20, (double) reserveBytes / 1048576,
                  (double) DECODER_RESERVE / 1048576);
        }
        enabled++;
        c.enabled = true;
        return true;
    }

    void FramePool::disable() {
        std::lock_guard<std::mutex> l(mutex);
        enabled = enabled > 0 ? enabled - 1 : 0;
        c.enabled = enabled > 0;
    }

    bool FramePool::fits(int width, int height) {
        return width >= enhance::MIN_WIDTH && height >= enhance::MIN_HEIGHT && width <= enhance::MAX_WIDTH
               && height <= enhance::MAX_HEIGHT && width % 8 == 0 && height % 2 == 0;
    }

    int FramePool::take(Kind kind, int width, int height, uint8_t **base) {
        if (kind < 0 || kind >= KINDS || !fits(width, height)) {
            return -1;
        }
        std::lock_guard<std::mutex> l(mutex);
        if (enabled == 0 || memory.data == nullptr || c.inUse[kind] >= c.limit[kind]) {
            c.refused[kind]++;
            return -1;
        }
        for (int i = 0; i < slots; i++) {
            if (owner[i] == 0 && !quarantined[i]) {
                owner[i] = (int8_t) (1 + kind);
                c.taken[kind]++;
                c.peak[kind] = std::max(c.peak[kind], ++c.inUse[kind]);
                *base = data(i);
                return i;
            }
        }
        c.refused[kind]++;
        return -1;
    }

    void FramePool::give(int slot) {
        std::lock_guard<std::mutex> l(mutex);
        if (slot < 0 || slot >= slots || owner[slot] <= 0) {
            LOG_E("gpu", "frame pool: slot %d given back but not in use", slot);
            return;
        }
        c.inUse[owner[slot] - 1]--;
        owner[slot] = 0;
    }

    void FramePool::quarantine(int slot) {
        std::lock_guard<std::mutex> l(mutex);
        if (slot >= 0 && slot < slots && !quarantined[slot]) {
            quarantined[slot] = true;
            c.quarantined++;
        }
    }

    int FramePool::slotAt(const uint8_t *base) const {
        if (memory.data == nullptr || base < memory.data || slotBytes == 0) {
            return -1;
        }
        const size_t off = (size_t) (base - memory.data);
        return off % slotBytes == 0 && off / slotBytes < (size_t) slots ? (int) (off / slotBytes) : -1;
    }

    int FramePool::find(const enhance::Image &image) const {
        const int w = image.width(), h = image.height();
        if (memory.data == nullptr || !fits(w, h) || image.p[0].data == nullptr) {
            return -1;
        }
        const uint8_t *y = image.p[0].data;
        if (y < memory.data || y >= memory.data + (size_t) slots * slotBytes) {
            return -1;
        }
        const int slot = (int) ((size_t) (y - memory.data) / slotBytes);
        const FrameLayout l = FrameLayout::of(w, h);
        for (int i = 0; i < 3; i++) {
            const enhance::Plane &p = image.p[i];
            if (p.data != data(slot) + l.at[i] || p.stride != (int) l.pitch[i] || p.width != (i ? w / 2 : w)
                || p.height != (i ? h / 2 : h)) {
                return -1;
            }
        }
        return l.bytes + SLACK <= slotBytes ? slot : -1;
    }

    FramePool::Counts FramePool::counts() const {
        std::lock_guard<std::mutex> l(mutex);
        return c;
    }

    std::string FramePool::memoryNote(Device *device) const {
        Counts k;
        size_t bytes = 0;
        {
            std::lock_guard<std::mutex> l(mutex);
            k = c;
            bytes = memory.bytes;
        }
        const long long free = device ? device->freeDirectBytes() : -1;
        return diag::format("direct memory free in one piece %lld MB; the GPU side holds %.1f MB, of which the frame pool "
                            "%.1f MB (%d slots, %d + %d in use, %s)", free < 0 ? -1 : free >> 20,
                            device ? (double) device->mappedBytes.load() / 1048576 : -1.0,
                            (double) bytes / 1048576, k.slots, k.inUse[SOURCE], k.inUse[OUTPUT],
                            k.enabled ? "on" : "off");
    }
}
