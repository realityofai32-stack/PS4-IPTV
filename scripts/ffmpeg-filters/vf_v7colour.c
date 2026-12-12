/*
 * "v7colour": V7 Player's colour mapping of pictures the PS4's mpv renderer cannot draw (HLG, HDR10 with metadata,
 * BT.2020 / P3 SDR) into 8-bit BT.709 SDR, as an FFmpeg 5.0 filter.
 * Copyright (C) 2026 V7 Player contributors. Licensed under the GPL, version 3 or later (V7 Player's licence); this
 * file is added to FFmpeg by scripts/build-ffmpeg-tls.sh and is not part of upstream FFmpeg.
 *
 * Only frames are moved here: the conversion is in the application (v7colour_bridge.h; on the console its graphics
 * processor). The source's description comes as options (mpv's names, as V7's colour plan read them), not from the
 * frames: an untagged picture keeps mpv's reading. 4:2:0 in, 8 to 16 bits; 8-bit 4:2:0 out, described as BT.709 SDR.
 * When the application does not convert a picture, it is passed on with only that description (its samples reduced to
 * 8 bits): drawn, its colours approximate, never the renderer's error blue.
 * NG28: "fit" halves a picture larger than 1920x1088 (4K) on the way, to (w / 16 * 8) x (h / 4 * 2) (the source's last
 * columns / rows that do not make a whole output block are left out); "plain" maps no colour (a picture the renderer
 * draws as it is): its description is kept, only the range becomes limited. A picture the application does not
 * convert is then halved here (the mean of 2 x 2 samples, rounded to 8 bits).
 */

#include <math.h>
#include <string.h>

#include "libavutil/avutil.h"
#include "libavutil/frame.h"
#include "libavutil/opt.h"
#include "libavutil/pixdesc.h"
#include "avfilter.h"
#include "formats.h"
#include "internal.h"
#include "v7colour_bridge.h"
#include "video.h"

extern void *v7colour_open(const char *matrix, const char *levels, const char *primaries, const char *gamma,
                           double peak, int width, int height, int depth) __attribute__((weak));
extern int v7colour_convert(void *session, const uint8_t *const in[3], const int inStride[3], uint8_t *const out[3],
                            const int outStride[3], double time, double interval) __attribute__((weak));
extern void v7colour_close(void *session) __attribute__((weak));
extern void *v7colour_open2(const char *matrix, const char *levels, const char *primaries, const char *gamma,
                            double peak, int width, int height, int depth, int mode) __attribute__((weak));

/* NG28: the application asks for "fit" and "plain" only when this is there (v7colour_bridge.h) */
int v7colour_modes(void);
int v7colour_modes(void)
{
    return 1;
}

typedef struct V7ColourContext {
    const AVClass *class;
    char *matrix, *levels, *primaries, *gamma;
    double peak;
    int fit, plain;    /* NG28 */
    void *session;     /* NULL: described only */
    int depth;
    int64_t last;      /* the last input timestamp (its time base), for the interval */
} V7ColourContext;

#define OFFSET(x) offsetof(V7ColourContext, x)
#define FLAGS AV_OPT_FLAG_FILTERING_PARAM | AV_OPT_FLAG_VIDEO_PARAM

static const AVOption v7colour_options[] = {
    { "matrix",    "the source's matrix (mpv's name)",    OFFSET(matrix),    AV_OPT_TYPE_STRING, { .str = "bt.709" },  0, 0, FLAGS },
    { "levels",    "the source's range (mpv's name)",     OFFSET(levels),    AV_OPT_TYPE_STRING, { .str = "limited" }, 0, 0, FLAGS },
    { "primaries", "the source's primaries (mpv's name)", OFFSET(primaries), AV_OPT_TYPE_STRING, { .str = "bt.709" },  0, 0, FLAGS },
    { "gamma",     "the source's transfer (mpv's name)",  OFFSET(gamma),     AV_OPT_TYPE_STRING, { .str = "bt.1886" }, 0, 0, FLAGS },
    { "peak",      "the signal's peak / 203 nit, 0: none", OFFSET(peak),     AV_OPT_TYPE_DOUBLE, { .dbl = 0 },         0, 10000, FLAGS },
    { "fit",       "halve a picture larger than 1920x1088", OFFSET(fit),     AV_OPT_TYPE_BOOL,   { .i64 = 0 },         0, 1, FLAGS },
    { "plain",     "no colour mapping (with fit)",        OFFSET(plain),     AV_OPT_TYPE_BOOL,   { .i64 = 0 },         0, 1, FLAGS },
    { NULL }
};

