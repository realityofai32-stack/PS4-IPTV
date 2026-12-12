// What drawing on a graphics processor needs from the system. device_ps4.cpp: the console. The PC tests have a simulated
// one that reads the real packets (tests/v7-ng6/test_painter.cpp).

#ifndef PS4IPTV_PLAYER_GPU_DEVICE_H
#define PS4IPTV_PLAYER_GPU_DEVICE_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace gpu {

    struct Memory {
        uint8_t *data = nullptr;   // the same address for both processors
        size_t bytes = 0;
        int64_t physical = -1;
    };

    class Device {
    public:
        // Work never ended: nobody sends anything to this device any more, until the app ends.
        std::atomic<bool> stuck{false};

        // NG13-FIX1: bytes of direct memory this device has mapped and not yet given back (for the diagnostics)
        std::atomic<long long> mappedBytes{0};

        virtual ~Device() = default;

        // Finds the driver. Nothing is sent. error: what is missing
        virtual bool open(std::string &info, std::string &error) = 0;

        // fast: the graphics processor's own memory, which the processor writes quickly but reads very slowly (about
        // 60 ms for 3 MB on the console): for commands, never for pictures. Otherwise cached memory both see.
        virtual bool map(bool fast, size_t bytes, Memory &memory, std::string &error) = 0;

        virtual bool unmap(Memory &memory) = 0;

        // NG13-FIX1: the largest piece of direct memory that is free now, in bytes (-1: not known). The frame pool's
        // budget (frame_pool.h) and the diagnostics when the hardware decoder finds too little.
        virtual long long freeDirectBytes() { return -1; }

        // Work for the queue that the app's own drawing uses as well, done in order. 0: accepted.
        virtual int submit(const uint32_t *words, uint32_t bytes) = 0;

        virtual void fence() = 0;   // what the processor wrote is visible to the graphics processor

        virtual double seconds() = 0;   // real time

        virtual void sleep(unsigned microseconds) = 0;
    };

    // The console's, nullptr everywhere else.
    Device *systemDevice();
}

#endif // PS4IPTV_PLAYER_GPU_DEVICE_H
