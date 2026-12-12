#include "decode_bench.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/pixdesc.h>
}

#include "../../platform/clock.h"

namespace bench {

    namespace {

        std::string avError(const char *what, int code) {
            char text[AV_ERROR_MAX_STRING_SIZE] = {};
            av_strerror(code, text, sizeof(text));
            return std::string(what) + ": " + text;
        }

        struct Format {
            AVFormatContext *c = nullptr;

            ~Format() { avformat_close_input(&c); }
        };

        struct Codec {
            AVCodecContext *c = nullptr;

            ~Codec() { avcodec_free_context(&c); }
        };

        struct Packet {
            AVPacket *p = av_packet_alloc();

            ~Packet() { av_packet_free(&p); }
        };

        struct Frame {
            AVFrame *f = av_frame_alloc();

            ~Frame() { av_frame_free(&f); }
        };

        // the visible pixels, 8 bytes at a time
        uint64_t hashOf(const AVFrame *f) {
            const AVPixFmtDescriptor *d = av_pix_fmt_desc_get((AVPixelFormat) f->format);
            uint64_t h = 0xcbf29ce484222325ull;
            if (d == nullptr || (d->flags & (AV_PIX_FMT_FLAG_HWACCEL | AV_PIX_FMT_FLAG_BITSTREAM)) != 0) {
                return 0;
            }
            const int planes = std::min(4, (int) av_pix_fmt_count_planes((AVPixelFormat) f->format));
            for (int p = 0; p < planes; p++) {
                const bool chroma = p == 1 || p == 2;
                const int bytes = (d->comp[p].depth + 7) / 8;
                const int width = (chroma ? AV_CEIL_RSHIFT(f->width, d->log2_chroma_w) : f->width) * bytes;
                const int height = chroma ? AV_CEIL_RSHIFT(f->height, d->log2_chroma_h) : f->height;
                for (int y = 0; y < height; y++) {
                    const uint8_t *row = f->data[p] + (ptrdiff_t) y * f->linesize[p];
                    int x = 0;
                    for (; x + 8 <= width; x += 8) {
                        uint64_t v;
                        memcpy(&v, row + x, 8);
                        h = (h ^ v) * 0x9e3779b97f4a7c15ull;
                        h ^= h >> 29;
                    }
                    for (; x < width; x++) {
                        h = (h ^ row[x]) * 0x100000001b3ull;
                    }
                }
            }
            return h ^ ((uint64_t) f->width << 32 | (uint64_t) f->height);
        }
    }

    std::string DecodeResult::text() const {
        char b[320];
        snprintf(b, sizeof(b), "%s %dx%d %s, %d picture(s) in %.2f s = %.1f fps (video %.2f fps, %.1f Mbit/s)%s%s%s",
                 codec.c_str(), width, height, format.c_str(), pictures, seconds, fps(), sourceFps,
                 pictures > 0 && sourceFps > 0 ? megabits * sourceFps / pictures : 0,
                 complete ? "" : ", stopped early", error.empty() ? "" : "; error: ", error.c_str());
        return b;
    }

