// NG20: the colour plan (src/player/colour_plan.h). What the renderer draws and what V7 does otherwise, for every case
// tests/v7-ng20/shader_oracle measured with the console's own shader table: there each plan's chain was set during
// playback and mpv's error blue was gone from the renderer 0.5 s later (tests/v7-ng20/COLOUR.md). Here the plans are
// checked against that table, and the chains the oracle accepted are held fixed.

#include "check.h"
#include "../../src/player/colour_plan.h"

using namespace colourplan;

namespace {

    Params P(const char *pixfmt, const char *matrix, const char *primaries, const char *gamma, double peak = 1,
             const char *light = "display", int w = 1920, int h = 1080, double fps = 25, const char *levels = "limited") {
        Params p;
        p.pixfmt = pixfmt;
        p.matrix = matrix;
        p.levels = levels;
        p.primaries = primaries;
        p.gamma = gamma;
        p.light = light;
        p.peak = peak;
        p.width = w;
        p.height = h;
        p.fps = fps;
        return p;
    }

    // what the planned filters hand the renderer (as mpv reported video-out-params in the oracle)
    Params after(const Plan &plan, Params p) {
        if (plan.convert) {
            p.pixfmt = "yuv420p";
            if (p.matrix == "rgb" || p.matrix == "xyz") {
                p.matrix = "bt.709";
                p.levels = "limited";
            }
        }
        if (plan.mapFilter.find(":plain=1") != std::string::npos) {
            // NG28: halved only, its description kept (limited range)
            CHECK(plan.mapFilter.rfind("v7colour=", 0) == 0 && plan.fit);
            p.pixfmt = "yuv420p";
            p.levels = "limited";
        } else if (!plan.mapFilter.empty()) {
            // NG20-FIX1: v7colour: 8-bit 4:2:0 BT.709 SDR, limited range
            CHECK(plan.mapFilter.rfind("v7colour=", 0) == 0);
            p.pixfmt = "yuv420p";
            p.matrix = "bt.709";
            p.levels = "limited";
            p.primaries = "bt.709";
            p.gamma = "bt.1886";
        }
        std::string tags = plan.tagFilter;
        while (!tags.empty()) {
            const size_t colon = tags.find(':');
            const std::string kv = tags.substr(0, colon);
            tags = colon == std::string::npos ? "" : tags.substr(colon + 1);
            const size_t eq = kv.find('=');
            const std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
            if (k == "primaries") p.primaries = v;
            else if (k == "gamma") p.gamma = v;
            else if (k == "light") p.light = v;
            else if (k == "sig-peak") p.peak = std::atof(v.c_str());
            else if (k == "colormatrix") p.matrix = v;
            else CHECK(false);
        }
        return p;
    }

    // gpu: NG20-FIX1, v7colour usable (the console's graphics processor)
    void drawnAfterPlan(const Params &in, Kind kind, bool gpu = false) {
        const Plan plan = colourplan::plan(in, gpu);
        if (plan.kind != kind) {
            fprintf(stderr, "  %s %s %s %s (gpu %d): %s\n", in.pixfmt.c_str(), in.matrix.c_str(), in.primaries.c_str(),
                    in.gamma.c_str(), (int) gpu, plan.summary.c_str());
        }
        CHECK(plan.kind == kind);
        CHECK(plan.gpu == !plan.mapFilter.empty());
        CHECK(gpu || plan.mapFilter.empty());          // without it nothing touches a pixel's colour
        CHECK(drawable(after(plan, in)));
        CHECK(drawable(after(safe(in), in)));   // the last resort draws everything too
        CHECK(safe(in).mapFilter.empty());
        CHECK(!plan.summary.empty());
    }
}

