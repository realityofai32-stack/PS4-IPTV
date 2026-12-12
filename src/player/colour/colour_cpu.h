// NG20-FIX1: colour.cl on the processor (the same file compiled as C++): the GPU's twin for the checks on the console,
// and the conversion itself on the PC. About 140 ms a 1080p picture on one of the console's cores: never its way of
// playing (colour_gpu.h).
#ifndef PS4IPTV_PLAYER_COLOUR_CPU_H
#define PS4IPTV_PLAYER_COLOUR_CPU_H

#include <cstdint>
#include <cstring>

namespace colourcl {
    typedef unsigned char uchar;
    typedef unsigned int uint;

    inline uint bitsOf(float f) {
        uint u;
        std::memcpy(&u, &f, sizeof(u));
        return u;
    }

#define V7_HOST_CL
#define KERNEL [[maybe_unused]] static inline
#define INLINE static inline
#define __global
#define restrict __restrict
#define GROUP_X() 0u
#define GROUP_Y() 0u
#define ITEM() 0u
#define BITS(f) bitsOf(f)
#define RCP(x) (1.0f / (x))
#include "colour.cl"
#undef V7_HOST_CL
#undef KERNEL
#undef INLINE
#undef __global
#undef restrict
#undef GROUP_X
#undef GROUP_Y
#undef ITEM
#undef BITS
#undef RCP
#undef UNROLL
}

namespace colourmap {

    // where a picture lies: 4:2:0, Y then the two chroma planes, at these byte offsets from `base`
    struct Planes {
        uint8_t *base = nullptr;
        uint32_t pitchY = 0, pitchC = 0, offU = 0, offV = 0;
    };

    // Converts chroma rows [cy0, cy1) (luma rows 2 cy0 ... 2 cy1 - 1) of a picture `width` wide, as one colourConvert
    // dispatch does.
    inline void convertRows(const float *tables, uint32_t flags, const Planes &src, const Planes &dst, uint32_t width,
                            uint32_t cy0, uint32_t cy1) {
        for (uint32_t cy = cy0; cy < cy1; cy++) {
            for (uint32_t cx0 = 0; cx0 < width / 2; cx0 += 4) {
                colourcl::colourBlock(src.base, dst.base, tables, src.pitchY, src.pitchC, src.offU, src.offV,
                                      dst.pitchY, dst.pitchC, dst.offU, dst.offV, cx0, cy, flags);
            }
        }
    }

    // NG28: output chroma rows [cy0, cy1) of a picture halved on the way (colourFit): `width` is the OUTPUT's; the
    // source is twice as wide and high (src's pitches)
    inline void fitRows(const float *tables, uint32_t flags, const Planes &src, const Planes &dst, uint32_t width,
                        uint32_t cy0, uint32_t cy1) {
        for (uint32_t cy = cy0; cy < cy1; cy++) {
            for (uint32_t cx0 = 0; cx0 < width / 2; cx0 += 4) {
                colourcl::fitBlock(src.base, dst.base, tables, src.pitchY, src.pitchC, src.offU, src.offV, dst.pitchY,
                                   dst.pitchC, dst.offU, dst.offV, cx0, cy, flags);
            }
        }
    }
}

#endif // PS4IPTV_PLAYER_COLOUR_CPU_H
