// NG22, PC: embedded and external subtitles in the console's mpv (0.34.1, FFmpeg 5.0, built by tests/v7-ng3/check_mpv.sh
// with V7_MPV_NETWORK=1) with V7's options (decoder queue, the Balanced VOD cache, stereo) and V7's own actions:
// tracks chosen at load or switched on during playback, seeks, all over HTTP like an Xtream film. Null outputs; what
// a viewer would see is mpv's sub-text (the text of the subtitle at the playing position), sampled every 20 ms of
// playback time.
//
// Usage: sub-mpv-test <url> <step> ...
//   opt:<name>=<value>   an mpv option before the file opens (repeatable)
//   v7opt:<name>=<value>  the same, named as V7 sets it (kept apart in the output)
//   start:<s>            open at this position (V7's resume)
//   sid:<id>@load        choose the track when the file opens (V7's preload choice)
//   sid:<id>@<s>         switch to it when the position reaches s (the viewer in Options > Subtitles)
//   seek:<target>@<s>    absolute seek when the position reaches s
//   set:<prop>=<value>@<s>  set a property when the position reaches s (sub-visibility: V7's hidden standby track)
//   cmd:<mpv command>@<s>  NG24: run an mpv command string (mpv_command_string) when the position reaches s
//   cp:<codepage>        the code page for text that is not UTF-8 (V7's patched sd_ass.c: v7_sub_set_codepage)
//   keep                 NG23: keep every text subtitle track read (V7's patched demux.c: v7_sub_keep_text_streams)
//   end@<s>              stop when the position reaches s
// Output: "sub <position> <text>" on every change of sub-text, "msg ..." for mpv's warnings and errors and its
// subtitle / demuxer lines, "stall <from> <seconds>" for each wait for the cache, then
// "#RESULT lines=<distinct texts> shown_s=<seconds with text> first=<position of the first> switch_to_first=<s>
//  stalls=<n> stall_s=<total> end=<reason>"
// NG24: then "#AV drops=<frame-drop-count> decoder_drops=<n> max_avsync_ms=<largest |avsync|> at=<position>
//  end_pos=<playback-time at the end> end_audio_pts=<audio-pts at the end>"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "libmpv/client.h"
#include "../../src/player/stability.h"

extern "C" void v7_sub_set_codepage(int codepage) __attribute__((weak));   // only in V7's patched sd_ass.c
extern "C" void v7_sub_keep_text_streams(int on) __attribute__((weak));   // only in V7's patched demux.c (NG23)

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

namespace {
    struct Action {
        enum Kind { Sid, Seek, Set, Cmd } kind;
        double at;
        std::string value;
        bool done = false;
    };

    std::string oneLine(const char *s) {
        std::string t = s ? s : "";
        for (char &c: t) {
            if (c == '\n' || c == '\r' || c == '\t') c = ' ';
        }
        return t;
    }

    double getDouble(mpv_handle *h, const char *name, double fallback) {
        double v = fallback;
        return mpv_get_property(h, name, MPV_FORMAT_DOUBLE, &v) >= 0 ? v : fallback;
    }
}