TEST(colour_plan_what_the_console_draws) {
    // drawn as decoded (oracle: frag_default / frag_59EAFD found)
    CHECK(drawable(P("yuv420p", "bt.709", "bt.709", "bt.1886")));
    CHECK(drawable(P("yuv420p10", "bt.709", "bt.709", "bt.1886")));
    CHECK(drawable(P("yuv422p", "bt.709", "bt.709", "bt.1886")));
    CHECK(drawable(P("yuv444p10", "bt.601", "bt.709", "bt.1886")));
    CHECK(drawable(P("yuv420p12", "bt.601", "bt.709", "bt.1886")));
    CHECK(drawable(P("yuvj422p", "bt.601", "bt.709", "bt.1886", 1, "display", 1280, 720, 25, "full")));
    CHECK(drawable(P("yuv410p", "bt.601", "bt.709", "bt.1886")));
    CHECK(drawable(P("yuv420p", "bt.601", "bt.601-625", "bt.1886", 1, "display", 720, 576)));
    CHECK(drawable(P("yuv420p", "bt.709", "bt.709", "srgb")));
    CHECK(drawable(P("yuv420p", "ycgco", "bt.709", "bt.1886")));
    CHECK(drawable(P("yuv420p", "smpte-240m", "bt.601-525", "bt.1886")));
    CHECK(drawable(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", PQ_PEAK)));          // HDR10 without metadata
    CHECK(drawable(P("yuv420p10", "bt.709", "display-p3", "pq", PQ_PEAK)));
    // mpv's error blue (oracle: no precompiled shader)
    CHECK(!drawable(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 1000 / 203.0)));   // HDR10 with MaxCLL 1000
    CHECK(!drawable(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4000 / 203.0)));
    CHECK(!drawable(P("yuv420p10", "bt.709", "bt.709", "pq", PQ_PEAK)));
    CHECK(!drawable(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, "hlg")));
    CHECK(!drawable(P("yuv420p10", "bt.2020-ncl", "bt.2020", "bt.1886")));
    CHECK(!drawable(P("yuv420p10", "bt.2020-cl", "bt.2020", "bt.1886")));
    CHECK(!drawable(P("yuv420p", "bt.709", "display-p3", "bt.1886")));
    CHECK(!drawable(P("yuv420p", "bt.709", "dci-p3", "bt.1886")));
    CHECK(!drawable(P("yuv420p", "bt.709", "bt.470m", "bt.1886")));
    CHECK(!drawable(P("yuv420p", "bt.709", "bt.709", "linear")));
    CHECK(!drawable(P("gbrp", "rgb", "bt.709", "srgb", 1, "display", 1920, 1080, 25, "full")));
    CHECK(!drawable(P("bgr0", "rgb", "bt.709", "srgb", 1, "display", 1920, 1080, 25, "full")));
    CHECK(!drawable(P("gray", "bt.601", "bt.709", "bt.1886")));
    CHECK(!drawable(P("yuva420p", "bt.601", "bt.709", "bt.1886")));
    CHECK(!drawable(P("nv12", "bt.601", "bt.709", "bt.1886")));
    CHECK(!drawable(P("p010", "bt.709", "bt.2020", "pq", PQ_PEAK)));
}

