// NG20, PC: the shader oracle. A file is played by the console's mpv (0.34.1 + FFmpeg 5.0, PacBrew's PS4 ra_gl.c
// with its five precompiled shaders, ra_ps4.c) through vo_libmpv and the OpenGL render API, as V7 renders it (an RGBA8
// framebuffer, 1920x1080, mpv's default renderer options). The GL is fake_gl.c: nothing is drawn, but every shader
// mpv generates is hashed exactly as on the console and looked up among the five.
//
// Usage: shader-oracle <media> <seconds> [vf string|-|plan] [subtitle file|-] [w h]
//   "plan": V7's colour plan (src/player/colour_plan.h) is made from the first picture's video-params and its filter
//   chain set during playback, as Playback does; then "plan", "chain", "blue-after" (frames still blue 0.5 s after
//   the chain was accepted) and "out-drawable" are printed. NG20-FIX1: with V7_ORACLE_GPU set, the plan may map with
//   v7colour (on the PC its conversion runs on the processor: colour_bridge.h); then "colour <summary>" too, and with
//   V7_ORACLE_CAPTURE=<prefix> <prefix>.y4m holds the pictures of media 1.0 ... 1.5 s, each as NG20 showed it and
//   converted (pairs). NG28: with V7_ORACLE_FIT set as well, a picture larger than 1920x1088 is halved by v7colour
//   (colour_plan.h's fit); "out" then ends with the renderer's picture size.
// Prints: "params <video-params>", one "shader <vertex|fragment> <hash> <found|MISSING> <name>" line per distinct
// shader, "blue <n>" (frames mpv filled with its error blue), "frames <n>"; the GLSL of missing shaders goes to
// $V7_ORACLE_DUMP/<hash>.glsl when that is set.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>

#include "libmpv/client.h"
#include "libmpv/render.h"
#include "libmpv/render_gl.h"
#include "oracle.h"
#include "player/colour_plan.h"
#include "player/colour/colour_bridge.h"

extern "C" int ps4_mpv_use_precompiled_shaders;
extern "C" int __real_ps4_mpv_get_shader_hash(const char *prog, size_t len, char *out);
extern "C" void *__real_ps4_mpv_get_shader(const char *sha);

static std::string pendingSource;

// the console's lookup, observed: ra_gl.c hashes the source, then looks the hash up
extern "C" int __wrap_ps4_mpv_get_shader_hash(const char *prog, size_t len, char *out) {
    pendingSource.assign(prog, len);
    return __real_ps4_mpv_get_shader_hash(prog, len, out);
}

extern "C" void *__wrap_ps4_mpv_get_shader(const char *sha) {
    void *found = __real_ps4_mpv_get_shader(sha);
    v7_oracle_record *r = v7_oracle();
    if (r->shader_count < V7_ORACLE_MAX_SHADERS) {
        v7_oracle_shader &s = r->shaders[r->shader_count++];
        snprintf(s.hash, sizeof(s.hash), "%s", sha);
        s.found = found != nullptr;
        s.source = strdup(pendingSource.c_str());
    }
    return found;
}

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static const char *knownName(const std::string &hash) {
    static const std::map<std::string, const char *> names = {
        {"0343CB3E07C78C9502D7DC28FE81B01156659FAAD74DAFF538CA814D22C54934", "vert_default"},
        {"3656E3A040C0B5241A6B93FF03F59A793B0EF6F20D6F590F7C84D569BCB025EA", "frag_default"},
        {"C8F6C1D3AB0F60216199E37E11598772306FE946A7790A9F8223478ACEAB24C5", "vert_sub"},
        {"148634E777E2C3006104DB8FF2F97A8C486DE5C32A8B88479E5AA8B61571BB49", "frag_sub"},
        {"59EAFD8B6C03161A000079B3A3DB5831CBC0F6874BCE8C676B5372B22B30A891", "frag_59EAFD (HDR10 tone mapping)"}};
    auto it = names.find(hash);
    return it == names.end() ? "-" : it->second;
}

