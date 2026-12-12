// NG11: FFmpeg frames in the GPU's frame pool (src/player/gpu/frame_pool_av.cpp) on the PC, with the PC's FFmpeg and a
// device whose memory is ordinary memory: the processing's frames (Control's factory) and the hardware decoder's
// (v7hw_buffer), their layout as the painter finds it, their properties, and their slots coming back with the last
// reference, also on another thread.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
}

#include "../../src/player/enhance/pipeline.h"
#include "../../src/player/gpu/frame_pool.h"
#include "../../src/player/hwdec/v7hw_bridge.h"

static int checks = 0, failures = 0;
#define REQUIRE(x) do { checks++; if (!(x)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

namespace {
    struct Plain : gpu::Device {
        std::vector<void *> blocks;
        ~Plain() override { for (void *b: blocks) free(b); }
        bool open(std::string &, std::string &) override { return true; }
        bool map(bool, size_t bytes, gpu::Memory &m, std::string &) override {
            void *p = nullptr;
            if (posix_memalign(&p, 2u << 20, bytes) != 0) return false;
            blocks.push_back(p);
            m.data = static_cast<uint8_t *>(p);
            m.bytes = bytes;
            return true;
        }
        bool unmap(gpu::Memory &) override { return false; }
        long long freeDirectBytes() override { return 1LL << 30; }   // NG13-FIX1: room for all 24 slots
        int submit(const uint32_t *, uint32_t) override { return -1; }
        void fence() override {}
        double seconds() override { return 0; }
        void sleep(unsigned) override {}
    };

    enhance::Image imageOf(const AVFrame *f) {
        enhance::Image img;
        for (int i = 0; i < 3; i++) {
            img.p[i] = {f->data[i], f->linesize[i], i ? f->width / 2 : f->width, i ? f->height / 2 : f->height};
        }
        return img;
    }
}

int main() {
    static Plain device;   // outlives the app's pool (never given back)
    gpu::FramePool &pool = gpu::FramePool::shared();
    gpu::useFramePoolForPictures();
    const enhance::Control::FrameFactory make = enhance::Control::get().factory();
    REQUIRE(make != nullptr);
    AVFrame *like = av_frame_alloc();
    like->format = AV_PIX_FMT_YUV420P;
    like->width = 1920;
    like->height = 1080;
    like->pts = 123456;
    like->color_range = AVCOL_RANGE_MPEG;
    REQUIRE(make(like, 1920, 1080, gpu::FramePool::OUTPUT) == nullptr);   // the pool is off: the filter makes it
    std::string error;
    REQUIRE(pool.enable(device, 0, error) && pool.counts().slots == gpu::FramePool::MAX_SLOTS);

    // the processing's frames
    auto *f = static_cast<AVFrame *>(make(like, 1920, 1080, gpu::FramePool::OUTPUT));
    REQUIRE(f != nullptr);
    if (f == nullptr) return 1;
    REQUIRE(f->format == AV_PIX_FMT_YUV420P && f->width == 1920 && f->height == 1080 && f->pts == 123456
            && f->color_range == AVCOL_RANGE_MPEG && f->buf[0] != nullptr && f->buf[1] == nullptr);
    const int slot = pool.find(imageOf(f));
    REQUIRE(slot >= 0 && f->buf[0]->data == pool.data(slot) && f->buf[0]->size == pool.bytesPerSlot());
    memset(f->data[0], 1, (size_t) f->linesize[0] * 1080);   // the whole picture is writable
    AVFrame *ref = av_frame_clone(f);                           // mpv's reference
    av_frame_free(&f);
    REQUIRE(pool.counts().inUse[gpu::FramePool::OUTPUT] == 1);  // still referenced
    std::thread([&ref] { av_frame_free(&ref); }).join();        // the last one, elsewhere
    REQUIRE(pool.counts().inUse[gpu::FramePool::OUTPUT] == 0);
    like->format = AV_PIX_FMT_NV12;
    REQUIRE(make(like, 1920, 1080, gpu::FramePool::OUTPUT) == nullptr);   // not 4:2:0 planes
    like->format = AV_PIX_FMT_YUV420P;
    REQUIRE(make(like, 1918, 1080, gpu::FramePool::OUTPUT) == nullptr);   // a size the painter does not take

    // the decoder's frames, as ps4dec.c wraps them
    std::vector<AVFrame *> decoded;
    for (int i = 0; i < pool.counts().limit[gpu::FramePool::SOURCE] + 2; i++) {
        V7HwBuffer b{};
        if (v7hw_buffer(0, 1280, 720, &b) != 0) {
            break;
        }
        AVFrame *d = av_frame_alloc();
        d->buf[0] = av_buffer_create(b.base, (size_t) b.size, b.release, b.opaque, 0);
        d->format = AV_PIX_FMT_YUV420P;
        d->width = 1280;
        d->height = 720;
        for (int k = 0; k < 3; k++) {
            d->data[k] = b.data[k];
            d->linesize[k] = b.linesize[k];
        }
        REQUIRE(pool.find(imageOf(d)) >= 0 && pool.slotAt(b.base) >= 0);
        decoded.push_back(d);
    }
    REQUIRE((int) decoded.size() == pool.counts().limit[gpu::FramePool::SOURCE]);   // then FFmpeg's own memory
    auto *other = static_cast<AVFrame *>(make(like, 1920, 1080, gpu::FramePool::OUTPUT));
    REQUIRE(other != nullptr);   // the decoder never takes the processing's slots
    av_frame_free(&other);
    for (AVFrame *d: decoded) av_frame_free(&d);
    const gpu::FramePool::Counts c = pool.counts();
    REQUIRE(c.inUse[gpu::FramePool::SOURCE] == 0 && c.inUse[gpu::FramePool::OUTPUT] == 0 && c.refused[0] >= 1);
    pool.disable();
    V7HwBuffer none{};
    REQUIRE(v7hw_buffer(0, 1280, 720, &none) != 0);   // off: FFmpeg makes its frames
    av_frame_free(&like);
    printf("%s frame pool (FFmpeg frames): %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures != 0;
}
