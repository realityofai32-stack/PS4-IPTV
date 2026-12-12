// Thread priorities for work that must never hold up playback.

#ifndef PS4IPTV_PLATFORM_THREAD_TUNING_H
#define PS4IPTV_PLATFORM_THREAD_TUNING_H

#include <string>

namespace threads {

    // Priorities of the PS4: 700 is what every thread gets that does not ask, a higher number runs later (256 .. 767).
    constexpr int FEEDER = 720, WORKER = 730;

    // Finds the system's functions for background(). Called before the first thread that uses it starts: new threads
    // then do not all do this slow work at the same moment.
    void prepare();

    // The calling thread runs below the app's other threads from now on: sound, decoding (its own threads run at 700),
    // mpv and drawing take the processor first. false (and nothing changed) where this is not possible; on a PC only
    // with V7_PC_PRIORITIES=1 (presentation tests), otherwise false.
    bool background(int priority);

    // "priority 730, processors 0x3f" of the calling thread (diagnostics; "-" on a PC)
    std::string describe();

    // NG28FIX1K2: the calling thread's priority (-1: not known, and on a PC)
    int current();

    // NG28FIX1K2: the calling thread at this priority (256 .. 767). false: nothing changed (and on a PC)
    bool setCurrent(int priority);

    // NG17-FIX1: while it lives, a background thread runs at the app's default priority (DEFAULT), and then at its own
    // again. For a worker that only waits for the graphics processor and sends it the next work: at 730 its wake-ups
    // came late whenever the processors were busy (the console's NG17 report: the GPU's end seen tens of ms late, the
    // GPU idle meanwhile). Nothing changes for a thread at DEFAULT or above, where priorities cannot be set, and on a
    // PC unless V7_PC_PRIORITIES=1.
    constexpr int DEFAULT = 700;

    class Prompt {
    public:
        explicit Prompt(bool on = true);

        ~Prompt();

        Prompt(const Prompt &) = delete;

        Prompt &operator=(const Prompt &) = delete;

        bool raised() const { return old >= 0; }

    private:
        int old = -1;   // the priority to go back to (-1: nothing was changed)
    };
}

#endif // PS4IPTV_PLATFORM_THREAD_TUNING_H
