// Does playback stay where it is when a sound or subtitle track is chosen while a film plays? (PC, the PS4's mpv
// 0.34.1 with FFmpeg 5.0, the app's settings.) mpv fetches the new track's data again from just before the current
// position. FFmpeg's HLS reader refuses positions before its stream's first timestamp (many streams start at 1.4 or
// 10 s), and mpv goes on as if it had worked: what it had read ahead is skipped, or the film ends.
// Usage: tracks-test <film with two sound tracks and a subtitle track>   (see check_mpv.sh: tracks)
#include <algorithm>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

#include "../../src/platform/clock.h"
#include "../../src/player/stability.cpp"   // the app's buffering options (not in check_mpv.sh's list)
#include "libmpv/client.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static mpv_handle *h;
static bool loaded, ended;
static std::string hookProperty, hookValue;   // what the hook selects ("" = nothing)
static int hooks;

static std::string text(const std::string &name);

static void events(double seconds) {
    const double end = clockx::monotonic() + seconds;
    do {
        mpv_event *e = mpv_wait_event(h, std::max(0.0, end - clockx::monotonic()));
        if (e->event_id == MPV_EVENT_FILE_LOADED) loaded = true;
        if (e->event_id == MPV_EVENT_HOOK) {   // before tracks are selected and anything is read for them
            hooks++;
            if (!hookProperty.empty()) {
                const std::string before = text(hookProperty);
                REQUIRE(mpv_set_property_string(h, hookProperty.c_str(), hookValue.c_str()) >= 0);
            }
            REQUIRE(mpv_hook_continue(h, ((mpv_event_hook *) e->data)->id) >= 0);
        }
        if (e->event_id == MPV_EVENT_END_FILE) {   // not the one of a replaced file
            const int reason = ((mpv_event_end_file *) e->data)->reason;
            ended = ended || reason == MPV_END_FILE_REASON_EOF || reason == MPV_END_FILE_REASON_ERROR;
        }
    } while (clockx::monotonic() < end);
}

static double number(const char *name) {
    double v = -1;
    return mpv_get_property(h, name, MPV_FORMAT_DOUBLE, &v) >= 0 ? v : -1;
}

static std::string text(const std::string &name) {
    char *v = mpv_get_property_string(h, name.c_str());
    std::string s = v ? v : "-";
    mpv_free(v);
    return s;
}

// "sub 1 webvtt, audio 1 aac": the tracks mpv found
static std::string tracks() {
    std::string out;
    const int n = atoi(text("track-list/count").c_str());
    for (int i = 0; i < n; i++) {
        const std::string t = "track-list/" + std::to_string(i) + "/";
        out += (i ? ", " : "") + text(t + "type") + " " + text(t + "id") + " " + text(t + "codec");
    }
    return out;
}

static double watch(const char *what, double at, double pos) {
    for (int i = 0; i < 100 && pos < 0 && !ended; i++) {   // not known until the first picture
        events(0.02);
        pos = number("time-pos");
    }
    const double start = clockx::monotonic();
    double last = pos;
    while (clockx::monotonic() - start < 2.5 && !ended) {
        events(0.1);
        last = std::max(last, number("time-pos"));
    }
    const double gone = last - pos;
    printf("  %-46s at %5.2f s: position %+6.1f s after 2.5 s%s%s\n", what, at, gone, ended ? ", THE FILM ENDED" : "",
           gone > 5 ? "  <-- it jumped ahead" : gone < 1.2 ? "  <-- it did not play on" : "");
    return ended || gone < 1.2 ? 99 : gone;
}

