// NG24, PC: libass's cost of drawing text subtitles across several films played one after another in ONE mpv, as
// V7's Validation run and a viewer's evening do (the console's NG23 Full run: the worst subtitle render grew from
// 8.9 ms to 128.6 ms over five text-subtitle steps; the picture-subtitle steps in between did not grow).
//
// The console's mpv 0.34.1 + FFmpeg 5.0 + libass 0.14.0 / FreeType 2.10.1 / FriBidi 1.0.4 (no fontconfig, no
// HarfBuzz: the PS4 build's), built for the PC by tests/v7-ng3/check_mpv.sh, linked with V7's sd_ass.c (NG22) and
// demux.c (NG23). Subtitles are drawn by mpv's vo=image (sub/osd.c -> sd_ass get_bitmaps -> ass_render_frame, the
// same path the libmpv renderer takes on the console); the pictures go to a scratch folder.
//
// Usage: sub-render-timing <config dir with subfont.ttf> <image dir> <seconds per film> <url> [<url> ...]
// Every libass call that matters is wrapped (-Wl,--wrap=...): the time of each ass_render_frame, and how many
// libraries, renderers, tracks and FreeType faces are made and freed. Output, per film:
//   "film <n> renders=<calls> changed=<calls with a new picture> first_ms=<first call that drew text>
//    max_ms=<slowest> sum_ms=<all> | libraries +a -b renderers +c -d tracks +e -f faces +g -h"
#include "libmpv/client.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" {
struct ass_library;
struct ass_renderer;
struct ass_track;
struct ass_image;
struct FT_LibraryRec_;
struct FT_FaceRec_;
struct FT_Open_Args_;

void __real_ass_set_fonts(ass_renderer *r, const char *font, const char *family, int provider, const char *config,
                          int update);
struct sub_bitmap_list;
struct dec_sub;
struct mp_osd_res { int w, h, mt, mb, ml, mr; double display_par; };
struct sub_bitmaps;
struct sub_bitmaps *__real_sub_get_bitmaps(struct dec_sub *sub, struct mp_osd_res dim, int format, double pts);
void v7_sub_keep_text_streams(int on) __attribute__((weak));
ass_image *__real_ass_render_frame(ass_renderer *r, ass_track *t, long long now, int *change);
ass_library *__real_ass_library_init(void);
void __real_ass_library_done(ass_library *l);
ass_renderer *__real_ass_renderer_init(ass_library *l);
void __real_ass_renderer_done(ass_renderer *r);
ass_track *__real_ass_new_track(ass_library *l);
void __real_ass_free_track(ass_track *t);
int __real_FT_New_Face(FT_LibraryRec_ *lib, const char *path, long index, FT_FaceRec_ **face);
int __real_FT_New_Memory_Face(FT_LibraryRec_ *lib, const unsigned char *data, long size, long index,
                               FT_FaceRec_ **face);
int __real_FT_Done_Face(FT_FaceRec_ *face);
}

namespace {
    struct Counts {
        long renders = 0, changed = 0, libs = 0, libsDone = 0, renderers = 0, renderersDone = 0, tracks = 0,
             tracksDone = 0, faces = 0, facesDone = 0;
        double firstMs = -1, maxMs = 0, sumMs = 0, fontsMs = 0, getMaxMs = 0, getSumMs = 0;
        long gets = 0;
    } film;

    double nowMs() {
        using namespace std::chrono;
        return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
    }
}

