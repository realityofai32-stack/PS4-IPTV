// NG11: video frames in memory the graphics processor reads and writes, so that nothing has to be copied for it.
//
// Without it every picture the GPU draws is copied twice: its two sources from FFmpeg's frames into the painter's
// memory (copy in), and the result back into the frame mpv shows (copy out). With it the decoder copies its picture
// into a slot of this pool (one copy it makes anyway), the painter and the motion search read that slot where it is,
// and the GPU draws a picture straight into the slot of the frame that is shown.
//
// A slot holds one 8-bit 4:2:0 picture laid out as frameLayout() says (the painter's own layout), so the painter knows
// a pool frame by its addresses alone (find()). Frames of the pool are referenced by FFmpeg and mpv for as long as they
// like, on any thread: the memory is mapped once and never given back while the app runs, and a slot comes back with
// give(). Everything that does not fit (no slot free, another size, the pool off) uses ordinary memory and the copies
// as before: nothing depends on the pool.
//
// Plain C++ without FFmpeg (frame_pool_av.cpp makes FFmpeg frames of it): the PC tests use it with a simulated device.

#ifndef PS4IPTV_PLAYER_GPU_FRAME_POOL_H
#define PS4IPTV_PLAYER_GPU_FRAME_POOL_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

#include "../enhance/image.h"
#include "device.h"

namespace gpu {

    // where the planes of a w x h picture lie in one frame of the painter, and in a slot of the pool
    struct FrameLayout {
        size_t at[3] = {}, bytes = 0;
        uint32_t pitch[3] = {};

        static FrameLayout of(int width, int height);
    };

    class FramePool {
    public:
        enum Kind { SOURCE, OUTPUT, KINDS };   // decoded pictures; pictures made between them (and filtered ones)

        // NG13-FIX1: the number of slots is set when the pool is mapped, from the direct memory that is free then
        // (budget()), at most MAX_SLOTS. NG11-NG13 always took 24 slots (72 MB). On the console (NG13 report) the
        // app has about 255 MB of direct memory; a 1080p hardware decoder session needs 142.25 MB of it, the GPU's
        // drawing 40 MB and its motion search 16 MB. With 72 MB for the pool, every session with the GPU and
        // the hardware decoder ran out (sceKernelAllocateDirectMemory: 0x80020023), and the decoder fell back to
        // software (set-up code -3006).
        static constexpr int MAX_SLOTS = 24;
        static constexpr int MIN_SLOTS = 6;              // fewer: the pool is not used (pictures are copied as before)
        static constexpr size_t SLACK = 4096;            // after a picture: FFmpeg's and mpv's reads past the end
        // Kept free for the hardware decoder: the largest session the console measured (1920x1088, depth 4, 8 output
        // pictures: peak_direct_bytes 149159936), rounded up to 2 MB.
        static constexpr size_t DECODER_RESERVE = 144u << 20;
        // For the 2 MB rounding of the GPU's blocks and the decoder's 16 KB ones between them.
        static constexpr size_t MARGIN = 8u << 20;
        static constexpr size_t UNIT = 2u << 20;         // the pool's memory is a whole number of these

        struct Counts {
            uint64_t taken[KINDS] = {}, refused[KINDS] = {};   // frames made in the pool; asked for but not given
            int inUse[KINDS] = {}, peak[KINDS] = {};
            int quarantined = 0;
            int slots = 0, limit[KINDS] = {};   // NG13-FIX1: as mapped (0: not mapped)
            long long freeBefore = -1;          // largest free piece of direct memory when it was mapped (-1: unknown)
            size_t reserved = 0;                // what it left for the rest (drawing, motion search, decoder, margin)
            bool mapped = false, enabled = false;
        };

        // NG13-FIX1: how many slots of slotBytes fit in freeBytes (the largest free piece of direct memory) when
        // reserveBytes stay free for the rest: at most MAX_SLOTS, 0 when fewer than MIN_SLOTS or freeBytes unknown.
        static int budget(long long freeBytes, size_t reserveBytes, size_t slotBytes);

        // what each kind may hold of `slots`: the decoder's frames 10 of 24, the rest pictures made between them
        static int limitOf(Kind kind, int slots);

        // NG13-FIX1: the slot size the pool uses (the largest picture with SLACK)
        static size_t slotSize();

        // the app's one pool (for the console; tests make their own)
        static FramePool &shared();

        // Maps its memory the first time (it is never given back), then hands out slots until every enable() had its
        // disable() (the player's painter and the console test's may be open at once). NG13-FIX1: the first time,
        // as many slots as budget() gives with reserveBytes left free (the caller's own memory, which it maps
        // after this, the motion search's, DECODER_RESERVE and MARGIN). Called before the caller maps its own memory,
        // so the pool's block, which stays, lies at one end and does not split what is free for the others.
        bool enable(Device &device, size_t reserveBytes, std::string &error);

        // No new slots after the last one. Frames that use one stay valid until they are released.
        void disable();

        // Whether take() can give a slot of this size now (enabled, a size frameable() takes).
        static bool fits(int width, int height);

        // A slot for a w x h picture of `kind`, its planes as FrameLayout::of(w, h) from *base. -1: none (off, the
        // size, or this kind has all its slots).
        int take(Kind kind, int width, int height, uint8_t **base);

        // The slot comes back (any thread, once per take()).
        void give(int slot);

        // A slot the graphics processor may still write (work that never ended): never handed out again.
        void quarantine(int slot);

        // The slot that holds image exactly as take() laid it out (every plane where FrameLayout puts it, with its
        // pitch), -1 when it is not a frame of the pool.
        int find(const enhance::Image &image) const;

        // the slot that starts at base (-1: none)
        int slotAt(const uint8_t *base) const;

        uint8_t *data(int slot) const { return memory.data + (size_t) slot * slotBytes; }

        size_t bytesPerSlot() const { return slotBytes; }

        Counts counts() const;

        // NG13-FIX1: one line for the log when the decoder finds too little direct memory: the largest free piece,
        // what `device` has mapped, the pool's part and its slots in use (device may be nullptr)
        std::string memoryNote(Device *device) const;

    private:
        mutable std::mutex mutex;
        Memory memory;               // slots * slotBytes, mapped once
        size_t slotBytes = 0;
        int slots = 0;               // NG13-FIX1: as budgeted when mapped
        int enabled = 0;             // enable() calls without their disable()
        int8_t owner[MAX_SLOTS] = {};    // 0 free, else 1 + the kind that uses it
        bool quarantined[MAX_SLOTS] = {};   // never handed out again
        Counts c;
    };

    // The app (frame_pool_av.cpp, FFmpeg's frames): the video processing makes its frames in FramePool::shared()
    // while it is enabled. The hardware decoder does so on its own (v7hw_buffer).
    void useFramePoolForPictures();
}

#endif // PS4IPTV_PLAYER_GPU_FRAME_POOL_H