    DecodeResult decode(const DecodeRequest &r, const std::atomic<bool> &cancel) {
        DecodeResult out;
        Format format;
        Codec codec;
        Packet packet;
        Frame frame;
        if (packet.p == nullptr || frame.f == nullptr) {
            out.error = "no memory";
            return out;
        }
        int rc = avformat_open_input(&format.c, r.path.c_str(), nullptr, nullptr);
        if (rc < 0 || (rc = avformat_find_stream_info(format.c, nullptr)) < 0) {
            out.error = avError("open", rc);
            return out;
        }
        const int stream = av_find_best_stream(format.c, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (stream < 0) {
            out.error = "no video";
            return out;
        }
        const AVStream *s = format.c->streams[stream];
        const AVCodec *decoder = r.decoder.empty() ? avcodec_find_decoder(s->codecpar->codec_id)
                                                   : avcodec_find_decoder_by_name(r.decoder.c_str());
        out.codec = avcodec_get_name(s->codecpar->codec_id);
        out.width = s->codecpar->width;
        out.height = s->codecpar->height;
        const AVRational rate = s->avg_frame_rate.num > 0 ? s->avg_frame_rate : s->r_frame_rate;
        out.sourceFps = rate.num > 0 && rate.den > 0 ? av_q2d(rate) : 0;
        if (decoder == nullptr) {
            out.error = "no decoder for it in this build";
            return out;
        }
        codec.c = avcodec_alloc_context3(decoder);
        if (codec.c == nullptr || (rc = avcodec_parameters_to_context(codec.c, s->codecpar)) < 0) {
            out.error = codec.c == nullptr ? "no memory" : avError("parameters", rc);
            return out;
        }
        codec.c->pkt_timebase = s->time_base;
        codec.c->thread_count = std::max(1, std::min(16, r.threads));
        if ((rc = avcodec_open2(codec.c, decoder, nullptr)) < 0) {
            out.error = avError("decoder", rc);
            return out;
        }
        if (r.startSeconds > 0) {
            av_seek_frame(format.c, -1, (int64_t) (r.startSeconds * AV_TIME_BASE), AVSEEK_FLAG_BACKWARD);
        }

        const double start = clockx::monotonic();
        double end = start;
        bool input = true, done = false;
        while (!done && out.error.empty()) {
            if (cancel.load(std::memory_order_relaxed)) {
                out.error = "cancelled";
                break;
            }
            if (input) {
                rc = av_read_frame(format.c, packet.p);
                if (rc == AVERROR_EOF) {
                    input = false;
                    rc = avcodec_send_packet(codec.c, nullptr);
                } else if (rc >= 0 && packet.p->stream_index != stream) {
                    av_packet_unref(packet.p);
                    continue;
                } else if (rc >= 0) {
                    out.megabits += packet.p->size * 8 / 1e6;
                    rc = avcodec_send_packet(codec.c, packet.p);
                    av_packet_unref(packet.p);
                }
                if (rc < 0 && rc != AVERROR_EOF) {
                    out.error = avError("decoding", rc);
                    break;
                }
            }
            for (;;) {
                rc = avcodec_receive_frame(codec.c, frame.f);
                if (rc == AVERROR(EAGAIN)) {
                    break;
                }
                if (rc == AVERROR_EOF) {
                    out.complete = done = true;
                    break;
                }
                if (rc < 0) {
                    out.error = avError("decoding", rc);
                    break;
                }
                out.pictures++;
                if (out.format.empty()) {
                    const char *name = av_get_pix_fmt_name((AVPixelFormat) frame.f->format);
                    out.format = name != nullptr ? name : "?";
                    out.width = frame.f->width;
                    out.height = frame.f->height;
                }
                if (r.hashes) {
                    out.hashes.push_back(hashOf(frame.f));
                }
                if (r.picture) {
                    r.picture(frame.f);
                }
                av_frame_unref(frame.f);
                end = clockx::monotonic();
                if (r.maxPictures > 0 && out.pictures >= r.maxPictures) {
                    out.complete = done = true;
                    break;
                }
            }
            if (!done && clockx::monotonic() - start > r.maxSeconds) {
                done = true;
            }
        }
        out.seconds = end - start;
        if (out.error.empty() && out.pictures == 0) {
            out.error = "no pictures";
        }
        return out;
    }

    std::string difference(const DecodeResult &expected, const DecodeResult &actual) {
        if (!expected.ok() || !actual.ok()) {
            return !expected.ok() ? "the comparison failed: " + expected.error : actual.error;
        }
        char b[160];
        if (expected.hashes.size() != actual.hashes.size() || expected.hashes.empty()) {
            snprintf(b, sizeof(b), "%zu picture(s) instead of %zu", actual.hashes.size(), expected.hashes.size());
            return b;
        }
        size_t first = 0, wrong = 0;
        for (size_t i = 0; i < expected.hashes.size(); i++) {
            if (expected.hashes[i] != actual.hashes[i] || expected.hashes[i] == 0) {
                first = wrong == 0 ? i : first;
                wrong++;
            }
        }
        if (wrong == 0) {
            return "";
        }
        snprintf(b, sizeof(b), "picture %zu of %zu differs (%zu in all)", first + 1, expected.hashes.size(), wrong);
        return b;
    }
}
