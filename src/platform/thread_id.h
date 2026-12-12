// A number for every thread of the program: never 0, never -1 and never used again while the program runs.

#ifndef PS4IPTV_PLATFORM_THREAD_ID_H
#define PS4IPTV_PLATFORM_THREAD_ID_H

#include <cstdint>

namespace threads {

    // Safe at any time, also before main() and inside the C++ runtime: no locks, no allocation, no guarded static.
    uint32_t id();
}

#endif // PS4IPTV_PLATFORM_THREAD_ID_H
