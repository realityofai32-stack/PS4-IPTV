/*
 * "v7video": V7 Player's video processing (picture filters, motion smoothing) as an FFmpeg 5.0 filter.
 * Copyright (C) 2026 V7 Player contributors. Licensed under the GPL, version 3 or later (V7 Player's licence); this
 * file is added to FFmpeg by scripts/build-ffmpeg-tls.sh and is not part of upstream FFmpeg.
 *
 * Only frames are moved here: every decision and all processing is in the application (v7video_bridge.h), on its own
 * threads. Every pixel format is accepted and everything that is not 8-bit 4:2:0 passes through untouched, so FFmpeg
 * never adds a conversion.
 *
 * Reading ahead: the application works on several frames at once, so this filter asks for input as long as there is
 * room, also when a frame was just sent on (see ask()). Nothing can wake a filter up from another thread: with no
 * finished frame and no room, it waits inside v7video_pull().
 */

#include <math.h>

#include "libavutil/avutil.h"
#include "libavutil/frame.h"
#include "libavutil/pixdesc.h"
#include "avfilter.h"
#include "filters.h"
#include "internal.h"
#include "v7video_bridge.h"
#include "video.h"

extern void *v7video_open(const V7VideoFrames *frames, int width, int height, int usable) __attribute__((weak));
extern void v7video_close(void *session) __attribute__((weak));
extern int v7video_wants_input(void *session) __attribute__((weak));
extern void v7video_push(void *session, void *frame) __attribute__((weak));
extern int v7video_pull(void *session, int ended, void **frame) __attribute__((weak));

typedef struct V7VideoContext {
    void *session;       /* NULL: frames pass through */
    int ended, status;   /* no further input (the reason) */
    int64_t last;        /* the last timestamp sent on */
} V7VideoContext;

static int usable(const AVFrame *f, const AVFilterLink *outlink)
{
    return f->format == AV_PIX_FMT_YUV420P && f->width == outlink->w && f->height == outlink->h &&
           f->linesize[0] > 0 && f->linesize[1] > 0 && f->linesize[2] > 0;
}

static void *frame_create(void *context, void *like)
{
    AVFilterContext *ctx = context;
    AVFilterLink *outlink = ctx->outputs[0];
    AVFrame *out = ff_get_video_buffer(outlink, outlink->w, outlink->h);
    if (out && av_frame_copy_props(out, like) < 0)
        av_frame_free(&out);
    return out;
}

static void *frame_share(void *frame)
{
    return av_frame_clone(frame);
}

static void frame_release(void *frame)
{
    AVFrame *f = frame;
    av_frame_free(&f);
}

static int frame_view(void *context, void *frame, V7VideoPicture *picture)
{
    AVFilterContext *ctx = context;
    const AVFrame *f = frame;
    V7VideoPicture p = { { f->data[0], f->data[1], f->data[2] },
                         { f->linesize[0], f->linesize[1], f->linesize[2] }, f->width, f->height };
    *picture = p;
    return usable(f, ctx->outputs[0]);
}

static double frame_time(void *frame)
{
    const AVFrame *f = frame;
    return f->pts == AV_NOPTS_VALUE ? NAN : f->pts / 1000000.0;
}

static void frame_set_time(void *frame, double seconds)
{
    AVFrame *f = frame;
    if (isfinite(seconds))
        f->pts = llrint(seconds * 1000000.0);
}

static int frame_interlaced(void *frame)
{
    const AVFrame *f = frame;
    return f->interlaced_frame;
}

static int config_output(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    AVFilterLink *inlink = ctx->inputs[0];
    V7VideoContext *s = ctx->priv;
    const V7VideoFrames frames = { ctx, frame_create, frame_share, frame_release, frame_view, frame_time,
                                   frame_set_time, frame_interlaced };

    outlink->w = inlink->w;
    outlink->h = inlink->h;
    outlink->sample_aspect_ratio = inlink->sample_aspect_ratio;
    outlink->time_base = (AVRational){ 1, 1000000 };   /* pictures between two source ones need fine timestamps */
    outlink->frame_rate = (AVRational){ 0, 1 };        /* not constant */
    s->last = AV_NOPTS_VALUE;
    s->ended = 0;
    if (s->session)
        v7video_close(s->session);
    s->session = NULL;
    if (v7video_open && v7video_close && v7video_wants_input && v7video_push && v7video_pull)
        s->session = v7video_open(&frames, inlink->w, inlink->h, inlink->format == AV_PIX_FMT_YUV420P);
    return 0;
}