TEST(colour_plan_every_case_is_drawn) {
    // the same with and without the graphics processor
    for (bool gpu: {false, true}) {
        drawnAfterPlan(P("yuv420p", "bt.709", "bt.709", "bt.1886"), Kind::Native, gpu);
        drawnAfterPlan(P("yuvj422p", "bt.601", "bt.709", "bt.1886", 1, "display", 1280, 720, 25, "full"), Kind::Native, gpu);
        drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", PQ_PEAK), Kind::Native, gpu);
        drawnAfterPlan(P("yuv420p", "bt.709", "prophoto", "bt.1886"), Kind::Approx, gpu);       // primaries not known
        drawnAfterPlan(P("yuv420p", "bt.709", "bt.709", "s-log1"), Kind::Approx, gpu);
        drawnAfterPlan(P("yuv420p", "bt.709", "bt.709", "bt.1886", 1, "709-1886"), Kind::Mapped, gpu);   // description only
        drawnAfterPlan(P("gbrp", "rgb", "bt.709", "srgb", 1, "display", 1920, 1080, 25, "full"), Kind::Convert, gpu);
        drawnAfterPlan(P("gray10", "bt.601", "bt.709", "bt.1886"), Kind::Convert, gpu);
        drawnAfterPlan(P("yuva420p", "bt.601", "bt.709", "bt.1886"), Kind::Convert, gpu);
        drawnAfterPlan(P("nv12", "bt.601", "bt.709", "bt.1886"), Kind::Convert, gpu);
        drawnAfterPlan(P("uyvy422", "bt.601", "bt.709", "bt.1886"), Kind::Convert, gpu);
        // what v7colour does not take: 4:2:2, a width not a multiple of 8, larger than 1920x1088
        drawnAfterPlan(P("yuv422p10", "bt.2020-ncl", "bt.2020", "hlg", 4.9, "hlg"), Kind::Approx, gpu);
        drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 4.9, "hlg", 854, 480), Kind::Approx, gpu);
        drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 4.9, "hlg", 3840, 2160), Kind::Approx, gpu);
        drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 1000 / 203.0, "display", 3840, 2160), Kind::Hdr10, gpu);
    }
    // NG20: without it (the PC, a failed or too slow conversion): HDR10 by the console's shader, the rest described
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 1000 / 203.0), Kind::Hdr10);
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4000 / 203.0), Kind::Hdr10);
    drawnAfterPlan(P("yuv420p10", "bt.709", "bt.709", "pq", PQ_PEAK), Kind::Hdr10);
    drawnAfterPlan(P("yuv420p10", "bt.2020-cl", "bt.2020", "pq", 1000 / 203.0), Kind::Hdr10);
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, "hlg"), Kind::Approx);
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "bt.1886"), Kind::Approx);
    drawnAfterPlan(P("yuv420p", "bt.709", "display-p3", "bt.1886"), Kind::Approx);
    drawnAfterPlan(P("yuv420p", "bt.709", "bt.709", "linear"), Kind::Approx);
    drawnAfterPlan(P("gbrp", "rgb", "bt.2020", "srgb", 1, "display", 1280, 720, 25, "full"), Kind::Approx);
    // NG20-FIX1: with it, every pixel as mpv would have drawn it
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 1000 / 203.0), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4000 / 203.0), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p10", "bt.709", "bt.709", "pq", PQ_PEAK), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p10", "bt.2020-cl", "bt.2020", "pq", 1000 / 203.0), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, "hlg"), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, "hlg", 1920, 1080, 50), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "bt.1886"), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p10", "bt.2020-cl", "bt.2020", "bt.1886"), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p", "bt.709", "display-p3", "bt.1886"), Kind::Mapped, true);
    drawnAfterPlan(P("yuvj420p", "bt.709", "display-p3", "bt.1886", 1, "display", 1920, 1080, 25, "full"), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p", "bt.709", "dci-p3", "bt.1886"), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p", "bt.709", "bt.470m", "bt.1886", 1, "display", 720, 480, 29.97), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p", "bt.709", "bt.709", "linear"), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p", "bt.709", "bt.709", "gamma2.2"), Kind::Mapped, true);
    drawnAfterPlan(P("yuv420p12", "bt.2020-ncl", "bt.2020", "hlg", 4.9, "hlg", 1280, 720), Kind::Mapped, true);
    drawnAfterPlan(P("gbrp", "rgb", "bt.2020", "srgb", 1, "display", 1280, 720, 25, "full"), Kind::Mapped, true);
}