// Opens the film at `from` with the track already selected in the hook (from 0: V7's automatic choice; later: a
// change by hand, for which V7 opens the film again where it is).
static double opened(const char *file, const char *property, const char *type, double from) {
    loaded = ended = false;
    hookProperty.clear();
    mpv_set_option_string(h, "sid", "no");
    mpv_set_option_string(h, "aid", "auto");
    std::string before = "1";
    if (from > 0) {   // plays first, then is opened again
        const char *first[] = {"loadfile", file, "replace", "pause=no", nullptr};
        REQUIRE(mpv_command(h, first) >= 0);
        double pos = -1;
        for (int i = 0; i < 1500 && (pos = number("time-pos")) < from && !ended; i++) events(0.02);
        REQUIRE(pos >= from && !ended);
        before = text(property);
        loaded = false;
        from = pos;
    }
    const std::string value = strcmp(property, "sid") == 0 ? "1" : before == "1" ? "2" : "1";
    hookProperty = property;
    hookValue = value;
    char options[64];
    snprintf(options, sizeof(options), "pause=yes,start=%.3f", from);
    const char *load[] = {"loadfile", file, "replace", options, nullptr};
    REQUIRE(mpv_command(h, load) >= 0);
    for (int i = 0; i < 400 && !loaded && !ended; i++) events(0.05);
    REQUIRE(loaded && !ended);
    const std::string now = text("current-tracks/" + std::string(type) + "/id");
    mpv_set_property_string(h, "pause", "no");
    const char *what = from > 0 ? "opened again with another track" : "track selected before reading";
    if (now != value) {
        printf("  %-46s at %5.2f s: NOT TESTED (wanted %s %s, got %s)\n", what, from, property, value.c_str(), now.c_str());
        return 0;
    }
    for (int i = 0; i < 200 && number("time-pos") < from && !ended; i++) events(0.02);
    char name[64];
    snprintf(name, sizeof(name), "%s (%s %s)", what, property, value.c_str());
    return watch(name, from, number("time-pos"));
}

// plays for a while, changes one track and returns how far the position is from where it should be 2.5 s later
static double jump(const char *file, const char *what, const char *property, const char *value, double at, bool fix) {
    loaded = ended = false;
    const char *load[] = {"loadfile", file, "replace", "pause=yes", nullptr};
    mpv_set_option_string(h, "sid", "no");
    mpv_set_option_string(h, "aid", "auto");
    REQUIRE(mpv_command(h, load) >= 0);
    for (int i = 0; i < 400 && !loaded && !ended; i++) events(0.05);
    REQUIRE(loaded && !ended);
    if (property == nullptr) {
        printf("tracks: %s\n", tracks().c_str());
    }
    mpv_set_property_string(h, "pause", "no");
    double pos = -1;
    for (int i = 0; i < 1500 && (pos = number("time-pos")) < at && !ended; i++) events(0.02);
    if (pos < at || ended) {
        printf("  %-46s at %5.2f s: did not get there (position %.1f%s)\n", what, at, pos, ended ? ", ended" : "");
        return 99;
    }
    if (property != nullptr && strcmp(property, "seek") == 0) {   // an ordinary seek, no change of track
        const char *seek[] = {"seek", value, "absolute", nullptr};
        REQUIRE(mpv_command(h, seek) >= 0);
        events(0.6);
        pos = atof(value);
    } else if (property != nullptr) {
        const std::string before = text(property);
        const std::string other = strcmp(value, "other") != 0 ? value : before == "1" ? "2" : "1";   // not the one that plays
        REQUIRE(mpv_set_property_string(h, property, other.c_str()) >= 0);
        value = other.c_str();
        events(0.05);
        const std::string type = strcmp(property, "sid") == 0 ? "sub" : "audio";
        const std::string now = text("current-tracks/" + type + "/id");
        if (now != value || before == value) {   // (a track that does not exist or was already on tests nothing)
            printf("  %-46s at %5.2f s: NOT TESTED (%s was %s, now %s)\n", what, at, property, before.c_str(), now.c_str());
            return 0;
        }
        if (fix) {
            char where[32];
            snprintf(where, sizeof(where), "%.3f", pos);
            const char *seek[] = {"seek", where, "absolute+exact", nullptr};
            REQUIRE(mpv_command(h, seek) >= 0);
        }
    }
    const double start = clockx::monotonic();
    const double expected = pos;
    double now = pos;
    double last = pos;
    while (clockx::monotonic() - start < 2.5 && !ended) {
        events(0.1);
        const double p = number("time-pos");
        if (p >= 0) {
            now = p;
            last = std::max(last, p);
        }
    }
    const double gone = last - expected;   // 2.5 s have gone by
    printf("  %-46s at %5.2f s: position %+6.1f s after 2.5 s%s%s\n", what, at, gone, ended ? ", THE FILM ENDED" : "",
           gone > 5 ? "  <-- it jumped ahead" : "");
    (void) now;
    return ended ? 99 : gone;
}