static av_cold void uninit(AVFilterContext *ctx)
{
    V7VideoContext *s = ctx->priv;
    if (s->session)
        v7video_close(s->session);
    s->session = NULL;
}

/* sends f on (its timestamp is in the output's time base already; never earlier than or equal to the last one) */
static int show(AVFilterContext *ctx, AVFrame *f)
{
    V7VideoContext *s = ctx->priv;
    f->pkt_duration = 0;
    if (f->pts != AV_NOPTS_VALUE) {
        if (s->last != AV_NOPTS_VALUE && f->pts <= s->last && s->last - f->pts < 1000)
            f->pts = s->last + 1;   /* rounding */
        s->last = f->pts;
    }
    return ff_filter_frame(ctx->outputs[0], f);
}

/* the next input frame, in the output's time base; 0: none there */
static int take(AVFilterContext *ctx, AVFrame **in)
{
    AVFilterLink *inlink = ctx->inputs[0];
    int ret = ff_inlink_consume_frame(inlink, in);
    if (ret > 0 && (*in)->pts != AV_NOPTS_VALUE)
        (*in)->pts = av_rescale_q((*in)->pts, inlink->time_base, ctx->outputs[0]->time_base);
    return ret;
}

/* Asks for another frame. The graph itself would pass this on to a source only when no other filter can run, and a
 * filter with finished frames can always run: the queue would only be filled again once it was empty. mpv adds frames
 * when the source counted a request, so the source is told directly, the way ff_request_frame_to_filter() does it.
 * Its request_frame() only counts. */
static void ask(AVFilterLink *inlink)
{
    ff_inlink_request_frame(inlink);
    if (!inlink->src->nb_inputs && inlink->srcpad->request_frame)
        inlink->srcpad->request_frame(inlink);
}

static int finish(AVFilterContext *ctx)
{
    V7VideoContext *s = ctx->priv;
    ff_outlink_set_status(ctx->outputs[0], s->status, s->last == AV_NOPTS_VALUE ? 0 : s->last + 1);
    return 0;
}

static int activate(AVFilterContext *ctx)
{
    AVFilterLink *inlink = ctx->inputs[0];
    AVFilterLink *outlink = ctx->outputs[0];
    V7VideoContext *s = ctx->priv;
    AVFrame *frame = NULL;
    void *done = NULL;
    int64_t pts;
    int ret, what = V7VIDEO_MORE;

    FF_FILTER_FORWARD_STATUS_BACK(outlink, inlink);

    while (!s->ended && (!s->session || v7video_wants_input(s->session))) {
        ret = take(ctx, &frame);
        if (ret < 0)
            return ret;
        if (ret == 0) {
            if (ff_inlink_acknowledge_status(inlink, &s->status, &pts))
                s->ended = 1;
            break;
        }
        if (!s->session)
            return show(ctx, frame);
        v7video_push(s->session, frame);
    }
    if (!s->session) {
        if (s->ended)
            return finish(ctx);
        FF_FILTER_FORWARD_WANTED(outlink, inlink);
        return FFERROR_NOT_READY;
    }

    if (ff_outlink_frame_wanted(outlink)) {
        what = v7video_pull(s->session, s->ended, &done);
        if (what == V7VIDEO_END)
            return finish(ctx);
    } else if (s->ended) {
        return FFERROR_NOT_READY;
    }
    /* Ask for more while there is room. Frames that are queued already are taken first: a link with a pending end of
     * input must not be asked (it has queued frames until they are taken). */
    ret = 0;
    if (!s->ended && v7video_wants_input(s->session)) {
        if (ff_inlink_queued_frames(inlink))
            ff_filter_set_ready(ctx, 100);
        else
            ask(inlink);
        ret = 1;
    }
    if (what == V7VIDEO_FRAME)
        return show(ctx, done);
    return ret ? 0 : FFERROR_NOT_READY;
}

static const AVFilterPad v7video_inputs[] = {
    {
        .name = "default",
        .type = AVMEDIA_TYPE_VIDEO,
    },
};

static const AVFilterPad v7video_outputs[] = {
    {
        .name         = "default",
        .type         = AVMEDIA_TYPE_VIDEO,
        .config_props = config_output,
    },
};

const AVFilter ff_vf_v7video = {
    .name        = "v7video",
    .description = NULL_IF_CONFIG_SMALL("V7 Player's video processing."),
    .priv_size   = sizeof(V7VideoContext),
    .uninit      = uninit,
    .activate    = activate,
    FILTER_INPUTS(v7video_inputs),
    FILTER_OUTPUTS(v7video_outputs),
};