TEST(colour_plan_filters_as_the_oracle_ran_them) {
    // HDR10 with metadata, no graphics processor: the peak only (no pixel touched)
    Plan p = plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 1000 / 203.0));
    CHECK(p.mapFilter.empty() && !p.convert);
    CHECK_EQ(p.tagFilter, std::string("sig-peak=49.261086"));
    CHECK_EQ(chain(p, false, false, ""), std::string("@v7tag:format=sig-peak=49.261086"));
    CHECK(p.summary.find("1000 nit") != std::string::npos);
    CHECK(p.summary.find("not converted: no graphics processor") != std::string::npos);
    CHECK_EQ(fromText(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 1000 / 203.0)), std::string("1000 nit"));
    // NG20-FIX1, the oracle's runs (tests/v7-ng20fix1): v7colour with the description as mpv read it, then described as
    // BT.709 SDR. A deep picture after V7's processing (which passes it untouched)
    p = plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, "hlg"), true);
    CHECK_EQ(chain(p, false, false, ""),
             std::string("@v7cs:lavfi=[v7colour=matrix=bt.2020-ncl:levels=limited:primaries=bt.2020:gamma=hlg:"
                         "peak=4.926108],@v7tag:format=primaries=bt.709:gamma=bt.1886:light=display:sig-peak=1"));
    CHECK(p.mapLate && p.gpu);
    CHECK(p.summary.find("HLG tone mapped") != std::string::npos && p.summary.find("1000 nit") != std::string::npos);
    p = plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 1000 / 203.0), true);
    CHECK_EQ(p.mapFilter, std::string("v7colour=matrix=bt.2020-ncl:levels=limited:primaries=bt.2020:gamma=pq:"
                                      "peak=4.926108"));
    // PQ without a peak: 10000 nit (mpv's own reading), SDR: no peak
    CHECK(plan(P("yuv420p10", "bt.709", "bt.709", "pq", 0), true).mapFilter.find(":peak=0.000000") != std::string::npos);
    p = plan(P("yuvj420p", "bt.709", "display-p3", "bt.1886", 1, "display", 1920, 1080, 25, "full"), true);
    CHECK_EQ(p.mapFilter, std::string("v7colour=matrix=bt.709:levels=full:primaries=display-p3:gamma=bt.1886:"
                                      "peak=0.000000"));
    CHECK(!p.mapLate);
    // without the graphics processor: HLG described only, the reason in the summary
    p = plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 1000 / 203.0, "hlg", 1920, 1080, 50));
    CHECK_EQ(chain(p, false, false, ""),
             std::string("@v7tag:format=primaries=bt.709:gamma=bt.1886:light=display:sig-peak=1"));
    CHECK(p.summary.find("not converted: no graphics processor") != std::string::npos);
    CHECK(plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 4.9, "hlg", 852, 480), true).summary.find("multiple of 8")
          != std::string::npos);
    // RGB: converted with BT.709 coefficients and tagged so
    p = plan(P("gbrp", "rgb", "bt.709", "srgb", 1, "display", 1920, 1080, 25, "full"));
    CHECK_EQ(chain(p, false, false, ""),
             std::string("@v7fmt:lavfi=[scale=out_color_matrix=bt709:out_range=tv,format=yuv420p,"
                         "setparams=colorspace=bt709:range=tv]"));
    CHECK(plan(P("gray", "bt.601", "bt.709", "bt.1886")).convertFilter == "format=yuv420p");
}

TEST(colour_plan_chain_order) {
    const std::string deint = "@v7deint:lavfi=[bwdif=mode=send_field:deint=interlaced]";
    // nothing to do: the chain is NG19's, unchanged
    const Plan none = plan(P("yuv420p", "bt.709", "bt.709", "bt.1886"), true);
    CHECK_EQ(chain(none, false, false, ""), std::string());
    CHECK_EQ(chain(none, true, true, deint), "@v7fmt:lavfi=[format=yuv420p],@v7:lavfi=[v7video]," + deint);
    CHECK_EQ(chain(Plan(), false, true, ""), std::string("@v7:lavfi=[v7video]"));
    // an 8-bit picture: converted ahead of V7's processing; after the deinterlacer when there is one; the tags last
    const Plan p3 = plan(P("yuv420p", "bt.709", "display-p3", "bt.1886"), true);
    const std::string cs3 = "@v7cs:lavfi=[" + p3.mapFilter + "]", tag3 = "@v7tag:format=" + p3.tagFilter;
    CHECK_EQ(chain(p3, false, true, ""), cs3 + ",@v7:lavfi=[v7video]," + tag3);
    CHECK_EQ(chain(p3, false, true, deint), "@v7:lavfi=[v7video]," + deint + "," + cs3 + "," + tag3);
    // a deeper one: after V7's processing (which passes it untouched, as it always did)
    const Plan hlg = plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 4.9, "hlg", 1920, 1080, 25), true);
    const std::string cs = "@v7cs:lavfi=[" + hlg.mapFilter + "]", tag = "@v7tag:format=" + hlg.tagFilter;
    CHECK_EQ(chain(hlg, false, true, ""), "@v7:lavfi=[v7video]," + cs + "," + tag);
    CHECK_EQ(chain(hlg, false, false, ""), cs + "," + tag);
    CHECK_EQ(chain(hlg, false, true, deint), "@v7:lavfi=[v7video]," + deint + "," + cs + "," + tag);
    // the plan's own conversion replaces NG19's
    const Plan rgb = plan(P("gbrp", "rgb", "bt.709", "srgb", 1, "display", 1920, 1080, 25, "full"));
    CHECK(chain(rgb, true, false, "").find("@v7fmt:lavfi=[scale=") == 0);
    // plans compare by their filters
    CHECK(plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4.9)) == plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 19.7)));
    CHECK(plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4.9), true)
          != plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 19.7), true));   // tone mapped for its own peak
    CHECK(plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4.9), true) != plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4.9)));
    CHECK(hlg != none);
}

