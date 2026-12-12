// NG28FIX1K2: the console's sound thread, and what it gives the sound output (docs/ng28fix1k2/README.md).
//
// The owner's NG28FIX1K console run (2026-12-12): a 4K HEVC film streamed at 88-99 % of real time, scene by scene,
// with no dropped picture, sound and picture together (A/V within 7 ms) and no underrun of mpv's sound buffer. The
// clock that ran slow was the sound's: mpv shows pictures by it (video-sync=audio), and it advances only as fast as
// the console's sound output takes buffers. SDL's PS4 output (SDL 2.0.18, PS4AUD) keeps a single 2048-sample buffer
// (42.7 ms at 48 kHz) ahead of the hardware, filled by SDL's sound thread from mpv's callback: a thread that wakes
// late leaves the output without a buffer, a gap no counter showed, and the sound clock falls behind real time.
//
// SDL raises that thread with SDL_SetThreadPriority(TIME_CRITICAL), which asks pthread_setschedparam for
// sched_get_priority_max() of the thread's policy. The console's own scale (256 runs first .. 767 last, 700 for every
// thread that does not ask, among them the decoder's six) is not that of POSIX, and what that call gives on the
// console is not known. V7 now sets the sound thread itself to AUDIO_PRIORITY, logs what it was before, what SDL made
// of it and what it is now, and counts what the thread gives the output: buffers a second against real time, buffers
// that came late, the longest time between two.
//
// The calls are SDL's own, through the linker (--wrap: SDL_SetThreadPriority, sceAudioOutOpen, sceAudioOutOutput,
// CMakeLists.txt); a PC has none of them and reports nothing.

#ifndef PS4IPTV_PLATFORM_AUDIO_WATCH_H
#define PS4IPTV_PLATFORM_AUDIO_WATCH_H

#include <string>

namespace audiowatch {

    // The sound thread's priority: before every other thread of the app (700 and later: mpv, the decoder, drawing,
    // downloads), well after the system's first ones. Its work is one buffer copied from mpv about 23 times a second.
    constexpr int AUDIO_PRIORITY = 480;

    struct Thread {
        long starts = 0;        // sound threads started (SDL starts one for each opening of the sound output)
        int before = -1;        // the last one's priority when it started (-1: not known)
        int bySdl = -1;         // ... after SDL's own request
        int now = -1;           // ... after V7's
        bool raised = false;    // V7 set AUDIO_PRIORITY
    };

    struct Feed {
        long opens = 0;                     // sound outputs opened (the counters below are the last one's)
        unsigned grain = 0, rate = 0;       // samples a buffer, and a second
        unsigned long long buffers = 0;     // given to the output
        double first = -1, last = -1;       // clockx::monotonic() when the first / last of them was taken
        unsigned long long late = 0;        // two buffers taken further apart than 1.5 buffers' time
        double lateMs = 0;                  // their time beyond one buffer's
        double worstMs = 0;                 // the longest time between two buffers
        unsigned long long slowFills = 0;   // fills (mpv's callback, from the output's "ready") over half a buffer's time
        double worstFillMs = 0;
        double bufferMs() const { return rate > 0 ? 1000.0 * grain / rate : 0; }
        double seconds() const { return rate > 0 ? (double) buffers * grain / rate : 0; }   // sound given
    };

    Thread thread();
    Feed feed();

    // Sound given against real time between two feeds of the same output: 1 = real time; < 0: not known (another
    // output, or under a second between them)
    double fedShare(const Feed &from, const Feed &to);

    // "priority 700 at start, 767 after SDL, 480 now (set by V7), 1 thread(s)" ("" on a PC, or no thread yet)
    std::string describe(const Thread &t);
}

#endif // PS4IPTV_PLATFORM_AUDIO_WATCH_H
