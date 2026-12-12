// NG20-FIX1: mpv's colour mapping (colour.cl) for whole pictures on the console's graphics processor.
//
// The console reported FFmpeg's colorspace filter at 8 pictures a second on a 1080p film (~118 ms a picture on one of its
// cores), and colour.cl on the processor would take ~140 ms. On the graphics processor a 1080p picture is a few ms of
// its time; the processor only copies the picture in and the result out (~1.3 + 1.2 ms for 8 bits, ~2.6 + 1.2 ms for
// 10 bits) and waits. The program shares the queue with the app's drawing and the video processing (gpu::Painter): one
// submission a picture, as the restoration's.
//
// States (as the drawing's, gpu/painter.h):
//   Checking  the first CHECKS pictures of a file: some rows are converted by the processor as well (colour_cpu.h) and
//             compared (within MAX_DIFFERENCE levels: the GPU's reciprocal may round where the processor divides);
//   Working   one picture in RECHECK is compared as before;
//   Slow      the file's pictures took longer than SLOW_SHARE of their time on average: not used again for this file
//             (the player shows it as before NG20-FIX1: described as BT.709, or the console's HDR10 shader). NG28FIX1K2:
//             never for a halved picture (fit): without the graphics processor a 4K picture is halved, or drawn whole,
//             by the processor, both slower (the owner's NG28FIX1K console run: John Wick 3, 3840x1600 10-bit, played at
//             0.88-1.0 of real time halved here, 0.77-0.84 drawn whole after a Slow verdict that came only while
//             motion smoothing warmed up on the same graphics processor). Over its share it is counted (overShare);
//   Broken    a wrong pixel, a refused command, or work that did not end: never used again until the app ends. After
//             work that did not end the memory is kept (the graphics processor may still use it), and the device is
//             marked stuck, as the painter does.
// Memory (direct memory, ~12 MB) is mapped for a file and given back when it ends: the hardware decoder of a later
// H.264 file needs it.
// NG28 ("fit"): a picture larger than 1920x1088 (4K) can be halved in both directions on the way (colour.cl's
// colourFit, its checks against the processor's fitRows): 1920x1088 at most out, so that V7's processing (smoothing,
// restoration) and the renderer get a picture of the screen's size. Its memory is sized for the picture (~28 MB for
// 10-bit 3840x2160) and given back as the other's; a map the console refuses means the file plays as before NG28.

#ifndef PS4IPTV_PLAYER_COLOUR_COLOUR_GPU_H
#define PS4IPTV_PLAYER_COLOUR_COLOUR_GPU_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "../gpu/device.h"
#include "colour_tables.h"

namespace colourgpu {

    enum class State { Closed, Checking, Working, Slow, Broken };

    const char *stateName(State s);

    struct Stats {
        State state = State::Closed;
        std::string reason;        // Slow / Broken: why
        long pictures = 0;         // converted by the graphics processor (this file)
        long checked = 0;          // of them compared with the processor's rows
        int largestDifference = 0; // in levels, over all compared rows
        double wallMeanMs = 0, wallP95Ms = 0, wallWorstMs = 0;   // a picture: copy in, the work, copy out
        double copyInMs = 0, copyOutMs = 0, waitMs = 0;          // means
        double gpuMeanMs = 0;      // the graphics processor's own clock (about 100 MHz on the console)
        double intervalMs = 0;     // the pictures' own time (mean)
        long overShare = 0;        // NG28FIX1K2: halved pictures whose mean of WINDOW was over SLOW_SHARE (kept: fit)
        double overWorstMs = 0;    // ... the highest such mean
    };

    // a 4:2:0 picture: three planes with their strides (bytes)
    struct Picture {
        const uint8_t *plane[3] = {nullptr, nullptr, nullptr};
        int stride[3] = {0, 0, 0};
    };

    struct Output {
        uint8_t *plane[3] = {nullptr, nullptr, nullptr};
        int stride[3] = {0, 0, 0};
    };

