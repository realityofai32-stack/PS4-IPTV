#include "audio_watch.h"

#include <cstdint>
#include <cstdio>
#include <mutex>

#include "clock.h"
#include "thread_tuning.h"

#ifdef __PS4__
#include <SDL2/SDL.h>
#endif

namespace audiowatch {

    namespace {
        std::mutex mutex;   // the sound thread writes (about 47 times a second), the player reads (4 times a second)
        Thread threadState;
        Feed feedState;
        int port = -1;          // the output SDL opened last
        double readyAt = -1;    // when the output last said it is ready for the next buffer
    }

    Thread thread() {
        std::lock_guard<std::mutex> l(mutex);
        return threadState;
    }

    Feed feed() {
        std::lock_guard<std::mutex> l(mutex);
        return feedState;
    }

    double fedShare(const Feed &from, const Feed &to) {
        if (from.opens != to.opens || from.last < 0 || to.last - from.last < 1.0 || to.rate == 0) {
            return -1;
        }
        return (to.seconds() - from.seconds()) / (to.last - from.last);
    }

    std::string describe(const Thread &t) {
        if (t.starts == 0) {
            return "";
        }
        char text[160];
        snprintf(text, sizeof(text), "priority %d at start, %d after SDL, %d now (%s), %ld thread(s)", t.before,
                 t.bySdl, t.now, t.raised ? "set by V7" : "V7 could not set it", t.starts);
        return text;
    }

#ifdef __PS4__
    namespace {
        void opened(int handle, unsigned grain, unsigned rate) {
            std::lock_guard<std::mutex> l(mutex);
            const long opens = feedState.opens + 1;
            feedState = Feed();
            feedState.opens = opens;
            feedState.grain = grain;
            feedState.rate = rate;
            port = handle;
            readyAt = -1;
        }

        void output(int handle, bool buffer, double called, double returned, int result) {
            std::lock_guard<std::mutex> l(mutex);
            if (handle != port || result < 0) {
                return;
            }
            if (!buffer) {
                readyAt = returned;   // SDL's WaitDevice: the output takes the next buffer now
                return;
            }
            Feed &f = feedState;
            const double one = f.bufferMs();
            if (readyAt >= 0) {
                const double fill = (called - readyAt) * 1000;
                f.slowFills += fill > one / 2;
                if (fill > f.worstFillMs) f.worstFillMs = fill;
            }
            if (f.last >= 0) {
                const double gap = (returned - f.last) * 1000;
                if (gap > f.worstMs) f.worstMs = gap;
                if (one > 0 && gap > 1.5 * one) {
                    f.late++;
                    f.lateMs += gap - one;
                }
            } else {
                f.first = returned;
            }
            f.buffers++;
            f.last = returned;
            readyAt = -1;
        }
    }
#endif
}

#ifdef __PS4__
// The linker sends SDL's calls here (CMakeLists.txt: --wrap); the __real_ names are the originals.
extern "C" {
    int __real_SDL_SetThreadPriority(SDL_ThreadPriority priority);
    int32_t __real_sceAudioOutOpen(int32_t user, int32_t type, int32_t index, uint32_t length, uint32_t rate,
                                   uint32_t format);
    int32_t __real_sceAudioOutOutput(int32_t handle, const void *data);

    // SDL asks TIME_CRITICAL only for its sound thread (SDL_RunAudio, at its start)
    int __wrap_SDL_SetThreadPriority(SDL_ThreadPriority priority) {
        if (priority != SDL_THREAD_PRIORITY_TIME_CRITICAL) {
            return __real_SDL_SetThreadPriority(priority);
        }
        const int before = threads::current();
        const int result = __real_SDL_SetThreadPriority(priority);
        const int bySdl = threads::current();
        const bool raised = threads::setCurrent(audiowatch::AUDIO_PRIORITY);
        const int now = threads::current();
        {
            std::lock_guard<std::mutex> l(audiowatch::mutex);
            audiowatch::Thread &t = audiowatch::threadState;
            t.starts++;
            t.before = before;
            t.bySdl = bySdl;
            t.now = now;
            t.raised = raised;
        }
        return raised ? 0 : result;
    }

    int32_t __wrap_sceAudioOutOpen(int32_t user, int32_t type, int32_t index, uint32_t length, uint32_t rate,
                                   uint32_t format) {
        const int32_t handle = __real_sceAudioOutOpen(user, type, index, length, rate, format);
        if (handle >= 0) {
            audiowatch::opened(handle, length, rate);
        }
        return handle;
    }

    int32_t __wrap_sceAudioOutOutput(int32_t handle, const void *data) {
        const double called = clockx::monotonic();
        const int32_t result = __real_sceAudioOutOutput(handle, data);
        audiowatch::output(handle, data != nullptr, called, clockx::monotonic(), result);
        return result;
    }
}
#endif
