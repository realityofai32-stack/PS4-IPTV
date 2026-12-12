// SPDX-License-Identifier: GPL-3.0-only

#include "gpu.h"

#include <cstdio>
#include <cstring>
#include <emmintrin.h>

namespace gpu {

#ifdef V7_GPU_RECOVERY
    // LLVM's GFX7 encoding for s_endpgm. A wave that never reads an argument
    // or writes a pixel separates dispatch from memory/argument problems.
    static constexpr uint32_t END_PROGRAM = 0xbf810000u;
    static constexpr size_t END_AT = (gpukernels::CODE_BYTES + 255) & ~size_t(255);
#endif

    static std::string hex(int rc) {
        char text[16];
        snprintf(text, sizeof(text), "0x%08x", (unsigned) rc);
        return text;
    }

    bool Gpu::open(std::string &error) {
        if (isOpen()) {
            return true;
        }
        static_assert(gpukernels::CODE_BYTES <= COMMANDS_AT, "the code fits");
        static_assert(COMMANDS_AT + COMMAND_WORDS * 4 <= ARGUMENTS_AT, "the commands fit");
        static_assert(ARGUMENTS_AT + ARGUMENT_BYTES <= RESULTS_AT, "the arguments fit");
        static_assert(RESULTS_AT + 4096 <= RING_AT && RING_AT + RING_WORDS * 4 <= CONTROL_BYTES, "the ring fits");
        state.assign(STATE_WORDS, 0);
        if (!platform::trace("BEFORE GnmDrawInitDefaultHardwareState350 (%zu dwords)", STATE_WORDS)) {
            error = "could not save the default-state boundary";
            return false;
        }
        const int rc = platform::defaultState(state.data(), STATE_WORDS);
        platform::trace("AFTER GnmDrawInitDefaultHardwareState350 rc=%d", rc);
        unsigned packets = 0;
        const std::string wrong = pm4::walk(state.data(), STATE_WORDS,
                                            [&](uint32_t, const uint32_t *, size_t, uint32_t) {
                                                packets++;
                                                return std::string();
                                            });
        char text[160];
        snprintf(text, sizeof(text), "the driver's default state: returned %d, %u packets in %u words", rc, packets,
                 (unsigned) STATE_WORDS);
        stateText = text;
        if (rc != static_cast<int>(STATE_WORDS) || !wrong.empty() || packets == 0) {
            error = stateText + ", not usable: " + (wrong.empty() ? "empty" : wrong);
            return false;
        }
        platform::Memory memory;
        if (!platform::map(true, CONTROL_BYTES, memory, error)) {
            return false;
        }
        control = memory;
        platform::trace("BEFORE copy GFX7 ISA to Garlic (%zu bytes)", gpukernels::CODE_BYTES);
        memset(control.data, 0, CONTROL_BYTES);
        memcpy(control.data + CODE_AT, gpukernels::CODE, gpukernels::CODE_BYTES);
#ifdef V7_GPU_RECOVERY
        static_assert(END_AT + sizeof(END_PROGRAM) < COMMANDS_AT, "end-program ISA fits");
        *word(CODE_AT + END_AT) = END_PROGRAM;
#endif
        platform::fence();
        platform::trace("AFTER copy GFX7 ISA to Garlic");
        return true;
    }

    bool Gpu::close() {
        std::string error;
        if (!isOpen()) {
            return true;
        }
        return !hung && closeQueue(error) && platform::unmap(control);
    }

    void Gpu::begin(const Options &o) {
        options = o;
        broken.clear();
        argumentsUsed = 0;
        if (!isOpen() || (o.queue && queueId == 0)) {
            broken = "not open";
            return;
        }
        if (o.queue) {
            commands.start(word(RING_AT) + ringUsed, RING_WORDS - ringUsed, true);
        } else {
            commands.start(word(COMMANDS_AT), COMMAND_WORDS, false);
            for (size_t i = 0; o.state && i < STATE_WORDS; i++) {
                commands.put(state[i]);
            }
        }
        commands.registers(pm4::RESOURCE_LIMITS, {0});
        commands.registers(pm4::THREAD_MGMT_SE0, {0xffffffffu, 0xffffffffu});   // every compute unit of both halves
        commands.registers(pm4::TMPRING_SIZE, {0});                             // no scratch memory
        commands.registers(pm4::START_X, {0, 0, 0});
        // The level 2 cache does not see what the processor writes.
        commands.drop(pm4::DROP_L1 | pm4::DROP_L2 | pm4::DROP_CONSTANTS
#ifndef V7_GPU_RECOVERY
                      | pm4::DROP_PROGRAMS
#endif
        );
        commands.clock(address(RESULTS_AT + 256));
    }