int main(int argc, char **argv) {
    REQUIRE(argc >= 3);
    const std::string media = argv[1];
    const double seconds = atof(argv[2]);
    const bool planMode = argc > 3 && strcmp(argv[3], "plan") == 0;
    const std::string vf = argc > 3 && strcmp(argv[3], "-") != 0 && !planMode ? argv[3] : "";
    const std::string sub = argc > 4 && strcmp(argv[4], "-") != 0 ? argv[4] : "";
    const int w = argc > 6 ? atoi(argv[5]) : 1920, h = argc > 6 ? atoi(argv[6]) : 1080;
    ps4_mpv_use_precompiled_shaders = 1;   // as V7 (pPlay's Mpv constructor)
    if (getenv("V7_ORACLE_GPU")) {
        colourbridge::setProcessorForTests(true);
        if (const char *prefix = getenv("V7_ORACLE_CAPTURE")) {
            (void) prefix;
            colourbridge::armCapture(1.0, 1.5, w, h, 6);
        }
    }

    mpv_handle *mpv = mpv_create();
    REQUIRE(mpv);
    for (auto [k, v]: std::initializer_list<std::pair<const char *, const char *>>{
            {"vo", "libmpv"}, {"ao", "null"}, {"hwdec", "no"}, {"vd-lavc-dr", "no"}, {"osd-scale", "0.5"},
            {"vd-lavc-threads", "6"}, {"audio-channels", "stereo"}, {"sub-auto", "no"}, {"keep-open", "yes"}}) {
        REQUIRE(mpv_set_option_string(mpv, k, v) >= 0);
    }
    REQUIRE(mpv_initialize(mpv) >= 0);
    mpv_request_log_messages(mpv, getenv("V7_ORACLE_LOG") ? "v" : "warn");
    mpv_opengl_init_params gl{v7_oracle_get_proc_address, nullptr, nullptr};
    mpv_render_param params[] = {{MPV_RENDER_PARAM_API_TYPE, (void *) MPV_RENDER_API_TYPE_OPENGL},
                                 {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    mpv_render_context *render = nullptr;
    REQUIRE(mpv_render_context_create(&render, mpv, params) >= 0);
    if (!vf.empty()) REQUIRE(mpv_set_property_string(mpv, "vf", vf.c_str()) >= 0);
    std::string planChain, planSummary;
    double chainAcceptedAt = -1;
    int blueAfter = 0;
    bool planned = false;
    const char *load[] = {"loadfile", media.c_str(), "replace", nullptr};
    REQUIRE(mpv_command(mpv, load) >= 0);

    // NG20-FIX2: V7_ORACLE_TRACE prints, in time order, video-out-params as Playback observes it (its primaries) and
    // every render (blue or not): the order of the renderer's input and its description
    const bool trace = getenv("V7_ORACLE_TRACE") != nullptr;
    if (trace) REQUIRE(mpv_observe_property(mpv, 0, "video-out-params", MPV_FORMAT_NODE) >= 0);
    const int64_t start = mpv_get_time_us(mpv);
    int frames = 0, blueFrames = 0;
    bool loaded = false, subDone = sub.empty();
    std::string paramsText, outText, outLast;
    while ((mpv_get_time_us(mpv) - start) / 1e6 < seconds) {
        mpv_event *ev = mpv_wait_event(mpv, 0.005);
        if (ev->event_id == MPV_EVENT_FILE_LOADED) loaded = true;
        if (ev->event_id == MPV_EVENT_END_FILE) {
            auto *e = (mpv_event_end_file *) ev->data;
            if (e->reason == MPV_END_FILE_REASON_ERROR) { printf("end-error %s\n", mpv_error_string(e->error)); break; }
        }
        if (ev->event_id == MPV_EVENT_SET_PROPERTY_REPLY && ev->reply_userdata == 77) {
            printf("chain-reply %d\n", ev->error);
            chainAcceptedAt = (mpv_get_time_us(mpv) - start) / 1e6;
        }
        if (trace && ev->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto *pc = (mpv_event_property *) ev->data;
            std::string prim = "-";
            if (pc->format == MPV_FORMAT_NODE && pc->data && ((mpv_node *) pc->data)->format == MPV_FORMAT_NODE_MAP) {
                mpv_node_list *l = ((mpv_node *) pc->data)->u.list;
                for (int i = 0; i < l->num; i++)
                    if (!strcmp(l->keys[i], "primaries") && l->values[i].format == MPV_FORMAT_STRING) prim = l->values[i].u.string;
            }
            printf("trace %.3f out-params primaries=%s\n", (mpv_get_time_us(mpv) - start) / 1e6, prim.c_str());
        }
        if (ev->event_id == MPV_EVENT_LOG_MESSAGE) {
            auto *m = (mpv_event_log_message *) ev->data;
            fprintf(stderr, "[%s] %s: %s", m->level, m->prefix, m->text);
        }
        if (loaded && !subDone) {
            subDone = true;
            const char *add[] = {"sub-add", sub.c_str(), "select", nullptr};
            printf("sub-add %d\n", mpv_command(mpv, add));
        }
        if (mpv_render_context_update(render) & MPV_RENDER_UPDATE_FRAME) {
            int zero = 0;
            mpv_opengl_fbo fbo{1, w, h, 0x8058 /* GL_RGBA8 */};
            mpv_render_param r[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &fbo}, {MPV_RENDER_PARAM_FLIP_Y, &zero},
                                    {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &zero}, {MPV_RENDER_PARAM_INVALID, nullptr}};
            const int before = v7_oracle()->error_blue;
            if (mpv_render_context_render(render, r) >= 0) frames++;
            if (trace) printf("trace %.3f render %d%s\n", (mpv_get_time_us(mpv) - start) / 1e6, frames,
                              v7_oracle()->error_blue > before ? " BLUE" : "");
            if (v7_oracle()->error_blue > before) {
                blueFrames++;
                if (chainAcceptedAt >= 0 && (mpv_get_time_us(mpv) - start) / 1e6 > chainAcceptedAt + 0.5) blueAfter++;
            }
            if (planMode && !planned && frames > 0) {
                colourplan::Params cp;
                auto get = [mpv](const char *k) {
                    char *x = mpv_get_property_string(mpv, (std::string("video-params/") + k).c_str());
                    std::string s = x ? x : "";
                    mpv_free(x);
                    return s;
                };
                cp.pixfmt = get("pixelformat"); cp.matrix = get("colormatrix"); cp.levels = get("colorlevels");
                cp.primaries = get("primaries"); cp.gamma = get("gamma"); cp.light = get("light");
                cp.peak = atof(get("sig-peak").c_str()); cp.width = atoi(get("w").c_str());
                cp.height = atoi(get("h").c_str());
                char *fps = mpv_get_property_string(mpv, "container-fps");
                cp.fps = fps ? atof(fps) : 0;
                mpv_free(fps);
                if (cp.known()) {
                    planned = true;
                    colourplan::Plan pl = getenv("V7_ORACLE_SAFE") ? colourplan::safe(cp)
                                          : colourplan::plan(cp, getenv("V7_ORACLE_GPU") != nullptr,
                                                             // NG28: V7_ORACLE_FIT: halve pictures above 1920x1088
                                                             getenv("V7_ORACLE_GPU") && getenv("V7_ORACLE_FIT"));
                    planChain = colourplan::chain(pl, false, false, "");
                    planSummary = pl.summary;
                    if (!planChain.empty()) {
                        const char *value = planChain.c_str();
                        REQUIRE(mpv_set_property_async(mpv, 77, "vf", MPV_FORMAT_STRING, &value) >= 0);
                        if (trace) printf("trace %.3f vf set\n", (mpv_get_time_us(mpv) - start) / 1e6);
                    } else {
                        chainAcceptedAt = (mpv_get_time_us(mpv) - start) / 1e6;
                    }
                }
            }
            char *p = mpv_get_property_string(mpv, "video-params");
            if (p && paramsText.empty() && frames > 0) {
                char *pf = mpv_get_property_string(mpv, "video-params/pixelformat");
                char *cm = mpv_get_property_string(mpv, "video-params/colormatrix");
                char *lv = mpv_get_property_string(mpv, "video-params/colorlevels");
                char *pr = mpv_get_property_string(mpv, "video-params/primaries");
                char *ga = mpv_get_property_string(mpv, "video-params/gamma");
                char *sp = mpv_get_property_string(mpv, "video-params/sig-peak");
                char *dec = mpv_get_property_string(mpv, "video-dec-params/pixelformat");
                paramsText = std::string(dec ? dec : "?") + " -> " + (pf ? pf : "?") + " " + (cm ? cm : "?") + "/"
                             + (lv ? lv : "?") + "/" + (pr ? pr : "?") + "/" + (ga ? ga : "?") + " peak "
                             + (sp ? sp : "?");
                for (char *x: {pf, cm, lv, pr, ga, sp, dec}) mpv_free(x);
            }
            if (frames > 0) {   // NG28: the last picture's too ("out-last": after the plan's chain)
                std::string o;
                for (const char *k: {"pixelformat", "colormatrix", "primaries", "gamma", "w", "h"}) {
                    char *x = mpv_get_property_string(mpv, (std::string("video-out-params/") + k).c_str());
                    o += std::string(o.empty() ? "" : " ") + (x ? x : "?");
                    mpv_free(x);
                }
                outLast = o;
            }
            if (frames > 0 && outText.empty()) {
                // what the renderer gets (after the filters)
                std::string o;
                for (const char *k: {"pixelformat", "colormatrix", "colorlevels", "primaries", "gamma", "light", "sig-peak",
                                     "w", "h"}) {   // NG28: and its size
                    char *x = mpv_get_property_string(mpv, (std::string("video-out-params/") + k).c_str());
                    o += std::string(o.empty() ? "" : " ") + (x ? x : "?");
                    mpv_free(x);
                }
                outText = o;
            }
            mpv_free(p);
        }
    }
    printf("params %s\n", paramsText.c_str());
    printf("out %s\n", outText.c_str());
    printf("out-last %s\n", outLast.c_str());
    std::set<std::string> seen;
    v7_oracle_record *rec = v7_oracle();
    const char *dump = getenv("V7_ORACLE_DUMP");
    for (int i = 0; i < rec->shader_count; i++) {
        const v7_oracle_shader &s = rec->shaders[i];
        if (!seen.insert(s.hash).second) continue;
        const bool vertex = strstr(s.source, "gl_Position") != nullptr;
        printf("shader %s %s %s %s\n", vertex ? "vertex" : "fragment", s.hash, s.found ? "found" : "MISSING",
               knownName(s.hash));
        if (!s.found && dump) {
            std::string path = std::string(dump) + "/" + s.hash + ".glsl";
            if (FILE *f = fopen(path.c_str(), "w")) { fputs(s.source, f); fclose(f); }
        }
    }
    printf("blue %d\nframes %d\nunknown-gl %d\n", blueFrames, frames, rec->unknown_lookups);
    if (getenv("V7_ORACLE_GPU")) {
        printf("colour %s\n", colourbridge::summary(colourbridge::status()).c_str());
        if (const char *prefix = getenv("V7_ORACLE_CAPTURE")) {
            const std::vector<colourbridge::Captured> c = colourbridge::takeCapture();
            if (!c.empty()) {
                FILE *f = fopen((std::string(prefix) + ".y4m").c_str(), "wb");
                fprintf(f, "YUV4MPEG2 W%d H%d F24:1 Ip A1:1 C420jpeg\n", c[0].width, c[0].height);
                for (const auto &x: c) {
                    fputs("FRAME\n", f);
                    fwrite(x.yuv.data(), 1, x.yuv.size(), f);
                }
                fclose(f);
                // the console's index format (console_test_screen.cpp saveColourCapture)
                FILE *t = fopen((std::string(prefix) + ".txt").c_str(), "w");
                fputs("# NG20-FIX1 colour capture (shader oracle, the PC)\n", t);
                for (size_t i = 0; i < c.size(); i++) {
                    fprintf(t, "%zu %.6f %s\n", i, c[i].time, c[i].converted ? "converted" : "described");
                }
                fclose(t);
            }
            printf("captured %zu\n", c.size());
        }
    }
    if (planMode) {
        colourplan::Params o;
        auto get = [mpv](const char *k) {
            char *x = mpv_get_property_string(mpv, (std::string("video-out-params/") + k).c_str());
            std::string s = x ? x : "";
            mpv_free(x);
            return s;
        };
        o.pixfmt = get("pixelformat"); o.matrix = get("colormatrix"); o.levels = get("colorlevels");
        o.primaries = get("primaries"); o.gamma = get("gamma"); o.light = get("light");
        o.peak = atof(get("sig-peak").c_str());
        printf("plan %s\nchain %s\nblue-after %d\nout-drawable %s\n", planSummary.c_str(),
               planChain.empty() ? "-" : planChain.c_str(), blueAfter, colourplan::drawable(o) ? "yes" : "no");
    }
    mpv_render_context_free(render);
    mpv_terminate_destroy(mpv);
    return 0;
}
