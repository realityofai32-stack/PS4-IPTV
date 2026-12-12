// 4K candidate (docs/ng28fix1r-4k/): mpv's frame dropping when the software decoder is just slower than the film. The
// PS4's mpv (0.34.1) and FFmpeg 5.0 with V7's filters, vo_libmpv with a software render context at 59.94 Hz as the app
// draws it, the app's decoder queue, sound on a null output (mpv's sound clock). The PC is made as slow as the console
// with fewer cores (taskset) and decoder threads: it says nothing about the console's speed, only how each frame
// dropping mode behaves at the same decoder speed. One result line; the caller compares them.
//
// Usage: framedrop-test <file> <vo|decoder+vo> <seconds> <decoder threads> <vf chain or "">
// FRAMEDROP_SPEED=x plays faster (mpv's speed, the sound kept as the clock): the decoder's margin set finely
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "../../src/player/enhance/presets.h"
#include "../../src/player/stability.h"
#include "libmpv/client.h"
#include "libmpv/render.h"

#define REQUIRE(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

static int64_t integer(mpv_handle *h, const char *name) {
    int64_t v = -1;
    mpv_get_property(h, name, MPV_FORMAT_INT64, &v);
    return v;
}

static double number(mpv_handle *h, const char *name) {
    double v = -1;
    mpv_get_property(h, name, MPV_FORMAT_DOUBLE, &v);
    return v;
}

int main(int argc, char **argv) {
    REQUIRE(argc == 6);
    const std::string mode = argv[2], threads = argv[4], chain = argv[5];
    const double seconds = atof(argv[3]);
    mpv_handle *h = mpv_create();
    REQUIRE(h);
    for (auto o: {std::pair<const char *, const char *>{"vo", "libmpv"}, {"ao", "null"}, {"config", "no"},
                  {"video-sync", "audio"}, {"vd-lavc-dr", "no"}, {"hwdec", "no"}, {"vd-lavc-software-fallback", "yes"}}) {
        REQUIRE(mpv_set_option_string(h, o.first, o.second) >= 0);
    }
    REQUIRE(mpv_set_option_string(h, "vd-lavc-threads", threads.c_str()) >= 0);
    for (const auto &o: stability::decoderQueueOptions()) {   // what the app sets
        REQUIRE(mpv_set_option_string(h, o.first.c_str(), o.second.c_str()) >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    mpv_render_context *render = nullptr;
    mpv_render_param create[] = {{MPV_RENDER_PARAM_API_TYPE, (void *) MPV_RENDER_API_TYPE_SW},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    REQUIRE(mpv_render_context_create(&render, h, create) >= 0);
    enhance::Control::get().setScreenHz(59.94);
    enhance::Control::get().newVideo();
    if (!chain.empty()) {
        REQUIRE(mpv_set_property_string(h, "vf", chain.c_str()) >= 0);
    }
    // as the app does: set while the file plays (Playback::applyFrameDrop), a property like any other
    REQUIRE(mpv_set_property_string(h, "framedrop", mode.c_str()) >= 0);
    if (const char *speed = getenv("FRAMEDROP_SPEED")) {
        REQUIRE(mpv_set_property_string(h, "speed", speed) >= 0);
    }
    const char *load[] = {"loadfile", argv[1], nullptr};
    REQUIRE(mpv_command(h, load) >= 0);

    const int size[2] = {320, 180};
    const size_t stride = 320 * 4;
    std::vector<uint8_t> pixels(stride * 180);
    std::vector<double> gaps;
    double begun = -1, last = -1, startPos = -1;
    bool ended = false;
    long shown = 0;
    auto now = [&] { return mpv_get_time_us(h) / 1e6; };
    const double start = now();
    double tick = start;
    while (!ended && (begun < 0 ? now() - start < 30 : now() - begun < seconds)) {
        for (const mpv_event *e; (e = mpv_wait_event(h, 0))->event_id != MPV_EVENT_NONE;) ended |= e->event_id == MPV_EVENT_END_FILE;
        if (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME) {
            mpv_render_frame_info info{};
            mpv_render_context_get_info(render, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info});
            int zero = 0;
            size_t s = stride;
            mpv_render_param params[] = {{MPV_RENDER_PARAM_SW_SIZE, (void *) size}, {MPV_RENDER_PARAM_SW_FORMAT, (void *) "rgb0"},
                                         {MPV_RENDER_PARAM_SW_STRIDE, &s}, {MPV_RENDER_PARAM_SW_POINTER, pixels.data()},
                                         {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &zero}, {MPV_RENDER_PARAM_INVALID, nullptr}};
            REQUIRE(mpv_render_context_render(render, params) >= 0);
            mpv_render_context_report_swap(render);
            if ((info.flags & MPV_RENDER_FRAME_INFO_PRESENT) && !(info.flags & MPV_RENDER_FRAME_INFO_REPEAT)
                && !(info.flags & MPV_RENDER_FRAME_INFO_REDRAW)) {
                const double t = now();
                if (begun < 0) {
                    begun = t;
                    startPos = number(h, "time-pos");
                }
                shown++;
                if (last > 0) gaps.push_back((t - last) * 1000);
                last = t;
            }
        }
        tick = std::max(tick + 1 / 59.94, now() - 0.05);
        const double wait = tick - now();
        if (wait > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
    }
    REQUIRE(begun > 0 && gaps.size() > 20);
    const double played = number(h, "time-pos") - startPos, fps = number(h, "container-fps"), speed = number(h, "speed");
    const int64_t vo = integer(h, "frame-drop-count"), decoder = integer(h, "decoder-frame-drop-count");
    std::sort(gaps.begin(), gaps.end());
    int longGaps = 0;
    for (double g: gaps) longGaps += g > 100;
    printf("framedrop %-10s threads %s speed %.2f: %.1f s of film, %ld of %.0f pictures shown, dropped %lld by mpv + %lld by the "
           "decoder, gaps p50 %.1f p99 %.1f worst %.1f ms, %d over 100 ms\n", mode.c_str(), threads.c_str(), speed, played, shown,
           played * fps, (long long) vo, (long long) decoder, gaps[gaps.size() / 2], gaps[gaps.size() * 99 / 100],
           gaps.back(), longGaps);
    const char *stop[] = {"stop", nullptr};
    REQUIRE(mpv_command(h, stop) >= 0);
    mpv_render_context_free(render);
    mpv_terminate_destroy(h);
    return 0;
}
