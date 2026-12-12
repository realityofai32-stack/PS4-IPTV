// The PS4 player's presentation loop with the real mpv 0.34.1 + FFmpeg 5.0 + V7's filter, on the PC: the same order as
// src/player/pplay/video_texture.cpp (render when mpv has a frame, wait until its target minus a lead, then a swap that
// returns at the next vertical blank of a simulated 59.94 Hz screen; no mpv_render_context_report_swap, as on the
// console). It counts what the console test counts: renders that start after their target, swaps one refresh or more
// after it, refresh gaps, mpv's drops. It says nothing about the PS4's own timing.
// test_pacing <media> <video-sync: audio|display-resample> <catch-up ms> <seconds> <smoothing 0|1|2|3>
// V7_REPORT_SWAP=1: tell mpv about each swap (mpv_render_context_report_swap) as its display-synced mode expects.
// NG28-FIX1: V7_PACING_FIT=1 puts the console's colour filter for HDR10 above 1080p in front (v7colour fit=1: halved,
// tone-mapped, as playback.cpp builds it), and a second line gives the smoothing's own counters (made, repeated,
// waits, pair times) and mpv's decoder drops.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "libmpv/client.h"
#include "libmpv/render.h"
#include "../../src/player/enhance/pipeline.h"
#include "../../src/player/enhance/presets.h"
#include "../../src/player/stability.h"
#include "../../src/platform/log.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static int64_t integer(mpv_handle *h, const char *name) {
    int64_t v = -1;
    mpv_get_property(h, name, MPV_FORMAT_INT64, &v);
    return v;
}