#ifdef V7_PROBE
// NG24: V7's own probe (src/player/subtitle_probe.cpp) supplies these four wraps; the harness prints its line per film
#include "player/subtitle_probe.h"
#endif
extern "C" {
#ifndef V7_PROBE
ass_image *__wrap_ass_render_frame(ass_renderer *r, ass_track *t, long long now, int *change) {
    double a = nowMs();
    ass_image *img = __real_ass_render_frame(r, t, now, change);
    double ms = nowMs() - a;
    film.renders++;
    film.sumMs += ms;
    if (ms > film.maxMs) film.maxMs = ms;
    if (change && *change) film.changed++;
    if (img && film.firstMs < 0) film.firstMs = ms;
    return img;
}
#endif
void __wrap_ass_set_fonts(ass_renderer *r, const char *font, const char *family, int provider, const char *config,
                          int update) {
    double a = nowMs();
    __real_ass_set_fonts(r, font, family, provider, config, update);
    film.fontsMs += nowMs() - a;
}
#ifndef V7_PROBE
struct sub_bitmaps *__wrap_sub_get_bitmaps(struct dec_sub *sub, struct mp_osd_res dim, int format, double pts) {
    double a = nowMs();
    struct sub_bitmaps *res = __real_sub_get_bitmaps(sub, dim, format, pts);
    double ms = nowMs() - a;
    film.gets++;
    film.getSumMs += ms;
    if (ms > film.getMaxMs) film.getMaxMs = ms;
    return res;
}
#endif
ass_library *__wrap_ass_library_init(void) { film.libs++; return __real_ass_library_init(); }
void __wrap_ass_library_done(ass_library *l) { if (l) film.libsDone++; __real_ass_library_done(l); }
ass_renderer *__wrap_ass_renderer_init(ass_library *l) { film.renderers++; return __real_ass_renderer_init(l); }
void __wrap_ass_renderer_done(ass_renderer *r) { if (r) film.renderersDone++; __real_ass_renderer_done(r); }
ass_track *__wrap_ass_new_track(ass_library *l) { film.tracks++; return __real_ass_new_track(l); }
void __wrap_ass_free_track(ass_track *t) { if (t) film.tracksDone++; __real_ass_free_track(t); }
#ifndef V7_PROBE
int __wrap_FT_New_Face(FT_LibraryRec_ *lib, const char *path, long index, FT_FaceRec_ **face) {
    int res = __real_FT_New_Face(lib, path, index, face);
    if (res == 0 && face && *face) film.faces++;
    return res;
}
int __wrap_FT_New_Memory_Face(FT_LibraryRec_ *lib, const unsigned char *data, long size, long index,
                              FT_FaceRec_ **face) {
    int res = __real_FT_New_Memory_Face(lib, data, size, index, face);
    if (res == 0 && face && *face) film.faces++;
    return res;
}
#endif
int __wrap_FT_Done_Face(FT_FaceRec_ *face) { if (face) film.facesDone++; return __real_FT_Done_Face(face); }
}

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: %s <config dir> <image dir> <seconds> <url> [<url> ...]\n", argv[0]);
        return 2;
    }
    const double seconds = atof(argv[3]);
    mpv_handle *h = mpv_create();
    REQUIRE(h);
    const std::string imageDir = argv[2];
    const char *opts[][2] = {
        {"config", "yes"}, {"config-dir", argv[1]}, {"vo", "image"}, {"vo-image-outdir", imageDir.c_str()},
        {"vo-image-format", "jpg"}, {"vo-image-jpeg-quality", "30"}, {"ao", "null"}, {"sid", "1"},
        {"sub-visibility", "yes"}, {"sub-font-size", "52"}, {"idle", "yes"}, {"keep-open", "no"},
        {"terminal", getenv("RT_VERBOSE") ? "yes" : "no"}, {"msg-level", getenv("RT_VERBOSE") ? getenv("RT_VERBOSE") : "all=warn"}, {"cache", "yes"}, {"demuxer-max-bytes", "64MiB"}};
    for (auto &o: opts) REQUIRE(mpv_set_option_string(h, o[0], o[1]) >= 0);
    REQUIRE(mpv_initialize(h) >= 0);
    if (getenv("RT_KEEP") && v7_sub_keep_text_streams) v7_sub_keep_text_streams(1);   // V7's films (NG23)
    for (int i = 4; i < argc; i++) {
        film = Counts();
#ifdef V7_PROBE
        subprobe::reset();
#endif
        const char *cmd[] = {"loadfile", argv[i], nullptr};
        REQUIRE(mpv_command(h, cmd) >= 0);
        bool loaded = false, ended = false;
        while (!ended) {
            mpv_event *ev = mpv_wait_event(h, 0.05);
            if (ev->event_id == MPV_EVENT_FILE_LOADED) loaded = true;
            if (ev->event_id == MPV_EVENT_END_FILE) ended = loaded;
            if (loaded && !ended) {
                double pos = -1;
                if (mpv_get_property(h, "playback-time", MPV_FORMAT_DOUBLE, &pos) >= 0 && pos >= seconds) {
                    const char *stop[] = {"stop", nullptr};
                    mpv_command(h, stop);
                }
            }
        }
        // the closing film's libass objects are freed once its subtitle decoder goes: wait for that
        for (int k = 0; k < 20; k++) mpv_wait_event(h, 0.01);
        printf("film %d renders=%ld changed=%ld first_ms=%.2f max_ms=%.2f sum_ms=%.1f set_fonts_ms=%.2f get_bitmaps_max_ms=%.2f | libraries +%ld -%ld "
               "renderers +%ld -%ld tracks +%ld -%ld faces +%ld -%ld\n", i - 3, film.renders, film.changed,
               film.firstMs, film.maxMs, film.sumMs, film.fontsMs, film.getMaxMs, film.libs, film.libsDone, film.renderers, film.renderersDone,
               film.tracks, film.tracksDone, film.faces, film.facesDone);
#ifdef V7_PROBE
        printf("film %d %s\n", i - 3, subprobe::describe(subprobe::peek()).c_str());
#endif
        fflush(stdout);
    }
    mpv_terminate_destroy(h);
    return 0;
}
