// NG21, PC: V7's audio chains (src/player/audio_fx.*) run through the console's FFmpeg 5.0 libavfilter, against mpv
// 0.34.1's own downmix (libswresample with the options filters/f_swresample.c sets: rematrix_maxval 1000, libswresample's
// default matrix). Synthetic programme material at 48 kHz, every channel layout V7 meets:
//   * film 5.1 / 5.1(side) / 7.1: dialogue in the centre, ambience around, then a loud passage in every channel
//   * stereo and mono: dialogue in the middle, wide music on the sides, a loud passage
// Checks (exit 1 on a failure):
//   1. transparency: the default chain (surround: V7's downmix + limiter) equals mpv's downmix sample for sample
//      (after the limiter's 5 ms) wherever mpv's downmix stays below the limit
//   2. no clipping: the chain never exceeds audiofx::LIMIT, while mpv's downmix does on the loud passage
//   3. dialogue enhancement raises the dialogue against everything else (surround and stereo)
//   4. night mode narrows the range between the quiet and the loud passage
//   5. the default plan for stereo / mono is "no filter" (NG20-FIX2's path)
// and reports the processor time per second of sound for each chain.
//   audio_chain_check            (built by tests/v7-ng21/check_audio.sh)
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
}

#include "player/audio_fx.h"

namespace {

    constexpr int RATE = 48000;
    int failures = 0;

    void check(bool ok, const std::string &what) {
        printf("  %s %s\n", ok ? "OK  " : "FAIL", what.c_str());
        if (!ok) {
            failures++;
        }
    }

    // planar programme: channels x samples
    using Planar = std::vector<std::vector<float>>;

    struct Layout {
        const char *name;
        uint64_t mask;
        int centre = -1;   // index of FC (-1: none)
        int lfe = -1;
    };

    // a "syllable" stream: band-limited noise switched on and off at about 4 Hz, like speech
    std::vector<float> speech(size_t n, unsigned seed, float rms) {
        std::mt19937 rng(seed);
        std::normal_distribution<float> g(0, 1);
        std::vector<float> out(n);
        float lp = 0, lp2 = 0, hp = 0;
        for (size_t i = 0; i < n; i++) {
            float x = g(rng);
            lp += 0.35f * (x - lp);            // about 3 kHz low-pass
            lp2 += 0.35f * (lp - lp2);
            hp += 0.04f * (lp2 - hp);          // about 300 Hz high-pass
            double t = (double) i / RATE;
            double env = std::max(0.0, std::sin(2 * M_PI * 4.1 * t)) * (0.6 + 0.4 * std::sin(2 * M_PI * 0.7 * t));
            out[i] = (lp2 - hp) * (float) env;
        }
        double s = 0;
        for (float v: out) {
            s += v * v;
        }
        float k = rms / (float) std::sqrt(s / n + 1e-12);
        for (float &v: out) {
            v *= k;
        }
        return out;
    }

    std::vector<float> noise(size_t n, unsigned seed, float rms) {
        std::mt19937 rng(seed);
        std::normal_distribution<float> g(0, rms);
        std::vector<float> out(n);
        float lp = 0;
        for (size_t i = 0; i < n; i++) {
            lp += 0.5f * (g(rng) - lp);
            out[i] = lp * 1.6f;
        }
        return out;
    }

    // seconds 0-4 dialogue + ambience, 4-6 the loud passage, 6-8 dialogue + ambience again
    struct Programme {
        Planar all, dialogueOnly, restOnly;
        size_t loudFrom = 4 * RATE, loudTo = 6 * RATE;
    };

    Programme film(const Layout &l, int channels) {
        const size_t n = 8 * RATE;
        Programme p;
        p.all.assign((size_t) channels, std::vector<float>(n, 0));
        p.dialogueOnly = p.all;
        p.restOnly = p.all;
        std::vector<float> talk = speech(n, 7, 0.08f);   // about -22 dBFS
        for (int c = 0; c < channels; c++) {
            std::vector<float> amb = noise(n, 100 + (unsigned) c, c == l.lfe ? 0.05f : 0.02f);
            std::vector<float> boom = noise(n, 200 + (unsigned) c, 0.30f);
            for (size_t i = 0; i < n; i++) {
                const bool loud = i >= p.loudFrom && i < p.loudTo;
                float d = 0, r = amb[i];
                if (l.centre >= 0 ? c == l.centre : c < 2) {
                    d = loud ? 0 : talk[i] * (l.centre >= 0 ? 1.0f : 0.7071f);
                }
                if (loud) {
                    // a loud, partly correlated passage (an explosion): about -1 dBFS peaks in each channel
                    r = std::max(-0.89f, std::min(0.89f, 0.55f * boom[i] + 0.45f * boom[(i + 7) % n] + (c == l.lfe ? 0 : 0.4f * talk[(i * 3) % n] * 6)));
                } else if (l.centre < 0 && c < 2) {
                    // stereo / mono: wide music on the sides (opposite phase between the sides: side signal)
                    r = amb[i] + (c == 0 ? 1.f : -1.f) * 0.05f * (float) std::sin(2 * M_PI * 330 * (double) i / RATE);
                }
                p.all[(size_t) c][i] = d + r;
                p.dialogueOnly[(size_t) c][i] = d;
                p.restOnly[(size_t) c][i] = loud ? 0 : r;
            }
        }
        return p;
    }

