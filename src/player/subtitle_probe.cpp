// NG24 diagnostic (subtitle_probe.h): link wraps around mpv's / libass's / FreeType's calls and the libc heap's handle.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <ctime>

#include "subtitle_probe.h"
#include "subtitle_font_cache.h"
#include "../platform/log.h"
#include "../platform/clock.h"

namespace {

    // durations in nanoseconds (atomics of integers: any thread may count, the UI reads)
    struct Counter {
        std::atomic<uint64_t> calls{0};
        std::atomic<uint64_t> sumNs{0};
        std::atomic<uint64_t> maxNs{0};
        std::atomic<int64_t> firstNs{-1};

        void reset() {
            calls.store(0, std::memory_order_relaxed);
            sumNs.store(0, std::memory_order_relaxed);
            maxNs.store(0, std::memory_order_relaxed);
            firstNs.store(-1, std::memory_order_relaxed);
        }

        // true: this call is the slowest so far. `first`: this call may be the period's first (for libass: the first
        // that drew something, the console's slow picture)
        bool add(uint64_t ns, bool first = true) {
            calls.fetch_add(1, std::memory_order_relaxed);
            sumNs.fetch_add(ns, std::memory_order_relaxed);
            int64_t none = -1;
            if (first) {
                firstNs.compare_exchange_strong(none, (int64_t) ns, std::memory_order_relaxed);
            }
            uint64_t old = maxNs.load(std::memory_order_relaxed);
            while (ns > old) {
                if (maxNs.compare_exchange_weak(old, ns, std::memory_order_relaxed)) {
                    return true;
                }
            }
            return false;
        }
    };

    Counter g_gets, g_renders, g_fileFaces, g_memoryFaces, g_keptFaces;
    // NG28-FIX1A: libass's font set-up of a new track (ass_set_fonts: the fonts folder is loaded in it) and how the folder
    // was given (subtitle_font_cache.h Folder)
    Counter g_fontSetups;
    std::atomic<uint64_t> g_folderFromMemory{0}, g_folderFromDisk{0};
    std::atomic<int64_t> g_renderMaxCpuNs{-1};

    uint64_t nowNs() {
        return (uint64_t) (clockx::monotonic() * 1e9);
    }

    // the calling thread's CPU time, -1 if the kernel does not give it. The PS4 kernel is FreeBSD's:
    // CLOCK_THREAD_CPUTIME_ID is 14 there (the toolchain's musl headers carry Linux's 3, see platform/clock.cpp).
    int64_t threadCpuNs() {
#ifdef __PS4__
        const clockid_t id = (clockid_t) 14;
#else
        const clockid_t id = CLOCK_THREAD_CPUTIME_ID;
#endif
        static std::atomic<int> usable{-1};   // -1 not tried, 0 refused, 1 works
        if (usable.load(std::memory_order_relaxed) == 0) {
            return -1;
        }
        struct timespec ts = {};
        if (clock_gettime(id, &ts) != 0) {
            usable.store(0, std::memory_order_relaxed);
            return -1;
        }
        usable.store(1, std::memory_order_relaxed);
        return (int64_t) ts.tv_sec * 1000000000LL + ts.tv_nsec;
    }

    double ms(uint64_t ns) {
        return (double) ns / 1e6;
    }

    // the libc heap: OpenOrbis' malloc.lo makes one sceLibcMspace in malloc_init() and calls
    // sceLibcMspaceMallocStatsFast(space, &size) with size.size = 40, size.version = 1 (its own disassembly)
    struct MallocManagedSize {
        uint16_t size;
        uint16_t version;
        uint32_t reserved;
        size_t maxSystemSize;
        size_t currentSystemSize;
        size_t maxInuseSize;
        size_t currentInuseSize;
    };
    static_assert(sizeof(MallocManagedSize) == 40, "SceLibcMallocManagedSize is 40 bytes");

    std::atomic<void *> g_heap{nullptr};
}

// mpv 0.34.1 sub/osd.h, passed by value
struct mp_osd_res {
    int w, h, mt, mb, ml, mr;
    double display_par;
};
struct dec_sub;
struct sub_bitmaps;