AVFILTER_DEFINE_CLASS(v7colour);

static int query_formats(AVFilterContext *ctx)
{
    static const enum AVPixelFormat in[] = { AV_PIX_FMT_YUV420P, AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV420P9,
                                             AV_PIX_FMT_YUV420P10, AV_PIX_FMT_YUV420P12, AV_PIX_FMT_YUV420P14,
                                             AV_PIX_FMT_YUV420P16, AV_PIX_FMT_NONE };
    static const enum AVPixelFormat out[] = { AV_PIX_FMT_YUV420P, AV_PIX_FMT_NONE };
    int ret = ff_formats_ref(ff_make_format_list(in), &ctx->inputs[0]->outcfg.formats);
    if (ret < 0)
        return ret;
    return ff_formats_ref(ff_make_format_list(out), &ctx->outputs[0]->incfg.formats);
}

static int config_input(AVFilterLink *inlink)
{
    AVFilterContext *ctx = inlink->dst;
    V7ColourContext *s = ctx->priv;
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(inlink->format);

    s->depth = d ? d->comp[0].depth : 8;
    s->last = AV_NOPTS_VALUE;
    if (s->session)
        v7colour_close(s->session);
    s->session = NULL;
    if (s->fit || s->plain) {
        if (v7colour_open2 && v7colour_convert && v7colour_close)
            s->session = v7colour_open2(s->matrix, s->levels, s->primaries, s->gamma, s->peak, inlink->w, inlink->h,
                                        s->depth, (s->fit ? V7COLOUR_FIT : 0) | (s->plain ? V7COLOUR_PLAIN : 0));
    } else if (v7colour_open && v7colour_convert && v7colour_close) {
        s->session = v7colour_open(s->matrix, s->levels, s->primaries, s->gamma, s->peak, inlink->w, inlink->h,
                                   s->depth);
    }
    return 0;
}

/* NG28: the output's size (halved with fit, when the picture can be) */
static int config_output(AVFilterLink *outlink)
{
    AVFilterContext *ctx = outlink->src;
    V7ColourContext *s = ctx->priv;
    AVFilterLink *inlink = ctx->inputs[0];

    outlink->w = inlink->w;
    outlink->h = inlink->h;
    if (s->fit && inlink->w >= 16 && inlink->h >= 4) {
        outlink->w = inlink->w / 16 * 8;
        outlink->h = inlink->h / 4 * 2;
    }
    outlink->sample_aspect_ratio = inlink->sample_aspect_ratio;
    return 0;
}

static av_cold void uninit(AVFilterContext *ctx)
{
    V7ColourContext *s = ctx->priv;
    if (s->session)
        v7colour_close(s->session);
    s->session = NULL;
}

/* a picture only described keeps its matrix (BT.2020's constant luminance read as its other one: the renderer has no
 * shader for it) */
static enum AVColorSpace source_matrix(const char *m)
{
    if (!m)
        return AVCOL_SPC_BT709;
    if (!strcmp(m, "bt.2020-ncl") || !strcmp(m, "bt.2020-cl"))
        return AVCOL_SPC_BT2020_NCL;
    if (!strcmp(m, "bt.601"))
        return AVCOL_SPC_BT470BG;
    if (!strcmp(m, "smpte-240m"))
        return AVCOL_SPC_SMPTE240M;
    return AVCOL_SPC_BT709;
}

/* the picture as it is, its samples rounded to 8 bits */
static void reduce(const AVFrame *in, AVFrame *out, int depth)
{
    for (int p = 0; p < 3; p++) {
        const int w = p ? (in->width + 1) / 2 : in->width, h = p ? (in->height + 1) / 2 : in->height;
        for (int y = 0; y < h; y++) {
            uint8_t *o = out->data[p] + (ptrdiff_t) y * out->linesize[p];
            if (depth <= 8) {
                memcpy(o, in->data[p] + (ptrdiff_t) y * in->linesize[p], w);
            } else {
                const uint16_t *i = (const uint16_t *) (in->data[p] + (ptrdiff_t) y * in->linesize[p]);
                const int shift = depth - 8, half = 1 << (shift - 1);
                for (int x = 0; x < w; x++) {
                    const int v = (i[x] + half) >> shift;
                    o[x] = v > 255 ? 255 : v;
                }
            }
        }
    }
}

