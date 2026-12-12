// NG19: picture subtitles (PGS, DVB, DVD, XSUB) drawn with the text-subtitle shader (host-testable, no platform calls).
//
// Why: the console's libmpv renders only with its 5 precompiled shaders (ra_ps4.c). mpv 0.34.1 draws a picture
// subtitle as an RGBA bitmap, whose fragment shader ("color = texture(osdtex, texcoord).bgra" + colour mapping, SHA-256
// 94C63EAE...) is not among them, so every PGS / DVB / DVD subtitle failed with "precompiled shader not found". Text
// subtitles use libass parts: one colour per part times an 8-bit coverage mask (frag_sub, precompiled). This module
// turns one paletted subtitle picture into a few such parts that, drawn in order with mpv's libass blending
// (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), give the same picture:
//
//   base layer B (the colour at the subtitle's edges: outline, shadow or box), then up to 5 colour layers G_k.
//   A palette entry of colour C = t * G_k + (1 - t) * B and opacity A is drawn with coverage
//       base mb = (1 - t) A / (1 - t A),   layer k mo = t A          (all other layers 0)
//   which composes to exactly C over the video with opacity A (any t and A). Entries off every B..G_k line are
//   projected onto the nearest one (the error is reported).
//
// The base layer covers the whole letter (fill and outline) with one continuous mask, and the colour layers are
// smooth, so bilinear scaling of the masks (720p / SD subtitles on a 1080p screen) leaves no seams between colours.
//
// Used by the patched mpv object sub/sd_lavc.c (scripts/mpv-ps4/sd_lavc-layers.patch) through the C entry point
// below; the struct is repeated there and checked by its size.

#ifndef PS4IPTV_PLAYER_SUBTITLE_LAYERS_H
#define PS4IPTV_PLAYER_SUBTITLE_LAYERS_H

#include <stddef.h>
#include <stdint.h>

#define V7_SUB_LAYERS_MAX 6

#ifdef __cplusplus
extern "C" {
#endif

struct v7_sub_layer_plan {
    int count;                                   // layers to draw, base first (0: nothing visible)
    uint32_t color[V7_SUB_LAYERS_MAX];           // libass colour 0xRRGGBBTT (TT = 255 - opacity; always 0 here)
    uint8_t mask[V7_SUB_LAYERS_MAX][256];        // each palette index's coverage in each layer
};

// palette: nb_colors entries 0xAARRGGBB with straight alpha (FFmpeg's AVSubtitleRect data[1]); indexes at or above
// nb_colors are transparent. pixels: w x h indexes, stride bytes per row. gray: mpv's sub-gray (colours averaged).
// plan_size must be sizeof(struct v7_sub_layer_plan). Returns 1 with the plan, 0 when the arguments are invalid.
int v7_sub_layers_plan(const uint32_t *palette, int nb_colors, const uint8_t *pixels, int w, int h, int stride,
                       int gray, struct v7_sub_layer_plan *plan, size_t plan_size);

#ifdef __cplusplus
}

#include <string>

namespace sublayers {

    struct Stats {
        int layers = 0;                // as in the plan
        int visibleEntries = 0;        // palette entries with pixels and opacity
        double maxResidual = 0;        // largest colour distance (0..441) of an entry projected onto a layer line
        double weightedResidual = 0;   // mean over visible pixels, weighted by opacity
    };

    // the same as v7_sub_layers_plan, with what the fit costs (host tests, the Validation log)
    bool plan(const uint32_t *palette, int colors, const uint8_t *pixels, int w, int h, int stride, bool gray,
              v7_sub_layer_plan &out, Stats *stats = nullptr);

    // what mpv asked v7_sub_layers_plan for since V7 started (its thread; read from any): picture parts planned, the
    // layers they became, and parts refused (those reach the renderer as before, which cannot draw them). Validation
    // compares them before and after a subtitle step: proof that the console's mpv used the layers.
    struct Counters {
        unsigned long long parts = 0, layers = 0, refused = 0;
    };
    Counters counters();
}
#endif

#endif // PS4IPTV_PLAYER_SUBTITLE_LAYERS_H
