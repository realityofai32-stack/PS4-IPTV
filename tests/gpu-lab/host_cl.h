// SPDX-License-Identifier: GPL-3.0-only
// Lets the PC tests compile kernels.cl as C++: the kernel language's words, the numbers of the running item, and the
// three GPU instructions as their documentation defines them. A dispatch runs the items one after the other.

#pragma once

#include <cstdint>
#include <cstdlib>

#define V7_HOST_CL

namespace hostcl {

    typedef unsigned char uchar;
    typedef unsigned int uint;

    struct alignas(16) uint4 {
        uint v[4];
    };

    struct Item {
        uint groupX = 0, groupY = 0, item = 0;
    };

    inline thread_local Item current;

    inline uint SAD4(uint a, uint b, uint sum) {
        for (int i = 0; i < 32; i += 8) {
            sum += (uint) std::abs((int) (a >> i & 255) - (int) (b >> i & 255));
        }
        return sum;
    }

    inline uint AVG4(uint a, uint b) {
        uint out = 0;
        for (int i = 0; i < 32; i += 8) {
            out |= ((a >> i & 255) + (b >> i & 255) + 1) >> 1 << i;
        }
        return out;
    }

    inline uint BYTES(uint hi, uint lo, uint n) { return (uint) (((uint64_t) hi << 32 | lo) >> 8 * (n & 3)); }

    template<typename Run>
    inline void dispatch(uint groupsX, uint groupsY, Run run) {
        for (uint y = 0; y < groupsY; y++) {
            for (uint x = 0; x < groupsX; x++) {
                for (uint i = 0; i < 64; i++) {
                    current = Item{x, y, i};
                    run();
                }
            }
        }
    }

#define KERNEL inline
#define INLINE inline
#define __global
#define restrict __restrict
#define GROUP_X() (current.groupX)
#define GROUP_Y() (current.groupY)
#define ITEM() (current.item)

#ifndef HOST_CL_FILE
#define HOST_CL_FILE "kernels.cl"
#endif
#include HOST_CL_FILE

#undef KERNEL
#undef INLINE
#undef __global
#undef restrict
#undef GROUP_X
#undef GROUP_Y
#undef ITEM
}
