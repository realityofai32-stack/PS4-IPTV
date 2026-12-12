// One playback start as the app does it, in a fresh process: production cache options, the settings chosen BEFORE the
// file is opened, a resume position, a preloaded non-default audio track, mpv's real vo_libmpv (drawn by a software
// render context at about 60 Hz) and, as at the first playback on the console, no known refresh rate.
//
// Usage: startup-test <url> <picture 0-4> <smooth 0-2> <start seconds> <screen Hz, 0 = unknown> [seconds to play]
//                     [what: start|enable|seek|toggle|hls]
// hls: as Playback does for HLS since NG3: start=none in the preload hook, then an exact seek once the file is loaded
// Driver with many runs and varying network timing: tests/v7-ng3/startup_matrix.py
// NG18: a resume (start > 0 with start or hls) must also land there: the position at the playback restart that follows
// the resume, and the position of the first picture drawn after it, within 0.75 s of the start (the Validation's
// play-hls-fmp4 tolerance). Before NG18 a resume one HLS segment late passed here.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../../src/player/enhance/presets.h"
#include "../../src/player/stability.h"
#include "libmpv/client.h"
#include "libmpv/render.h"

#define REQUIRE(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

namespace {
    double number(mpv_handle *h, const char *name) {
        double value = NAN;
        mpv_get_property(h, name, MPV_FORMAT_DOUBLE, &value);
        return value;
    }
}

