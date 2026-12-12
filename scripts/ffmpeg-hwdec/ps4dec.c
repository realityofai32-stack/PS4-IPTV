/*
 * PS4 hardware H.264 decoder wrapper ("h264_ps4") for V7 Player's FFmpeg 5.0 build (experimental).
 * Copyright (C) 2026 V7 Player contributors. Licensed under the GPL, version 3 or later (V7 Player's licence); this
 * file is added to FFmpeg by scripts/build-ffmpeg-tls.sh --hwdec and is not part of upstream FFmpeg.
 *
 * FFmpeg only moves packets and frames here: the application (v7hw_bridge.h) owns the native decoder, checks each
 * stream, keeps the timestamps and copies each decoded picture into the frame. Declared AV_CODEC_CAP_HARDWARE with
 * wrapper "ps4", so mpv offers it as hwdec=ps4 and falls back to software decoding when it cannot be opened or keeps
 * failing. Registered after every other H.264 decoder: never chosen unless asked for.
 */

#include "avcodec.h"
#include "decode.h"
#include "internal.h"
#include "v7hw_bridge.h"

/* the application provides these (weak: a program without them gets AVERROR(ENOSYS) at open) */
extern int v7hw_open(const V7HwStream *stream, char *why, int whyLen) __attribute__((weak));
extern int v7hw_decode(int session, const uint8_t *au, int size, int64_t pts, V7HwPicture *pic) __attribute__((weak));
extern int v7hw_drain(int session, V7HwPicture *pic) __attribute__((weak));
extern int v7hw_copy(int session, uint8_t *y, int lineY, uint8_t *u, int lineU, uint8_t *v, int lineV)
    __attribute__((weak));
extern void v7hw_flush(int session) __attribute__((weak));
extern int v7hw_buffer(int session, int width, int height, V7HwBuffer *buffer) __attribute__((weak));
extern void v7hw_close(int session) __attribute__((weak));

typedef struct PS4DecContext {
    int session;
    int draining;
    AVPacket *pkt;
} PS4DecContext;

static av_cold int ps4_init(AVCodecContext *avctx)
{
    PS4DecContext *s = avctx->priv_data;
    V7HwStream st;
    char why[192] = "";

    s->session = -1;
    if (!v7hw_open || !v7hw_decode || !v7hw_drain || !v7hw_copy || !v7hw_flush || !v7hw_close)
        return AVERROR(ENOSYS);
    st.profile = avctx->profile > 0 ? (avctx->profile & 0xff) : 0;
    st.level = avctx->level > 0 ? avctx->level : 0;
    st.width = avctx->width;
    st.height = avctx->height;
    st.extradata = avctx->extradata;
    st.extradataSize = avctx->extradata_size;
    s->session = v7hw_open(&st, why, sizeof(why));
    if (s->session < 0) {
        av_log(avctx, AV_LOG_WARNING, "PS4 hardware decoder not used: %s\n", why);
        return AVERROR(ENOSYS);
    }
    s->pkt = av_packet_alloc();
    if (!s->pkt) {
        v7hw_close(s->session);
        s->session = -1;
        return AVERROR(ENOMEM);
    }
    avctx->pix_fmt = AV_PIX_FMT_YUV420P;
    av_log(avctx, AV_LOG_INFO, "PS4 hardware decoder session %d\n", s->session);
    return 0;
}

static av_cold int ps4_close(AVCodecContext *avctx)
{
    PS4DecContext *s = avctx->priv_data;
    if (s->session >= 0 && v7hw_close)
        v7hw_close(s->session);
    s->session = -1;
    av_packet_free(&s->pkt);
    return 0;
}

static void ps4_flush(AVCodecContext *avctx)
{
    PS4DecContext *s = avctx->priv_data;
    s->draining = 0;
    if (s->session >= 0)
        v7hw_flush(s->session);
}

/* The frame's memory: the application's (NG11: memory its GPU work reads where it is) if it gives some, else
 * FFmpeg's own. The decoder never keeps a frame: it only copies each picture into one. */
