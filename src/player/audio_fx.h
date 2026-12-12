// NG21: V7's audio processing as one mpv audio filter chain (host-testable, no mpv calls).
//
// The console's sound leaves as 48 kHz stereo: SDL's PS4 audio driver opens only mono / stereo AudioOut ports (S16 or
// F32), so mpv runs with audio-channels=stereo and every surround track is downmixed by mpv's resampler
// (libswresample: centre and surrounds at -3 dB, LFE dropped, NOT normalised: rematrix_maxval 1000). That downmix can
// go above full scale on loud surround passages, and the console's output then clips them.
//
// mpv 0.34.1 runs user audio filters BEFORE its own converter (filters/f_output_chain.c), so a filter placed after
// mpv's downmix is impossible. V7 therefore does the downmix itself, in the same library with the same matrix, and
// adds only what is asked for:
//   - surround source (3+ channels): downmix exactly as mpv does, then a peak limiter that only acts above
//     LIMIT (below it every sample is mpv's own, 5 ms later: the limiter's look-ahead keeps the frames' timestamps,
//     so the sound is 5 ms behind, far below what lip sync can show). Always on: it removes clipping and changes
//     nothing else (tests/v7-ng21/check_audio.sh: sample for sample equal outside the clipped passages).
//   - Dialogue enhancement (setting): surround: the centre channel (where films put the dialogue) 4.5 dB louder and the
//     surrounds 3 dB quieter in the downmix; stereo / mono: the side signal (ambience, wide music) 4.4 dB lower and the
//     speech band (1 - 4 kHz) 3 dB higher. Then the limiter.
//   - Night mode (setting): a compressor without look-ahead (no added delay: channel changes stay as fast) that
//     brings quiet and loud passages closer (about 21 dB of range to 6), then the limiter.
//   - A stereo or mono source with both settings off gets NO filter at all: exactly the path of NG20-FIX2.
// mpv disables a filter that fails and passes the sound on unchanged ("Disabling filter ... because it has failed"),
// so a fault here can cost the processing, never the sound.
//
// Investigated and not done (tests/v7-ng21/NG21.md): multichannel PCM output (needs a new SDL audio driver, the
// console here reports a 2-channel output), AC-3 / DTS passthrough (no AudioOut API), loudnorm (resamples to 192 kHz
// with 3 s look-ahead: too heavy and too slow for live TV), dynaudnorm (about a second of delay).

#ifndef PS4IPTV_PLAYER_AUDIO_FX_H
#define PS4IPTV_PLAYER_AUDIO_FX_H

#include <string>
#include <vector>

namespace audiofx {

    struct Options {
        bool dialogue = false;   // Settings > Audio & subtitles > Dialogue enhancement
        bool night = false;      // Night mode
    };

    // the limiter's ceiling (-0.2 dBFS): the console's float output clips at 1.0
    constexpr double LIMIT = 0.977;

    struct Plan {
        int sourceChannels = 0;   // of the track that plays (0 = not known: treated as stereo)
        bool downmix = false;     // V7 downmixes (3+ channels)
        bool dialogue = false;
        bool night = false;
        std::string graph;        // the libavfilter graph ("" = no filter)
        std::string af;           // mpv's "af" value ("" = none)

        bool active() const { return !graph.empty(); }   // V7 processes the sound (a meter alone does not count)
    };

    // the chain for a track with `sourceChannels` channels. meter: an astats stage is added after everything (label
    // "v7meter" in mpv's af-metadata), and one before the limiter ("v7premeter"); with no chain, a meter alone (it
    // passes every sample on unchanged). Only the console test uses it.
    Plan plan(int sourceChannels, const Options &options, bool meter = false);

    // the mpv label of the chain (af-metadata/<label>)
    const char *label();

    // Settings > Audio delay: milliseconds, negative = earlier (mpv "audio-delay", positive delays the sound)
    const std::vector<int> &delayChoices();
    int clampDelay(int ms);   // the nearest choice (0 for anything unusable)
}

#endif // PS4IPTV_PLAYER_AUDIO_FX_H
