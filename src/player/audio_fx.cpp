#include <algorithm>
#include <cstdlib>

#include "audio_fx.h"

namespace audiofx {

    namespace {
        // mpv's own downmix (filters/f_swresample.c with libswresample's defaults: centre and surrounds -3 dB, LFE
        // left out, no normalisation), computed in float whatever the decoder delivers (an integer rematrix would
        // saturate before the limiter could act)
        // (libswresample's own defaults, not written out: a rounded 0.707107 would differ from mpv in the last bit)
        const char *const DOWNMIX = "aresample=ocl=stereo:osf=fltp:rematrix_maxval=1000";
        // Dialogue enhancement on a surround track: the centre +4.5 dB, the surrounds -3 dB against mpv's downmix
        const char *const DOWNMIX_DIALOGUE = "aresample=ocl=stereo:osf=fltp:clev=1.189207:slev=0.5:lfe_mix_level=0"
                                             ":rematrix_maxval=1000";
        // a stereo or mono track: in float, as stereo (mono: both sides -3 dB, as mpv's converter does)
        const char *const STEREO = "aresample=ocl=stereo:osf=fltp:rematrix_maxval=1000";
        // Dialogue enhancement on stereo: the side signal -4.4 dB (dialogue sits in the middle), speech 1 - 4 kHz +3 dB
        const char *const STEREO_DIALOGUE = "stereotools=mlev=1:slev=0.6,equalizer=f=2000:t=o:w=2:g=3";
        // Night mode: no look-ahead (no delay); about 21 dB of range above -26 dBFS brought to 6, quiet parts +8 dB
        const char *const NIGHT = "acompressor=threshold=0.05:ratio=4:attack=5:release=200:makeup=2.5:knee=2.5"
                                  ":detection=rms:link=maximum";
        // only above -0.2 dBFS; below it every sample is the input's, 5 ms later. level=0: no automatic make-up gain
        const char *const LIMITER = "alimiter=limit=0.977:attack=5:release=100:level=0";
        // NG22: 2048-sample frames into the chain, the samples unchanged (pad 0: the last frame keeps its own length;
        // the output is sample-identical, tests/v7-ng22). TrueHD hands over 40 samples a frame, 1200 frames a second,
        // and every frame costs mpv's filter wrapper and the meter's metadata as much as a large one: on the console
        // the Validation chain could not keep up (NG21 audio-truehd). PC processor time for 20 s of TrueHD: playback
        // 0.77 -> 0.29 s, with Validation's meters 6.70 -> 0.51 s; AC-3, E-AC-3, DTS, AAC the same or less.
        const char *const REGROUP = "asetnsamples=n=2048:p=0";
        const char *const METER = "astats=metadata=1:reset=0:measure_perchannel=none:measure_overall=Peak_level+RMS_level";

        const char *const LABEL = "v7audio";
        const char *const PRE_LABEL = "v7premeter";
        const char *const METER_LABEL = "v7meter";

        std::string join(const std::vector<std::string> &parts) {
            std::string out;
            for (const auto &p: parts) {
                out += (out.empty() ? "" : ",") + p;
            }
            return out;
        }
    }

    const char *label() {
        return LABEL;
    }

    Plan plan(int sourceChannels, const Options &options, bool meter) {
        Plan p;
        p.sourceChannels = std::max(0, sourceChannels);
        p.downmix = sourceChannels > 2;
        p.dialogue = options.dialogue;
        p.night = options.night;
        if (!p.downmix && !p.dialogue && !p.night) {
            if (meter) {
                p.af = std::string("@") + METER_LABEL + ":lavfi=[" + REGROUP + "," + METER + "]";   // measures, changes nothing
            }
            return p;   // NG20-FIX2's path: no filter at all
        }
        std::vector<std::string> before;   // everything up to the limiter
        before.emplace_back(REGROUP);
        if (p.downmix) {
            before.emplace_back(p.dialogue ? DOWNMIX_DIALOGUE : DOWNMIX);
        } else {
            before.emplace_back(STEREO);
            if (p.dialogue) {
                before.emplace_back(STEREO_DIALOGUE);
            }
        }
        if (p.night) {
            before.emplace_back(NIGHT);
        }
        std::vector<std::string> all = before;
        all.emplace_back(LIMITER);
        p.graph = join(all);
        if (meter) {
            before.emplace_back(METER);
            p.af = std::string("@") + PRE_LABEL + ":lavfi=[" + join(before) + "],@" + METER_LABEL + ":lavfi=[" + LIMITER
                   + "," + METER + "]";
        } else {
            p.af = std::string("@") + LABEL + ":lavfi=[" + p.graph + "]";
        }
        return p;
    }

    const std::vector<int> &delayChoices() {
        static const std::vector<int> list = [] {
            std::vector<int> v;
            for (int ms = -500; ms <= 500; ms += 25) {
                v.push_back(ms);
            }
            return v;
        }();
        return list;
    }

    int clampDelay(int ms) {
        const std::vector<int> &c = delayChoices();
        int best = 0;
        for (int v: c) {
            if (std::abs(v - ms) < std::abs(best - ms)) {
                best = v;
            }
        }
        return best;
    }
}
