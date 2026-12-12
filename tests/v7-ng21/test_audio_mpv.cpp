// NG21, PC: V7's audio chains (player/audio_fx.h) in the console's mpv (0.34.1, FFmpeg 5.0, built by
// tests/v7-ng3/check_mpv.sh) on real encoded files: mpv accepts the graph, the meter's values reach the client as
// af-metadata (what Playback::audioLevels reads on the console), and what mpv hands its audio output.
// Video off; mpv's pcm output (untimed: as fast as it decodes) writes 32-bit float WAV, so overs past full scale are
// seen as they are (the console's output takes float as well: mpv's converter clips there).
//
// Usage: audio-mpv-test <file> <wav out> <channels of the file> <mode>
//   mode: mpv (no V7 chain: mpv's own downmix, as before NG21), v7, dialogue, night, both, delay (v7 + 100 ms)
// Output: one line "peak_wav_db=... rms_wav_db=... frames=... clipped=<samples at full scale> meter_peak_db=... meter_rms_db=... pre_peak_db=...
//   af=<what was set> end=<reason>"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "libmpv/client.h"
#include "../../src/player/audio_fx.h"

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

namespace {
    bool readMeter(mpv_handle *h, const char *label, double &peak, double &rms) {
        mpv_node node;
        const std::string prop = std::string("af-metadata/") + label;
        if (mpv_get_property(h, prop.c_str(), MPV_FORMAT_NODE, &node) < 0) {
            return false;
        }
        int found = 0;
        if (node.format == MPV_FORMAT_NODE_MAP) {
            for (int i = 0; i < node.u.list->num; i++) {
                const mpv_node &v = node.u.list->values[i];
                if (v.format != MPV_FORMAT_STRING) continue;
                if (strcmp(node.u.list->keys[i], "lavfi.astats.Overall.Peak_level") == 0) {
                    peak = atof(v.u.string);
                    found |= 1;
                } else if (strcmp(node.u.list->keys[i], "lavfi.astats.Overall.RMS_level") == 0) {
                    rms = atof(v.u.string);
                    found |= 2;
                }
            }
        }
        mpv_free_node_contents(&node);
        return found == 3;
    }

    // 32-bit float WAV (mpv's ao_pcm with a header): peak and RMS over every sample, and the frames
    bool readWav(const std::string &path, int &channels, double &peak, double &rms, long &frames, long &clipped) {
        FILE *f = fopen(path.c_str(), "rb");
        if (!f) return false;
        std::vector<unsigned char> all;
        unsigned char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) all.insert(all.end(), buf, buf + n);
        fclose(f);
        if (all.size() < 44 || memcmp(all.data(), "RIFF", 4) != 0) return false;
        size_t at = 12, data = 0, dataSize = 0;
        int format = 0, bits = 0;
        while (at + 8 <= all.size()) {
            uint32_t size;
            memcpy(&size, &all[at + 4], 4);
            if (memcmp(&all[at], "fmt ", 4) == 0) {
                uint16_t v;
                memcpy(&v, &all[at + 8], 2);
                format = v;
                memcpy(&v, &all[at + 10], 2);
                channels = v;
                memcpy(&v, &all[at + 22], 2);
                bits = v;
                if (format == 0xFFFE) {   // WAVE_FORMAT_EXTENSIBLE: the sub-format's first two bytes
                    memcpy(&v, &all[at + 32], 2);
                    format = v;
                }
            } else if (memcmp(&all[at], "data", 4) == 0) {
                data = at + 8;
                dataSize = std::min<size_t>(size, all.size() - data);   // mpv may leave the size 0 or too big
                if (size == 0 || size == 0xFFFFFFFFu) dataSize = all.size() - data;
                break;
            }
            at += 8 + size + (size & 1);
        }
        if (data == 0 || format != 3 || bits != 32 || channels <= 0) return false;
        const size_t count = dataSize / 4;
        double sum = 0;
        peak = 0;
        clipped = 0;
        for (size_t i = 0; i < count; i++) {
            float s;
            memcpy(&s, &all[data + i * 4], 4);
            peak = std::max(peak, (double) std::fabs(s));
            clipped += std::fabs(s) >= 0.99997f;   // at full scale (mpv's own clip, in its conversion for the output)
            sum += (double) s * s;
        }
        frames = (long) (count / channels);
        rms = count ? std::sqrt(sum / count) : 0;
        return true;
    }

    double db(double v) { return v > 0 ? 20 * std::log10(v) : -999; }
}