TEST(colour_plan_unknown_picture) {
    const Plan p = plan(Params());
    CHECK(p.kind == Kind::Native && chain(p, false, false, "").empty());
    CHECK(!Params().known());
}

// NG28: a picture larger than 1920x1088 halved by v7colour on the graphics processor (fit), ahead of V7's processing
TEST(colour_plan_fit_large_pictures) {
    // HDR10 with metadata, 10-bit 3840x1600 (the console's 4K film): mapped and halved, before the processing
    const Params hdr = P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4.926, "display", 3840, 1600, 23.976);
    const Plan before = plan(hdr, true);   // an FFmpeg without the modes: as NG27 (the console's HDR10 shader)
    CHECK(before.kind == Kind::Hdr10 && !before.fit && before.mapFilter.empty());
    CHECK(before.summary.find("not converted: larger than 1920x1088") != std::string::npos);
    const Plan fit = plan(hdr, true, true);
    CHECK(fit.kind == Kind::Mapped && fit.fit && fit.gpu && !fit.mapLate && fit.fitWidth == 1920 && fit.fitHeight == 800);
    CHECK(fit.mapFilter.find("v7colour=matrix=bt.2020-ncl") == 0 && fit.mapFilter.find(":fit=1") != std::string::npos
          && fit.mapFilter.find("plain") == std::string::npos);
    CHECK(fit.summary.find("1920x800 (halved on the graphics processor)") != std::string::npos);
    CHECK(fit != before && drawable(after(fit, hdr)));
    CHECK_EQ(chain(fit, false, true, ""),
             "@v7cs:lavfi=[" + fit.mapFilter + "],@v7:lavfi=[v7video],@v7tag:format=" + fit.tagFilter);
    // without the graphics processor the modes do nothing
    CHECK(plan(hdr, false, true) == plan(hdr, false));
    // SDR 8-bit 3840x2160 (drawn as decoded): halved only, its description kept, no tags
    const Params sdr = P("yuv420p", "bt.709", "bt.709", "bt.1886", 1, "display", 3840, 2160, 25);
    CHECK(plan(sdr, true).mapFilter.empty() && !plan(sdr, true).fit);
    const Plan plainFit = plan(sdr, true, true);
    CHECK(plainFit.kind == Kind::Native && plainFit.fit && plainFit.tagFilter.empty() && plainFit.fitWidth == 1920
          && plainFit.fitHeight == 1080);
    CHECK(plainFit.mapFilter.find(":fit=1:plain=1") != std::string::npos);
    CHECK(drawable(after(plainFit, sdr)));
    CHECK_EQ(chain(plainFit, false, true, ""), "@v7cs:lavfi=[" + plainFit.mapFilter + "],@v7:lavfi=[v7video]");
    // HDR10 without metadata (the console's own shader draws it): halved, still drawn by that shader
    const Params pqNoMeta = P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", PQ_PEAK, "display", 3840, 2160, 24);
    const Plan pf = plan(pqNoMeta, true, true);
    CHECK(pf.fit && pf.mapFilter.find("plain=1") != std::string::npos && drawable(after(pf, pqNoMeta)));
    // HLG 3840x2160: mapped and halved
    const Plan hlg = plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "hlg", 4.9, "hlg", 3840, 2160, 50), true, true);
    CHECK(hlg.kind == Kind::Mapped && hlg.fit && hlg.fitHeight == 1080);
    // too large even halved (DCI 4096 wide), not 4:2:0, 1080p: as before
    const Params dci = P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4.926, "display", 4096, 2160, 24);
    CHECK(!plan(dci, true, true).fit && plan(dci, true, true) == plan(dci, true));
    const Params p422 = P("yuv422p10", "bt.709", "bt.709", "bt.1886", 1, "display", 3840, 2160, 25);
    CHECK(!plan(p422, true, true).fit);
    const Params hd = P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4.926, "display", 1920, 1080, 24);
    CHECK(plan(hd, true, true) == plan(hd, true) && !plan(hd, true, true).fit);
    // an odd 4K height: its last rows left out (3840x1606 -> 1920x802)
    const Plan odd = plan(P("yuv420p10", "bt.2020-ncl", "bt.2020", "pq", 4.926, "display", 3840, 1606, 24), true, true);
    CHECK(odd.fit && odd.fitHeight == 802);
}
