// The console test's measurement of drawing on the graphics processor (player/gpu/painter.h), on real pictures.
// Nothing here needs FFmpeg or a console: the PC tests run it with a simulated device.

#ifndef PS4IPTV_PLAYER_BENCH_GPU_BENCH_H
#define PS4IPTV_PLAYER_BENCH_GPU_BENCH_H

#include <atomic>
#include <string>
#include <vector>

#include "../gpu/painter.h"
#include "speed_bench.h"

namespace bench {

    struct GpuSpeed {
        std::string problem;                        // "" = every picture was the same, and all of them were drawn by it
        int compared = 0;                           // pictures drawn by both, every byte the same
        enhance::Timings processor, graphics;       // ms: the last step of one picture, alone
        double processorPairs = 0, graphicsPairs = 0;   // pairs a second with all threads
        gpu::PainterStats stats;
    };

    // painter must be open. At least `pictures` are compared, then each way runs for `seconds` with `threads`.
    GpuSpeed measureGpu(const Pictures &p, gpu::Painter &painter, int pictures, int threads, double seconds,
                        const std::atomic<bool> &cancel);

    // NG11: the same drawing with every frame in the painter's frame pool (painter.framePool(), enabled by its open):
    // the sources read where they are, each picture drawn straight into its frame. Every picture is compared with the
    // processor's, byte for byte.
    struct InPlaceSpeed {
        std::string problem;                        // "" = every picture the same, and some were drawn in place
        int pictures = 0;                           // drawn by the GPU and compared
        uint64_t direct = 0, inPlace = 0;           // pictures drawn into their frame; sources read where they are
        enhance::Timings graphics;                  // ms: the last step of one picture, alone (as GpuSpeed::graphics)
    };

    // painter must be open and working (after measureGpu). At least `pictures` pictures.
    InPlaceSpeed measureInPlace(const Pictures &p, gpu::Painter &painter, int pictures, const std::atomic<bool> &cancel);

    // NG9: the motion search on the graphics processor against the processor's own
    struct GpuMotionSpeed {
        std::string problem;                        // "" = every vector, cost and picture the same, and it searched
        int pairs = 0;                              // searched by both: the same scene, every vector and cost the same
        int fromGpu = 0;                            // ... of them with the graphics processor's vectors
        int pictures = 0;                           // drawn (by the GPU) from its vectors: every byte as the processor's
        // one pair's search on one thread with nothing beside it (high quality, ms): all of it, and the processor's
        // own work in it (all of it but the waiting for the graphics processor)
        enhance::Timings processorSearch, graphicsSearch, graphicsWork;
        // pairs a second with all threads, both drawing on the GPU: searched by the processor, by the GPU (where it
        // has a place free, else by the processor); the processors' work per pair (ms: search and pictures, without
        // the waiting for the GPU) and the share of pairs the GPU searched
        double processorPairs = 0, graphicsPairs = 0, processorPairWork = 0, graphicsPairWork = 0, graphicsShare = 0;
        gpu::MotionStats stats;
    };

    // painter must be open with its motion search (setMotionSearch). sets: pictures of a few scenes, of one size;
    // the first is also used for the speed with all threads. Each way runs for `seconds`.
    GpuMotionSpeed measureGpuMotion(const std::vector<const Pictures *> &sets, gpu::Painter &painter, int threads,
                                    double seconds, const std::atomic<bool> &cancel);

    // NG18: Picture Restoration on the graphics processor (painter.restore()) against the processor's twin of the same
    // program (restoration.cpp), whole pictures, every byte; then its cost per picture at the weakest and the strongest
    // strength and at the one the pictures' own measurement chooses.
    struct GpuRestoreSpeed {
        std::string problem;                        // "" = every picture the same, and all of them restored
        int compared = 0;                           // whole pictures restored by both, every byte the same
        enhance::Timings weakest, strongest, chosen;   // ms: the GPU's commands of one picture (sent until done)
        enhance::Timings whole;                     // ms: a whole call (with its copies), at the strongest
        enhance::Timings measure;                   // ms: the processor's measurement of one picture's defects
        restoration::Strength measured;             // what the measurement of the first picture chose
        restoration::Defects defects;
        gpu::RestoreStats stats;
    };

    // painter must be open. `timed` pictures at each strength.
    GpuRestoreSpeed measureGpuRestore(const Pictures &p, gpu::Painter &painter, int timed,
                                      const std::atomic<bool> &cancel);
}

#endif // PS4IPTV_PLAYER_BENCH_GPU_BENCH_H
