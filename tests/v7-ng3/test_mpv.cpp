// See check_mpv.sh. Usage: mpv-test <video with audio, at least 25 s, at most 30 fps>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../../src/player/enhance/pipeline.h"
#include "libmpv/client.h"

using namespace enhance;

static mpv_handle *h;
static bool ended, failedFile, loaded;

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static void run(double seconds) {
    double end = mpv_get_time_us(h) / 1e6 + seconds;
    for (;;) {
        double left = end - mpv_get_time_us(h) / 1e6;
        if (left <= 0 || ended) return;
        mpv_event *e = mpv_wait_event(h, left);
        if (e->event_id == MPV_EVENT_FILE_LOADED) loaded = true;
        if (e->event_id == MPV_EVENT_LOG_MESSAGE) {
            auto *m = (mpv_event_log_message *) e->data;
            if (m->log_level <= MPV_LOG_LEVEL_ERROR || strstr(m->text, "v7")) fprintf(stderr, "  [%s] %s", m->prefix, m->text);
        }
        if (e->event_id == MPV_EVENT_END_FILE) {
            auto *f = (mpv_event_end_file *) e->data;
            ended = f->reason == MPV_END_FILE_REASON_EOF || f->reason == MPV_END_FILE_REASON_ERROR;
            failedFile = f->reason == MPV_END_FILE_REASON_ERROR;
        }
    }
}

static double num(const char *name) {
    double d = NAN;
    mpv_get_property(h, name, MPV_FORMAT_DOUBLE, &d);
    return d;
}

static void show(const char *what) {
    Stats timing = Control::get().stats();
    Stats s = Control::get().stats();
    printf("%-34s pos %6.2f  running %d  %.2f -> %.2f fps  %llu made %llu repeated %llu cuts  avsync %+.4f  drops %.0f/%.0f  idle %d quality %d  load %.0f %%  pair p50/p95/p99 %.1f/%.1f/%.1f ms  waits %llu of %llu (worst %.1f ms)  queue %.1f, ready %.1f\n",
           what, num("time-pos"), s.running, s.sourceFps, s.outputFps, (unsigned long long) s.generated,
           (unsigned long long) s.repeated, (unsigned long long) s.cuts, num("avsync"), num("frame-drop-count"),
           num("decoder-frame-drop-count"), (int) s.idle, (int) s.quality, s.load * 100,
           timing.pair.percentile(0.5), timing.pair.percentile(0.95), timing.pair.percentile(0.99),
           (unsigned long long) timing.waits, (unsigned long long) timing.wait.count(), timing.wait.worst(), timing.queued, timing.finished);
}

static void load(const char *file) {
    ended = failedFile = loaded = false;
    Control::get().newVideo();
    const char *cmd[] = {"loadfile", file, nullptr};
    REQUIRE(mpv_command(h, cmd) >= 0);
    for (int i = 0; i < 100 && !loaded && !ended; i++) run(0.1);
    REQUIRE(loaded);
}