int main(int argc, char **argv) {
    REQUIRE(argc >= 2);
    const std::string url = argv[1];
    std::vector<std::pair<std::string, std::string>> opts;
    std::vector<Action> actions;
    std::string loadSid, start;
    double endAt = 60;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        auto after = [&](const char *p) { return a.substr(strlen(p)); };
        if (a.rfind("opt:", 0) == 0 || a.rfind("v7opt:", 0) == 0) {
            std::string kv = a.substr(a.find(':') + 1);
            size_t eq = kv.find('=');
            REQUIRE(eq != std::string::npos);
            opts.push_back({kv.substr(0, eq), kv.substr(eq + 1)});
        } else if (a.rfind("start:", 0) == 0) {
            start = after("start:");
        } else if (a.rfind("sid:", 0) == 0) {
            std::string v = after("sid:");
            size_t at = v.find('@');
            REQUIRE(at != std::string::npos);
            if (v.substr(at + 1) == "load") {
                loadSid = v.substr(0, at);
            } else {
                actions.push_back({Action::Sid, atof(v.c_str() + at + 1), v.substr(0, at)});
            }
        } else if (a.rfind("seek:", 0) == 0) {
            std::string v = after("seek:");
            size_t at = v.find('@');
            REQUIRE(at != std::string::npos);
            actions.push_back({Action::Seek, atof(v.c_str() + at + 1), v.substr(0, at)});
        } else if (a.rfind("set:", 0) == 0) {
            std::string v = after("set:");
            size_t at = v.rfind('@');
            REQUIRE(at != std::string::npos && v.find('=') < at);
            actions.push_back({Action::Set, atof(v.c_str() + at + 1), v.substr(0, at)});
        } else if (a.rfind("cmd:", 0) == 0) {
            std::string v = after("cmd:");
            size_t at = v.rfind('@');
            REQUIRE(at != std::string::npos);
            actions.push_back({Action::Cmd, atof(v.c_str() + at + 1), v.substr(0, at)});
        } else if (a == "keep") {
            REQUIRE(v7_sub_keep_text_streams != nullptr);
            v7_sub_keep_text_streams(1);   // NG23: V7 sets it for a film before its tracks are chosen
        } else if (a.rfind("cp:", 0) == 0) {
            REQUIRE(v7_sub_set_codepage != nullptr);
            v7_sub_set_codepage(atoi(a.c_str() + 3));
        } else if (a.rfind("end@", 0) == 0) {
            endAt = atof(a.c_str() + 4);
        } else {
            fprintf(stderr, "unknown step %s\n", a.c_str());
            return 2;
        }
    }

    // NG23: V7 keeps a film's text subtitle tracks read; V7_TEST_KEEP=1 runs every case that way (when the libmpv has it)
    if (getenv("V7_TEST_KEEP") && v7_sub_keep_text_streams != nullptr) {
        v7_sub_keep_text_streams(1);
        printf("keep text subtitle streams: on\n");
    }
    mpv_handle *h = mpv_create();
    REQUIRE(h);
    // pPlay's options (src/player/pplay/mpv.cpp) and Playback's (src/player/playback.cpp), outputs replaced by null ones
    for (auto [k, v]: std::initializer_list<std::pair<const char *, const char *>>{
            {"vd-lavc-threads", "6"}, {"video-sync", "audio"}, {"hwdec", "no"}, {"vd-lavc-dr", "no"},
            {"vd-lavc-software-fallback", "yes"}, {"audio-channels", "stereo"}, {"vo", "null"}, {"ao", "null"},
            {"sub-auto", "no"}, {"resume-playback", "no"}}) {
        REQUIRE(mpv_set_option_string(h, k, v) >= 0);
    }
    for (const auto &o: stability::decoderQueueOptions()) {
        REQUIRE(mpv_set_option_string(h, o.first.c_str(), o.second.c_str()) >= 0);
    }
    for (const auto &o: opts) {
        const int r = mpv_set_option_string(h, o.first.c_str(), o.second.c_str());
        printf("opt %s=%s: %d\n", o.first.c_str(), o.second.c_str(), r);
        REQUIRE(r >= 0);
    }
    REQUIRE(mpv_initialize(h) >= 0);
    REQUIRE(mpv_request_log_messages(h, "v") >= 0);
    for (const auto &o: stability::vodOptions(StabilityPreset::Balanced)) {
        REQUIRE(mpv_set_property_string(h, o.first.c_str(), o.second.c_str()) >= 0);
    }
    REQUIRE(mpv_set_option_string(h, "sid", loadSid.empty() ? "no" : loadSid.c_str()) >= 0);
    REQUIRE(mpv_set_option_string(h, "pause", "no") >= 0);
    std::string loadOpts = start.empty() ? "" : "start=" + start;
    const char *load[] = {"loadfile", url.c_str(), "replace", loadOpts.c_str(), nullptr};
    REQUIRE(mpv_command(h, load) >= 0);

    const int64_t t0 = mpv_get_time_us(h);
    auto now = [&] { return (mpv_get_time_us(h) - t0) / 1e6; };
    std::string lastText, end = "timeout";
    std::set<std::string> texts;
    double shown = 0, first = -1, lastPos = -1, lastSwitch = -1, switchToFirst = -1, stallFrom = -1, stallTotal = 0;
    int stalls = 0;
    bool loaded = false, cacheWait = false;
    double lastSample = -1;
    double maxAv = 0, maxAvAt = -1;
    while (now() < endAt * 4 + 60) {
        mpv_event *ev = mpv_wait_event(h, 0.005);
        if (ev->event_id == MPV_EVENT_LOG_MESSAGE) {
            const auto *m = static_cast<mpv_event_log_message *>(ev->data);
            const std::string prefix = m->prefix ? m->prefix : "", text = oneLine(m->text);
            const bool wanted = m->log_level <= MPV_LOG_LEVEL_WARN || prefix == "sub" || prefix == "sub/ass"
                                || prefix == "mkv" || text.find("refresh") != std::string::npos
                                || text.find("select track") != std::string::npos || prefix.rfind("ffmpeg", 0) == 0
                                || text.find("V7:") != std::string::npos;
            if (wanted && text.find("Opening") == std::string::npos) {
                printf("msg %.2f %s %s %s\n", lastPos, m->level, prefix.c_str(), text.c_str());
            }
        } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            loaded = true;
        } else if (ev->event_id == MPV_EVENT_END_FILE) {
            const auto *e = static_cast<mpv_event_end_file *>(ev->data);
            end = std::string(e->reason == MPV_END_FILE_REASON_EOF ? "eof" : "other") + "/" + mpv_error_string(e->error);
            break;
        }
        if (!loaded) continue;
        const double pos = getDouble(h, "playback-time", -1);
        if (pos < 0) continue;
        // NG24: A/V offset and dropped pictures, for the "#AV" line (audio track changes)
        const double avsync = getDouble(h, "avsync", 0);
        if (std::fabs(avsync) > maxAv) {
            maxAv = std::fabs(avsync);
            maxAvAt = pos;
        }
        int pausedForCache = 0;
        mpv_get_property(h, "paused-for-cache", MPV_FORMAT_FLAG, &pausedForCache);
        if (pausedForCache && !cacheWait) {
            cacheWait = true;
            stallFrom = now();
        } else if (!pausedForCache && cacheWait) {
            cacheWait = false;
            const double d = now() - stallFrom;
            stalls++;
            stallTotal += d;
            printf("stall %.2f %.2f\n", pos, d);
        }
        for (auto &a: actions) {
            if (!a.done && pos >= a.at) {
                a.done = true;
                if (a.kind == Action::Sid) {
                    const int r = mpv_set_property_string(h, "sid", a.value.c_str());
                    printf("action %.2f sid=%s: %d\n", pos, a.value.c_str(), r);
                    lastSwitch = pos;
                    switchToFirst = -1;
                } else if (a.kind == Action::Set) {
                    const size_t eq = a.value.find('=');
                    const int r = mpv_set_property_string(h, a.value.substr(0, eq).c_str(), a.value.substr(eq + 1).c_str());
                    printf("action %.2f %s: %d\n", pos, a.value.c_str(), r);
                    lastSwitch = pos;
                    switchToFirst = -1;
                } else if (a.kind == Action::Cmd) {
                    const int r = mpv_command_string(h, a.value.c_str());
                    printf("action %.2f cmd %s: %d\n", pos, a.value.c_str(), r);
                } else {
                    const char *cmd[] = {"seek", a.value.c_str(), "absolute", nullptr};
                    const int r = mpv_command(h, cmd);
                    printf("action %.2f seek %s: %d\n", pos, a.value.c_str(), r);
                    lastSwitch = atof(a.value.c_str());
                }
            }
        }
        if (pos >= endAt) {
            end = "pos";
            break;
        }
        if (lastSample >= 0 && pos < lastSample + 0.02 && pos >= lastSample) continue;
        char *s = mpv_get_property_string(h, "sub-text");
        const std::string text = oneLine(s);
        mpv_free(s);
        if (!text.empty() && lastSample >= 0 && pos > lastSample && pos - lastSample < 1) shown += pos - lastSample;
        lastSample = pos;
        lastPos = pos;
        if (text != lastText) {
            printf("sub %.2f %s\n", pos, text.empty() ? "-" : text.c_str());
            lastText = text;
            if (!text.empty()) {
                texts.insert(text);
                if (first < 0) first = pos;
                if (lastSwitch >= 0 && switchToFirst < 0) switchToFirst = pos - lastSwitch;
            }
        }
    }
    printf("#RESULT lines=%zu shown_s=%.1f first=%.2f switch_to_first=%.2f stalls=%d stall_s=%.2f end=%s\n",
           texts.size(), shown, first, switchToFirst, stalls, stallTotal, end.c_str());
    int64_t drops = -1, decoderDrops = -1;
    mpv_get_property(h, "frame-drop-count", MPV_FORMAT_INT64, &drops);
    mpv_get_property(h, "decoder-frame-drop-count", MPV_FORMAT_INT64, &decoderDrops);
    const double posEnd = getDouble(h, "playback-time", -1), audioEnd = getDouble(h, "audio-pts", -1);
    printf("#AV drops=%lld decoder_drops=%lld max_avsync_ms=%.0f at=%.2f end_pos=%.2f end_audio_pts=%.2f\n",
           (long long) drops, (long long) decoderDrops, maxAv * 1000, maxAvAt, posEnd, audioEnd);
    // NG23: close the file and print what mpv says while it closes (the "V7:" lines of each subtitle track)
    const char *stop[] = {"stop", nullptr};
    mpv_command(h, stop);
    const int64_t closing = mpv_get_time_us(h);
    while (mpv_get_time_us(h) - closing < 3000000) {
        mpv_event *ev = mpv_wait_event(h, 0.1);
        if (ev->event_id == MPV_EVENT_IDLE) break;
        if (ev->event_id == MPV_EVENT_LOG_MESSAGE) {
            const auto *m = static_cast<mpv_event_log_message *>(ev->data);
            const std::string text = oneLine(m->text);
            if (text.find("V7:") != std::string::npos) {
                printf("msg close %s %s %s\n", m->level, m->prefix ? m->prefix : "", text.c_str());
            }
        }
    }
    mpv_terminate_destroy(h);
    return 0;
}