    struct Result {
        std::vector<float> left, right;
        double seconds = 0;   // processor time
        bool ok = false;
    };

    Result run(const std::string &graph, const Planar &in, uint64_t mask, int repeat = 1) {
        Result r;
        AVFilterGraph *g = avfilter_graph_alloc();
        AVFilterContext *src = nullptr, *sink = nullptr;
        char args[256];
        snprintf(args, sizeof(args), "time_base=1/%d:sample_rate=%d:sample_fmt=fltp:channel_layout=0x%llx", RATE, RATE,
                 (unsigned long long) mask);
        if (avfilter_graph_create_filter(&src, avfilter_get_by_name("abuffer"), "in", args, nullptr, g) < 0
            || avfilter_graph_create_filter(&sink, avfilter_get_by_name("abuffersink"), "out", nullptr, nullptr, g) < 0) {
            avfilter_graph_free(&g);
            return r;
        }
        const enum AVSampleFormat fmts[] = {AV_SAMPLE_FMT_FLTP, AV_SAMPLE_FMT_NONE};
        av_opt_set_int_list(sink, "sample_fmts", fmts, AV_SAMPLE_FMT_NONE, AV_OPT_SEARCH_CHILDREN);
        const int64_t layouts[] = {(int64_t) AV_CH_LAYOUT_STEREO, -1};
        av_opt_set_int_list(sink, "channel_layouts", layouts, -1, AV_OPT_SEARCH_CHILDREN);
        AVFilterInOut *outputs = avfilter_inout_alloc(), *inputs = avfilter_inout_alloc();
        outputs->name = av_strdup("in");
        outputs->filter_ctx = src;
        inputs->name = av_strdup("out");
        inputs->filter_ctx = sink;
        int res = avfilter_graph_parse_ptr(g, graph.c_str(), &inputs, &outputs, nullptr);
        avfilter_inout_free(&inputs);
        avfilter_inout_free(&outputs);
        if (res < 0 || avfilter_graph_config(g, nullptr) < 0) {
            printf("  graph refused: %s\n", graph.c_str());
            avfilter_graph_free(&g);
            return r;
        }
        const size_t n = in[0].size(), block = 1024;
        AVFrame *f = av_frame_alloc(), *o = av_frame_alloc();
        auto t0 = std::chrono::steady_clock::now();
        int64_t pts = 0;
        for (int rep = 0; rep < repeat; rep++) {
            for (size_t at = 0; at < n; at += block) {
                const int count = (int) std::min(block, n - at);
                f->nb_samples = count;
                f->format = AV_SAMPLE_FMT_FLTP;
                f->channel_layout = mask;
                f->channels = (int) in.size();
                f->sample_rate = RATE;
                f->pts = pts;
                pts += count;
                av_frame_get_buffer(f, 0);
                for (size_t c = 0; c < in.size(); c++) {
                    memcpy(f->extended_data[c], in[c].data() + at, (size_t) count * sizeof(float));
                }
                if (av_buffersrc_add_frame(src, f) < 0) {
                    break;
                }
                av_frame_unref(f);
                while (av_buffersink_get_frame(sink, o) >= 0) {
                    if (rep == 0) {
                        const float *l = (const float *) o->extended_data[0], *rr = (const float *) o->extended_data[1];
                        r.left.insert(r.left.end(), l, l + o->nb_samples);
                        r.right.insert(r.right.end(), rr, rr + o->nb_samples);
                    }
                    av_frame_unref(o);
                }
            }
        }
        if (av_buffersrc_add_frame(src, nullptr) < 0) {
            r.ok = false;
        }
        while (av_buffersink_get_frame(sink, o) >= 0) {
            if (repeat == 1) {
                const float *l = (const float *) o->extended_data[0], *rr = (const float *) o->extended_data[1];
                r.left.insert(r.left.end(), l, l + o->nb_samples);
                r.right.insert(r.right.end(), rr, rr + o->nb_samples);
            }
            av_frame_unref(o);
        }
        r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / repeat;
        av_frame_free(&f);
        av_frame_free(&o);
        avfilter_graph_free(&g);
        r.ok = !r.left.empty();
        return r;
    }