int main(int argc, char **argv) {
    REQUIRE(argc == 5);
    const std::string file = argv[1], wav = argv[2], mode = argv[4];
    const int channels = atoi(argv[3]);
    audiofx::Options o;
    o.dialogue = mode == "dialogue" || mode == "both";
    o.night = mode == "night" || mode == "both";
    const audiofx::Plan plan = audiofx::plan(channels, o, true);
    const char *custom = getenv("V7_TEST_AF");   // NG22: a chain given whole (per-stage cost measurements)
    const std::string af = custom ? std::string(custom) : mode == "mpv" ? std::string() : plan.af;

    mpv_handle *h = mpv_create();
    REQUIRE(h);
    for (auto [k, v]: std::initializer_list<std::pair<const char *, const char *>>{
            {"audio-channels", "stereo"}, {"vid", "no"}, {"vo", "null"}, {"ao", "pcm"}, {"ao-pcm-waveheader", "yes"},
            {"audio-format", "float"}, {"audio-samplerate", "48000"}, {"sub-auto", "no"}, {"resume-playback", "no"},
            {"terminal", "no"}}) {
        REQUIRE(mpv_set_option_string(h, k, v) >= 0);
    }
    REQUIRE(mpv_set_option_string(h, "ao-pcm-file", wav.c_str()) >= 0);
    REQUIRE(mpv_initialize(h) >= 0);
    if (mode == "delay") {
        REQUIRE(mpv_set_property_string(h, "audio-delay", "0.100") >= 0);
    }
    const int setAf = mpv_set_property_string(h, "af", af.c_str());
    REQUIRE(setAf >= 0);
    const char *load[] = {"loadfile", file.c_str(), "replace", nullptr};
    REQUIRE(mpv_command(h, load) >= 0);
    double peak = 1, rms = 1, prePeak = 1, preRms = 1;
    bool meter = false, pre = false;
    std::string end = "timeout";
    const int64_t start = mpv_get_time_us(h);
    while ((mpv_get_time_us(h) - start) / 1e6 < 120) {
        mpv_event *ev = mpv_wait_event(h, 0.02);
        double a, b;
        if (readMeter(h, "v7meter", a, b)) {
            peak = a;
            rms = b;
            meter = true;
        }
        if (readMeter(h, "v7premeter", a, b)) {
            prePeak = a;
            preRms = b;
            pre = true;
        }
        if (ev->event_id == MPV_EVENT_END_FILE) {
            const auto *e = static_cast<mpv_event_end_file *>(ev->data);
            end = e->reason == MPV_END_FILE_REASON_EOF ? "eof" : std::string("error:") + mpv_error_string(e->error);
            break;
        }
    }
    mpv_terminate_destroy(h);
    int wch = 0;
    double wpeak = 0, wrms = 0;
    long frames = 0, clipped = 0;
    REQUIRE(readWav(wav, wch, wpeak, wrms, frames, clipped));
    printf("channels_out=%d peak_wav_db=%.2f rms_wav_db=%.2f frames=%ld clipped=%ld meter=%s meter_peak_db=%.2f meter_rms_db=%.2f "
           "pre=%s pre_peak_db=%.2f pre_rms_db=%.2f end=%s af=%s\n", wch, db(wpeak), db(wrms), frames, clipped,
           meter ? "yes" : "no", peak, rms, pre ? "yes" : "no", prePeak, preRms, end.c_str(),
           af.empty() ? "-" : af.c_str());
    return 0;
}