    class Converter {
    public:
        static constexpr int CHECKS = 3, RECHECK = 120, MAX_DIFFERENCE = 2, CHECK_ROWS = 8;   // chroma rows
        static constexpr int MAX_WIDTH = 1920, MAX_HEIGHT = 1088;
        static constexpr int WINDOW = 24;              // pictures in the slow check's mean
        static constexpr int PUBLISH_EVERY = 8;        // pictures between two updates of stats() (and at changes)
        // of the pictures' own time: mpv's core thread runs the filters and also takes each decoded picture and queues
        // it for the screen; above this share a 1080p50 file would fall behind
        static constexpr double SLOW_SHARE = 0.7;
        static constexpr double TIMEOUT = 1.0;         // seconds for one picture, and at least ...
        static constexpr int TIMEOUT_LOOKS = 500;      // ... so often looked at (the clock may jump: rest mode)

        explicit Converter(gpu::Device *device) : device(device) {}
        ~Converter();

        // can the graphics processor convert pictures of this kind? (why: when not)
        static bool fits(int width, int height, int depth, std::string &why);

        // NG28: the size a picture larger than MAX_WIDTH x MAX_HEIGHT is halved to (the source's last columns / rows
        // that do not make a whole output block are left out: width a multiple of 8, height of 2 out). false: it is
        // not larger, or too large even halved (why)
        static bool fitSize(int width, int height, int &outWidth, int &outHeight, std::string &why);

        // A file's pictures: tables for its description, its size. false: not usable (why), nothing is kept.
        // fit (NG28): halved on the way (fitSize; width x height are the source's)
        bool begin(const colourmap::Tables &tables, int width, int height, std::string &why, bool fit = false);

        // One picture (depth as begin's tables say). interval: its own time in seconds (0: not known).
        // false: not converted; error says why; state() tells whether the converter is still usable.
        bool convert(const Picture &in, const Output &out, double interval, std::string &error);

        // the file ended: its memory goes back (unless the graphics processor may still use it)
        void end();

        // what the last picture left (never waits for one being converted: the drawing thread asks)
        State state();
        Stats stats();

        // never usable again in this run of the app (Broken, or the device is stuck)
        bool broken();

    private:
        gpu::Device *device;
        std::mutex mutex;              // the work: begin, convert, end
        std::mutex published;          // `snapshot` only
        Stats snapshot;
        gpu::Memory control, shared;
        bool keepMemory = false;
        State st = State::Closed;
        std::atomic<bool> everBroken{false};
        std::string reason;
        std::vector<float> tables;
        uint32_t flags = 0;
        int width = 0, height = 0, bytes = 1;   // the output's size (the picture's, unless fit)
        bool fit = false;                      // NG28: halved on the way
        int srcWidth = 0, srcHeight = 0;       // what is read of the source (twice the output's when fit)
        size_t outAt = 0;                      // in `shared`: the result, after the picture in
        uint32_t serial = 0;
        long pictures = 0, checked = 0;
        long overShare = 0;          // NG28FIX1K2 (Stats)
        double overWorst = 0;
        int largest = 0;
        std::vector<double> walls, window;
        double copyIn = 0, copyOut = 0, waited = 0, gpuMs = 0, intervals = 0;
        long intervalCount = 0;
        std::vector<uint8_t> twin;   // the processor's rows (an output-sized picture)

        void publish();   // the numbers into `snapshot` (with `mutex` held)
        bool mapMemory(size_t sharedBytes, std::string &why);
        void unmapMemory();
        void fail(State s, const std::string &why);
        bool send(uint64_t &ticks, std::string &error);
        bool check(std::string &error);
    };

    // The console's converter (the graphics processor's), nullptr where there is none (the PC).
    Converter *console();
}

#endif // PS4IPTV_PLAYER_COLOUR_COLOUR_GPU_H
