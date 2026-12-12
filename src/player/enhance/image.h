// Video processing on the processor: 8-bit 4:2:0 pictures, as both decoders hand them to mpv. Plain C++17 and SSE2
// (part of every x86-64 processor), no PS4 or FFmpeg code: host-testable.

#ifndef PS4IPTV_PLAYER_ENHANCE_IMAGE_H
#define PS4IPTV_PLAYER_ENHANCE_IMAGE_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace enhance {

    constexpr int MIN_WIDTH = 64, MIN_HEIGHT = 64, MAX_WIDTH = 1920, MAX_HEIGHT = 1088;

    struct Plane {
        uint8_t *data = nullptr;
        int stride = 0;
        int width = 0;
        int height = 0;

        uint8_t *row(int y) const { return data + (ptrdiff_t) y * stride; }
    };

    struct Image {
        Plane p[3];   // Y, U, V (the chroma planes are (width + 1) / 2 x (height + 1) / 2)
        uint64_t key = 0;   // the same number = the same pixels, as long as the app runs (0 = not known)

        int width() const { return p[0].width; }

        int height() const { return p[0].height; }

        bool valid() const;
    };

    // owns its memory (64-byte aligned rows)
    class Buffer {
    public:
        // false when the size is outside the limits above or memory is short (the old picture is gone then)
        bool resize(int width, int height);

        const Image &image() const { return img; }

        void copyFrom(const Image &src);

    private:
        std::vector<uint8_t> memory;
        Image img;
    };

    void copyPlane(const Plane &src, const Plane &dst, int y0, int y1);

    // rows [first, last) of slice i of n, starting at multiples of `align`
    inline void sliceRows(int height, int n, int i, int align, int &first, int &last) {
        int units = (height + align - 1) / align;
        first = units * i / n * align;
        last = i + 1 == n ? height : units * (i + 1) / n * align;
    }
}

#endif // PS4IPTV_PLAYER_ENHANCE_IMAGE_H