/* NG28: the picture halved here (fit, not converted): each sample the mean of its 2 x 2, rounded to 8 bits */
static void halve(const AVFrame *in, AVFrame *out, int depth)
{
    for (int p = 0; p < 3; p++) {
        const int w = p ? out->width / 2 : out->width, h = p ? out->height / 2 : out->height;
        for (int y = 0; y < h; y++) {
            uint8_t *o = out->data[p] + (ptrdiff_t) y * out->linesize[p];
            if (depth <= 8) {
                const uint8_t *a = in->data[p] + (ptrdiff_t) (2 * y) * in->linesize[p], *b = a + in->linesize[p];
                for (int x = 0; x < w; x++)
                    o[x] = (a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + 2) >> 2;
            } else {
                const uint16_t *a = (const uint16_t *) (in->data[p] + (ptrdiff_t) (2 * y) * in->linesize[p]);
                const uint16_t *b = (const uint16_t *) ((const uint8_t *) a + in->linesize[p]);
                const int shift = depth - 8 + 2, half = 1 << (shift - 1);
                for (int x = 0; x < w; x++) {
                    const int v = (a[2 * x] + a[2 * x + 1] + b[2 * x] + b[2 * x + 1] + half) >> shift;
                    o[x] = v > 255 ? 255 : v;
                }
            }
        }
    }
}

static int filter_frame(AVFilterLink *inlink, AVFrame *in)
{
    AVFilterContext *ctx = inlink->dst;
    AVFilterLink *outlink = ctx->outputs[0];
    V7ColourContext *s = ctx->priv;
    AVFrame *out = ff_get_video_buffer(outlink, outlink->w, outlink->h);
    double interval = 0, time = in->pts == AV_NOPTS_VALUE ? NAN : in->pts * av_q2d(inlink->time_base);
    int done = 0;

    if (!out) {
        av_frame_free(&in);
        return AVERROR(ENOMEM);
    }
    av_frame_copy_props(out, in);
    if (in->pts != AV_NOPTS_VALUE) {
        if (s->last != AV_NOPTS_VALUE && in->pts > s->last)
            interval = (in->pts - s->last) * av_q2d(inlink->time_base);
        s->last = in->pts;
    }
    if (s->session) {
        const uint8_t *const src[3] = { in->data[0], in->data[1], in->data[2] };
        const int srcStride[3] = { in->linesize[0], in->linesize[1], in->linesize[2] };
        uint8_t *const dst[3] = { out->data[0], out->data[1], out->data[2] };
        const int dstStride[3] = { out->linesize[0], out->linesize[1], out->linesize[2] };
        done = v7colour_convert(s->session, src, srcStride, dst, dstStride, time, interval);
    }
    if (!done && (out->width != in->width || out->height != in->height))
        halve(in, out, s->depth);
    else if (!done)
        reduce(in, out, s->depth);
    av_frame_free(&in);

    if (s->plain) {
        /* the picture as the renderer draws it: its own description; limited range when the application made it */
        if (done)
            out->color_range = AVCOL_RANGE_MPEG;
        return ff_filter_frame(outlink, out);
    }

    /* described as BT.709 SDR (a picture only described keeps its range); the HDR metadata goes: mpv would read a
     * peak from it */
    out->color_primaries = AVCOL_PRI_BT709;
    out->color_trc = AVCOL_TRC_BT709;
    out->colorspace = done ? AVCOL_SPC_BT709 : source_matrix(s->matrix);
    out->color_range = !done && s->levels && !strcmp(s->levels, "full") ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    av_frame_remove_side_data(out, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    av_frame_remove_side_data(out, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    av_frame_remove_side_data(out, AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
    return ff_filter_frame(outlink, out);
}

static const AVFilterPad v7colour_inputs[] = {
    {
        .name         = "default",
        .type         = AVMEDIA_TYPE_VIDEO,
        .filter_frame = filter_frame,
        .config_props = config_input,
    },
};

static const AVFilterPad v7colour_outputs[] = {
    {
        .name         = "default",
        .type         = AVMEDIA_TYPE_VIDEO,
        .config_props = config_output,
    },
};

const AVFilter ff_vf_v7colour = {
    .name          = "v7colour",
    .description   = NULL_IF_CONFIG_SMALL("V7 Player's colour mapping to BT.709 SDR."),
    .priv_size     = sizeof(V7ColourContext),
    .priv_class    = &v7colour_class,
    .uninit        = uninit,
    FILTER_INPUTS(v7colour_inputs),
    FILTER_OUTPUTS(v7colour_outputs),
    FILTER_QUERY_FUNC(query_formats),
};
