// libFuzzer target: the experimental hardware decoder's readers of untrusted stream bytes (player/hwdec/hwdec_core):
// H.264 sequence parameter sets, decoder extradata (avcC / Annex B), access unit inspection, the stream check and the
// NV12 -> 4:2:0 copy with sizes taken from the input. Invariants: the traits of an accepted SPS are consistent and
// bounded; the copy never reads or writes outside the buffers (ASan) and refuses what does not fit.
#include <cstdint>
#include <cstring>
#include <vector>

#include "../../src/player/hwdec/hwdec_core.h"

#define REQUIRE(c) do { if (!(c)) { __builtin_trap(); } } while (0)

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > 64 * 1024) {
        return 0;
    }
    hwdec::Traits t;
    if (hwdec::parseSps(data, size, t)) {
        REQUIRE(t.valid && t.width > 0 && t.height > 0 && t.width <= t.codedWidth && t.height <= t.codedHeight);
        REQUIRE(t.codedWidth <= 16384 && t.codedHeight <= 32768 && t.bitDepth >= 8 && t.bitDepth <= 14);
        REQUIRE(t.chroma >= 0 && t.chroma <= 3 && t.cropLeft >= 0 && t.cropTop >= 0);
        (void) hwdec::check(t);
    }
    hwdec::Traits e;
    if (hwdec::fromExtradata(data, size, e)) {
        REQUIRE(e.valid);
    }
    hwdec::AuInfo info = hwdec::inspect(data, size);
    REQUIRE(!info.sps || info.traits.valid);
    REQUIRE(!info.idr || info.slice);

    // the copy: geometry from the first bytes, picture bytes from the rest
    if (size >= 8) {
        int pitch = 2 + (data[0] % 48) * 2;
        int rows = 2 + (data[1] % 24) * 2;
        int left = (data[2] % 16) * 2;
        int top = (data[3] % 16) * 2;
        int width = 2 + (data[4] % 48) * 2;
        int height = 2 + (data[5] % 24) * 2;
        int line = width + (data[6] % 4) * 2 - 2;
        size_t srcBytes = (size_t) pitch * (size_t) rows * 3 / 2 - (data[7] % 2);   // sometimes one byte short
        std::vector<uint8_t> src(srcBytes);
        size_t avail = size - 8;
        for (size_t i = 0; i < srcBytes; i++) {
            src[i] = avail > 0 ? data[8 + i % avail] : 0;
        }
        int chromaLine = line / 2 > 0 ? line / 2 : 1;
        std::vector<uint8_t> y((size_t) (line > 0 ? line : 1) * (size_t) height);
        std::vector<uint8_t> u((size_t) chromaLine * (size_t) (height / 2));
        std::vector<uint8_t> v((size_t) chromaLine * (size_t) (height / 2));
        bool ok = hwdec::copyNv12(src.data(), src.size(), pitch, rows, left, top, width, height, y.data(),
                                  line, u.data(), chromaLine, v.data(), chromaLine);
        if (ok) {
            REQUIRE(left + width <= pitch && top + height <= rows && line >= width);
        }
    }
    return 0;
}
