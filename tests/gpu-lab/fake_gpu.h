// SPDX-License-Identifier: GPL-3.0-only
// The PC's stand-in for the console (platform.h): a GPU that reads the real packets and runs the real kernels (compiled
// as C++). It refuses what real hardware would do wrong, and can be told to fail. It proves the lab's logic and its
// packets' structure, nothing about the PS4's GPU.

#pragma once

#include <string>

namespace fake {

    struct Faults {
        int hangAt = 0;             // this submission (from 1) never ends
        int exitAt = 0;             // ... ends the process, like a crash
        int submitErrorAt = 0;      // ... is refused by the driver
        std::string wrongKernel;    // one bit of this kernel's result is wrong
        int wrongDispatch = 0;      // one bit of the result of this kernel of a list (from 1) is wrong: from 5 on it
                                    // only shows in the whole chain, not in a step for one kernel
        bool writeOutside = false;  // fill also writes the word behind its range
        int state = 0;              // the default state: 1 = all zero, 2 = its last packet is too long
        bool noClock = false;       // the GPU's clock is not written
        bool noQueue = false;       // no compute queue
        int drawErrorAt = 0;        // this picture (from 1) cannot be drawn
        bool noDriver = false;      // its module cannot be loaded
        bool noQueueFunctions = false;
        bool noWindow = false;
        bool pro = false;
    };

    extern Faults faults;
    extern std::string data;        // the data folder, with a slash
    extern std::string usb;         // a drive, or ""
    extern std::string problem;     // the first thing real hardware would have done wrong
    extern int submissions, dispatches, queueSubmissions, pictures;

    void reset();                   // everything above except the folders (and memory the lab kept)

    int memoryInUse();              // blocks the lab has not given back
}