int main(int argc, char **argv) {
    REQUIRE(argc >= 6);
    const std::string url = argv[1], start = argv[4], what = argc > 7 ? argv[7] : "start";
    const auto picture = enhance::clampPicture(atoi(argv[2]));
    const auto smooth = enhance::clampSmooth(atoi(argv[3]));
    const double hz = atof(argv[5]), play = argc > 6 ? atof(argv[6]) : 2;
    mpv_handle *h = mpv_create();
    REQUIRE(h);
    // Mpv::Mpv, then stability::vodOptions(MaxStability)
    for (auto o: {std::pair<const char *, const char *>{"vo", "libmpv"}, {"ao", "null"}, {"config", "no"},
                  {"osd-scale", "0.5"}, {"vd-lavc-threads", "6"}, {"video-sync", "audio"}, {"vd-lavc-dr", "no"},
                  {"hwdec", "no"}, {"audio-channels", "stereo"}, {"resume-playback", "no"}, {"sub-auto", "no"},
                  {"cache", "yes"}, {"cache-secs", "60"}, {"demuxer-max-bytes", "128MiB"},
                  {"demuxer-max-back-bytes", "18MiB"}, {"cache-pause", "yes"}, {"cache-pause-initial", "yes"},
                  {"cache-pause-wait", "8"}, {"network-timeout", "25"}}) {
        REQUIRE(mpv_set_option_string(h, o.first, o.second) >= 0);
    }
    for (const auto &o: stability::decoderQueueOptions()) {
        REQUIRE(mpv_set_option_string(h, o.first.c_str(), o.second.c_str()) >= 0);
    }
    if (getenv("V7_MPV_NOCACHE")) {   // every seek goes to the demuxer (NG8: FFmpeg's HLS seek)
        REQUIRE(mpv_set_option_string(h, "cache", "no") >= 0);
        REQUIRE(mpv_set_option_string(h, "demuxer-readahead-secs", "0.5") >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    REQUIRE(mpv_hook_add(h, 0, "on_preloaded", 50) >= 0);
    mpv_request_log_messages(h, getenv("V7_MPV_LOG") ? getenv("V7_MPV_LOG") : "warn");

    mpv_render_context *render = nullptr;
    mpv_render_param create[] = {{MPV_RENDER_PARAM_API_TYPE, (void *) MPV_RENDER_API_TYPE_SW},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    REQUIRE(mpv_render_context_create(&render, h, create) >= 0);
    const int size[2] = {640, 360};
    const size_t stride = 640 * 4;
    std::vector<uint8_t> pixels(stride * 360);
    uint64_t rendered = 0;
    auto draw = [&] {
        if (!(mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME)) return;
        int zero = 0;
        mpv_render_frame_info info{};
        mpv_render_context_get_info(render, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info});
        size_t s = stride;
        mpv_render_param params[] = {{MPV_RENDER_PARAM_SW_SIZE, (void *) size},
                                     {MPV_RENDER_PARAM_SW_FORMAT, (void *) "rgb0"},
                                     {MPV_RENDER_PARAM_SW_STRIDE, &s},
                                     {MPV_RENDER_PARAM_SW_POINTER, pixels.data()},
                                     {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &zero},
                                     {MPV_RENDER_PARAM_INVALID, nullptr}};
        rendered += mpv_render_context_render(render, params) >= 0;
    };

    auto &control = enhance::Control::get();
    control.setScreenHz(hz);
    const bool later = what == "enable";
    const auto wanted = enhance::make(picture, smooth);
    const auto original = enhance::make(enhance::Picture::Original, enhance::Smooth::Off);
    // App::applyEnhancement, then Playback::open
    control.setSettings(later ? original : wanted);
    control.newVideo();
    REQUIRE(mpv_set_property_string(h, "sid", "no") >= 0);
    REQUIRE(mpv_set_property_string(h, "aid", "auto") >= 0);
    REQUIRE(mpv_set_property_string(h, "vf", !later && wanted.any() ? "@v7:lavfi=[v7video]" : "") >= 0);
    const std::string options = "pause=yes,speed=1" + (atof(argv[4]) > 0 ? ",start=" + start : std::string());
    const char *stop[] = {"stop", nullptr};
    REQUIRE(mpv_command(h, stop) >= 0);
    const char *load[] = {"loadfile", url.c_str(), "replace", options.c_str(), nullptr};
    REQUIRE(mpv_command(h, load) >= 0);

    bool loaded = false, changed = false, ended = false, resumed = false;
    double first = NAN, firstAt = NAN, landed = NAN, drawnAt = NAN;
    unsigned long long drawnBefore = 0;
    const bool resume = atof(argv[4]) > 0 && (what == "hls" || what == "start");
    const double begin = mpv_get_time_us(h) / 1e6;
    while (mpv_get_time_us(h) / 1e6 - begin < 40 && !ended) {
        for (;;) {
            const mpv_event *e = mpv_wait_event(h, 0);
            if (e->event_id == MPV_EVENT_NONE) break;
            if (e->event_id == MPV_EVENT_LOG_MESSAGE) {
                auto *m = (mpv_event_log_message *) e->data;
                fprintf(stderr, "  [%s] %s", m->prefix, m->text);
            } else if (e->event_id == MPV_EVENT_HOOK) {
                if (what == "hls") {
                    char *format = mpv_get_property_string(h, "file-format");
                    REQUIRE(format != nullptr && strstr(format, "hls") != nullptr);
                    mpv_free(format);
                    REQUIRE(mpv_set_property_string(h, "start", "none") >= 0);
                }
                mpv_set_property_string(h, "aid", "2");   // fails with one track: mpv then keeps its choice
                mpv_set_property_string(h, "sid", "no");
                REQUIRE(mpv_hook_continue(h, ((mpv_event_hook *) e->data)->id) >= 0);
            } else if (e->event_id == MPV_EVENT_FILE_LOADED) {
                loaded = true;
                if (what == "hls") {
                    const char *seek[] = {"seek", start.c_str(), "absolute+exact", nullptr};
                    REQUIRE(mpv_command(h, seek) >= 0);
                }
                resumed = true;   // with start=, mpv's own first restart is the resume
                REQUIRE(mpv_command_string(h, "set pause no") >= 0);
            } else if (e->event_id == MPV_EVENT_PLAYBACK_RESTART && resumed && std::isnan(landed)) {
                landed = number(h, "time-pos");
                drawnBefore = rendered;
            } else if (e->event_id == MPV_EVENT_END_FILE && loaded) {
                ended = true;
                fprintf(stderr, "END_FILE reason %d at %.3f after %llu rendered\n",
                        ((mpv_event_end_file *) e->data)->reason, number(h, "time-pos"), (unsigned long long) rendered);
            }
        }
        draw();
        std::this_thread::sleep_for(std::chrono::milliseconds(16));   // the app's swap
        if (!std::isnan(landed) && std::isnan(drawnAt) && rendered > drawnBefore) {
            drawnAt = number(h, "time-pos");
        }
        if (!loaded || rendered == 0) continue;
        const double pos = number(h, "time-pos");
        if (std::isnan(first)) {
            first = pos;
            firstAt = mpv_get_time_us(h) / 1e6;
        }
        const double since = mpv_get_time_us(h) / 1e6 - firstAt;
        if (!changed && since > play / 2) {
            changed = true;
            if (later) {
                control.setSettings(wanted);
                REQUIRE(mpv_set_property_string(h, "vf", "@v7:lavfi=[v7video]") >= 0);
            } else if (what == "toggle") {
                control.setSettings(original);
                REQUIRE(mpv_set_property_string(h, "vf", "") >= 0);
                control.setSettings(wanted);
                REQUIRE(mpv_set_property_string(h, "vf", "@v7:lavfi=[v7video]") >= 0);
            } else if (what == "seek") {
                const char *seek[] = {"seek", "10", "relative+exact", nullptr};
                REQUIRE(mpv_command(h, seek) >= 0);
            }
        }
        if (since > play) break;
    }
    const auto stats = control.stats();
    REQUIRE(loaded && rendered > 10);
    if (resume) {
        fprintf(stderr, "resume to %s: landed %.3f, first picture after it %.3f\n", start.c_str(), landed, drawnAt);
        REQUIRE(std::fabs(landed - atof(argv[4])) <= 0.75 && std::fabs(drawnAt - atof(argv[4])) <= 0.75);
    }
    if (!later && wanted.any()) REQUIRE(stats.input > 0);
    REQUIRE(mpv_command(h, stop) >= 0);
    mpv_render_context_free(render);
    mpv_terminate_destroy(h);
    printf("PASS %d/%d %s from %s (first %.3f, landed %.3f): %llu rendered, %llu in, %llu made, buffered %d, startup %d\n",
           (int) picture, (int) smooth, what.c_str(), start.c_str(), first, landed, (unsigned long long) rendered,
           (unsigned long long) stats.input, (unsigned long long) stats.generated, stats.maxBuffered,
           stats.startupBuffered);
}
