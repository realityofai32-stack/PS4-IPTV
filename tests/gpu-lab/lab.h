// SPDX-License-Identifier: GPL-3.0-only
// The GPU lab's steps, in order. Every step is written to disk before it starts (app/console_test.h): one that closed
// the lab is marked and never run again by itself; the rest goes on at the next start.

#pragma once

#include <string>

namespace lab {

    enum class End {
        Finished,       // every step has ended
        RestartConsole  // work on the GPU never ended: nothing may be sent before the console is restarted
    };

    // how much of the repetitions is done, in percent (the console: all)
    extern int percent;

    End run(const std::string &build);
}
