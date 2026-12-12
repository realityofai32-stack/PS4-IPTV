// NG26, PC: does the Settings subtitle preview (src/player/subtitle_render.cpp) draw exactly what playback draws?
//
// Playback here is the console's own mpv 0.34.1 + FFmpeg 5.0 + libass 0.14.0 / FreeType 2.10.1 / FriBidi 1.0.4 (no
// fontconfig: the PS4 build's), built for the PC (tests/v7-ng3/check_mpv.sh, build/v7-ng20-host/mpv-net), with V7's
// sd_ass.c (NG22). mpv plays an RGB test video with an SRT file and the --sub-* options of substyle::mpvOptions(style),
// set the way the app sets them (config=yes, config-dir with subfont.ttf and fonts/). vo=image asks mpv for the frame's
// subtitle pictures (sub_get_bitmaps: sd_ass -> libass, the path the console's renderer takes); a link wrap takes
// mpv's libass pictures there and lays them over the background (the PC FFmpeg has no image encoder, so vo=image
// itself writes nothing). The preview renderer, linked with the same libass, draws the same lines; this program
// writes both pictures, run_subtitle_match.sh compares them.
//
// Usage: subtitle-match <config dir> <video.mkv> <subs.srt> <outdir> <background RRGGBB> <style>...
//   style: p<N> = substyle::preset(N), or ten digits, the substyle::Field values in order (font size color opacity
//   background backgroundOpacity edge edgeSize shadow position), e.g. 0200710100 = the defaults (= p0)
// Writes <outdir>/<style>-mpv.rgb and <outdir>/<style>-preview.rgb (1920x1080 RGB over the same background).
#include "libmpv/client.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "player/subtitle_render.h"
#include "player/subtitle_style.h"

// mpv 0.34.1 sub/osd.h (the layout the wrap reads)
struct sub_bitmap {
    void *bitmap;
    int stride;
    int w, h;
    int x, y;
    int dw, dh;
    int src_x, src_y;
    struct {
        uint32_t color;
    } libass;
};
struct sub_bitmaps {
    int render_index;
    int format;   // 1 = SUBBITMAP_LIBASS
    struct sub_bitmap *parts;
    int num_parts;
    void *packed;
    int packed_w, packed_h;
    int change_id;
};
struct mp_osd_res {
    int w, h, mt, mb, ml, mr;
    double display_par;
};
struct dec_sub;

namespace {
    std::vector<uint8_t> g_frame;   // the background, then mpv's libass pictures over it (straight "over")
    bool g_captured = false;

    void over(std::vector<uint8_t> &rgb, int w, int h, const uint8_t *alpha, int stride, int bw, int bh, int x0, int y0,
              uint32_t color) {
        const int r = (int) (color >> 24), g = (int) ((color >> 16) & 0xFF), b = (int) ((color >> 8) & 0xFF);
        const int opacity = 255 - (int) (color & 0xFF);
        for (int y = 0; y < bh; y++) {
            for (int x = 0; x < bw; x++) {
                const int px = x0 + x, py = y0 + y;
                if (px < 0 || py < 0 || px >= w || py >= h) {
                    continue;
                }
                const int a = (alpha[(size_t) y * (size_t) stride + (size_t) x] * opacity + 127) / 255;
                uint8_t *d = &rgb[((size_t) py * (size_t) w + (size_t) px) * 3];
                d[0] = (uint8_t) ((r * a + d[0] * (255 - a) + 127) / 255);
                d[1] = (uint8_t) ((g * a + d[1] * (255 - a) + 127) / 255);
                d[2] = (uint8_t) ((b * a + d[2] * (255 - a) + 127) / 255);
            }
        }
    }
}

extern "C" {
struct sub_bitmaps *__real_sub_get_bitmaps(struct dec_sub *sub, struct mp_osd_res dim, int format, double pts);

struct sub_bitmaps *__wrap_sub_get_bitmaps(struct dec_sub *sub, struct mp_osd_res dim, int format, double pts) {
    struct sub_bitmaps *res = __real_sub_get_bitmaps(sub, dim, format, pts);
    if (!g_captured && res && res->format == 1 && res->num_parts > 0 && dim.w == 1920 && dim.h == 1080) {
        for (int i = 0; i < res->num_parts; i++) {
            const sub_bitmap &p = res->parts[i];
            over(g_frame, 1920, 1080, (const uint8_t *) p.bitmap, p.stride, p.w, p.h, p.x, p.y, p.libass.color);
        }
        g_captured = true;
    }
    return res;
}
}

namespace {
    bool check(int r, const char *what) {
        if (r < 0) {
            fprintf(stderr, "%s: %s\n", what, mpv_error_string(r));
            return false;
        }
        return true;
    }

