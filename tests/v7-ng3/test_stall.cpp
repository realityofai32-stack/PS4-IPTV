// How long V7's drawing thread is stopped by reading mpv's properties (PC, real mpv 0.34.1 with the v7video filter).
// Usage: stall-test <1080p video with audio, at least 25 s, at most 30 fps>
// See check_mpv.sh (stall). Not a PS4 measurement: the mechanism is the same, the times are not.
#include <algorithm>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/platform/clock.h"
#include "../../src/player/enhance/pipeline.h"
#include "../../src/player/stat_poll.h"
#include "libmpv/client.h"

using namespace enhance;

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static mpv_handle *h;
static bool loaded, ended;
static int batches;
static StatPoll poll;   // the app's reader

// what Playback::pollStats() read every 0.25 s up to NG2, in its order
static const struct { const char *name; mpv_format format; } READS[] = {
        {"hwdec-current", MPV_FORMAT_STRING}, {"current-ao", MPV_FORMAT_STRING},
        {"audio-out-params/samplerate", MPV_FORMAT_INT64}, {"audio-out-params/channel-count", MPV_FORMAT_INT64},
        {"time-pos", MPV_FORMAT_DOUBLE}, {"demuxer-cache-duration", MPV_FORMAT_DOUBLE},
        {"frame-drop-count", MPV_FORMAT_INT64}, {"decoder-frame-drop-count", MPV_FORMAT_INT64},
        {"video-bitrate", MPV_FORMAT_DOUBLE}, {"cache-speed", MPV_FORMAT_INT64}, {"sub-text", MPV_FORMAT_STRING},
        {"avsync", MPV_FORMAT_DOUBLE}, {"audio-pts", MPV_FORMAT_DOUBLE}};

static void handle(mpv_event *e) {
    if (e->event_id == MPV_EVENT_FILE_LOADED) loaded = true;
    if (e->event_id == MPV_EVENT_END_FILE) {   // not the one of a replaced file
        int reason = ((mpv_event_end_file *) e->data)->reason;
        ended = ended || reason == MPV_END_FILE_REASON_EOF || reason == MPV_END_FILE_REASON_ERROR;
    }
    if (e->event_id == MPV_EVENT_GET_PROPERTY_REPLY && poll.reply(e)) batches++;
}

static void events() {
    for (;;) {
        mpv_event *e = mpv_wait_event(h, 0);
        if (e->event_id == MPV_EVENT_NONE) return;
        handle(e);
    }
}

static void sleepMs(double ms) {
    double end = clockx::monotonic() + ms / 1000;
    while (clockx::monotonic() < end) {
        mpv_event *e = mpv_wait_event(h, std::max(0.0, end - clockx::monotonic()));
        handle(e);
    }
}