int main(int argc, char **argv) {
    REQUIRE(argc > 1);
    setlocale(LC_NUMERIC, "C");
    h = mpv_create();
    REQUIRE(h != nullptr);
    for (auto &o: stability::vodOptions(StabilityPreset::Balanced)) {
        std::string value = o.second;
        if (o.first == "demuxer-lavf-o") value += ",allowed_extensions=ALL";   // (a local file instead of a server)
        REQUIRE(mpv_set_option_string(h, o.first.c_str(), value.c_str()) >= 0);
    }
    for (auto &o: std::vector<std::pair<const char *, const char *>>{{"vo", "null"}, {"ao", "null"}, {"config", "no"},
                                                                     {"video-sync", "audio"}, {"audio-channels", "stereo"},
                                                                     {"hls-bitrate", "8223601"}}) {
        REQUIRE(mpv_set_option_string(h, o.first, o.second) >= 0);
    }
    if (const char *log = getenv("MPV_LOG")) {
        REQUIRE(mpv_set_option_string(h, "log-file", log) >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    printf("mpv %s\n", mpv_get_property_string(h, "mpv-version"));
    const char *file = argv[1];
    const bool fix = argc > 2 && strcmp(argv[2], "fix") == 0;
    if (argc > 3 && strcmp(argv[2], "seek-with") == 0) {   // "seek-with <aid> <to>": a track from the start, then a seek
        REQUIRE(mpv_hook_add(h, 0, "on_preloaded", 50) >= 0);
        hookProperty = "aid";
        hookValue = argv[3];
        loaded = ended = false;
        const char *load[] = {"loadfile", file, "replace", "pause=no", nullptr};
        REQUIRE(mpv_command(h, load) >= 0);
        for (int i = 0; i < 1500 && number("time-pos") < 3 && !ended; i++) events(0.02);
        const std::string now = text("current-tracks/audio/id");
        const char *seek[] = {"seek", argv[4], "absolute", nullptr};
        REQUIRE(now == argv[3] && mpv_command(h, seek) >= 0);
        events(0.8);
        char name[64];
        snprintf(name, sizeof(name), "seek to %s s while sound track %s plays", argv[4], argv[3]);
        const double gone = watch(name, 3, number("time-pos"));
        mpv_terminate_destroy(h);
        return gone > 5;
    }
    if (argc > 3 && strcmp(argv[2], "close") == 0) {
        // V7 is closed while a film opens and mpv waits for the answer to its hook: "stop", then the player is taken
        // down, as App::~App does. "close answer" answers in between (Playback::answerHooks), "close silent" does not.
        const bool answer = strcmp(argv[3], "answer") == 0;
        REQUIRE(mpv_hook_add(h, 0, "on_preloaded", 50) >= 0);
        const char *load[] = {"loadfile", file, "replace", nullptr};
        REQUIRE(mpv_command(h, load) >= 0);
        uint64_t id = 0;
        for (int i = 0; i < 1000 && id == 0; i++) {   // until mpv really waits; not answered
            mpv_event *e = mpv_wait_event(h, 0.02);
            if (e->event_id == MPV_EVENT_HOOK) {
                id = ((mpv_event_hook *) e->data)->id;
            }
        }
        REQUIRE(id != 0);
        const char *stop[] = {"stop", nullptr};
        const double begin = clockx::monotonic();
        REQUIRE(mpv_command(h, stop) >= 0);
        const double stopped = clockx::monotonic();
        int idle = 0;
        mpv_get_property(h, "idle-active", MPV_FORMAT_FLAG, &idle);
        bool ended = false;
        if (answer) {
            REQUIRE(mpv_hook_continue(h, id) >= 0);
            for (int i = 0; i < 100 && !ended; i++) {   // only an answered film ends
                mpv_event *e = mpv_wait_event(h, 0.02);
                ended = e->event_id == MPV_EVENT_END_FILE;
            }
        }
        const double before = clockx::monotonic();
        mpv_terminate_destroy(h);
        const double done = clockx::monotonic();
        printf("  closed while mpv waits for its hook (%s): stop took %.2f s, idle-active %d%s, taken down in %.2f s\n",
               answer ? "answered" : "NOT answered", stopped - begin, idle,
               !answer ? "" : ended ? ", the film ended" : ", THE FILM DID NOT END", done - before);
        return done - begin > 3 || (answer && !ended);
    }
    if (argc > 4 && strcmp(argv[2], "resume") == 0) {   // "resume <auto|aid> <from>": opened in the middle
        REQUIRE(mpv_hook_add(h, 0, "on_preloaded", 50) >= 0);
        hookProperty = strcmp(argv[3], "auto") == 0 ? "" : "aid";
        hookValue = argv[3];
        loaded = ended = false;
        char options[64];
        const bool seekAfter = argc > 5 && strcmp(argv[5], "seek-after") == 0;   // opened at 0, a seek once it is loaded
        snprintf(options, sizeof(options), seekAfter ? "pause=yes" : "pause=yes,start=%s", argv[4]);
        const char *load[] = {"loadfile", file, "replace", options, nullptr};
        REQUIRE(mpv_command(h, load) >= 0);
        for (int i = 0; i < 400 && !loaded && !ended; i++) events(0.05);
        const std::string now = ended ? "-" : text("current-tracks/audio/id");
        if (seekAfter) {
            const char *seek[] = {"seek", argv[4], "absolute+exact", nullptr};
            REQUIRE(mpv_command(h, seek) >= 0);
        }
        mpv_set_property_string(h, "pause", "no");
        events(0.8);
        char name[64];
        snprintf(name, sizeof(name), "%s %s s, sound %s (playing: %s)", seekAfter ? "loaded, then seek to" : "opened at", argv[4], argv[3], now.c_str());
        const double gone = ended ? watch(name, atof(argv[4]), atof(argv[4])) : watch(name, atof(argv[4]), number("time-pos"));
        mpv_terminate_destroy(h);
        return gone > 5;
    }
    if (argc > 2 && strcmp(argv[2], "hook") == 0) {   // what V7 does now
        REQUIRE(mpv_hook_add(h, 0, "on_preloaded", 50) >= 0);
        int wrong = 0, cases = 0;
        for (double from: {0.0, 0.3, 4.0, 12.0}) {
            for (auto &t: std::vector<std::pair<const char *, const char *>>{{"aid", "audio"}, {"sid", "sub"}}) {
                const double gone = opened(file, t.first, t.second, from);
                cases++;
                wrong += gone > 5;
            }
        }
        printf("%d of %d cases went wrong, %d hooks answered\n", wrong, cases, hooks);
        mpv_terminate_destroy(h);
        return wrong > 0;
    }
    if (argc > 4) {   // one case alone: sid|aid  1|other  seconds
        const double gone = jump(file, argv[2], argv[2], argv[3], atof(argv[4]), argc > 5);
        mpv_terminate_destroy(h);
        return gone > 5;
    }
    int bad = 0;
    bad += jump(file, "nothing changed (control)", nullptr, nullptr, 0.3, false) > 5;
    for (double at: {0.3, 4.0, 12.0}) {
        bad += jump(file, "subtitles turned on", "sid", "1", at, fix) > 5;
        bad += jump(file, "another sound track", "aid", "other", at, fix) > 5;
    }
    mpv_terminate_destroy(h);
    printf("%d of 7 cases jumped ahead or ended\n", bad);
    return bad > 0;
}
