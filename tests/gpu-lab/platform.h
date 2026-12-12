// SPDX-License-Identifier: GPL-3.0-only
// Everything the lab needs from the system. platform_ps4.cpp: the console. fake_gpu.cpp: the PC tests, with a
// simulated GPU that reads the real packets.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace platform {

    struct Memory {
        uint8_t *data = nullptr;   // the same address for the processor and the GPU
        size_t bytes = 0;
        int64_t physical = -1;
    };

    // both may read and write it. garlic: the GPU's fast memory, not cached by the processor (reading it is slow);
    // otherwise the processor's cached memory, which both see
    bool map(bool garlic, size_t bytes, Memory &memory, std::string &error);

    bool unmap(Memory &memory);

    void fence();   // what the processor wrote is visible to the GPU

    // Written before anything else happens: even a failure while starting leaves a trace.
    void breadcrumb(const char *text);

    // The graphics driver (GnmDriver). The functions below only work after this has succeeded; what is missing is in
    // `error` (required) or `info` (the queue's functions).
    bool openDriver(std::string &info, std::string &error);

    bool hasQueueFunctions();

    int defaultState(uint32_t *words, uint32_t count);

    int submit(const uint32_t *words, uint32_t bytes);

    int submitDone();

    int mapQueue(uint32_t pipe, uint32_t queue, void *ring, uint32_t ringWords, uint32_t *readPointer);

    void doorbell(uint32_t queue, uint32_t nextWord);

    int unmapQueue(uint32_t queue);

    double seconds();   // real time

    void sleep(unsigned microseconds);

    bool proConsole();

    std::string system();   // for the log: firmware, model

    std::string dataDir();   // with a slash at the end

    std::vector<std::string> usbDrives();   // with a slash at the end

    bool notify(const std::string &text);

#ifdef V7_GPU_RECOVERY
    // The recovery executable records native operation boundaries to disk.
    bool trace(const char *format, ...);
    void exitToMenu();
#else
    inline bool trace(const char *, ...) { return true; }
#endif

    // A window drawn by the console's OpenGL library (Piglet), like V7's own. One picture per screen refresh.
    bool openWindow(std::string &error);

    // Draws a picture and shows it. Every 30th one reads its pixels back and compares them. `beforeShow` runs after
    // the drawing commands and before the picture is shown.
    bool drawPicture(int number, void (*beforeShow)(void *), void *user, std::string &error);

    bool windowOpen();
}