    void Gpu::add(const gpukernels::Kernel &kernel, const void *args, size_t bytes, uint32_t groupsX,
                  uint32_t groupsY) {
        if (!broken.empty()) {
            return;
        }
        if (bytes > kernel.argumentBytes || kernel.argumentBytes > ARGUMENT_SLOT
            || argumentsUsed + ARGUMENT_SLOT > ARGUMENT_BYTES || kernel.argumentRegister + 2 > kernel.userRegisters
            || kernel.userRegisters > 16 || groupsX == 0 || groupsY == 0) {
            broken = std::string("bad work for ") + kernel.name;
            return;
        }
        // the hidden arguments behind the kernel's own are zero
        uint8_t *slot = control.data + ARGUMENTS_AT + argumentsUsed;
        memset(slot, 0, ARGUMENT_SLOT);
        memcpy(slot, args, bytes);
        const uint64_t at = address(ARGUMENTS_AT + argumentsUsed);
        argumentsUsed += ARGUMENT_SLOT;
        uint32_t user[16] = {};
        user[kernel.argumentRegister] = (uint32_t) at;
        user[kernel.argumentRegister + 1] = (uint32_t) (at >> 32);
        dispatchRegisters(kernel, user, groupsX, groupsY);
    }

#ifdef V7_GPU_RECOVERY
    void Gpu::dispatchEnd() {
        const gpukernels::Kernel end{"s_endpgm", END_AT, 0x00ac0040u, 0, 0, 0, 0};
        if (broken.empty()) {
            dispatchRegisters(end, nullptr, 1, 1);
        }
    }
#endif

    void Gpu::dispatchRegisters(const gpukernels::Kernel &kernel, const uint32_t *user,
                                uint32_t groupsX, uint32_t groupsY) {
        const uint64_t code = address(CODE_AT) + kernel.start;
        commands.registers(pm4::PGM_LO, {(uint32_t) (code >> 8), (uint32_t) (code >> 40)});
        commands.registers(pm4::PGM_RSRC1, {kernel.rsrc1, kernel.rsrc2});
        commands.registers(pm4::NUM_THREAD_X, {64, 1, 1});
        if (kernel.userRegisters != 0) {
            commands.registers(pm4::USER_DATA_0, user, kernel.userRegisters);
        }
        if (options.trace) {
            platform::trace("PM4 %s: code=0x%llx, RSRC1=%08x RSRC2=%08x, grid=%ux%u, lanes=64",
                            kernel.name, (unsigned long long) code, kernel.rsrc1, kernel.rsrc2, groupsX, groupsY);
        }
        commands.packet(pm4::DISPATCH_DIRECT, {groupsX, groupsY, 1, 1}, true);
        commands.packet(pm4::EVENT_WRITE, {pm4::CS_PARTIAL_FLUSH});
        commands.drop(pm4::DROP_L1 | pm4::DROP_CONSTANTS);   // the next work sees this one's results
    }

