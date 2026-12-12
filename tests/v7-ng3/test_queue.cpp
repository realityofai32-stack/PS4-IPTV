// mpv's queue of decoded pictures (vd-queue) against a decoder that stops now and then, as the PS4's does (console,
// NG5: 1.3-2.3 ms on average, single calls of 89-263 ms). The real mpv core, vo_libmpv with a software render
// context at about 60 Hz, FFmpeg's decoder; avcodec_send_packet() waits for the video decoder only (check_mpv.sh links
// it with --wrap). It says nothing about the PS4's speed. Every result is one line; the caller compares them.
//
// Usage: queue-test <file> <queue 0|1> <stall ms> <every n packets> <seconds> <v7video 0|1>
extern "C" {
#include <libavcodec/avcodec.h>
}

#include <algorithm>
#include <atomic>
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

static std::atomic<int> packets{0}, stalls{0}, stallMs{0}, every{0};

extern "C" int __real_avcodec_send_packet(AVCodecContext *c, const AVPacket *p);
extern "C" int __wrap_avcodec_send_packet(AVCodecContext *c, const AVPacket *p) {
    if (c->codec_type == AVMEDIA_TYPE_VIDEO && p && p->size > 0 && stallMs > 0 && ++packets % every == 0) {
        stalls++;
        std::this_thread::sleep_for(std::chrono::milliseconds(stallMs));
    }
    return __real_avcodec_send_packet(c, p);
}

static int64_t integer(mpv_handle *h, const char *name) {
    int64_t v = -1;
    mpv_get_property(h, name, MPV_FORMAT_INT64, &v);
    return v;
}

int main(int argc, char **argv) {
    REQUIRE(argc == 7);
    const bool queue = atoi(argv[2]), filter = atoi(argv[6]);
    stallMs = atoi(argv[3]);
    every = std::max(1, atoi(argv[4]));
    const double seconds = atof(argv[5]);
    mpv_handle *h = mpv_create();
    REQUIRE(h);
    for (auto o: {std::pair<const char *, const char *>{"vo", "libmpv"}, {"ao", "null"}, {"config", "no"},
                  {"vd-lavc-threads", "6"}, {"video-sync", "audio"}, {"vd-lavc-dr", "no"}, {"hwdec", "no"}}) {
        REQUIRE(mpv_set_option_string(h, o.first, o.second) >= 0);
    }
    if (queue) {
        for (const auto &o: stability::decoderQueueOptions()) {   // what the app sets
            REQUIRE(mpv_set_option_string(h, o.first.c_str(), o.second.c_str()) >= 0);
        }
    }
    REQUIRE(mpv_initialize(h) >= 0);
    mpv_render_context *render = nullptr;
    mpv_render_param create[] = {{MPV_RENDER_PARAM_API_TYPE, (void *) MPV_RENDER_API_TYPE_SW},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    REQUIRE(mpv_render_context_create(&render, h, create) >= 0);
    auto &control = enhance::Control::get();
    control.setScreenHz(59.94);
    control.newVideo();
    if (filter) {
        control.setSettings(enhance::make(enhance::clampPicture(2), enhance::Smooth::Off));
        REQUIRE(mpv_set_property_string(h, "vf", "@v7:lavfi=[v7video]") >= 0);
    }
    const char *load[] = {"loadfile", argv[1], nullptr};
    REQUIRE(mpv_command(h, load) >= 0);

    const int size[2] = {320, 180};
    const size_t stride = 320 * 4;
    std::vector<uint8_t> pixels(stride * 180);
    std::vector<double> gaps;
    double begun = -1, last = -1;
    int64_t droppedBefore = 0;
    bool sought = false, ended = false;
    auto seconds_ = [&] { return mpv_get_time_us(h) / 1e6; };
    const double start = seconds_();
    double tick = start;
    while (!ended && (begun < 0 ? seconds_() - start < 20 : seconds_() - begun < seconds)) {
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
                const double t = seconds_();
                if (begun < 0) begun = t;
                if (t - begun > 2) {   // not the start
                    if (last > 0) gaps.push_back((t - last) * 1000);
                    else droppedBefore = integer(h, "frame-drop-count");
                    last = t;
                }
            }
        }
        tick = std::max(tick + 1 / 59.94, seconds_() - 0.05);
        const double wait = tick - seconds_();
        if (wait > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
    }
    REQUIRE(begun > 0 && gaps.size() > 50);
    const int64_t dropped = integer(h, "frame-drop-count") - droppedBefore, decoder = integer(h, "decoder-frame-drop-count");
    const int during = stalls;
    std::sort(gaps.begin(), gaps.end());
    int longGaps = 0;
    for (double g: gaps) longGaps += g > 55;
    printf("queue %d, stall %d ms every %d, filter %d: %zu pictures, %d stalls, dropped %lld + %lld, gaps p99 %.1f worst %.1f ms, %d over 55 ms\n",
           queue, (int) stallMs, (int) every, filter, gaps.size() + 1, during, (long long) dropped, (long long) decoder,
           gaps[gaps.size() * 99 / 100], gaps.back(), longGaps);
    // seeks, a decoder that is gone and back, and the end, while the decoder's thread can be inside a stall
    for (int i = 0; i < 6 && !ended; i++) {
        const std::string to = std::to_string(1 + i % 3);
        const char *seek[] = {"seek", to.c_str(), "absolute+exact", nullptr};
        REQUIRE(mpv_command(h, seek) >= 0);
        if (i == 2) REQUIRE(mpv_set_property_string(h, "vid", "no") >= 0);
        if (i == 3) REQUIRE(mpv_set_property_string(h, "vid", "auto") >= 0);
        for (int n = 0; n < 6; n++) {
            mpv_render_context_update(render);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        sought = true;
    }
    REQUIRE(sought || ended);
    const char *stop[] = {"stop", nullptr};
    REQUIRE(mpv_command(h, stop) >= 0);
    mpv_render_context_free(render);
    mpv_terminate_destroy(h);
    return 0;
}
