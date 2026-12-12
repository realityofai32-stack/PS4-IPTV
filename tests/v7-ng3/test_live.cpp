// HTTP → FFmpeg 5.0 → mpv 0.34.1 → V7's live filter. The host uses null video and audio outputs.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "libmpv/client.h"
#include "../../src/player/enhance/session.h"
#include "../../src/player/stability.h"

using namespace enhance;

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static double sample(mpv_handle *h, const char *name) {
    double value = NAN;
    mpv_get_property(h, name, MPV_FORMAT_DOUBLE, &value);
    return value;
}

// target: the output rate the smoothing asks for (the screen's rate is not known here, as at the first playback)
static void play(mpv_handle *h, const std::string &url, const char *expectedDemuxer, double target) {
    Control &control = Control::get();
    control.newVideo();
    const char *command[] = {"loadfile", url.c_str(), "replace", nullptr};
    REQUIRE(mpv_command(h, command) >= 0);

    double first = NAN, last = NAN;
    const int64_t timeout = mpv_get_time_us(h) + 15 * 1000 * 1000;
    while (mpv_get_time_us(h) < timeout) {
        mpv_event *event = mpv_wait_event(h, 0.05);
        if (event->event_id == MPV_EVENT_END_FILE) {
            const int reason = static_cast<mpv_event_end_file *>(event->data)->reason;
            REQUIRE(reason != MPV_END_FILE_REASON_EOF && reason != MPV_END_FILE_REASON_ERROR);
        } else if (event->event_id == MPV_EVENT_LOG_MESSAGE) {
            const auto *log = static_cast<mpv_event_log_message *>(event->data);
            fprintf(stderr, "[%s] %s", log->prefix, log->text);
        }
        last = sample(h, "time-pos");
        if (!std::isfinite(first) && std::isfinite(last)) first = last;
        if (last >= first + 4) break;
    }
    char *format = mpv_get_property_string(h, "file-format");
    REQUIRE(format && std::string(format).find(expectedDemuxer) != std::string::npos);
    mpv_free(format);
    const Stats observed = control.stats();
    printf("%s: %.2f s media, %.2f -> %.2f fps, %llu generated, %d source frames buffered, %llu late groups\n",
           expectedDemuxer, last - first, observed.sourceFps, observed.outputFps,
           (unsigned long long)observed.generated, observed.maxBuffered, (unsigned long long)observed.liveMisses);
    REQUIRE(last >= first + 4 && observed.running && observed.generated >= 65);
    // NG15-NG26: 60 FPS is 60000/1001 for every source (the 45-55 here dated from before NG15 and failed since);
    // NG26-FIX2: the 50 FPS target, 25 -> 50 as an even cadence
    REQUIRE(std::fabs(observed.outputFps - target) < 2.5 && observed.startupBuffered == 0);
    REQUIRE(observed.maxBuffered <= LIVE_LOOKAHEAD && std::fabs(sample(h, "avsync")) < 0.1);

    const char *stop[] = {"stop", nullptr};
    REQUIRE(mpv_command(h, stop) >= 0);
    for (int i = 0; i < 80 && control.stats().running; ++i) mpv_wait_event(h, 0.05);
    REQUIRE(!control.stats().running);
}

int main(int argc, char **argv) {
    REQUIRE(argc == 2);
    mpv_handle *mpv = mpv_create();
    REQUIRE(mpv);
    for (const auto &option: {std::pair<const char *, const char *>{"vo", "null"}, {"ao", "null"}, {"config", "no"},
                             {"cache", "yes"}, {"cache-pause-initial", "no"}, {"demuxer-lavf-o", "live_start_index=-6"},
                             {"vf", "@v7:lavfi=[v7video]"}}) {
        REQUIRE(mpv_set_option_string(mpv, option.first, option.second) >= 0);
    }
    for (const auto &o: stability::decoderQueueOptions()) {
        REQUIRE(mpv_set_option_string(mpv, o.first.c_str(), o.second.c_str()) >= 0);
    }
    mpv_request_log_messages(mpv, "error");
    REQUIRE(mpv_initialize(mpv) >= 0);

    Settings settings;
    settings.smooth = Smooth::Fixed60;
    settings.live = true;
    Control::get().setSettings(settings);
    play(mpv, std::string(argv[1]) + "/live.m3u8", "hls", FIXED_60_HZ);
    play(mpv, std::string(argv[1]) + "/broadcast.ts", "mpegts", FIXED_60_HZ);
    play(mpv, std::string(argv[1]) + "/live.m3u8?reopen=1", "hls", FIXED_60_HZ);
    // NG26-FIX2: the same with the 50 FPS target
    settings.smooth = Smooth::Fixed50;
    Control::get().setSettings(settings);
    play(mpv, std::string(argv[1]) + "/live.m3u8?reopen=2", "hls", FIXED_50_HZ);
    play(mpv, std::string(argv[1]) + "/broadcast.ts", "mpegts", FIXED_50_HZ);
    mpv_terminate_destroy(mpv);
    puts("PASS live HLS, HTTP MPEG-TS, and HLS reopen with the production video filter at 60 FPS and 50 FPS");
}