    bool Gpu::run(std::string &error) {
        if (hung) {
            error = "earlier work never ended: nothing more is sent";
            return false;
        }
        if (!broken.empty()) {
            error = broken;
            return false;
        }
        commands.clock(address(RESULTS_AT + 512));
        commands.label(address(RESULTS_AT), ++serial);
        if (options.queue) {
            commands.pad(16);
        }
#ifdef V7_GPU_RECOVERY
        while (!commands.overflow() && commands.size() % 8) {
            commands.put(0x80000000u); // type-2 padding, as in Garlic LLM's submit path
        }
#endif
        if (commands.overflow()) {
            error = "the commands do not fit";
            return false;
        }
        uint32_t *const first = options.queue ? word(RING_AT) + ringUsed : word(COMMANDS_AT);
        const size_t skip = !options.queue && options.state ? STATE_WORDS : 0;   // checked in open()
        const std::string wrong = pm4::checkOwn(first + skip, commands.size() - skip);
        if (!wrong.empty()) {
            error = "not sent: " + wrong;
            return false;
        }
        auto *const label = word(RESULTS_AT);
        __atomic_store_n(label, 0u, __ATOMIC_RELEASE);
        memset(control.data + RESULTS_AT + 256, 0, 8);
        memset(control.data + RESULTS_AT + 512, 0, 8);
        platform::fence();
        double start;
        if (options.queue) {
            ringUsed += commands.size();
            start = platform::seconds();
            platform::doorbell(queueId, (uint32_t) ringUsed);
        } else {
            if (options.trace && !platform::trace("BEFORE GnmSubmitCommandBuffers (%zu dwords, fence=%u)",
                                                  commands.size(), serial)) {
                error = "could not save the submit boundary";
                return false;
            }
            start = platform::seconds();
            const int rc = platform::submit(first, (uint32_t) commands.size() * 4);
            if (options.trace) {
                platform::trace("AFTER GnmSubmitCommandBuffers rc=0x%08x", (unsigned) rc);
            }
            if (rc != 0) {
                error = "sceGnmSubmitCommandBuffers: " + hex(rc);
                return false;
            }
            if (options.done) {
                if (options.trace) platform::trace("BEFORE GnmSubmitDone");
                const int done = platform::submitDone();
                if (options.trace) platform::trace("AFTER GnmSubmitDone rc=0x%08x", (unsigned) done);
                if (done != 0) {   // (the work was sent: still wait for it)
                    error = "sceGnmSubmitDone: " + hex(done);
                }
            }
            if (options.trace) {
                platform::trace("BEFORE fence wait fence=%u deadline=%.3f s", serial, timeout);
                start = platform::seconds();
            }
        }
        while (__atomic_load_n(label, __ATOMIC_ACQUIRE) != serial) {
            const double waiting = platform::seconds() - start;
            if (waiting > timeout) {
                hung = true;
                error = "the GPU did not finish in time";
                platform::trace("AFTER fence wait TIMEOUT elapsed=%.6f s, label=0x%08x", waiting,
                                __atomic_load_n(label, __ATOMIC_ACQUIRE));
                return false;
            }
            if (waiting < 0.003) {
                _mm_pause();
            } else {
                platform::sleep(200);
            }
        }
        waitSeconds = platform::seconds() - start;
        platform::fence();
        if (options.trace) platform::trace("AFTER fence wait rc=0 elapsed=%.6f s label=%u", waitSeconds, serial);
        memcpy(&stamps[0], control.data + RESULTS_AT + 256, 8);
        memcpy(&stamps[1], control.data + RESULTS_AT + 512, 8);
        if (stamps[0] == 0 || stamps[1] < stamps[0]) {
            error = "the GPU's clock was not written";
            return false;
        }
        return error.empty();
    }

    bool Gpu::calibrate(std::string &error) {
        double time[2] = {};
        uint64_t ticks[2] = {};
        Options o;
        o.trace = false;
        for (int i = 0; i < 2; i++) {
            begin(o);
            if (!run(error)) {
                return false;
            }
            time[i] = platform::seconds();
            ticks[i] = stamps[1];
            if (i == 0) {
                platform::sleep(400000);
            }
        }
        const double hz = ticks[1] > ticks[0] && time[1] > time[0]
                ? (double) (ticks[1] - ticks[0]) / (time[1] - time[0]) : 0;
        if (!(hz >= 1e6 && hz <= 2e9)) {
            char text[64];
            snprintf(text, sizeof(text), "the GPU's clock runs at %.0f Hz?", hz);
            error = text;
            return false;
        }
        clockHz = hz;
        return true;
    }

    bool Gpu::openQueue(std::string &error) {
        if (!isOpen() || hung || queueId != 0) {
            error = "not possible now";
            return false;
        }
        if (!platform::hasQueueFunctions()) {
            error = "this system does not have the queue's functions";
            return false;
        }
        memset(control.data + RING_AT, 0, RING_WORDS * 4);
        memset(control.data + RESULTS_AT + 768, 0, 4);
        platform::fence();
        // the last queue of the last pipe: the least likely one to be used by the system's own libraries
        const int rc = platform::mapQueue(6, 7, word(RING_AT), RING_WORDS, word(RESULTS_AT + 768));
        if (rc <= 0) {
            error = "sceGnmMapComputeQueue: " + hex(rc);
            return false;
        }
        queueId = (uint32_t) rc;
        ringUsed = 0;
        return true;
    }

    bool Gpu::closeQueue(std::string &error) {
        if (queueId == 0 || hung) {   // with unfinished work the queue stays as it is
            return queueId == 0;
        }
        const int rc = platform::unmapQueue(queueId);
        queueId = 0;
        if (rc != 0) {
            error = "sceGnmUnmapComputeQueue: " + hex(rc);
            return false;
        }
        return true;
    }
}