int main(int argc, char **argv) {
    REQUIRE(argc == 6);
    if (const char *dir = getenv("V7_LOG_DIR")) diag::init(dir);   // the app's log, for its lines about waits
    const std::string sync = argv[2];
    const double catchUpMs = atof(argv[3]), seconds = atof(argv[4]);
    const int smooth = atoi(argv[5]);
    const double HZ = 60000.0 / 1001.0, PERIOD = 1e6 / HZ, LEAD = 1600;

    mpv_handle *h = mpv_create();
    REQUIRE(h);
    for (auto o: {std::pair<const char *, const char *>{"vo", "libmpv"}, {"ao", "null"}, {"config", "no"},
                  {"vd-lavc-threads", "6"}, {"vd-lavc-dr", "no"}, {"hwdec", "no"}, {"audio-channels", "stereo"}}) {
        REQUIRE(mpv_set_option_string(h, o.first, o.second) >= 0);
    }
    REQUIRE(mpv_set_option_string(h, "video-sync", sync.c_str()) >= 0);
    if (sync != "audio") REQUIRE(mpv_set_option_string(h, "display-fps", "59.94") >= 0);
    for (const auto &o: stability::decoderQueueOptions()) {
        REQUIRE(mpv_set_option_string(h, o.first.c_str(), o.second.c_str()) >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    mpv_render_context *render = nullptr;
    mpv_render_param create[] = {{MPV_RENDER_PARAM_API_TYPE, (void *) MPV_RENDER_API_TYPE_SW},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    REQUIRE(mpv_render_context_create(&render, h, create) >= 0);
    auto &control = enhance::Control::get();
    control.setScreenHz(59.94);
    control.newVideo();
    if (smooth) {
        // NG26-FIX2: 1 = 60 FPS, otherwise 50 FPS on this 59.94 Hz screen (NG15-NG26: Match screen, the same as 60 FPS)
        enhance::Settings wanted = enhance::make(enhance::clampPicture(0), smooth == 1 ? enhance::Smooth::Fixed60
                                                                                       : enhance::Smooth::Fixed50);
        control.setSettings(wanted);
        REQUIRE(mpv_set_property_string(h, "vf", "@v7:lavfi=[v7video]") >= 0);
    }
    if (getenv("V7_PACING_FIT")) {
        const std::string chain = std::string("@v7cs:lavfi=[v7colour=matrix=bt.2020-ncl:levels=limited:primaries=bt.2020:"
                                              "gamma=pq:peak=4.926108:fit=1],@v7tag:format=primaries=bt.709:gamma=bt.1886:"
                                              "light=display:sig-peak=1") + (smooth ? ",@v7:lavfi=[v7video]" : "");
        REQUIRE(mpv_set_property_string(h, "vf", chain.c_str()) >= 0);
    }
    const char *load[] = {"loadfile", argv[1], nullptr};
    REQUIRE(mpv_command(h, load) >= 0);

    const int size[2] = {64, 36};
    const size_t stride = 64 * 4;
    std::vector<uint8_t> pixels(stride * 36);
    auto now = [&] { return mpv_get_time_us(h); };
    const int64_t phase = now() + 3456;              // vertical blanks of the simulated screen
    auto nextBlank = [&](int64_t t) { return phase + (int64_t) (std::ceil((t - phase) / PERIOD) * PERIOD); };
    std::vector<int> gaps;                           // in refreshes, between two new pictures
    int64_t begun = -1, lastSwap = -1, droppedBefore = 0;
    long frames = 0, lateStart = 0, lateSwap = 0, caughtUp = 0, waitedForFrame = 0;
    bool ended = false;
    const int64_t start = now();
    while (!ended && (begun < 0 ? now() - start < 20e6 : now() - begun < seconds * 1e6)) {
        for (const mpv_event *e; (e = mpv_wait_event(h, 0))->event_id != MPV_EVENT_NONE;) ended |= e->event_id == MPV_EVENT_END_FILE;
        bool update = mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME;
        // the alternative under test: just after a blank, give mpv's VO thread a moment to hand over the next picture
        if (!update && catchUpMs > 0 && begun >= 0) {
            const int64_t until = now() + (int64_t) (catchUpMs * 1000);
            while (!update && now() < until) {
                std::this_thread::sleep_for(std::chrono::microseconds(250));
                update = mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME;
            }
            caughtUp += update;
        }
        mpv_render_frame_info info{};
        bool shown = false;
        if (update) {
            mpv_render_context_get_info(render, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info});
            int zero = 0;
            size_t s = stride;
            mpv_render_param params[] = {{MPV_RENDER_PARAM_SW_SIZE, (void *) size}, {MPV_RENDER_PARAM_SW_FORMAT, (void *) "rgb0"},
                                         {MPV_RENDER_PARAM_SW_STRIDE, &s}, {MPV_RENDER_PARAM_SW_POINTER, pixels.data()},
                                         {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &zero}, {MPV_RENDER_PARAM_INVALID, nullptr}};
            const int64_t renderStart = now();
            REQUIRE(mpv_render_context_render(render, params) >= 0);
            shown = (info.flags & MPV_RENDER_FRAME_INFO_PRESENT) && !(info.flags & MPV_RENDER_FRAME_INFO_REPEAT)
                    && !(info.flags & MPV_RENDER_FRAME_INFO_REDRAW);
            if (shown && info.target_time > 0) {
                if (begun >= 0) lateStart += renderStart - info.target_time > 1000;
                const int64_t until = std::min<int64_t>(info.target_time - (int64_t) LEAD, now() + 50000);
                while (now() < until) std::this_thread::sleep_for(std::chrono::microseconds(std::min<int64_t>(until - now(), 1000)));
            }
        }
        // the swap: returns at the next blank (the UI drawing of a loop pass costs about 1 ms on the console)
        const int64_t blank = nextBlank(now() + 1000);
        while (now() < blank) std::this_thread::sleep_for(std::chrono::microseconds(std::min<int64_t>(blank - now(), 1000)));
        if (getenv("V7_REPORT_SWAP")) mpv_render_context_report_swap(render);
        if (shown) {
            if (begun < 0 && now() - start > 2e6) {
                begun = now();
                droppedBefore = integer(h, "frame-drop-count");
            } else if (begun >= 0) {
                frames++;
                if (info.target_time > 0) lateSwap += blank - info.target_time >= 17000;
                if (lastSwap >= 0) gaps.push_back((int) std::lround((blank - lastSwap) / PERIOD));
                lastSwap = blank;
            }
        } else if (begun >= 0 && update) {
            waitedForFrame++;
        }
    }
    REQUIRE(begun > 0 && frames > 50);
    int bins[5] = {};
    for (int g: gaps) bins[std::min(4, std::max(0, g))]++;
    const double n = std::max<size_t>(1, gaps.size());
    printf("%s, catch-up %.1f ms, smoothing %d: %ld pictures in %.0f s = %.2f/s; late at render start %.1f %%, swap >= 17 ms "
           "after target %.1f %%; gaps 1/2/3+ refreshes %.1f/%.1f/%.1f %%; mpv dropped %lld; caught up %ld\n",
           sync.c_str(), catchUpMs, smooth, frames, seconds, frames / seconds, 100.0 * lateStart / frames,
           100.0 * lateSwap / frames, 100 * bins[1] / n, 100 * bins[2] / n, 100 * (bins[3] + bins[4]) / n,
           (long long) (integer(h, "frame-drop-count") - droppedBefore), caughtUp);
    {
        const enhance::Stats st = control.stats();
        printf("  smoothing: %llu made, %llu repeated, waits %llu (worst %.0f ms), pair p50/p95 %.0f/%.0f ms, live misses %llu, late replaced %llu, "
               "load %.0f %% of %d threads; mpv decoder drops %lld\n", (unsigned long long) st.generated,
               (unsigned long long) st.repeated, (unsigned long long) st.waits, st.wait.worst(), st.pair.percentile(0.5),
               st.pair.percentile(0.95), (unsigned long long) st.liveMisses, (unsigned long long) st.lateReplaced, st.load * 100, st.threads,
               (long long) integer(h, "decoder-frame-drop-count"));
    }
    const char *stop[] = {"stop", nullptr};
    mpv_command(h, stop);
    mpv_render_context_free(render);
    mpv_terminate_destroy(h);
    return 0;
}
