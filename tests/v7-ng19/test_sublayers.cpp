// NG19, PC: the PS4's mpv 0.34.1 (patched sub/sd_lavc.c) shows a picture subtitle; mpv's own screenshot with
// subtitles (sub/draw_bmp.c blends libass-format and RGBA parts on the CPU) is written as a PPM for each time.
// Linked twice by check_sublayers.sh: with V7's v7_sub_layers_plan() (layers, the console's path) and without it
// (the weak symbol stays NULL: mpv's RGBA parts, as before NG19). The two outputs are then compared.
// Usage: sublayers-test <media> <sid | /absolute/subtitle/file> <output prefix> <time>...
// (a file is added as V7 adds external subtitles: sub-add, after the media is loaded)
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "libmpv/client.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static mpv_handle *h;

static void waitFor(mpv_event_id id, double seconds) {
    for (int i = 0; i < (int) (seconds * 20); i++) {
        mpv_event *e = mpv_wait_event(h, 0.05);
        if (e->event_id == id) {
            return;
        }
        REQUIRE(e->event_id != MPV_EVENT_END_FILE);
    }
    fprintf(stderr, "FAIL: no event %d\n", (int) id);
    exit(1);
}

static int64_t intOf(const mpv_node_list *m, const char *key) {
    for (int i = 0; i < m->num; i++) {
        if (strcmp(m->keys[i], key) == 0 && m->values[i].format == MPV_FORMAT_INT64) {
            return m->values[i].u.int64;
        }
    }
    return -1;
}

int main(int argc, char **argv) {
    REQUIRE(argc >= 5);
    h = mpv_create();
    REQUIRE(h);
    for (auto o: {std::pair<const char *, const char *>{"vo", "null"}, {"ao", "null"}, {"pause", "yes"},
                  {"sid", argv[2][0] == '/' ? "no" : argv[2]}, {"sub-auto", "no"}, {"hr-seek", "yes"}, {"terminal", "no"}}) {
        REQUIRE(mpv_set_option_string(h, o.first, o.second) >= 0);
    }
    if (const char *level = getenv("V7_MPV_LOG")) {   // e.g. "all=v,sub=trace": mpv's log on stderr
        REQUIRE(mpv_set_option_string(h, "terminal", "yes") >= 0);
        REQUIRE(mpv_set_option_string(h, "msg-level", level) >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    const char *load[] = {"loadfile", argv[1], nullptr};
    REQUIRE(mpv_command(h, load) >= 0);
    waitFor(MPV_EVENT_FILE_LOADED, 10);
    waitFor(MPV_EVENT_PLAYBACK_RESTART, 10);   // the first picture (else it would answer the first seek below)
    if (argv[2][0] == '/') {
        const char *add[] = {"sub-add", argv[2], "select", nullptr};
        REQUIRE(mpv_command(h, add) >= 0);
    }
    for (int a = 4; a < argc; a++) {
        double pos = -1;
        const bool seekHere = argv[a][0] == 's';   // "s3.0": seek there (V7_PLAY: then play on to the next time)
        const char *time = seekHere ? argv[a] + 1 : argv[a];
        if (getenv("V7_PLAY") && !seekHere) {   // play up to the time instead of seeking (the times must rise)
            REQUIRE(mpv_set_property_string(h, "pause", "no") >= 0);
            for (int i = 0; i < 2000 && pos < atof(time); i++) {
                mpv_wait_event(h, 0.01);
                mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &pos);
            }
            REQUIRE(mpv_set_property_string(h, "pause", "yes") >= 0);
            mpv_wait_event(h, 0.2);
        } else {
            const char *seek[] = {"seek", time, "absolute+exact", nullptr};
            REQUIRE(mpv_command(h, seek) >= 0);
            waitFor(MPV_EVENT_PLAYBACK_RESTART, 10);
        }
        REQUIRE(mpv_get_property(h, "time-pos", MPV_FORMAT_DOUBLE, &pos) >= 0);
        if (std::fabs(pos - atof(time)) > (getenv("V7_PLAY") && !seekHere ? 0.2 : 0.05)) {
            fprintf(stderr, "FAIL: at %.3f instead of %s\n", pos, argv[a]);
            exit(1);
        }
        mpv_node res;
        const char *shot[] = {"screenshot-raw", "subtitles", nullptr};
        REQUIRE(mpv_command_ret(h, shot, &res) >= 0);
        REQUIRE(res.format == MPV_FORMAT_NODE_MAP);
        const mpv_node_list *m = res.u.list;
        const int64_t w = intOf(m, "w"), hh = intOf(m, "h"), stride = intOf(m, "stride");
        const mpv_byte_array *data = nullptr;
        for (int i = 0; i < m->num; i++) {
            if (strcmp(m->keys[i], "data") == 0 && m->values[i].format == MPV_FORMAT_BYTE_ARRAY) {
                data = m->values[i].u.ba;
            }
        }
        REQUIRE(w > 0 && hh > 0 && data != nullptr && (int64_t) data->size >= stride * hh);
        const std::string name = std::string(argv[3]) + "-" + argv[a] + ".ppm";
        FILE *f = fopen(name.c_str(), "wb");
        REQUIRE(f);
        fprintf(f, "P6\n%lld %lld\n255\n", (long long) w, (long long) hh);
        for (int64_t y = 0; y < hh; y++) {
            const unsigned char *row = (const unsigned char *) data->data + y * stride;
            for (int64_t x = 0; x < w; x++) {   // bgr0
                const unsigned char px[3] = {row[x * 4 + 2], row[x * 4 + 1], row[x * 4]};
                fwrite(px, 1, 3, f);
            }
        }
        fclose(f);
        mpv_free_node_contents(&res);
        printf("%s\n", name.c_str());
    }
    mpv_terminate_destroy(h);
    return 0;
}
