// SPDX-License-Identifier: GPL-3.0-only
// The few command packets the GPU lab (tests/gpu-lab) and the player send to the PS4's GPU, and a check that reads them
// back before they are sent.
//
// Numbers: AMD's public register and packet definitions as in Mesa's sid.h / amdgfxregs.h (MIT). How to use them for
// compute work on this console: garlic-llm (GPL-3.0, see NOTICE.txt). No code was taken from either.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>

namespace pm4 {

    enum : uint32_t {
        NOP = 0x10, DISPATCH_DIRECT = 0x15, EVENT_WRITE = 0x46, EVENT_WRITE_EOP = 0x47, RELEASE_MEM = 0x49,
        ACQUIRE_MEM = 0x58, SET_SH_REG = 0x76
    };

    // registers as word offsets from 0xB000
    enum : uint32_t {
        START_X = 0x204, NUM_THREAD_X = 0x207, PGM_LO = 0x20c, PGM_RSRC1 = 0x212, RESOURCE_LIMITS = 0x215,
        THREAD_MGMT_SE0 = 0x216, TMPRING_SIZE = 0x218, USER_DATA_0 = 0x240
    };

    // events (with their index)
    enum : uint32_t {
        CS_PARTIAL_FLUSH = 7 | 4 << 8,                 // wait until all dispatches have finished
        BOTTOM_OF_PIPE_TS = 0x28 | 5 << 8,             // ... then write something
        CACHE_FLUSH_AND_INV_TS = 0x14 | 5 << 8
    };

    // write back and drop the level 2 cache, drop the level 1 caches (with the event that writes the label)
    constexpr uint32_t WRITE_BACK_CACHES = 0x38u << 12;

    // what ACQUIRE_MEM drops: the vector level 1 cache, the constants' and the program's, the level 2 cache
    enum : uint32_t {
        DROP_L1 = 1u << 22, DROP_L2 = 1u << 23, DROP_CONSTANTS = 1u << 27, DROP_PROGRAMS = 1u << 29
    };

    enum : uint32_t { WRITE_32 = 1, WRITE_CLOCK = 3 };   // what an end-of-pipe event writes

    constexpr uint32_t COMPUTE_BIT = 2;   // a packet's "for compute" flag

    constexpr uint32_t header(uint32_t op, uint32_t dataWords, uint32_t flags) {
        return 3u << 30 | (dataWords - 1) << 16 | op << 8 | flags;
    }

    // Writes packets into a fixed buffer. One that does not fit marks it as full: then it must not be sent.
    class Commands {
    public:
        // computeQueue: a queue of its own (every packet is marked as compute, other end-of-work packet)
        void start(uint32_t *buffer, size_t capacity, bool computeQueue) {
            words = buffer;
            room = capacity;
            used = 0;
            full = false;
            queue = computeQueue;
        }

        void packet(uint32_t op, std::initializer_list<uint32_t> data, bool compute = false) {
            put(header(op, (uint32_t) data.size(), compute || queue ? COMPUTE_BIT : 0));
            for (uint32_t w: data) {
                put(w);
            }
        }

        void registers(uint32_t first, const uint32_t *values, uint32_t count) {
            put(header(SET_SH_REG, count + 1, queue ? COMPUTE_BIT : 0));
            put(first);
            for (uint32_t i = 0; i < count; i++) {
                put(values[i]);
            }
        }

        void registers(uint32_t first, std::initializer_list<uint32_t> values) {
            registers(first, values.begin(), (uint32_t) values.size());
        }

        void drop(uint32_t what) { packet(ACQUIRE_MEM, {what, 0xffffffffu, 0, 0, 0, 10}); }

        // when all earlier work is done: the GPU's clock (64 bits), or a value
        void clock(uint64_t address) { atEnd(BOTTOM_OF_PIPE_TS, address, WRITE_CLOCK, 0); }

        void label(uint64_t address, uint32_t value) {
            atEnd(CACHE_FLUSH_AND_INV_TS | WRITE_BACK_CACHES, address, WRITE_32, value);
        }

        // fills up to a multiple of `unit` words
        void pad(size_t unit) {
            size_t n = (unit - used % unit) % unit;
            if (n == 1) {
                n += unit;   // the smallest such packet has two words
            }
            if (n > 0) {
                put(header(NOP, (uint32_t) n - 1, queue ? COMPUTE_BIT : 0));
                for (size_t i = 1; i < n; i++) {
                    put(0);
                }
            }
        }

        size_t size() const { return used; }

        bool overflow() const { return full; }

        void put(uint32_t w) {
            if (used >= room) {
                full = true;
                return;
            }
            words[used++] = w;
        }

    private:
        uint32_t *words = nullptr;
        size_t room = 0, used = 0;
        bool full = false, queue = false;

        void atEnd(uint32_t event, uint64_t address, uint32_t what, uint32_t value) {
            const auto low = (uint32_t) address, high = (uint32_t) (address >> 32);
            if (queue) {
                packet(RELEASE_MEM, {event, what << 29, low, high, value, 0});
            } else {
                packet(EVENT_WRITE_EOP, {event, low, (high & 0xffffu) | what << 29, value, 0});
            }
        }
    };

    // Reads [words, words + count) as packets: every one has to be a type 3 packet that ends inside, or a one-word
    // filler. A zero would be a packet that writes a register. Returns "" when this is so.
    // visit(op, data, dataWords, header) is called for every packet except fillers; what it returns is an error as well.
    template<typename Visit>
    std::string walk(const uint32_t *words, size_t count, Visit visit) {
        size_t at = 0;
        while (at < count) {
            const uint32_t h = words[at];
            if (h == 0x80000000u || h == 0xffff1000u) {   // the two one-word fillers
                at++;
                continue;
            }
            char text[96];
            const size_t data = (size_t) ((h >> 16) & 0x3fff) + 1;
            if (h >> 30 != 3 || at + 1 + data > count) {
                snprintf(text, sizeof(text), "word %u of %u is not a packet (0x%08x)", (unsigned) at, (unsigned) count,
                         (unsigned) h);
                return text;
            }
            const std::string error = visit((h >> 8) & 0xff, words + at + 1, data, h);
            if (!error.empty()) {
                return error;
            }
            at += 1 + data;
        }
        return "";
    }

    // the same for commands the lab built itself: only its own packets, with their exact lengths, and registers only
    // in the compute range
    inline std::string checkOwn(const uint32_t *words, size_t count) {
        return walk(words, count, [](uint32_t op, const uint32_t *data, size_t n, uint32_t) -> std::string {
            bool ok = false;
            switch (op) {
                case NOP: ok = true; break;
                case DISPATCH_DIRECT: ok = n == 4 && data[0] > 0 && data[1] > 0 && data[2] == 1 && data[3] == 1; break;
                case EVENT_WRITE: ok = n == 1 && data[0] == CS_PARTIAL_FLUSH; break;
                case EVENT_WRITE_EOP: ok = n == 5 && (data[1] & 3) == 0 && data[1] != 0; break;
                case RELEASE_MEM: ok = n == 6 && (data[2] & 3) == 0 && data[2] != 0; break;
                case ACQUIRE_MEM: ok = n == 6; break;
                case SET_SH_REG: ok = n >= 2 && data[0] >= 0x200 && data[0] + n - 1 <= 0x250; break;   // compute only
                default: break;
            }
            char text[64];
            snprintf(text, sizeof(text), "unexpected packet 0x%02x with %u words", (unsigned) op, (unsigned) n);
            return ok ? std::string() : std::string(text);
        });
    }
}
