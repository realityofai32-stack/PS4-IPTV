// NG19, PC: which subtitle files the PS4's mpv 0.34.1 with FFmpeg 5.0 reads when V7 adds them (sub-add, as
// Playback::addSubtitleFile does), and the text it shows. For each file: the track's codec and the subtitle text at
// each time ("" = nothing shown).
// Usage: subformats-test <video> <time,time,...> <subtitle file>...
//        V7_VF=<mpv vf> subformats-test <video>...   prints the decoder's and the chain's picture format instead
//        (NG19: the renderer fallback's conversion; mpv accepts a vf it cannot build, so the output format is read)
//        V7_DEINT=send_field|send_frame subformats-test <video> x x   deinterlacing added during playback
//        V7_ASYNC=1 subformats-test <video> <time> <subtitle file>   NG19-FIX1: Playback's queued calls while the video
//        plays (sub-add "auto" by mpv_command_async, then sid and a bwdif vf by mpv_set_property_async): the replies,
//        the new track's id in the track list, the selection, the chain and the subtitle text at <time>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "libmpv/client.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static mpv_handle *h;

// waits up to 10 s for the event; false when the file ended (could not be opened) first
static bool waitFor(mpv_event_id id, bool mayEnd = false) {
    for (int i = 0; i < 200; i++) {
        mpv_event *e = mpv_wait_event(h, 0.05);
        if (e->event_id == id) {
            return true;
        }
        if (mayEnd && e->event_id == MPV_EVENT_END_FILE) {
            return false;
        }
        if (e->event_id != MPV_EVENT_NONE) {
            i--;   // only quiet waits count towards the 10 s
        }
    }
    fprintf(stderr, "FAIL: no event %d\n", (int) id);
    exit(1);
}

static std::string text(const std::string &name) {
    char *v = mpv_get_property_string(h, name.c_str());
    std::string s = v ? v : "-";
    mpv_free(v);
    return s;
}