    bool playOne(const std::string &config, const std::string &video, const std::string &subs, const std::string &out,
                 const substyle::Style &style) {
        mpv_handle *h = mpv_create();
        if (!h) {
            return false;
        }
        bool ok = check(mpv_set_option_string(h, "config", "yes"), "config")
                  && check(mpv_set_option_string(h, "config-dir", config.c_str()), "config-dir")
                  && check(mpv_set_option_string(h, "vo", "image"), "vo")
                  && check(mpv_set_option_string(h, "vo-image-format", "png"), "format")
                  && check(mpv_set_option_string(h, "vo-image-outdir", out.c_str()), "outdir")
                  && check(mpv_set_option_string(h, "ao", "null"), "ao")
                  && check(mpv_set_option_string(h, "audio", "no"), "audio")
                  && check(mpv_set_option_string(h, "sub-auto", "no"), "sub-auto")
                  && check(mpv_set_option_string(h, "sub-files", subs.c_str()), "sub-files")
                  && check(mpv_set_option_string(h, "start", "2"), "start")
                  && check(mpv_set_option_string(h, "frames", "1"), "frames")
                  && check(mpv_set_option_string(h, "hwdec", "no"), "hwdec");
        if (getenv("MATCH_VERBOSE")) {
            mpv_set_option_string(h, "terminal", "yes");
            mpv_set_option_string(h, "msg-level", "all=v");
        }
        for (const auto &o: substyle::mpvOptions(style)) {   // as vod_player_screen.cpp applies them
            ok = ok && check(mpv_set_option_string(h, o.first.c_str(), o.second.c_str()), o.first.c_str());
        }
        ok = ok && check(mpv_initialize(h), "initialize");
        const char *cmd[] = {"loadfile", video.c_str(), nullptr};
        ok = ok && check(mpv_command(h, cmd), "loadfile");
        while (ok) {
            mpv_event *e = mpv_wait_event(h, 30);
            if (e->event_id == MPV_EVENT_END_FILE || e->event_id == MPV_EVENT_SHUTDOWN || e->event_id == MPV_EVENT_NONE) {
                break;
            }
        }
        mpv_terminate_destroy(h);
        return ok;
    }
}

int main(int argc, char **argv) {
    if (argc < 7) {
        fprintf(stderr, "usage: %s <config dir> <video> <srt> <outdir> <background RRGGBB> <style>...\n", argv[0]);
        return 2;
    }
    const std::string config = argv[1], video = argv[2], subs = argv[3], outdir = argv[4];
    const unsigned bg = (unsigned) strtoul(argv[5], nullptr, 16);
    // the SRT's text (lines 3..): the preview draws the same lines
    std::string text;
    {
        std::ifstream f(subs);
        std::string line;
        int n = 0;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (++n >= 3 && !line.empty()) {
                text += (text.empty() ? "" : "\n") + line;
            }
        }
    }
    subrender::Renderer preview(config);
    if (!preview.ok()) {
        fprintf(stderr, "preview renderer failed\n");
        return 1;
    }
    int failed = 0;
    for (int i = 6; i < argc; i++) {
        const std::string code = argv[i];
        substyle::Style s = substyle::defaults();
        if (code.size() == 2 && code[0] == 'p') {
            s = substyle::preset(code[1] - '0');
        } else if (code.size() == (size_t) substyle::FIELDS) {
            for (int f = 0; f < substyle::FIELDS; f++) {
                s[(substyle::Field) f] = code[(size_t) f] - '0';
            }
        } else {
            fprintf(stderr, "bad style: %s\n", code.c_str());
            failed++;
            continue;
        }
        if (substyle::clamp(s) != s) {   // a digit out of the field's range: a mistake in the list, not a test
            fprintf(stderr, "style out of range: %s\n", code.c_str());
            failed++;
            continue;
        }
        g_frame.assign((size_t) 1920 * 1080 * 3, 0);
        for (size_t k = 0; k < (size_t) 1920 * 1080; k++) {
            g_frame[k * 3] = (uint8_t) (bg >> 16);
            g_frame[k * 3 + 1] = (uint8_t) (bg >> 8);
            g_frame[k * 3 + 2] = (uint8_t) bg;
        }
        g_captured = false;
        if (!playOne(config, video, subs, outdir + "/" + code + "-mpv", s) || !g_captured) {
            fprintf(stderr, "%s: mpv drew no subtitle\n", code.c_str());
            failed++;
            continue;
        }
        {
            FILE *f = fopen((outdir + "/" + code + "-mpv.rgb").c_str(), "wb");
            if (!f || fwrite(g_frame.data(), 1, g_frame.size(), f) != g_frame.size()) {
                failed++;
            }
            if (f) {
                fclose(f);
            }
        }
        subrender::Picture p;
        if (!preview.render(s, text, 1920, 1080, p)) {
            failed++;
            continue;
        }
        std::vector<uint8_t> rgb((size_t) 1920 * 1080 * 3);
        for (size_t k = 0; k < (size_t) 1920 * 1080; k++) {
            rgb[k * 3] = (uint8_t) (bg >> 16);
            rgb[k * 3 + 1] = (uint8_t) (bg >> 8);
            rgb[k * 3 + 2] = (uint8_t) bg;
        }
        for (int y = 0; y < p.h; y++) {
            for (int x = 0; x < p.w; x++) {
                const uint8_t *src = &p.rgba[((size_t) y * (size_t) p.w + (size_t) x) * 4];
                uint8_t *dst = &rgb[((size_t) (p.y + y) * 1920 + (size_t) (p.x + x)) * 3];
                for (int c = 0; c < 3; c++) {
                    dst[c] = (uint8_t) ((src[c] * src[3] + dst[c] * (255 - src[3]) + 127) / 255);
                }
            }
        }
        FILE *f = fopen((outdir + "/" + code + "-preview.rgb").c_str(), "wb");
        if (!f || fwrite(rgb.data(), 1, rgb.size(), f) != rgb.size()) {
            failed++;
        }
        if (f) {
            fclose(f);
        }
        printf("%s drawn\n", code.c_str());
    }
    return failed == 0 ? 0 : 1;
}