static int ps4_get_buffer(AVCodecContext *avctx, AVFrame *frame)
{
    PS4DecContext *s = avctx->priv_data;
    V7HwBuffer b;
    int ret, i;

    if (v7hw_buffer && v7hw_buffer(s->session, avctx->width, avctx->height, &b) == 0) {
        frame->buf[0] = av_buffer_create(b.base, b.size, b.release, b.opaque, 0);
        if (!frame->buf[0]) {
            b.release(b.opaque, b.base);
            return AVERROR(ENOMEM);
        }
        frame->width  = avctx->width;
        frame->height = avctx->height;
        frame->format = avctx->pix_fmt;
        ret = ff_decode_frame_props(avctx, frame);
        if (ret < 0) {
            av_frame_unref(frame);
            return ret;
        }
        for (i = 0; i < 3; i++) {
            frame->data[i]     = b.data[i];
            frame->linesize[i] = b.linesize[i];
        }
        return 0;
    }
    return ff_get_buffer(avctx, frame, 0);
}

static int ps4_output(AVCodecContext *avctx, AVFrame *frame, const V7HwPicture *pic)
{
    PS4DecContext *s = avctx->priv_data;
    int ret;

    if (pic->width <= 0 || pic->height <= 0)
        return AVERROR_INVALIDDATA;
    if (pic->width != avctx->width || pic->height != avctx->height) {
        ret = ff_set_dimensions(avctx, pic->width, pic->height);
        if (ret < 0)
            return ret;
    }
    ret = ps4_get_buffer(avctx, frame);
    if (ret < 0)
        return ret;
    if (v7hw_copy(s->session, frame->data[0], frame->linesize[0], frame->data[1], frame->linesize[1],
                  frame->data[2], frame->linesize[2]) < 0) {
        av_frame_unref(frame);
        return AVERROR_INVALIDDATA;
    }
    frame->pts = pic->pts == V7HW_NO_PTS ? AV_NOPTS_VALUE : pic->pts;
    frame->pkt_dts = AV_NOPTS_VALUE;
    return 0;
}

static int ps4_receive_frame(AVCodecContext *avctx, AVFrame *frame)
{
    PS4DecContext *s = avctx->priv_data;
    V7HwPicture pic;
    int ret;

    for (;;) {
        if (s->draining) {
            ret = v7hw_drain(s->session, &pic);
            if (ret > 0)
                return ps4_output(avctx, frame, &pic);
            return ret < 0 ? AVERROR_INVALIDDATA : AVERROR_EOF;
        }
        ret = ff_decode_get_packet(avctx, s->pkt);
        if (ret == AVERROR_EOF) {
            s->draining = 1;
            continue;
        }
        if (ret < 0)
            return ret;
        ret = v7hw_decode(s->session, s->pkt->data, s->pkt->size,
                          s->pkt->pts != AV_NOPTS_VALUE ? s->pkt->pts : V7HW_NO_PTS, &pic);
        av_packet_unref(s->pkt);
        if (ret < 0)
            return AVERROR_INVALIDDATA;   /* mpv counts these and decodes in software after a few */
        if (ret > 0)
            return ps4_output(avctx, frame, &pic);
    }
}

const AVCodec ff_h264_ps4_decoder = {
    .name           = "h264_ps4",
    .long_name      = NULL_IF_CONFIG_SMALL("H.264 (PS4 hardware decoder, experimental)"),
    .type           = AVMEDIA_TYPE_VIDEO,
    .id             = AV_CODEC_ID_H264,
    .priv_data_size = sizeof(PS4DecContext),
    .init           = ps4_init,
    .close          = ps4_close,
    .receive_frame  = ps4_receive_frame,
    .flush          = ps4_flush,
    .bsfs           = "h264_mp4toannexb",
    .capabilities   = AV_CODEC_CAP_DELAY | AV_CODEC_CAP_AVOID_PROBING | AV_CODEC_CAP_HARDWARE,
    .caps_internal  = FF_CODEC_CAP_SETS_PKT_DTS,
    .pix_fmts       = (const enum AVPixelFormat[]) { AV_PIX_FMT_YUV420P, AV_PIX_FMT_NONE },
    .wrapper_name   = "ps4",
};
