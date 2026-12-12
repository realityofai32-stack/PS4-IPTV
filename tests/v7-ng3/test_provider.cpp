// Pinned mpv/FFmpeg, HTTP range requests, resume and a non-default AC-3 track.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "../../src/player/enhance/presets.h"
#include "../../src/player/tracks.h"
#include "libmpv/client.h"

#define REQUIRE(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

namespace {
    std::string property(mpv_handle *h, const std::string &name) {
        char *v = mpv_get_property_string(h, name.c_str());
        const std::string value = v ? v : "";
        mpv_free(v);
        return value;
    }

    double number(mpv_handle *h, const char *name) {
        double value = NAN;
        mpv_get_property(h, name, MPV_FORMAT_DOUBLE, &value);
        return value;
    }
}

int main(int argc, char **argv) {
    REQUIRE(argc == 2);
    mpv_handle *h = mpv_create();
    REQUIRE(h);
    for (auto o: {std::pair<const char *, const char *>{"vo", "null"}, {"ao", "null"}, {"config", "no"},
                  {"audio-channels", "stereo"}, {"video-sync", "audio"}, {"cache", "yes"},
                  {"cache-secs", "60"}, {"demuxer-max-bytes", "96MiB"}, {"cache-pause", "yes"},
                  {"cache-pause-initial", "yes"}, {"cache-pause-wait", "8"}, {"sid", "no"}, {"aid", "auto"}}) {
        REQUIRE(mpv_set_option_string(h, o.first, o.second) >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    REQUIRE(mpv_hook_add(h, 1, "on_preloaded", 0) >= 0);
    REQUIRE(mpv_set_property_string(h, "vf", "@v7:lavfi=[v7video]") >= 0);
    auto &control = enhance::Control::get();
    control.setScreenHz(60000.0 / 1001);
    control.setSettings(enhance::make(enhance::Picture::Restoration, enhance::Smooth::Fixed60));   // NG26-FIX2: was Match screen (= 60 FPS)
    control.newVideo();

    constexpr double resume = 664.669;
    const char *load[] = {"loadfile", argv[1], "replace", "pause=yes,speed=1,start=664.669", nullptr};
    REQUIRE(mpv_command(h, load) >= 0);
    bool hooked = false, loaded = false, advanced = false;
    double first = NAN;
    const auto deadline = mpv_get_time_us(h) + 24000000;
    while (mpv_get_time_us(h) < deadline) {
        const mpv_event *e = mpv_wait_event(h, 0.02);
        if (e->event_id == MPV_EVENT_HOOK) {
            REQUIRE(!hooked && !loaded);
            const std::string count = property(h, "track-list/count");
            REQUIRE(!count.empty());
            std::vector<tracks::Track> list;
            for (int i = 0; i < std::stoi(count); ++i) {
                const std::string base = "track-list/" + std::to_string(i) + "/";
                if (property(h, base + "type") != "audio") continue;
                tracks::Track track;
                track.id = std::stoi(property(h, base + "id"));
                track.lang = property(h, base + "lang");
                list.push_back(track);
            }
            REQUIRE(list.size() == 2);
            const int pick = tracks::chooseAudio(list, "tr");
            REQUIRE(pick == 2);
            REQUIRE(mpv_set_property_string(h, "aid", std::to_string(pick).c_str()) >= 0);
            REQUIRE(mpv_set_property_string(h, "sid", "no") >= 0);
            REQUIRE(mpv_hook_continue(h, static_cast<mpv_event_hook *>(e->data)->id) >= 0);
            hooked = true;
        }
        if (e->event_id == MPV_EVENT_FILE_LOADED) {
            REQUIRE(hooked && !loaded);
            REQUIRE(property(h, "current-tracks/audio/lang") == "tur");
            REQUIRE(mpv_set_property_string(h, "pause", "no") >= 0);
            loaded = true;
        }
        REQUIRE(e->event_id != MPV_EVENT_END_FILE);
        if (loaded) {
            const double pos = number(h, "time-pos");
            const double audio = number(h, "audio-pts");
            if (pos >= resume - 0.1 && !std::isfinite(first)) first = pos;
            if (pos > resume + 2.5 && audio > resume + 2.4) {
                advanced = true;
                break;
            }
        }
    }
    REQUIRE(loaded && advanced && std::fabs(first - resume) < 0.35);
    const auto stats = control.stats();
    // NG15: above 720p the processor alone makes nothing (Idle::NeedsGpu); this PC harness has no graphics processor, so
    // the filter runs and passes the 1080p pictures through at the source's rate (NG5-NG14 asked for 59.94 FPS here)
    REQUIRE(stats.running && stats.generated == 0 && stats.idle == enhance::Idle::NeedsGpu);
    REQUIRE(std::fabs(stats.outputFps - stats.sourceFps) < 0.5);
    const char *stop[] = {"stop", nullptr};
    REQUIRE(mpv_command(h, stop) >= 0);
    mpv_terminate_destroy(h);
    REQUIRE(!control.stats().running);
    printf("PASS HTTP 1080p Matroska AC-3 resume from %.3f with Turkish audio; %.3f FPS, %llu generated (needs the GPU); "
           "stop and destroy\n", first, stats.outputFps, (unsigned long long) stats.generated);
}
