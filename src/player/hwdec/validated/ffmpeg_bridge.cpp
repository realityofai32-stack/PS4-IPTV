// The functions FFmpeg's h264_ps4 decoder calls (v7hw_bridge.h), on mpv's decoder thread: a thin layer over the
// broker (player/hwdec/broker.h), which owns the native decoder.

#include <cstring>

#include "../broker.h"
#include "../v7hw_bridge.h"

namespace {
    void setWhy(char *why, int len, const std::string &text) {
        if (why != nullptr && len > 0) {
            strncpy(why, text.c_str(), (size_t) len - 1);
            why[len - 1] = '\0';
        }
    }

    void toC(const hwdec::Picture &p, V7HwPicture *out) {
        if (out != nullptr) {
            out->width = p.width;
            out->height = p.height;
            out->pts = p.pts == INT64_MIN ? V7HW_NO_PTS : p.pts;
        }
    }
}

extern "C" int v7hw_open(const V7HwStream *stream, char *why, int whyLen) {
    if (stream == nullptr) {
        setWhy(why, whyLen, "no stream");
        return -1;
    }
    std::string reason;
    int s = hwdec::Broker::get().open(stream->profile, stream->level, stream->width, stream->height,
                                      stream->extradata, stream->extradataSize > 0 ? (size_t) stream->extradataSize : 0,
                                      reason);
    setWhy(why, whyLen, reason);
    return s;
}

extern "C" int v7hw_decode(int session, const uint8_t *au, int size, int64_t pts, V7HwPicture *pic) {
    hwdec::Picture p;
    int r = hwdec::Broker::get().decode(session, au, size > 0 ? (size_t) size : 0,
                                        pts == V7HW_NO_PTS ? INT64_MIN : pts, p);
    if (r > 0) {
        toC(p, pic);
    }
    return r;
}

extern "C" int v7hw_drain(int session, V7HwPicture *pic) {
    hwdec::Picture p;
    int r = hwdec::Broker::get().drain(session, p);
    if (r > 0) {
        toC(p, pic);
    }
    return r;
}

extern "C" int v7hw_copy(int session, uint8_t *y, int lineY, uint8_t *u, int lineU, uint8_t *v, int lineV) {
    return hwdec::Broker::get().copy(session, y, lineY, u, lineU, v, lineV) ? 0 : -1;
}

extern "C" void v7hw_flush(int session) {
    hwdec::Broker::get().flush(session);
}

extern "C" void v7hw_close(int session) {
    hwdec::Broker::get().close(session);
}