int main(int argc, char **argv) {
    REQUIRE(argc >= 4);
    std::vector<std::string> times;
    for (const char *p = argv[2]; *p;) {
        const char *comma = strchr(p, ',');
        times.emplace_back(p, comma ? comma - p : strlen(p));
        p = comma ? comma + 1 : p + strlen(p);
    }
    h = mpv_create();
    REQUIRE(h);
    for (auto o: {std::pair<const char *, const char *>{"vo", "null"}, {"ao", "null"}, {"pause", "yes"},
                  {"sub-auto", "no"}, {"hr-seek", "yes"}, {"terminal", "no"}, {"sub-fix-timing", "no"}}) {
        REQUIRE(mpv_set_option_string(h, o.first, o.second) >= 0);
    }
    if (const char *level = getenv("V7_MPV_LOG")) {
        REQUIRE(mpv_set_option_string(h, "terminal", "yes") >= 0);
        REQUIRE(mpv_set_option_string(h, "msg-level", level) >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    if (getenv("V7_ASYNC")) {
        const char *load[] = {"loadfile", argv[1], nullptr};
        REQUIRE(mpv_command(h, load) >= 0);
        waitFor(MPV_EVENT_FILE_LOADED);
        REQUIRE(mpv_set_property_string(h, "pause", "no") >= 0);
        const char *add[] = {"sub-add", argv[3], "auto", "title", "tr", nullptr};
        REQUIRE(mpv_command_async(h, 7u << 16 | 0u, add) >= 0);
        mpv_event *e;
        do {
            e = mpv_wait_event(h, 10);
        } while (e->event_id != MPV_EVENT_COMMAND_REPLY);
        printf("sub-add reply: userdata %llu error %d\n", (unsigned long long) e->reply_userdata, e->error);
        printf("tracks: %s\n", text("track-list/count").c_str());
        std::string id;
        for (int i = 0; i < 8; i++) {
            const std::string k = "track-list/" + std::to_string(i) + "/";
            if (text(k + "type") == "sub" && text(k + "external") == "yes") {
                id = id.empty() ? text(k + "id") : id;
                printf("external sub track id %s lang %s selected %s file %s\n", text(k + "id").c_str(), text(k + "lang").c_str(),
                       text(k + "selected").c_str(),
                       text(k + "external-filename") == argv[3] ? "= the path given" : text(k + "external-filename").c_str());
            }
        }
        const char *value = id.c_str();
        REQUIRE(mpv_set_property_async(h, 2, "sid", MPV_FORMAT_STRING, &value) >= 0);
        const char *vf = "@v7deint:lavfi=[bwdif=mode=send_field:deint=interlaced]";
        REQUIRE(mpv_set_property_async(h, 1, "vf", MPV_FORMAT_STRING, &vf) >= 0);
        for (int replies = 0; replies < 2;) {
            e = mpv_wait_event(h, 10);
            if (e->event_id == MPV_EVENT_SET_PROPERTY_REPLY) {
                printf("set reply: userdata %llu error %d\n", (unsigned long long) e->reply_userdata, e->error);
                replies++;
            }
        }
        printf("sid %s vf %s\n", text("sid").c_str(), text("vf").c_str());
        const char *seek[] = {"seek", argv[2], "absolute+exact", nullptr};
        REQUIRE(mpv_command(h, seek) >= 0);
        REQUIRE(mpv_set_property_string(h, "pause", "yes") >= 0);
        waitFor(MPV_EVENT_PLAYBACK_RESTART);
        printf("sub-text at %s: \"%s\"\n", argv[2], text("sub-text").c_str());
        // "no" as Playback::selectSubtitleAsync(0) gives it
        const char *off = "no";
        REQUIRE(mpv_set_property_async(h, 3, "sid", MPV_FORMAT_STRING, &off) >= 0);
        do {
            e = mpv_wait_event(h, 10);
        } while (e->event_id != MPV_EVENT_SET_PROPERTY_REPLY);
        printf("off reply error %d, sid %s\n", e->error, text("sid").c_str());
        mpv_terminate_destroy(h);
        return 0;
    }
    if (const char *deint = getenv("V7_DEINT")) {
        // NG19: Playback's deinterlacing as it happens there: play, see the interlaced picture, add bwdif during
        // playback (mode from V7_DEINT: send_field / send_frame), read the picture flag and the output rate again
        REQUIRE(mpv_set_property_string(h, "vo", "null") >= 0);
        const char *load[] = {"loadfile", argv[1], nullptr};
        REQUIRE(mpv_command(h, load) >= 0);
        waitFor(MPV_EVENT_FILE_LOADED);
        REQUIRE(mpv_set_property_string(h, "pause", "no") >= 0);
        auto settle = [](double seconds) {
            for (double t = 0; t < seconds; t += 0.05) {
                mpv_wait_event(h, 0.05);
            }
        };
        settle(1.5);
        printf("before: interlaced=%s fps=%s\n", text("video-frame-info/interlaced").c_str(),
               text("estimated-vf-fps").c_str());
        const std::string vf = std::string("@v7deint:lavfi=[bwdif=mode=") + deint + ":deint=interlaced]";
        REQUIRE(mpv_set_property_string(h, "vf", vf.c_str()) >= 0);
        settle(2.5);
        printf("after: interlaced=%s fps=%s vf=%s drops=%s pos=%s\n", text("video-frame-info/interlaced").c_str(),
               text("estimated-vf-fps").c_str(), text("vf").c_str(), text("frame-drop-count").c_str(),
               text("time-pos").c_str());
        mpv_terminate_destroy(h);
        return 0;
    }
    if (const char *vf = getenv("V7_VF")) {
        REQUIRE(mpv_set_property_string(h, "vf", vf) >= 0);
        for (int f = 1; f < argc; f++) {
            if (f == 2) {
                continue;
            }
            const char *load[] = {"loadfile", argv[f], nullptr};
            REQUIRE(mpv_command(h, load) >= 0);
            const char *name = strrchr(argv[f], '/') ? strrchr(argv[f], '/') + 1 : argv[f];
            waitFor(MPV_EVENT_START_FILE);   // the file before it ends first (END_FILE "stop")
            if (!waitFor(MPV_EVENT_FILE_LOADED, true) || !waitFor(MPV_EVENT_PLAYBACK_RESTART, true)) {
                printf("%s: not played\n", name);
                continue;
            }
            printf("%s: decoder %s -> chain %s\n", name, text("video-dec-params/pixelformat").c_str(),
                   text("video-out-params/pixelformat").c_str());
        }
        mpv_terminate_destroy(h);
        return 0;
    }
    for (int f = 3; f < argc; f++) {
        const char *load[] = {"loadfile", argv[1], nullptr};
        REQUIRE(mpv_command(h, load) >= 0);
        waitFor(MPV_EVENT_FILE_LOADED);
        waitFor(MPV_EVENT_PLAYBACK_RESTART);
        const char *add[] = {"sub-add", argv[f], "select", nullptr};
        const int added = mpv_command(h, add);
        printf("%s: ", strrchr(argv[f], '/') ? strrchr(argv[f], '/') + 1 : argv[f]);
        if (added < 0) {
            printf("not loaded (%s)\n", mpv_error_string(added));
            continue;
        }
        printf("codec %s;", text("current-tracks/sub/codec").c_str());
        for (const auto &t: times) {
            const char *seek[] = {"seek", t.c_str(), "absolute+exact", nullptr};
            REQUIRE(mpv_command(h, seek) >= 0);
            waitFor(MPV_EVENT_PLAYBACK_RESTART);
            std::string s = text("sub-text");
            for (auto &c: s) {
                if (c == '\n') {
                    c = '|';
                }
            }
            printf(" %s=\"%s\"", t.c_str(), s.c_str());
        }
        printf("\n");
    }
    mpv_terminate_destroy(h);
    return 0;
}
