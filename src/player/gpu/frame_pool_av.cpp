// NG11: FFmpeg frames in the GPU's frame pool (frame_pool.h), for the two places that make frames:
//   - the video processing's pictures (made between two source pictures, and filtered ones): Control's frame factory,
//     so the GPU draws a picture straight into the frame that is shown;
//   - the hardware decoder's pictures (v7hw_buffer, called by FFmpeg's h264_ps4), so the GPU reads them where they
//     are instead of a copy.
// A frame keeps its slot until FFmpeg and mpv release its last reference, on whichever thread that happens.

#include "frame_pool.h"

#include "../enhance/pipeline.h"
#include "../hwdec/v7hw_bridge.h"

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

namespace gpu {

    namespace {
        void giveSlot(void *opaque, uint8_t *base) {
            auto *pool = static_cast<FramePool *>(opaque);
            pool->give(pool->slotAt(base));
        }

        // a slot of `kind` with its planes as FrameLayout says; false: none
        bool slotFor(FramePool &pool, int kind, int w, int h, uint8_t *data[3], int linesize[3], AVBufferRef **buf) {
            uint8_t *base = nullptr;
            const int slot = pool.take((FramePool::Kind) kind, w, h, &base);
            if (slot < 0) {
                return false;
            }
            *buf = av_buffer_create(base, (size_t) pool.bytesPerSlot(), giveSlot, &pool, 0);
            if (*buf == nullptr) {
                pool.give(slot);
                return false;
            }
            const FrameLayout l = FrameLayout::of(w, h);
            for (int i = 0; i < 3; i++) {
                data[i] = base + l.at[i];
                linesize[i] = (int) l.pitch[i];
            }
            return true;
        }

        void *makeFrame(void *like, int width, int height, int kind) {
            const auto *model = static_cast<const AVFrame *>(like);
            if (model == nullptr || model->format != AV_PIX_FMT_YUV420P || kind < 0 || kind >= FramePool::KINDS) {
                return nullptr;
            }
            AVFrame *f = av_frame_alloc();
            if (f == nullptr) {
                return nullptr;
            }
            if (!slotFor(FramePool::shared(), kind, width, height, f->data, f->linesize, &f->buf[0])) {
                av_frame_free(&f);
                return nullptr;
            }
            f->format = AV_PIX_FMT_YUV420P;
            f->width = width;
            f->height = height;
            if (av_frame_copy_props(f, model) < 0) {
                av_frame_free(&f);   // gives the slot back
                return nullptr;
            }
            return f;
        }
    }

    // the app: frames of the video processing in the pool (while a painter with this pool is open)
    void useFramePoolForPictures() { enhance::Control::get().setFrameFactory(makeFrame); }
}

namespace {
    void giveDecoderSlot(void *opaque, uint8_t *base) { gpu::giveSlot(opaque, base); }
}

// The hardware decoder's pictures (v7hw_bridge.h). Its own frames take the pool's SOURCE slots; when there is none
// FFmpeg makes the frame as before.
extern "C" int v7hw_buffer(int session, int width, int height, V7HwBuffer *buffer) {
    (void) session;
    if (buffer == nullptr) {
        return -1;
    }
    gpu::FramePool &pool = gpu::FramePool::shared();
    uint8_t *base = nullptr;
    const int slot = pool.take(gpu::FramePool::SOURCE, width, height, &base);
    if (slot < 0) {
        return -1;
    }
    const gpu::FrameLayout l = gpu::FrameLayout::of(width, height);
    for (int i = 0; i < 3; i++) {
        buffer->data[i] = base + l.at[i];
        buffer->linesize[i] = (int) l.pitch[i];
    }
    buffer->base = base;
    buffer->size = (int) pool.bytesPerSlot();
    buffer->opaque = &pool;
    buffer->release = giveDecoderSlot;
    return 0;
}
