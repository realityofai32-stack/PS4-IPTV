// NG22, PC: the console's play-colour-p3 freeze (NG21: "the picture froze for 300 ms") in the console's mpv (0.34.1,
// FFmpeg 5.0, tests/v7-ng3/check_mpv.sh) with V7's options. V7 plans a file's colours from its first picture's
// description (mpv's video-params) and sets the plan's filters then; the renderer shows nothing until mpv's output is
// the planned one (video-out-params: Playback::pictureReady).
//   now   NG21: the file starts at once when loaded (pPlay); the filters are set while its clock runs
//   hold  NG22: kept paused until the planned output came (ColourState::holdSince), then started
// Prints the media time already played when the first planned picture came (what the viewer missed: the console
// showed the picture before it, frozen, while the sound went on), and how long after loading playback started.
//   colour-hold-test <file> now|hold <vf>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "libmpv/client.h"
#include "../../src/player/stability.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

namespace {
    std::string prop(mpv_handle *h, const char *name) {
        char *s = mpv_get_property_string(h, name);
        std::string v = s ? s : "";
        mpv_free(s);
        return v;
    }

    double num(mpv_handle *h, const char *name) {
        double d = -1;
        return mpv_get_property(h, name, MPV_FORMAT_DOUBLE, &d) >= 0 ? d : -1;
    }
}

int main(int argc, char **argv) {
    REQUIRE(argc == 4);
    const std::string file = argv[1], mode = argv[2], vf = argv[3];
    REQUIRE(mode == "now" || mode == "hold");
    mpv_handle *h = mpv_create();
    REQUIRE(h);
    for (auto [k, v]: std::initializer_list<std::pair<const char *, const char *>>{
            {"vd-lavc-threads", "6"}, {"video-sync", "audio"}, {"hwdec", "no"}, {"vd-lavc-dr", "no"},
            {"audio-channels", "stereo"}, {"vo", "null"}, {"ao", "null"}, {"resume-playback", "no"}}) {
        REQUIRE(mpv_set_option_string(h, k, v) >= 0);
    }
    for (const auto &o: stability::decoderQueueOptions()) {
        REQUIRE(mpv_set_option_string(h, o.first.c_str(), o.second.c_str()) >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    REQUIRE(mpv_observe_property(h, 1, "video-params/primaries", MPV_FORMAT_STRING) >= 0);
    REQUIRE(mpv_observe_property(h, 2, "video-out-params/primaries", MPV_FORMAT_STRING) >= 0);
    const char *load[] = {"loadfile", file.c_str(), "replace", "pause=yes,speed=1", nullptr};
    REQUIRE(mpv_command(h, load) >= 0);
    const int64_t t0 = mpv_get_time_us(h);
    auto now = [&] { return (mpv_get_time_us(h) - t0) / 1e6; };
    double loaded = -1, planned = -1, ready = -1, started = -1, missed = 0;
    std::string outPrimaries;
    while (now() < 20) {
        mpv_event *ev = mpv_wait_event(h, 0.002);
        if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            loaded = now();
            if (mode == "now") {
                REQUIRE(mpv_set_property_string(h, "pause", "no") >= 0);
                started = now();
            }
        } else if (ev->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            const auto *p = static_cast<mpv_event_property *>(ev->data);
            const char *v = p->format == MPV_FORMAT_STRING ? *static_cast<char **>(p->data) : nullptr;
            if (ev->reply_userdata == 1 && v && planned < 0) {
                // the first picture's description: V7's plan, its filters queued as Playback does
                planned = now();
                const char *cmd[] = {"set", "vf", vf.c_str(), nullptr};
                REQUIRE(mpv_command_async(h, 0, cmd) >= 0);
                printf("first picture %s at %.3f s (media %.3f): filters set\n", v, planned, num(h, "playback-time"));
            } else if (ev->reply_userdata == 2 && v && planned >= 0 && ready < 0 && strcmp(v, "bt.709") == 0) {
                ready = now();
                missed = started >= 0 ? num(h, "playback-time") : 0.0;
                printf("planned output at %.3f s: %.3f s after the plan, media already played %.3f s\n", ready,
                       ready - planned, missed);
                if (mode == "hold") {
                    REQUIRE(mpv_set_property_string(h, "pause", "no") >= 0);
                    started = now();
                }
            }
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            break;
        }
        if (started >= 0 && ready >= 0 && now() > started + 2) {
            break;
        }
    }
    REQUIRE(loaded >= 0 && planned >= 0 && ready >= 0 && started >= 0);
    printf("#RESULT mode=%s started_after_load=%.3f plan_to_ready=%.3f missed_media=%.3f drops=%s\n", mode.c_str(),
           started - loaded, ready - planned, missed,
           prop(h, "frame-drop-count").c_str());
    mpv_terminate_destroy(h);
    return 0;
}