extern "C" {
#if defined(__PS4__) || defined(V7_SUBPROBE_HOST)
    // NG25: only the PS4 link wraps these (CMakeLists.txt --wrap=...); a PC build of the app (tests/ui-preview) links
    // a shared libmpv whose inner calls cannot be wrapped: there the counters stay at zero. NG26-FIX2:
    // V7_SUBPROBE_HOST = tests/v7-ng26fix2's PC harness, which links these same wraps around a static libass
    struct sub_bitmaps *__real_sub_get_bitmaps(struct dec_sub *sub, struct mp_osd_res dim, int format, double pts);
    void *__real_ass_render_frame(void *renderer, void *track, long long now, int *change);
    // NG28-FIX1A: libass 0.14 (ass/ass.h)
    void __real_ass_set_fonts_dir(void *library, const char *dir);
    void __real_ass_set_fonts(void *renderer, const char *defaultFont, const char *defaultFamily, int provider,
                              const char *config, int update);
    void ass_add_font(void *library, char *name, char *data, int size);
    int __real_FT_New_Face(void *library, const char *path, long index, void **face);
    int __real_FT_New_Memory_Face(void *library, const unsigned char *data, long size, long index, void **face);
#endif
#ifdef __PS4__
    void *__real_sceLibcMspaceCreate(const char *name, void *base, size_t capacity, unsigned flags);
    int sceLibcMspaceMallocStatsFast(void *space, MallocManagedSize *size);
#endif
#if defined(__PS4__) || defined(V7_SUBPROBE_HOST)

    struct sub_bitmaps *__wrap_sub_get_bitmaps(struct dec_sub *sub, struct mp_osd_res dim, int format, double pts) {
        const uint64_t a = nowNs();
        struct sub_bitmaps *res = __real_sub_get_bitmaps(sub, dim, format, pts);
        g_gets.add(nowNs() - a);
        return res;
    }

    void *__wrap_ass_render_frame(void *renderer, void *track, long long now, int *change) {
        const int64_t cpu = threadCpuNs();
        const uint64_t a = nowNs();
        void *res = __real_ass_render_frame(renderer, track, now, change);
        const uint64_t wall = nowNs() - a;
        const int64_t cpuAfter = cpu >= 0 ? threadCpuNs() : -1;
        if (g_renders.add(wall, res != nullptr)) {
            g_renderMaxCpuNs.store(cpu >= 0 && cpuAfter >= cpu ? cpuAfter - cpu : -1, std::memory_order_relaxed);
        }
        return res;
    }

    // NG26-FIX2: the default subtitle font from memory when its bytes are kept (subtitle_font_cache.h); FreeType
    // reads nothing from disk for it then, neither now nor for later glyphs. Any other path opens its file as before.
    // NG27: should FreeType refuse the kept copy (it holds the file's bytes, so it never should), the file is opened
    // as before instead of failing: the cache can only ever save the file read, never cost a font.
    int __wrap_FT_New_Face(void *library, const char *path, long index, void **face) {
        const uint64_t a = nowNs();
        if (const subfontcache::Font *kept = subfontcache::find(path)) {
            const int res = __real_FT_New_Memory_Face(library, kept->data, (long) kept->size, index, face);
            if (res == 0) {
                g_keptFaces.add(nowNs() - a);
                return res;
            }
        }
        const int res = __real_FT_New_Face(library, path, index, face);
        g_fileFaces.add(nowNs() - a);
        return res;
    }

    // NG28-FIX1A (subtitle_font_cache.h Folder): mpv's ass_mp.c names <config-dir>/fonts once per new library; when that
    // whole folder is kept, the library gets exactly what libass's load_fonts_from_dir would add (each file's name and
    // bytes, ass_add_font copies them) and no folder to read from disk
    void __wrap_ass_set_fonts_dir(void *library, const char *dir) {
        if (const subfontcache::Folder *kept = dir != nullptr ? subfontcache::findFolder(dir) : nullptr) {
            for (const auto &f: kept->fonts) {
                ass_add_font(library, const_cast<char *>(f.name.c_str()),
                             reinterpret_cast<char *>(const_cast<unsigned char *>(f.data)), (int) f.size);
            }
            __real_ass_set_fonts_dir(library, nullptr);
            g_folderFromMemory.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (dir != nullptr) {
            g_folderFromDisk.fetch_add(1, std::memory_order_relaxed);
        }
        __real_ass_set_fonts_dir(library, dir);
    }

    void __wrap_ass_set_fonts(void *renderer, const char *defaultFont, const char *defaultFamily, int provider,
                              const char *config, int update) {
        const uint64_t a = nowNs();
        __real_ass_set_fonts(renderer, defaultFont, defaultFamily, provider, config, update);
        g_fontSetups.add(nowNs() - a);
    }

    int __wrap_FT_New_Memory_Face(void *library, const unsigned char *data, long size, long index, void **face) {
        const uint64_t a = nowNs();
        const int res = __real_FT_New_Memory_Face(library, data, size, index, face);
        g_memoryFaces.add(nowNs() - a);
        return res;
    }
#endif

#ifdef __PS4__
    // called once, from malloc_init() (before main and before any constructor may run): only keeps the handle
    void *__wrap_sceLibcMspaceCreate(const char *name, void *base, size_t capacity, unsigned flags) {
        void *space = __real_sceLibcMspaceCreate(name, base, capacity, flags);
        if (space != nullptr && g_heap.load(std::memory_order_relaxed) == nullptr) {
            g_heap.store(space, std::memory_order_relaxed);
        }
        return space;
    }
#endif
}

namespace subprobe {

    void reset() {
        g_gets.reset();
        g_renders.reset();
        g_fileFaces.reset();
        g_memoryFaces.reset();
        g_keptFaces.reset();
        g_fontSetups.reset();
        g_folderFromMemory.store(0, std::memory_order_relaxed);
        g_folderFromDisk.store(0, std::memory_order_relaxed);
        g_renderMaxCpuNs.store(-1, std::memory_order_relaxed);
    }

    Stats peek() {
        Stats s;
        s.gets = g_gets.calls.load(std::memory_order_relaxed);
        s.getMaxMs = ms(g_gets.maxNs.load(std::memory_order_relaxed));
        const int64_t getFirst = g_gets.firstNs.load(std::memory_order_relaxed);
        s.getFirstMs = getFirst < 0 ? -1 : ms((uint64_t) getFirst);
        s.renders = g_renders.calls.load(std::memory_order_relaxed);
        s.renderMaxMs = ms(g_renders.maxNs.load(std::memory_order_relaxed));
        const int64_t cpu = g_renderMaxCpuNs.load(std::memory_order_relaxed);
        s.renderMaxCpuMs = cpu < 0 ? -1 : ms((uint64_t) cpu);
        const int64_t renderFirst = g_renders.firstNs.load(std::memory_order_relaxed);
        s.renderFirstMs = renderFirst < 0 ? -1 : ms((uint64_t) renderFirst);
        s.renderSumMs = ms(g_renders.sumNs.load(std::memory_order_relaxed));
        s.fileFaces = g_fileFaces.calls.load(std::memory_order_relaxed);
        s.fileFaceMaxMs = ms(g_fileFaces.maxNs.load(std::memory_order_relaxed));
        s.fileFaceSumMs = ms(g_fileFaces.sumNs.load(std::memory_order_relaxed));
        s.memoryFaces = g_memoryFaces.calls.load(std::memory_order_relaxed);
        s.memoryFaceMaxMs = ms(g_memoryFaces.maxNs.load(std::memory_order_relaxed));
        s.memoryFaceSumMs = ms(g_memoryFaces.sumNs.load(std::memory_order_relaxed));
        s.keptFaces = g_keptFaces.calls.load(std::memory_order_relaxed);
        s.keptFaceMaxMs = ms(g_keptFaces.maxNs.load(std::memory_order_relaxed));
        s.fontSetups = g_fontSetups.calls.load(std::memory_order_relaxed);
        s.fontSetupMaxMs = ms(g_fontSetups.maxNs.load(std::memory_order_relaxed));
        s.folderFromMemory = g_folderFromMemory.load(std::memory_order_relaxed);
        s.folderFromDisk = g_folderFromDisk.load(std::memory_order_relaxed);
        return s;
    }

    std::string describe(const Stats &s) {
        if (s.gets == 0 && s.renders == 0 && s.fileFaces == 0 && s.memoryFaces == 0 && s.keptFaces == 0
            && s.fontSetups == 0) {
            return "";
        }
        std::string cpu = s.renderMaxCpuMs < 0 ? "n/a" : diag::format("%.1f", s.renderMaxCpuMs);
        return diag::format("subtitle drawing (NG24): mpv sub_get_bitmaps %llu calls, first %.1f ms, worst %.1f ms; "
                            "libass ass_render_frame %llu calls, first picture %.1f ms, worst %.1f ms (thread CPU %s ms), "
                            "total %.1f ms; fonts opened from files %llu (worst %.1f ms, total %.1f), from memory %llu "
                            "(worst %.1f ms, total %.1f); NG26-FIX2 default font from memory %llu (worst %.1f ms); "
                            "NG28-FIX1A libass font set-up %llu (worst %.1f ms), fonts folder from memory %llu, from disk %llu",
                            s.gets, s.getFirstMs < 0 ? 0.0 : s.getFirstMs, s.getMaxMs, s.renders,
                            s.renderFirstMs < 0 ? 0.0 : s.renderFirstMs, s.renderMaxMs, cpu.c_str(), s.renderSumMs,
                            s.fileFaces, s.fileFaceMaxMs, s.fileFaceSumMs, s.memoryFaces, s.memoryFaceMaxMs,
                            s.memoryFaceSumMs, s.keptFaces, s.keptFaceMaxMs, s.fontSetups, s.fontSetupMaxMs,
                            s.folderFromMemory, s.folderFromDisk);
    }

    Heap heap() {
        Heap h;
#ifdef __PS4__
        void *space = g_heap.load(std::memory_order_relaxed);
        if (space == nullptr) {
            return h;
        }
        MallocManagedSize m = {};
        m.size = sizeof(m);
        m.version = 1;
        if (sceLibcMspaceMallocStatsFast(space, &m) != 0) {
            return h;
        }
        const double mb = 1024.0 * 1024.0;
        h.known = true;
        h.inUseMb = (double) m.currentInuseSize / mb;
        h.maxInUseMb = (double) m.maxInuseSize / mb;
        h.systemMb = (double) m.currentSystemSize / mb;
        h.maxSystemMb = (double) m.maxSystemSize / mb;
#endif
        return h;
    }

    std::string describe(const Heap &h) {
        if (!h.known) {
            return "heap: not known";
        }
        return diag::format("heap: in use %.1f MB (most %.1f), from the system %.1f MB (most %.1f)", h.inUseMb,
                            h.maxInUseMb, h.systemMb, h.maxSystemMb);
    }
}
