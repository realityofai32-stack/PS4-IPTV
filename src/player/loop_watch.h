// NG13-FIX2: which part of the main loop's pass makes a picture miss its refresh.
//
// The NG13-FIX1 console report: at Match screen (as many pictures a second as the screen shows), mpv dropped 11-14
// pictures a minute while the video processing kept up (load 14-41 %), in hardware and software decoding alike. The
// main loop made 3579 passes in 60 s against 3596 refreshes: about every 10 s a pass took 2-6 refreshes (longest
// swap gap 99.8 ms). A picture shown late stays late at that rate until mpv drops one (tests/v7-ng3/test_pacing.cpp
// reproduces this with real mpv on the PC). So every long pass costs one repeated picture now and a dropped one later.
// The report cannot say what the long pass was doing. This records it, per playback, for the session log and the
// console test: the time of each part of a pass, the passes longer than 1.5 refreshes, and where their time went.
//
// Main thread only (the loop and the video texture). Costs a clock read per part of a pass.

#ifndef PS4IPTV_PLAYER_LOOP_WATCH_H
#define PS4IPTV_PLAYER_LOOP_WATCH_H

#include <array>
#include <cstdint>
#include <string>

namespace loopwatch {

    enum Phase {
        INPUT,          // libcross2d's update before the app's logic (SDL events, pads, scene geometry)
        SCREENS,        // the app's logic other than below: keys, held keys, navigation, toasts, screen ticks
        JOBS,           // completed background jobs (their main-thread part)
        IMAGES,         // new image textures
        NATIVE,         // the hardware decoder's main-thread services (v7hw::pump)
        PLAYER,         // mpv's events and statistics (Playback::update)
        VIDEO_RENDER,   // mpv_render_context_render
        VIDEO_WAIT,     // waiting for the picture's target time before the swap
        DRAW_SWAP,      // the rest of the draw pass: scene update and drawing, then the swap (waits for the screen)
        PHASES
    };

    const char *name(Phase p);

    struct Stall {
        double at = 0;      // seconds since recording began
        double ms = 0;
        std::array<double, PHASES> phaseMs{};
        bool video = false; // a new video picture was rendered in that pass

        Phase largest() const;
    };

    // The record of one playback (testable without the app).
    class Record {
    public:
        static constexpr int WORST = 8;

        void reset(double refreshMs);

        // one finished pass
        void add(double at, const std::array<double, PHASES> &phaseMs, bool video);

        uint64_t passes() const { return count; }

        uint64_t stalls() const { return slow; }

        double threshold() const { return limitMs; }

        const std::array<double, PHASES> &stallMs() const { return inStalls; }

        const std::array<uint64_t, PHASES> &largestCounts() const { return largestIn; }

        // the WORST longest, in the order they happened
        std::array<Stall, WORST> worst(int &n) const;

        // one line: "NG13-FIX2 main loop: ..."
        std::string summary() const;

    private:
        double limitMs = 25;
        uint64_t count = 0, slow = 0;
        std::array<double, PHASES> inStalls{};
        std::array<uint64_t, PHASES> largestIn{};
        std::array<Stall, WORST> longest{};
        int kept = 0;
    };

    // The app's one record (main thread). startRecording at each new video, after the screen's refresh is known.
    void startRecording(double refreshHz);
    void stopRecording();
    bool recording();
    const Record &current();

    // NG13-FIX3: the log's writer thread since recording began: the time the main thread no longer spends on log lines
    std::string logWriterSummary();

    // The parts of the pass, in this order: beginPass, then each mark(p) closes phase p (time since the previous mark),
    // video() adds the video texture's own times (inside the draw pass), endPass closes DRAW_SWAP.
    void beginPass();
    void mark(Phase p);
    void video(double renderMs, double waitMs);
    void endPass();
}

#endif // PS4IPTV_PLAYER_LOOP_WATCH_H
