#include "image.h"

#include <cstring>
#include <new>

namespace enhance {

    bool Image::valid() const {
        int w = width(), h = height();
        if (w < MIN_WIDTH || h < MIN_HEIGHT || w > MAX_WIDTH || h > MAX_HEIGHT) {
            return false;
        }
        for (int i = 0; i < 3; i++) {
            int pw = i == 0 ? w : (w + 1) / 2, ph = i == 0 ? h : (h + 1) / 2;
            if (p[i].data == nullptr || p[i].width != pw || p[i].height != ph || p[i].stride < pw) {
                return false;   // negative strides (bottom-up pictures) too
            }
        }
        return true;
    }

    bool Buffer::resize(int width, int height) {
        if (width < MIN_WIDTH || height < MIN_HEIGHT || width > MAX_WIDTH || height > MAX_HEIGHT) {
            img = Image();
            return false;
        }
        if (img.width() == width && img.height() == height) {
            return true;
        }
        img = Image();
        size_t sy = ((size_t) width + 63) & ~(size_t) 63;
        size_t sc = ((size_t) (width + 1) / 2 + 63) & ~(size_t) 63;
        size_t ch = (size_t) (height + 1) / 2;
        try {
            memory.assign(sy * (size_t) height + 2 * sc * ch + 64, 0);
        } catch (const std::bad_alloc &) {
            memory.clear();
            return false;
        }
        uint8_t *base = memory.data() + (64 - ((uintptr_t) memory.data() & 63)) % 64;
        img.p[0] = {base, (int) sy, width, height};
        img.p[1] = {base + sy * (size_t) height, (int) sc, (width + 1) / 2, (int) ch};
        img.p[2] = {img.p[1].data + sc * ch, (int) sc, (width + 1) / 2, (int) ch};
        return true;
    }

    void copyPlane(const Plane &src, const Plane &dst, int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            memcpy(dst.row(y), src.row(y), (size_t) src.width);
        }
    }

    void Buffer::copyFrom(const Image &src) {
        for (int i = 0; i < 3; i++) {
            copyPlane(src.p[i], img.p[i], 0, src.p[i].height);
        }
    }
}