static void measure(const char *what, bool async, double seconds) {
    std::vector<double> ms;
    int sent = 0;
    batches = 0;
    double end = clockx::monotonic() + seconds;
    while (clockx::monotonic() < end && !ended) {
        sleepMs(250);
        double t0 = clockx::monotonic();
        if (async) {
            events();
            sent += poll.request(h, true, clockx::monotonic());
        } else {
            for (const auto &r: READS) {
                if (r.format == MPV_FORMAT_STRING) {
                    mpv_free(mpv_get_property_string(h, r.name));
                } else {
                    int64_t i;
                    double d;
                    mpv_get_property(h, r.name, r.format, r.format == MPV_FORMAT_DOUBLE ? (void *) &d : (void *) &i);
                }
            }
        }
        ms.push_back((clockx::monotonic() - t0) * 1000);
    }
    sleepMs(200);
    events();
    REQUIRE(!ms.empty());
    std::sort(ms.begin(), ms.end());
    auto at = [&ms](double p) { return ms[std::min(ms.size() - 1, (size_t) (p * (double) ms.size()))]; };
    Stats s = Control::get().stats();
    printf("  %-34s %-5s %3zu polls: median %6.2f  p95 %6.2f  worst %6.2f ms", what, async ? "async" : "sync", ms.size(),
           at(0.5), at(0.95), ms.back());
    if (async) printf("  (%d of %d batches complete)", batches, sent);
    printf("\n");
    if (s.running) printf("  %-34s       %.2f -> %.2f fps, %llu made, pair p50/p99 %.1f/%.1f ms on one thread, load %.0f %%, waits %llu (worst %.1f ms)\n", "",
                          s.sourceFps, s.outputFps, (unsigned long long) s.generated, s.pair.percentile(0.5), s.pair.percentile(0.99),
                          s.load * 100, (unsigned long long) s.waits, s.wait.worst());
    if (async) {
        const StatValues &v = poll.values();
        REQUIRE(batches == sent && sent >= 15 && poll.givenUp() == 0);
        REQUIRE(v.timePos && v.hwdec && *v.hwdec == "no" && v.audioOutput && *v.audioOutput == "null" && v.droppedFrames);
        int64_t channels = -1;   // what a blocking read says (mono files stay mono)
        mpv_get_property(h, "audio-out-params/channel-count", MPV_FORMAT_INT64, &channels);
        char *sub = mpv_get_property_string(h, "sub-text");
        if (!(v.outputChannels && *v.outputChannels == channels && channels > 0 && v.avSync && v.subText.has_value() == (sub != nullptr)
              && (sub == nullptr || *v.subText == sub)))
            fprintf(stderr, "  values: channels %lld / blocking %lld, avsync %d, sub-text %d / blocking %s\n",
                    (long long) v.outputChannels.value_or(-9), (long long) channels, v.avSync.has_value(),
                    v.subText.has_value(), sub ? sub : "(none)");
        REQUIRE(v.outputChannels && *v.outputChannels == channels && channels > 0 && v.avSync);
        REQUIRE(v.subText.has_value() == (sub != nullptr) && (sub == nullptr || *v.subText == sub));
        mpv_free(sub);
        // the same as a blocking read gives now
        double pos = -1;
        mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &pos);
        REQUIRE(*v.timePos > 1 && pos >= *v.timePos && pos < *v.timePos + 1.5);
        // answers still on their way when the file changes are ignored
        REQUIRE(poll.request(h, true, clockx::monotonic()));
        REQUIRE(!poll.request(h, true, clockx::monotonic()));   // one batch at a time
        poll.reset();
        batches = 0;
        sleepMs(300);
        REQUIRE(batches == 0 && !poll.values().timePos);
        // a batch that never completes is given up after a while (and counted)
        REQUIRE(poll.request(h, false, 100) && poll.request(h, false, 100 + StatPoll::GIVE_UP_SECONDS));
        REQUIRE(poll.givenUp() == 1);
        poll = StatPoll();
    }
}

int main(int argc, char **argv) {
    REQUIRE(argc == 2);
    setlocale(LC_NUMERIC, "C");
    h = mpv_create();
    REQUIRE(h);
    for (auto o: {std::pair<const char *, const char *>{"vo", "null"}, {"ao", "null"}, {"video-sync", "audio"}, {"config", "no"},
                  {"audio-channels", "stereo"}, {"vd-lavc-threads", "4"}, {"vd-lavc-dr", "no"}, {"osc", "no"}})
        mpv_set_option_string(h, o.first, o.second);
    REQUIRE(mpv_initialize(h) >= 0);
    for (int mode = 0; mode < 2; mode++) {
        loaded = ended = false;
        Control::get().newVideo();
        Settings s;
        s.smooth = mode ? Smooth::Fixed60 : Smooth::Off;
        Control::get().setSettings(s);
        REQUIRE(mpv_set_property_string(h, "vf", mode ? "@v7:lavfi=[v7video]" : "") >= 0);
        const char *cmd[] = {"loadfile", argv[1], nullptr};
        REQUIRE(mpv_command(h, cmd) >= 0);
        for (int i = 0; i < 200 && !loaded; i++) sleepMs(50);
        REQUIRE(loaded);
        sleepMs(2500);
        const char *what = mode ? "smoothing (own threads, NG3)" : "original, no filter";
        measure(what, false, 5);
        measure(what, true, 5);
    }
    mpv_terminate_destroy(h);
    printf("DONE\n");
}