    double peak(const Result &r, size_t from = 0, size_t to = SIZE_MAX) {
        double p = 0;
        for (size_t i = from; i < std::min(to, r.left.size()); i++) {
            p = std::max(p, (double) std::max(std::fabs(r.left[i]), std::fabs(r.right[i])));
        }
        return p;
    }

    double rms(const Result &r, size_t from, size_t to) {
        double s = 0;
        size_t n = 0;
        for (size_t i = from; i < std::min(to, r.left.size()); i++) {
            s += (double) r.left[i] * r.left[i] + (double) r.right[i] * r.right[i];
            n += 2;
        }
        return n ? std::sqrt(s / (double) n) : 0;
    }

    std::string diag(double want) {
        char b[96];
        snprintf(b, sizeof(b), "Dialogue enhancement raises the dialogue by %.1f dB or more against the rest", want);
        return b;
    }

    double db(double v) {
        return 20 * std::log10(std::max(v, 1e-9));
    }

    size_t over(const Result &r, double limit) {
        size_t n = 0;
        for (size_t i = 0; i < r.left.size(); i++) {
            n += (std::fabs(r.left[i]) > limit) + (std::fabs(r.right[i]) > limit);
        }
        return n;
    }

    // the chain's delay against the reference (the limiter's look-ahead), from the quiet start
    size_t delayOf(const Result &chain, const Result &ref) {
        size_t best = 0;
        double bestErr = 1e30;
        for (size_t d = 0; d < 1000; d++) {
            double e = 0;
            for (size_t i = 10000; i < 30000; i++) {
                e += std::fabs(chain.left[i + d] - ref.left[i]) + std::fabs(chain.right[i + d] - ref.right[i]);
            }
            if (e < bestErr) {
                bestErr = e;
                best = d;
            }
        }
        return best;
    }

    const std::string MPV_DOWNMIX = "aresample=ocl=stereo:osf=fltp:rematrix_maxval=1000";

    std::string graphOf(int channels, bool dialogue, bool night) {
        audiofx::Options o;
        o.dialogue = dialogue;
        o.night = night;
        return audiofx::plan(channels, o).graph;
    }