int main(int argc, char **argv) {
    REQUIRE(argc == 2);
    setlocale(LC_NUMERIC, "C");
    h = mpv_create();
    REQUIRE(h);
    // the app's options that matter here
    for (auto o: {std::pair<const char *, const char *>{"vo", "null"}, {"ao", "null"}, {"video-sync", "audio"}, {"config", "no"},
                  {"audio-channels", "stereo"}, {"vd-lavc-threads", "4"}, {"vd-lavc-dr", "no"}, {"osc", "no"}})
        mpv_set_option_string(h, o.first, o.second);
    mpv_request_log_messages(h, "warn");
    REQUIRE(mpv_initialize(h) >= 0);
    printf("%s, FFmpeg %s\n", mpv_get_property_string(h, "mpv-version"), mpv_get_property_string(h, "ffmpeg-version"));
    Control &c = Control::get();
    c.setScreenHz(59.94);

    load(argv[1]);
    run(3);
    show("original (empty chain)");
    REQUIRE(!c.stats().running && c.stats().input == 0);

    // on during playback
    double before = num("time-pos");
    Settings s;
    s.smooth = Smooth::Fixed60;
    c.setSettings(s);
    REQUIRE(mpv_set_property_string(h, "vf", "@v7:lavfi=[v7video]") >= 0);
    run(4);
    show("double, switched on");
    Stats st = c.stats();
    REQUIRE(st.running && st.generated > 30 && num("time-pos") > before + 3 && std::fabs(num("avsync")) < 0.05);
    REQUIRE(st.outputFps > 1.8 * st.sourceFps && st.outputFps < 2.2 * st.sourceFps);

    // the comparison and back
    c.setBypass(true);
    run(1.5);
    uint64_t made = c.stats().generated;
    run(1);
    show("comparison: original");
    REQUIRE(c.stats().generated == made && c.stats().idle == Idle::Paused);
    c.setBypass(false);

    // a seek: mpv builds the filter again
    made = c.stats().generated;
    const char *seek[] = {"seek", "3", "absolute", nullptr};
    REQUIRE(mpv_command(h, seek) >= 0);
    run(3.5);
    show("after a seek");
    REQUIRE(c.stats().running && c.stats().generated > made + 20 && std::fabs(num("avsync")) < 0.05);
    REQUIRE(num("time-pos") > 5 && num("time-pos") < 9);

    // pause and go on
    int yes = 1, no = 0;
    mpv_set_property(h, "pause", MPV_FORMAT_FLAG, &yes);
    run(1);
    double paused = num("time-pos");
    run(0.5);
    REQUIRE(std::fabs(num("time-pos") - paused) < 0.1);
    mpv_set_property(h, "pause", MPV_FORMAT_FLAG, &no);

    // 50 FPS (NG26-FIX2; NG15-NG26: the screen's rate) with Picture Restoration wanted (NG18; no graphics processor
    // here: shown as decoded)
    s.smooth = Smooth::Fixed50;
    s.restore = true;
    c.setSettings(s);
    run(4);
    show("50 FPS + restoration wanted");
    st = c.stats();
    REQUIRE(st.running && std::fabs(num("avsync")) < 0.05);
    REQUIRE(std::fabs(st.outputFps - 50) < 3 || st.waits > 0);   // NG15: reached, or its waits are counted

    // off again: an empty chain, playback goes on
    REQUIRE(mpv_set_property_string(h, "vf", "") >= 0);
    run(1.5);
    before = num("time-pos");
    uint64_t input = c.stats().input;
    run(1.5);
    show("off again");
    REQUIRE(!c.stats().running && c.stats().input == input && num("time-pos") > before + 1);

    // on at the start of a file, played to its end: the held last picture does not stop the end
    c.setSettings([] { Settings d; d.smooth = Smooth::Fixed60; return d; }());
    REQUIRE(mpv_set_property_string(h, "vf", "@v7:lavfi=[v7video]") >= 0);
    load(argv[1]);
    run(1);
    double length = num("duration");
    std::string at = std::to_string(length - 4);
    const char *toEnd[] = {"seek", at.c_str(), "absolute", nullptr};
    REQUIRE(mpv_command(h, toEnd) >= 0);
    run(3);
    show("second file, near its end");
    made = c.stats().generated;
    REQUIRE(made > 10);
    run(8);
    printf("%-34s ended %d\n", "end of the file", ended);
    REQUIRE(ended && !failedFile);

    // a filter that does not exist: what does mpv say? (the app relies on the filter's own report)
    // (with an earlier chain mpv keeps that one: from an empty one, as in the app)
    REQUIRE(mpv_set_property_string(h, "vf", "") >= 0);
    load(argv[1]);
    int rc = mpv_set_property_string(h, "vf", "@v7:lavfi=[v7missing]");
    run(2);
    printf("%-34s set_property %d, position %.2f, running %d\n", "missing filter", rc, num("time-pos"), c.stats().running);
    REQUIRE(num("time-pos") > 0.5 && !c.stats().running);

    mpv_terminate_destroy(h);
    REQUIRE(!c.stats().running);
    printf("PASS (mpv 0.34.1 + FFmpeg 5.0 on the PC; null outputs, no PS4 result)\n");
}
