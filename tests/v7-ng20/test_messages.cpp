// NG20, PC: the messages the console's mpv (0.34.1, FFmpeg 5.0, built by tests/v7-ng3/check_mpv.sh with
// V7_MPV_NETWORK=1) hands a client that asks for them, as V7 asks (mpv_request_log_messages "v") with V7's options
// (stability presets, decoder queue, stereo). Null video and audio outputs: no renderer messages here (see
// tests/v7-ng20/shader_oracle for those).
//
// Usage: messages-test <url> <seconds> <live|vod> [subtitle file to sub-add once loaded]
// Output (stdout), one line per message: "<seconds since loadfile>\t<level>\t<prefix>\t<text>", then "#END <reason>
// <error>" and "#COUNT <level> <n>" lines.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

#include "libmpv/client.h"
#include "../../src/player/stability.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

int main(int argc, char **argv) {
    REQUIRE(argc == 4 || argc == 5);
    const std::string url = argv[1], mode = argv[3];
    const double seconds = atof(argv[2]);
    mpv_handle *h = mpv_create();
    REQUIRE(h);
    // pPlay's options (src/player/pplay/mpv.cpp), outputs replaced by null ones
    for (auto [k, v]: std::initializer_list<std::pair<const char *, const char *>>{
            {"vd-lavc-threads", "6"}, {"video-sync", "audio"}, {"hwdec", "no"}, {"vd-lavc-dr", "no"},
            {"vd-lavc-software-fallback", "yes"}, {"audio-channels", "stereo"}, {"vo", "null"}, {"ao", "null"},
            {"sub-auto", "no"}, {"resume-playback", "no"}, {"tls-verify", "yes"}}) {
        REQUIRE(mpv_set_option_string(h, k, v) >= 0);
    }
    for (const auto &o: stability::decoderQueueOptions()) {
        REQUIRE(mpv_set_option_string(h, o.first.c_str(), o.second.c_str()) >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    REQUIRE(mpv_request_log_messages(h, "v") >= 0);
    const auto options = mode == "live" ? stability::mpvOptions(StabilityPreset::Balanced)
                                        : stability::vodOptions(StabilityPreset::Balanced);
    for (const auto &o: options) {
        REQUIRE(mpv_set_property_string(h, o.first.c_str(), o.second.c_str()) >= 0);
    }
    const char *load[] = {"loadfile", url.c_str(), "replace", nullptr};
    REQUIRE(mpv_command(h, load) >= 0);
    const int64_t start = mpv_get_time_us(h);
    auto since = [&] { return (mpv_get_time_us(h) - start) / 1e6; };
    std::map<std::string, int> counts;
    bool loaded = false, subAdded = false;
    std::string end = "timeout";
    while (since() < seconds) {
        mpv_event *ev = mpv_wait_event(h, 0.05);
        if (ev->event_id == MPV_EVENT_LOG_MESSAGE) {
            const auto *m = static_cast<mpv_event_log_message *>(ev->data);
            std::string text = m->text ? m->text : "";
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
            for (char &c: text) if (c == '\t') c = ' ';
            printf("%.3f\t%s\t%s\t%s\n", since(), m->level, m->prefix, text.c_str());
            counts[m->level]++;
        } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            loaded = true;
            printf("%.3f\t#EVENT\tfile-loaded\t\n", since());
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            const auto *e = static_cast<mpv_event_end_file *>(ev->data);
            end = std::to_string(e->reason) + " " + std::to_string(e->error) + " " + mpv_error_string(e->error);
            printf("%.3f\t#EVENT\tend-file\t%s\n", since(), end.c_str());
            break;
        }
        if (loaded && !subAdded && argc == 5) {
            subAdded = true;
            const char *add[] = {"sub-add", argv[4], "select", nullptr};
            const int r = mpv_command(h, add);
            printf("%.3f\t#EVENT\tsub-add\t%d %s\n", since(), r, mpv_error_string(r));
        }
    }
    printf("#END %s\n", end.c_str());
    for (const auto &c: counts) printf("#COUNT %s %d\n", c.first.c_str(), c.second);
    mpv_terminate_destroy(h);
    return 0;
}