    void layoutCase(const Layout &l) {
        const int channels = av_get_channel_layout_nb_channels(l.mask);
        printf("== %s (%d channels)\n", l.name, channels);
        Programme p = film(l, channels);
        Result ref = run(MPV_DOWNMIX, p.all, l.mask);
        check(ref.ok, "mpv's downmix ran");
        if (!ref.ok) {
            return;
        }
        const double refPeak = peak(ref);
        printf("  mpv's downmix: peak %.2f dBFS, %zu samples above %.3f\n", db(refPeak), over(ref, audiofx::LIMIT),
               audiofx::LIMIT);

        const std::string base = graphOf(channels, false, false);
        if (channels <= 2) {
            check(base.empty(), "default plan: no filter (the NG20-FIX2 path)");
        } else {
            Result chain = run(base, p.all, l.mask);
            check(chain.ok, "default chain ran: " + base);
            if (!chain.ok) {
                return;
            }
            size_t d = delayOf(chain, ref);
            // transparency where mpv's downmix stays below the limit (with 0.15 s of margin for the release)
            double worst = 0;
            size_t compared = 0;
            for (size_t i = 0; i + d < chain.left.size() && i < ref.left.size(); i++) {
                bool nearLoud = i + RATE / 6 >= p.loudFrom && i < p.loudTo + RATE / 6;
                if (nearLoud) {
                    continue;
                }
                worst = std::max(worst, (double) std::max(std::fabs(chain.left[i + d] - ref.left[i]),
                                                          std::fabs(chain.right[i + d] - ref.right[i])));
                compared++;
            }
            printf("  default chain: delay %zu samples (%.1f ms), peak %.2f dBFS, %zu above the limit; outside the"
                   " loud passage %zu samples compared, largest difference %.3g\n", d, d * 1000.0 / RATE,
                   db(peak(chain)), over(chain, audiofx::LIMIT + 1e-4), compared, worst);
            check(refPeak > 1.0, "mpv's downmix clips the loud passage (the case being fixed)");
            check(over(chain, audiofx::LIMIT + 1e-4) == 0, "the chain never goes above the limit");
            check(worst == 0, "outside the loud passage the chain equals mpv's downmix sample for sample");
            check(d <= 250, "delay is the limiter's 5 ms");
        }

        // dialogue: dialogue level against everything else, with and without
        const std::string dlg = graphOf(channels, true, false);
        Result dOff = run(base.empty() ? MPV_DOWNMIX : base, p.dialogueOnly, l.mask);
        Result rOff = run(base.empty() ? MPV_DOWNMIX : base, p.restOnly, l.mask);
        Result dOn = run(dlg, p.dialogueOnly, l.mask);
        Result rOn = run(dlg, p.restOnly, l.mask);
        const size_t q1 = 0, q2 = p.loudFrom;
        double before = db(rms(dOff, q1, q2)) - db(rms(rOff, q1, q2));
        double after = db(rms(dOn, q1, q2)) - db(rms(rOn, q1, q2));
        printf("  dialogue against the rest: %.1f dB, with Dialogue enhancement %.1f dB (%+.1f dB)\n", before, after,
               after - before);
        // surround: the centre's own level; stereo: side and speech band; mono: the speech band only (nothing else
        // separates a voice from a mono mix)
        const double want = channels > 2 ? 3.0 : channels == 2 ? 3.0 : 1.0;
        check(after - before >= want, diag(want));
        Result dAll = run(dlg, p.all, l.mask);
        check(over(dAll, audiofx::LIMIT + 1e-4) == 0, "Dialogue enhancement stays below the limit");

        // night mode: the quiet part against the loud passage
        const std::string night = graphOf(channels, false, true);
        Result nOn = run(night, p.all, l.mask);
        Result nOff = base.empty() ? run(MPV_DOWNMIX, p.all, l.mask) : run(base, p.all, l.mask);
        double rangeOff = db(rms(nOff, p.loudFrom + RATE / 2, p.loudTo)) - db(rms(nOff, RATE / 2, p.loudFrom));
        double rangeOn = db(rms(nOn, p.loudFrom + RATE / 2, p.loudTo)) - db(rms(nOn, RATE / 2, p.loudFrom));
        printf("  loud passage against the quiet part: %.1f dB, with Night mode %.1f dB; quiet part %+.1f dB\n",
               rangeOff, rangeOn, db(rms(nOn, RATE / 2, p.loudFrom)) - db(rms(nOff, RATE / 2, p.loudFrom)));
        check(rangeOff - rangeOn >= 6, "Night mode narrows the range by 6 dB or more");
        check(over(nOn, audiofx::LIMIT + 1e-4) == 0, "Night mode stays below the limit");

        // processor time per second of sound (8 s programme, 8 repeats)
        for (int k = 0; k < 4; k++) {
            const bool dl = k & 1, ni = k & 2;
            std::string g = graphOf(channels, dl, ni);
            if (g.empty()) {
                continue;
            }
            Result t = run(g, p.all, l.mask, 8);
            printf("  cost %-22s %.3f ms per second of sound (this PC, one core)\n",
                   (std::string(dl ? "dialogue" : "") + (ni ? (dl ? "+night" : "night") : (dl ? "" : "default"))).c_str(),
                   t.seconds / 8.0 * 1000);
        }
        Result t = run(MPV_DOWNMIX, p.all, l.mask, 8);
        printf("  cost %-22s %.3f ms per second of sound\n", "mpv's downmix", t.seconds / 8.0 * 1000);
    }
}

int main() {
    av_log_set_level(AV_LOG_ERROR);
    const Layout layouts[] = {
            {"5.1", AV_CH_LAYOUT_5POINT1_BACK, 2, 3},
            {"5.1(side)", AV_CH_LAYOUT_5POINT1, 2, 3},
            {"7.1", AV_CH_LAYOUT_7POINT1, 2, 3},
            {"stereo", AV_CH_LAYOUT_STEREO, -1, -1},
            {"mono", AV_CH_LAYOUT_MONO, -1, -1},
    };
    for (const auto &l: layouts) {
        layoutCase(l);
    }
    // the mpv strings, for the record
    audiofx::Options on;
    on.dialogue = on.night = true;
    printf("== mpv af values\n  5.1 default: %s\n  5.1 both: %s\n  stereo both: %s\n  meter: %s\n",
           audiofx::plan(6, {}).af.c_str(), audiofx::plan(6, on).af.c_str(), audiofx::plan(2, on).af.c_str(),
           audiofx::plan(6, {}, true).af.c_str());
    printf("%s: %d failure(s)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
