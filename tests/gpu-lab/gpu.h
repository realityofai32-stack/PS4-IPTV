// SPDX-License-Identifier: GPL-3.0-only
// Runs the lab's kernels on the GPU: one list of work at a time, which is checked, sent and waited for.

#pragma once

#include <string>
#include <vector>

#include "kernels_gen.h"
#include "platform.h"
#include "pm4.h"

namespace gpu {

    struct Options {
        // start with the driver's default state. Without it nothing but compute registers is changed, so another
        // user of the same queue (Piglet) keeps its own state.
        bool state = true;
        bool done = true;       // sceGnmSubmitDone() afterwards. Piglet calls it itself for every picture.
        bool queue = false;     // a compute queue of its own (openQueue())
        bool trace = true;      // use a durable stage boundary instead when timing a verified command list
    };

    class Gpu {
    public:
#ifdef __PS4__
        static constexpr double timeout = 10;
#else
        static inline double timeout = 10;   // seconds (the PC tests of a hanging GPU shorten it)
#endif

        // Memory, the kernels' code and the driver's default state, which must be a list of valid packets.
        // Nothing is sent to the GPU.
        bool open(std::string &error);

        // Gives the memory back, unless work never ended (the GPU may still use it).
        bool close();

        bool isOpen() const { return control.data != nullptr; }

        // A list of work never ended. The GPU may still use its memory: nothing is sent or freed any more.
        bool stuck() const { return hung; }

        void begin(const Options &options = Options());

        // Work that starts when the earlier work of this list is done and sees its results.
        template<typename Args>
        void dispatch(const gpukernels::Kernel &kernel, const Args &args, uint32_t groupsX, uint32_t groupsY = 1) {
            add(kernel, &args, sizeof(args), groupsX, groupsY);
        }

        bool run(std::string &error);

#ifdef V7_GPU_RECOVERY
        void dispatchEnd();
        uint32_t *scratch() { return word(RESULTS_AT + 1024); }
#endif

        // Of the last run: the GPU's time (0 before calibrate()), and the processor's from sending it to seeing its end
        double gpuSeconds() const { return clockHz > 0 ? (double) (stamps[1] - stamps[0]) / clockHz : 0; }

        double waited() const { return waitSeconds; }

        // Compares the GPU's clock with the real time (about 0.4 s).
        bool calibrate(std::string &error);

        double clock() const { return clockHz; }

        bool openQueue(std::string &error);

        bool closeQueue(std::string &error);

        const std::string &stateInfo() const { return stateText; }

    private:
        static constexpr size_t CONTROL_BYTES = 4u << 20, CODE_AT = 0, COMMANDS_AT = 1u << 20,
                COMMAND_WORDS = 64 * 1024, ARGUMENTS_AT = 3u << 19, ARGUMENT_BYTES = 128 * 1024, ARGUMENT_SLOT = 256,
                RESULTS_AT = 7u << 18, RING_AT = 2u << 20, RING_WORDS = 256 * 1024, STATE_WORDS = 256;

        platform::Memory control;
        pm4::Commands commands;
        Options options;
        std::vector<uint32_t> state;
        std::string stateText, broken;
        size_t argumentsUsed = 0, ringUsed = 0;
        uint32_t serial = 0, queueId = 0;
        bool hung = false;
        uint64_t stamps[2] = {};
        double clockHz = 0, waitSeconds = 0;

        uint64_t address(size_t at) const { return (uint64_t) (uintptr_t) (control.data + at); }

        uint32_t *word(size_t at) { return reinterpret_cast<uint32_t *>(control.data + at); }

        void add(const gpukernels::Kernel &kernel, const void *args, size_t bytes, uint32_t groupsX, uint32_t groupsY);
        void dispatchRegisters(const gpukernels::Kernel &kernel, const uint32_t *user, uint32_t groupsX, uint32_t groupsY);
    };
}
