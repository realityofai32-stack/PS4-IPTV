// Settings > Advanced > Validation (the console test): repeatable local playback and decoder tests. Engineering builds
// only (PS4IPTV_ENGINEERING).
//
// NG15: every playback step plays as V7 plays for a viewer: hardware decoding (the extended mode only where a stream
// needs it, at this console's proven depth), the graphics processor drawing and searching the motion whenever
// smoothing runs, one fixed quality, Balanced buffering. A step changes only what it tests (the file, Picture, the
// motion smoothing mode, live), or names the one fallback it checks (processorOnly, software).
//
// Quick (Cross, about 10 minutes): the viewing experience. Full (Options): every step of the current product but
// endurance. Endurance (R1). NG26-FIX2: Historical (R3): the comparisons that replay an older engine on purpose (the
// "-before" steps: NG16's motion rules, NG17's GPU scheduling, no warm-up, no light guard) with the steps they are
// compared with. They are never part of Full, and wherever they ran their results stay apart: the current product's
// counts and verdict (on screen, SUMMARY.txt, results.json) never include them. Nothing is re-judged: each step keeps
// the state its own criteria gave.
// Steps are judged on what reached the screen (bench::judge): new pictures a second against the cadence asked for,
// repeats where every refresh should be new, drops, pictures the smoothing missed, freezes, A/V, the GPU and the
// hardware decoder really used. ref60-*: a native 59.94 fps reference and the same scene at 29.97, smoothed to 60 FPS
// and compared with the real pictures in between.
//
//   - a step that closed V7 is marked as crashed at the next start and never run again by itself; the rest goes on
//   - the decoder steps test the extended mode one depth at a time. Only a depth whose pictures (and those of every
//     smaller depth) are all right is used for playback afterwards (player/hwdec/depth.h)
//   - every result goes to the log and to V7-<build>-results.txt in V7's data. Nothing is copied by itself: the run's
//     end (and Square) writes one report ZIP with this build's results and logs (app/diagnostics_export.h), then
//     (NG18-FIX3) the session's frame captures as their own ZIP; R2 = the report only (logs, never the frames);
//     L2 = the standalone USB export test (a small and a 136 MB file, no playback)
//
// What the test switches (processing, hardware decoding) is put back when it stops. Nothing is saved to the settings.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <pthread.h>

#include "build_info.h"
#include "common.h"
#include "../app/edition.h"
#include "../app/console_test.h"
#include "../app/diagnostics_export.h"
#include "../app/validation_report.h"
#include "../core/hash.h"
#include "../media/local_media.h"
#include "../platform/clock.h"
#include "../platform/fs.h"
#include "../platform/log.h"
#include "../platform/system_info.h"
#include "../platform/termination.h"
#include "../platform/thread_tuning.h"
#include "../player/bench/suite.h"
#include "../player/bench/media_preflight.h"
#include "../player/bench/subtitle_text_check.h"
#include "../player/enhance/capture.h"
#include "../player/enhance/motion.h"
#include "../player/enhance/presets.h"
#include "../player/enhance/session.h"
#include "../player/external_subtitles.h"
#include "../player/gpu/frame_pool.h"
#include "../player/gpu/painter.h"
#include "../player/subtitle_probe.h"
#include "../player/gpu/warm_up.h"
#include "../player/hwdec/broker.h"
#include "../player/hwdec/depth.h"
#include "../player/loop_watch.h"
#include "../player/colour/colour_bridge.h"
#include "../player/pplay/video_texture.h"
#include "../player/subtitle_layers.h"

#ifdef PS4IPTV_HWDEC_VALIDATED
#include "../player/hwdec/validated/runtime.h"
#endif

using namespace c2d;
using consoletest::State;
using A = actions::Action;

namespace {

    constexpr int PLAY_SECONDS = 20, START_TIMEOUT = 30;
    constexpr int BENCH_TIMEOUT = 150, JOIN_TIMEOUT = 8;
    constexpr int FILM_SECONDS = 60;
    constexpr double STALL_MS = 50;   // a pass of the main loop (drawing, waiting for the screen) that takes this long
    constexpr size_t WORKER_STACK = 4 * 1024 * 1024;   // FFmpeg's decoders run on it
    const char *const JOURNAL = "console-" BUILD_CHECKPOINT_ID "-journal.txt";   // i18n-exempt: a file name
    const char *const RESULTS = "V7-" BUILD_CHECKPOINT_ID "-results.txt";   // i18n-exempt: a file name

    struct Play {
        const char *file;
        enhance::Picture picture;
        enhance::Smooth smooth;
        int seconds = PLAY_SECONDS;   // shorter than the file, with room for its start
        bool software = false;
        double hlsStart = 0;
        bool live = false;
        bool gpuUpscale = false;
        int inputChannels = 0;
        bool avHole = false;          // the file has a hole in its sound: judged on the A/V recovery, not on drops
        bool processorOnly = false;   // the fallback after a GPU crash guard: smoothing without the graphics processor
        bool ng16Rules = false;       // NG17's "before": the same file with NG16's motion rules (enhance::setNg17Rules)
        bool ng17Scheduling = false;  // NG17-FIX1's "before": NG17's GPU scheduling (gpu::setFix1Scheduling)
        bool noLightGuard = false;    // NG17-FIX2's "before": NG17's cut confirmation for lights (setFix2LightGuard)
        bool noWarmUp = false;        // NG17-FIX2's "before": the GPU's first checks in the video (gpu::warmup)
        bool broadcast = false;       // NG18: the broadcast rule on a stream that is not live (Picture Sports' rule)
        // NG17-FIX3: engineering capture (enhance/capture.h) of `captureFrames` pictures of this size from media time
        // captureFrom; such a step is never judged on speed or picture (no verdict but "captured")
        double captureFrom = -1;
        int captureFrames = 0, captureWidth = 0, captureHeight = 0;
        // NG19: an embedded subtitle track to show (mpv's id, 0 = none), or a subtitle file of the media folder loaded
        // at the first picture as the player loads one (extsubs::load, then Playback::addSubtitleFile), and what the
        // step must see besides pictures in time (Expect)
        int subtitle = 0;
        const char *sidecar = nullptr;
        unsigned expect = 0;
        // NG20: the colour plan the picture must get (colourplan::Kind, with EXPECT_COLOUR); a step judged on its
        // function only (drawn, its colours planned) reports its pictures in time without being judged on them
        int colour = -1;
        bool functionOnly = false;
        // NG20-FIX1: the capture (captureFrom ...) is the colour conversion's (colourbridge::armCapture): each picture
        // as NG20 drew it (only described) and converted
        bool colourCapture = false;
        // NG21: the sound (EXPECT_AUDIO): the channels of the file's track, V7's options for it, and whether its loud
        // scene goes over full scale when mixed down (the limiter must have caught it)
        int audioChannels = 0;
        bool dialogue = false, night = false, loud = false;
        int audioDelay = 0;
        // NG22: subtitles off at the start with `subtitle` selected but hidden (Playback::OpenOptions::chooseStandby),
        // turned on at this media time: shown at once, nothing of it counted while hidden
        double subtitleOnAt = -1;
        // NG23: a seek back to `seekTo` once the media reaches `seekAt` (mpv serves it from what it has read): the
        // subtitles must go on after it (a track whose file does not mark its packets keyframe showed nothing more)
        double seekAt = -1, seekTo = -1;
        // NG26-FIX2: a smoothing target asked for a source already at or above it (50 fps at 50 or 60 FPS, 59.94 at
        // 60, interlaced broadcasts shown per field): judged on nothing being made and the source's own rate kept
        bool passThrough = false;
        // NG26-FIX2: after subtitleOnAt, the subtitles turned off and on again at these media times (off first, then
        // on, ...): the first turn-on reads the font, every later one must show at once and nothing while off
        const double *cycle = nullptr;
        int cycleCount = 0;
        // NG26-FIX2: another text track of the file selected at this media time while subtitles show
        double switchAt = -1;
        int switchTo = 0;
        // 4K candidate: the "before" of a 4K step, played with NG28FIX1R's frame dropping (mpv's default for 4K too:
        // Playback::setNg28Fix1rFrameDrop)
        bool ng28fix1rFrameDrop = false;
    };

    // NG19: what a step must see besides pictures in time
    enum Expect : unsigned {
        EXPECT_LAYERS = 1,         // picture subtitles drawn as layers: the planner's counters moved, nothing refused
        EXPECT_TEXT = 2,           // a text subtitle on screen for at least 2 s
        EXPECT_FIELDS = 4,         // deinterlaced, one picture per field
        EXPECT_FRAMES = 8,         // deinterlaced, one picture per frame
        EXPECT_UNSUPPORTED = 16,   // refused at once as an unsupported codec (not a black picture)
        EXPECT_DRAWN = 32,         // drawn at all, natively or converted for the renderer (which one is reported)
        EXPECT_COLOUR = 64,        // NG20: the planned colours (Play::colour), no error blue after them, mpv's messages
        EXPECT_AUDIO = 128         // NG21: V7's audio chain as planned, its meter read, never over the limit, stereo out
    };

    Play ng19(Play p, unsigned expect, int subtitle = 0, const char *sidecar = nullptr) {
        p.expect = expect;
        p.subtitle = subtitle;
        p.sidecar = sidecar;
        return p;
    }

    // NG22: an embedded text subtitle track (mpv's id) whose lines are the SAMI file's (bench::samiCues)
    Play ng22(Play p, int subtitle, double onAt = -1) {
        p = ng19(p, EXPECT_TEXT, subtitle);
        p.subtitleOnAt = onAt;
        return p;
    }

    // NG23: an NG22 subtitle step with a seek back from `at` to `to`. The seek interrupts the pictures: judged on its
    // function (the text before and after it), not on its pictures in time
    Play ng23(Play p, int subtitle, double at, double to) {
        p = ng22(p, subtitle);
        p.seekAt = at;
        p.seekTo = to;
        p.functionOnly = true;
        return p;
    }

    // NG26-FIX2: the target kept away from a source that needs nothing made (see Play::passThrough)
    Play passThrough(Play p) {
        p.passThrough = true;
        return p;
    }

    // NG26-FIX2: subtitles turned on at `onAt` (cold: the font read), then off and on at `times` (warm)
    Play subCycle(Play p, int subtitle, double onAt, const double *times, int count) {
        p = ng22(p, subtitle, onAt);
        p.cycle = times;
        p.cycleCount = count;
        return p;
    }

    // NG26-FIX2: subtitles turned on at `onAt`, another of the file's text tracks selected at `at`
    Play subSwitch(Play p, int subtitle, double onAt, double at, int to) {
        p = ng22(p, subtitle, onAt);
        p.switchAt = at;
        p.switchTo = to;
        return p;
    }

    // NG26-FIX2: play-sub-cycle's turns (ng22-sub-normal.mkv's lines start at 1, 4, 7, 10, 13, ... s and stay 2.5 s):
    // on at 3.8 (cold), off 5.8, on 8.0 (a line on screen), off 9.0, on 10.5, off 12.0, on 13.5; all four lines seen
    constexpr double SUB_CYCLE[] = {5.8, 8.0, 9.0, 10.5, 12.0, 13.5};

    // NG20: a colour step (player/colour_plan.h)
    Play ng20(Play p, colourplan::Kind kind, bool functionOnly = false) {
        p.expect = EXPECT_COLOUR;
        p.colour = (int) kind;
        p.functionOnly = functionOnly;
        return p;
    }

    // NG21: a sound step (player/audio_fx.h): the file's channels, V7's options, the loud scene (8 - 12 s) or not
    Play ng21(const char *file, int channels, bool dialogue, bool night, bool loud, int delayMs = 0) {
        Play p{file, enhance::Picture::Original, enhance::Smooth::Off, 13};   // the loud scene inside the 13 s
        p.expect = EXPECT_AUDIO;
        p.audioChannels = channels;
        p.dialogue = dialogue;
        p.night = night;
        p.loud = loud;
        p.audioDelay = delayMs;
        return p;
    }

    // NG21's files (tests/v7-ng21/make_media.sh): 20 s of film-1080p24.mkv's picture with a synthetic programme
    namespace ng21media {
        // i18n-exempt-begin: file names
        constexpr const char *AC3 = "ng21-ac3-51.mkv";
        constexpr const char *EAC3 = "ng21-eac3-51.mkv";
        constexpr const char *AAC51 = "ng21-aac-51.mp4";
        constexpr const char *DTS = "ng21-dts-51.mkv";
        constexpr const char *TRUEHD = "ng21-truehd-51.mkv";
        constexpr const char *FLAC71 = "ng21-flac-71.mkv";
        constexpr const char *OPUS = "ng21-opus-51.mkv";
        constexpr const char *MP2 = "ng21-mp2-stereo.ts";
        constexpr const char *STEREO = "ng21-dialogue-stereo.mkv";
        // i18n-exempt-end
    }

    // NG20's files (tests/v7-ng20/make_media.sh), in the Validation media folder with the others
    namespace ng20media {
        // i18n-exempt-begin: file names
        constexpr const char *HDR10 = "ng20-hdr10-1000nit-1080p24.mkv";    // HEVC 10-bit PQ, MaxCLL 1000, mastering 1000
        constexpr const char *HDR10_NOMETA = "ng20-hdr10-nometa-1080p24.mkv";   // the same without HDR metadata
        constexpr const char *HLG = "ng20-hlg-film-1080p24.mkv";           // film-1080p-hevc-10bit.mkv described as HLG
        constexpr const char *HLG_50 = "ng20-hlg-1080p50.mkv";             // HEVC 10-bit HLG, 50 pictures a second
        constexpr const char *P3 = "ng20-p3-film-1080p24.mkv";             // film-1080p24.mkv described as Display P3
        constexpr const char *RGB = "ng20-rgb-720p25.mkv";                 // H.264 RGB (High 4:4:4)
        // i18n-exempt-end
    }

    // NG22's files (tests/v7-ng22/make_media.sh): NG19's film with a Turkish SubRip track of the SAMI file's lines
    namespace ng22media {
        // i18n-exempt-begin: file names
        constexpr const char *ZERODUR = "ng22-sub-zerodur.mkv";   // BlockDuration 0: mpv 0.34.1 alone shows nothing
        constexpr const char *CP1254 = "ng22-sub-cp1254.mkv";     // Windows-1254 bytes: mpv alone breaks the letters
        constexpr const char *NORMAL = "ng22-sub-normal.mkv";     // UTF-8 with durations (turned on while playing)
        // i18n-exempt-end
    }

    // NG23's file (tests/v7-ng23/make_media.sh): ng22-sub-normal.mkv with its subtitle blocks not marked keyframe
    namespace ng23media {
        constexpr const char *NOKEY = "ng23-sub-nokey.mkv";   // i18n-exempt: a file name
    }

    // NG26-FIX2's file (tests/v7-ng26fix2/make_media.sh): the same lines as track 1 (SubRip) and track 2 (ASS whose
    // style asks for "Arial", which the console does not have: V7's subtitle font is used)
    namespace ng26fix2media {
        constexpr const char *TRACKS = "ng26fix2-sub-tracks.mkv";   // i18n-exempt: a file name
    }

    // NG19's files (tests/v7-ng19/make_media.sh), in the Validation media folder with the others
    namespace ng19media {
        // i18n-exempt-begin: file names
        constexpr const char *PGS = "ng19-film-pgs-1080p24.mkv";   // Sintel, PGS track 1
        constexpr const char *SUP = "ng19-film-pgs-1080p24.sup";
        constexpr const char *SAMI = "ng19-film-pgs-1080p24.smi";  // Windows-1254, lower-case tag after a blank line
        constexpr const char *DVB = "ng19-dvb-576i25.mkv";         // MPEG-2 576i, DVB track 1
        constexpr const char *IDX = "ng19-dvb-576i25.idx";         // VobSub with its .sub
        constexpr const char *I1080 = "ng19-1080i50.ts";
        constexpr const char *YUV444 = "ng19-444-720p25.mkv";
        constexpr const char *AV1 = "ng19-av1-360p.mkv";
        // i18n-exempt-end
    }

    // NG17-FIX3: a capture step (sources, made pictures and substitutes as handed to mpv, for a look on the PC)
    Play captured(Play p, double from, int frames, int width, int height) {
        p.captureFrom = from;
        p.captureFrames = frames;
        p.captureWidth = width;
        p.captureHeight = height;
        return p;
    }

    // NG20-FIX1: a colour capture step: `pairs` pictures from media time `from`, each only described and converted
    Play colourCaptured(Play p, double from, int pairs, int width, int height) {
        p = captured(p, from, pairs, width, height);
        p.colourCapture = true;
        p.functionOnly = true;   // the copies slow this step: never judged on its pictures in time
        return p;
    }

    // NG18: the broadcast rule of motion reconstruction on a stream that is not live (NG7-NG17's Picture Sports, gone
    // as a choice): the step keeps the motion work it was measured with
    Play broadcast(Play p) {
        p.broadcast = true;
        return p;
    }

    // NG17: the same playback with NG16's motion rules, for the before/after comparison
    Play ng16(Play p) {
        p.ng16Rules = true;
        return p;
    }

    // NG17-FIX1: the same playback with NG17's GPU scheduling (the processor took congested work), for before/after
    Play ng17Way(Play p) {
        p.ng17Scheduling = true;
        return p;
    }

    // NG17-FIX2: the same playback with NG17-FIX1's start (the first comparisons on the video's pictures) or with
    // NG17-FIX1's cut confirmation (lights kept as one scene), for before/after
    Play fix1Start(Play p) {
        p.noWarmUp = true;
        return p;
    }

    Play fix1Lights(Play p) {
        p.noLightGuard = true;
        return p;
    }

    // 4K candidate: the same playback with NG28FIX1R's frame dropping, for before/after
    Play ng28fix1rDrops(Play p) {
        p.ng28fix1rFrameDrop = true;
        return p;
    }

    struct Step {
        const char *id;                // also "ctest.<id>" in the languages
        bench::Outcome (*measure)(bench::Context &) = nullptr;
        unsigned depth = 0;            // decoder steps: 1 .. MAX_DEPTH = the extended mode at this depth, 99 = standard
        Play play{};
    };

#ifdef V7_UI_PREVIEW
    // the PC preview may shorten the test: V7_TEST_SCALE=0.2
    // i18n-exempt-begin: a variable's name
    double timeScale() { return getenv("V7_TEST_SCALE") ? std::max(0.05, atof(getenv("V7_TEST_SCALE"))) : 1; }
    // i18n-exempt-end
#else
    double timeScale() { return 1; }
#endif

    constexpr unsigned STANDARD = 99;
    constexpr char STANDARD_STEP[] = "standard";   // i18n-exempt: step ID
    // NG17-FIX3: four columns of 18 rows (72 places for the 70 steps; three columns of 19 put steps 58-70 past the
    // screen's right edge and the status lines under the hints). NG18: 78 steps (72 before), four columns of 20 closer
    // rows of the same total height (the status lines stay where they were). NG21: the column width follows the
    // number of steps (ConsoleTestScreen::column)

    const std::vector<Step> &steps() {
        using enhance::Picture;
        using enhance::Smooth;
        namespace m = bench::media;
        // i18n-exempt-begin: ids
        constexpr Smooth Off = Smooth::Off, Fps50 = Smooth::Fixed50, Fps60 = Smooth::Fixed60;
        // NG26-FIX2: NG15-NG26's "Screen" (Match Screen: the measured 59.94 Hz) is gone; it made the same pictures as
        // 60 FPS on the console, so every step that used it plays at Fps60 (step ids keep their "-screen")
        static const std::vector<Step> all = {
                {"system"},
                // the first video processing since V7 started (CE-34878-0 of NG4 and NG5 came at this point)
                {"play-start-screen", nullptr, 0, {m::FILM, Picture::Original, Fps60}},
                // NG15: what a viewer sees most: films (24 and 23.976 -> the screen) and TV (25 live, 29.97 -> 60 FPS)
                {"play-23976-screen", nullptr, 0, {m::FILM_23976, Picture::Original, Fps60, 27}},
                {"play-gpu-screen", nullptr, 0, {m::FILM, Picture::Original, Fps60, FILM_SECONDS}},
                {"play-gpu-live", nullptr, 0, {m::PITCH_1080, Picture::Original, Fps60, PLAY_SECONDS, false, 0, true}},
                // the same rendered scene natively at 59.94 (Off: every refresh a new picture) and at 29.97 made into
                // 60 FPS; then the made pictures against the real ones between them
                {"ref60-native", nullptr, 0, {m::REF_60, Picture::Original, Off, 10}},
                {"ref60-interp", nullptr, 0, {m::REF_30, Picture::Original, Fps60, 10}},
                {"ref60-quality", bench::reference60},
                // NG17: each file with NG16's motion rules, then with NG17's; then the made pictures against real ones
                {"ng17-water-before", nullptr, 0, ng16({m::NG17_WATER, Picture::Original, Fps60, 8})},
                {"ng17-water", nullptr, 0, {m::NG17_WATER, Picture::Original, Fps60, 8}},
                {"ng17-rain-before", nullptr, 0, ng16({m::NG17_RAIN, Picture::Original, Fps60, 8})},
                {"ng17-rain", nullptr, 0, {m::NG17_RAIN, Picture::Original, Fps60, 8}},
                {"ng17-neon-before", nullptr, 0, ng16({m::NG17_NEON, Picture::Original, Fps60, 10})},
                {"ng17-neon", nullptr, 0, {m::NG17_NEON, Picture::Original, Fps60, 10}},
                {"ng17-flashes-before", nullptr, 0, ng16({m::NG17_FLASHES, Picture::Original, Fps60, 18})},
                {"ng17-flashes", nullptr, 0, {m::NG17_FLASHES, Picture::Original, Fps60, 18}},
                {"ng17-quality", bench::ng17Quality},
                // NG17-FIX1: the demanding files natively (does the decoder alone keep up?), and with NG17's GPU
                // scheduling (before); ng17-water and ng17-neon above are the after
                {"fix1-water-native", nullptr, 0, {m::NG17_WATER, Picture::Original, Off, 8}},
                {"fix1-water-before", nullptr, 0, ng17Way({m::NG17_WATER, Picture::Original, Fps60, 8})},
                {"fix1-neon-native", nullptr, 0, {m::NG17_NEON, Picture::Original, Off, 10}},
                {"fix1-neon-before", nullptr, 0, ng17Way({m::NG17_NEON, Picture::Original, Fps60, 10})},
                // NG17-FIX2: the start as in NG17-FIX1 (ng17-water, ng17-neon, play-gpu-live are the after), and the
                // flashes with NG17-FIX1's cut confirmation (ng17-flashes is the after)
                {"fix2-water-before", nullptr, 0, fix1Start({m::NG17_WATER, Picture::Original, Fps60, 8})},
                {"fix2-neon-before", nullptr, 0, fix1Start({m::NG17_NEON, Picture::Original, Fps60, 10})},
                {"fix2-live-before", nullptr, 0, fix1Start({m::PITCH_1080, Picture::Original, Fps60, PLAY_SECONDS, false, 0, true})},
                {"fix2-flashes-before", nullptr, 0, fix1Lights({m::NG17_FLASHES, Picture::Original, Fps60, 18})},
                {"play-50fps", nullptr, 0, {m::PITCH_50, Picture::Original, Off}},
                {"play-av-hole", nullptr, 0, {m::AV_HOLE, Picture::Original, Fps60, 22, false, 0, false, false, 0, true}},
                {"play-hls-fmp4", nullptr, 0, {m::HLS, Picture::Original, Off, 10, true, 8}},
                {"audio", nullptr, 0, {m::PCM_51, Picture::Original, Off, 10, true, 0, false, false, 6}},
                // NG18 Picture Restoration (judged on speed and on every source picture being restored; what the
                // pictures look like: gpu-restore and capture-restore): the low-bitrate dark film Off and On, the
                // clean film, live sports with 60 FPS (NG18: Match screen), and restoration with 60 FPS smoothing
                {"play-dark-off", nullptr, 0, {m::NG18_DARK, Picture::Original, Off, 8}},
                {"play-restore-dark", nullptr, 0, {m::NG18_DARK, Picture::Restoration, Off, 8}},
                {"play-restore-film", nullptr, 0, {m::FILM, Picture::Restoration, Off}},
                {"play-restore-live", nullptr, 0, {m::PITCH_1080, Picture::Restoration, Fps60, PLAY_SECONDS, false, 0, true}},
                {"play-restore-60", nullptr, 0, {m::NG18_DARK, Picture::Restoration, Fps60, 8}},
                // NG18-FIX1: restoration at its strongest with 60 FPS smoothing held for half a minute on demanding
                // real footage, and clean real footage (nothing to restore: no work for the graphics processor) with
                // 60 FPS, as ng17-water without restoration
                {"play-restore-60-water", nullptr, 0, {m::NG18FIX1_WATER, Picture::Restoration, Fps60, 28}},
                {"play-restore-clean-60", nullptr, 0, {m::NG17_WATER, Picture::Restoration, Fps60, 8}},
                // NG26-FIX2: the 50 FPS target on the console's 59.94 Hz output (each picture held one or two
                // refreshes: its cadence, judged by its timestamps): films, PAL TV and live, NTSC rates; the sources
                // already at a target's rate (or above it) and interlaced broadcasts get nothing made (pass-through);
                // restoration, wide-gamut colour and subtitles with it
                {"play-50-23976", nullptr, 0, {m::FILM_23976, Picture::Original, Fps50, 27}},
                {"play-50-24", nullptr, 0, {m::FILM, Picture::Original, Fps50}},
                {"play-50-25", nullptr, 0, {m::PITCH_1080, Picture::Original, Fps50}},
                {"play-50-live", nullptr, 0, {m::PITCH_1080, Picture::Original, Fps50, PLAY_SECONDS, false, 0, true}},
                {"play-50-2997", nullptr, 0, {m::MOTION_2997, Picture::Original, Fps50}},
                {"play-50-30", nullptr, 0, {m::MOTION_720_30, Picture::Original, Fps50}},
                {"play-50-native", nullptr, 0, passThrough({m::PITCH_50, Picture::Original, Fps50})},
                {"play-60-native-50", nullptr, 0, passThrough({m::PITCH_50, Picture::Original, Fps60})},
                {"play-60-native", nullptr, 0, passThrough({m::REF_60, Picture::Original, Fps60, 10})},
                {"play-50-1080i", nullptr, 0, passThrough(ng19({ng19media::I1080, Picture::Original, Fps50}, EXPECT_FIELDS))},
                {"play-60-1080i", nullptr, 0, passThrough(ng19({ng19media::I1080, Picture::Original, Fps60}, EXPECT_FIELDS))},
                {"play-50-restore", nullptr, 0, {m::NG18_DARK, Picture::Restoration, Fps50, 8}},
                {"play-50-restore-live", nullptr, 0, {m::PITCH_1080, Picture::Restoration, Fps50, PLAY_SECONDS, false, 0, true}},
                {"play-colour-p3-50", nullptr, 0, ng20({ng20media::P3, Picture::Original, Fps50, 15}, colourplan::Kind::Mapped)},
                {"play-sub-standby-50", nullptr, 0, ng22({ng22media::NORMAL, Picture::Original, Fps50}, 1, 7.5)},
                // the rain over Xiph's real pan at 50 FPS: every made picture at phase 0.5, whose real picture the
                // 50 fps file has (tests/v7-ng17fix3: the same check as capture-rain's)
                {"capture-rain-50", nullptr, 0, captured({m::NG17_RAIN, Picture::Original, Fps50, 8}, 4.0, 8, 1280, 720)},
                // NG26-FIX2 subtitles: turned on (the font read: NG26-FIX1's 57 ms open on the drawing thread), off and
                // on again three times; switched from SubRip to an ASS track asking for a font the console lacks; a
                // seek back with restoration and 60 FPS
                {"play-sub-cycle", nullptr, 0, subCycle({ng22media::NORMAL, Picture::Original, Fps60}, 1, 3.8, SUB_CYCLE,
                                                        (int) (sizeof(SUB_CYCLE) / sizeof(SUB_CYCLE[0])))},
                {"play-sub-switch", nullptr, 0, subSwitch({ng26fix2media::TRACKS, Picture::Original, Fps60}, 1, 3.0, 11.0, 2)},
                {"play-sub-seek-60", nullptr, 0, ng23({ng22media::NORMAL, Picture::Restoration, Fps60, 18}, 1, 12.2, 9.0)},
                // Full only from here
                {"motion", bench::motionSpeed},
                {"motion-quality", bench::motionQuality},   // NG8: the film, the same pixels as on the PC
                {"gpu-restore", bench::gpuRestore},   // NG18: the GPU's restored pictures against the processor's
                {"software", bench::softwareSpeed},
                {"standard", bench::standardPictures, STANDARD},
                {"depth-1", bench::extendedPictures, 1},
                {"depth-2", bench::extendedPictures, 2},
                {"depth-3", bench::extendedPictures, 3},
                {"depth-4", bench::extendedPictures, 4},
                // the GPU's pictures and vectors against the processor's (playback checks its first pictures itself)
                {"gpu-draw", bench::gpuDrawing},
                {"gpu-motion", bench::gpuMotion},
                {"play-film", nullptr, 0, {m::FILM, Picture::Original, Off}},
                {"play-film-all", nullptr, 0, {m::FILM, Picture::Restoration, Fps60, FILM_SECONDS}},
                {"play-2997-60", nullptr, 0, {m::MOTION_2997, Picture::Original, Fps60}},
                {"play-pitch-720", nullptr, 0, {m::PITCH_720, Picture::Original, Fps60}},
                {"play-pitch-1080", nullptr, 0, {m::PITCH_1080, Picture::Original, Fps60}},
                {"play-pitch-1080-60", nullptr, 0, broadcast({m::PITCH_30, Picture::Original, Fps60})},
                {"play-gpu-upscale", nullptr, 0, {m::MOTION_720_30, Picture::Original, Fps60, PLAY_SECONDS, false, 0, false, true}},
                {"play-50fps-software", nullptr, 0, {m::PITCH_50, Picture::Original, Off, PLAY_SECONDS, true}},
                {"play-50fps-clean", nullptr, 0, {m::PITCH_50, Picture::Restoration, Off}},
                {"play-5refs", nullptr, 0, {m::REFS_5, Picture::Original, Off}},
                {"play-5refs-screen", nullptr, 0, {m::REFS_5, Picture::Original, Fps60}},
                {"play-40mbps", nullptr, 0, {m::MBPS_40, Picture::Original, Off}},
                // can they be shown? (the player has only a few ready-made shaders; decoding speed is "software")
                {"play-hevc", nullptr, 0, {m::HEVC_8, Picture::Original, Off, 10, true}},   // 12 s files
                {"play-hevc10", nullptr, 0, {m::HEVC_10, Picture::Original, Off, 10, true}},
                {"play-vp9", nullptr, 0, {m::VP9, Picture::Original, Off, 10, true}},
                {"play-high10", nullptr, 0, {m::HIGH10, Picture::Original, Off, 10, true}},
                {"play-live-hls", nullptr, 0, {m::HLS, Picture::Original, Fps60, PLAY_SECONDS, true, 0, true}},
                // the fallbacks: smoothing after a GPU crash guard (the processor alone, up to 720p) and software
                // decoding (a format or a decoder fault)
                {"play-live-720", nullptr, 0, {m::PITCH_720, Picture::Original, Fps60, PLAY_SECONDS, false, 0, true, false, 0, false, true}},
                {"play-gpu-software", nullptr, 0, {m::FILM, Picture::Original, Fps60, FILM_SECONDS, true}},
                {"play-gpu-all", nullptr, 0, {m::FILM, Picture::Restoration, Fps60, FILM_SECONDS}},
                // NG17-FIX3: engineering frame capture, after every judged step (its copies slow this step only):
                // 29.97 -> 60 FPS, whose made pictures sit exactly between sources, so motion-1080p5994.mkv has the real
                // picture of each; and rain over Xiph's real pan (the 50 fps file has the real picture at phase 0.5)
                {"capture-ref60", nullptr, 0, captured({m::REF_30, Picture::Original, Fps60, 8}, 4.0, 6, 1920, 1080)},
                {"capture-rain", nullptr, 0, captured({m::NG17_RAIN, Picture::Original, Fps60, 8}, 4.0, 8, 1280, 720)},
                // NG18: restored source pictures as shown (with their strength), checked on the PC against the
                // processor's twin of the same program on the same decoded pictures (tests/v7-ng18/check_capture.sh)
                {"capture-restore", nullptr, 0, captured({m::NG18_DARK, Picture::Restoration, Off, 8}, 4.0, 8, 1920, 1080)},
                // NG18-FIX1: the same pictures without restoration, as decoded and shown: the "before" of capture-restore
                {"capture-dark-off", nullptr, 0, captured({m::NG18_DARK, Picture::Original, Off, 8}, 4.0, 8, 1920, 1080)},
                // NG18-FIX2: the muzzle flashes (gunfire in the church: 13.6-13.9 s, a flash every second picture)
                // with motion smoothing, without and with restoration (the same window: the same sources and made
                // pictures, each with its phase and its source's restoration), and the flickering coloured lights
                // NG18-FIX5: each capture also brings the two sources of every made picture (pair-source), so more
                // pictures in the same windows
                {"capture-flashes", nullptr, 0, captured({m::NG17_FLASHES, Picture::Original, Fps60, 18}, 13.6, 24, 1280, 534)},
                {"capture-flashes-restore", nullptr, 0,
                 captured({m::NG17_FLASHES, Picture::Restoration, Fps60, 18}, 13.6, 24, 1280, 534)},
                {"capture-neon", nullptr, 0, captured({m::NG17_NEON, Picture::Original, Fps60, 10}, 4.0, 14, 1920, 1080)},
                // NG18-FIX5: the sustained gunfire (14.2-15.3 s: a flash nearly every picture, the deformation still
                // seen on 00.83) and the synthetic football pitch with the live rules (effort.broadcast: the far-vector
                // rule of pitch markings and the small-object rule of the ball, a white dot about 8 pixels across)
                {"capture-gunfire", nullptr, 0, captured({m::NG17_FLASHES, Picture::Original, Fps60, 18}, 14.2, 24, 1280, 534)},
                {"capture-pitch", nullptr, 0,
                 captured(broadcast({m::PITCH_1080, Picture::Original, Fps60, 8}), 4.0, 12, 1920, 1080)},
                // NG19: subtitles (picture ones drawn as layers by the console's mpv: Blu-ray embedded with motion
                // smoothing and as a .sup file, DVB, VobSub; SAMI text in Windows-1254), interlaced video, the
                // renderer's fallback for 4:4:4 and AV1's clear refusal
                {"play-sub-pgs", nullptr, 0, ng19({ng19media::PGS, Picture::Original, Fps60}, EXPECT_LAYERS, 1)},
                {"play-sub-sup", nullptr, 0,
                 ng19({ng19media::PGS, Picture::Original, Off}, EXPECT_LAYERS, 0, ng19media::SUP)},
                {"play-sub-sami", nullptr, 0,
                 ng19({ng19media::PGS, Picture::Original, Off}, EXPECT_TEXT, 0, ng19media::SAMI)},
                {"play-sub-dvb", nullptr, 0,
                 ng19({ng19media::DVB, Picture::Original, Off}, EXPECT_LAYERS | EXPECT_FIELDS, 1)},
                {"play-sub-vobsub", nullptr, 0,
                 ng19({ng19media::DVB, Picture::Original, Off}, EXPECT_LAYERS | EXPECT_FIELDS, 0, ng19media::IDX)},
                // NG22: the console's films whose subtitles never appeared (John Wick 1 and 3), as their tracks can be
                // carried, and subtitles turned on while a film plays (shown at once: no stall)
                {"play-sub-zerodur", nullptr, 0, ng22({ng22media::ZERODUR, Picture::Original, Off}, 1)},
                {"play-sub-cp1254", nullptr, 0, ng22({ng22media::CP1254, Picture::Original, Off}, 1)},
                {"play-sub-standby", nullptr, 0, ng22({ng22media::NORMAL, Picture::Original, Fps60}, 1, 7.5)},
                // NG23: subtitle packets the file does not mark keyframe (as the console's John Wick 3 can carry
                // them) and a seek back over lines read already: mpv 0.34.1 alone shows none after it
                {"play-sub-nokey", nullptr, 0, ng23({ng23media::NOKEY, Picture::Original, Off, 18}, 1, 12.2, 9.0)},
                {"play-1080i", nullptr, 0, ng19({ng19media::I1080, Picture::Original, Off}, EXPECT_FIELDS)},
                {"play-444", nullptr, 0, ng19({ng19media::YUV444, Picture::Original, Off, 15}, EXPECT_DRAWN)},
                {"play-av1", nullptr, 0, ng19({ng19media::AV1, Picture::Original, Off, 8}, EXPECT_UNSUPPORTED)},
                // NG20: colours the console's renderer did not draw before (mpv's error blue): HDR10 with metadata
                // (most HDR10), HLG, wide-gamut SDR with smoothing, RGB; HDR10 without metadata stays as it was.
                // NG20-FIX1: HDR10 with metadata, HLG (also at 50 pictures a second) and P3 mapped as mpv would draw
                // them, on the graphics processor (player/colour/); HLG 50 stays judged on its function (HEVC 10-bit
                // 1080p50 is at the edge of the console's software decoding: 55 a second in NG20's hevc10 step)
                {"play-colour-hdr10", nullptr, 0, ng20({ng20media::HDR10, Picture::Original, Off, 10}, colourplan::Kind::Mapped)},
                {"play-colour-hdr10-nometa", nullptr, 0,
                 ng20({ng20media::HDR10_NOMETA, Picture::Original, Off, 10}, colourplan::Kind::Native)},
                {"play-colour-hlg", nullptr, 0, ng20({ng20media::HLG, Picture::Original, Off, 10}, colourplan::Kind::Mapped)},
                {"play-colour-hlg-50", nullptr, 0,
                 ng20({ng20media::HLG_50, Picture::Original, Off, 10}, colourplan::Kind::Mapped, true)},
                // NG20-FIX2: P3 played plainly (no smoothing): its first picture reaches the renderer at once, before
                // the plan's filters (with smoothing the video processing holds it); NG20-FIX1's capture-colour-p3
                // judged that unconverted picture's missing shader as the plan's and fell back to approximate colours
                {"play-colour-p3", nullptr, 0, ng20({ng20media::P3, Picture::Original, Off, 10}, colourplan::Kind::Mapped)},
                {"play-colour-p3-screen", nullptr, 0,
                 ng20({ng20media::P3, Picture::Original, Fps60, 15}, colourplan::Kind::Mapped)},
                {"play-colour-rgb", nullptr, 0, ng20({ng20media::RGB, Picture::Original, Off, 8}, colourplan::Kind::Convert)},
                // NG20-FIX1: the colour conversion's pictures for a look on the PC (each as NG20 showed it and
                // converted; the PC compares them with mpv's own mapping of the same file: tests/v7-ng20fix1)
                {"capture-colour-hlg", nullptr, 0,
                 colourCaptured(ng20({ng20media::HLG, Picture::Original, Off, 8}, colourplan::Kind::Mapped), 4.0, 3, 1920, 1080)},
                {"capture-colour-hdr10", nullptr, 0,
                 colourCaptured(ng20({ng20media::HDR10, Picture::Original, Off, 8}, colourplan::Kind::Mapped), 4.0, 3, 1920, 1080)},
                {"capture-colour-p3", nullptr, 0,
                 colourCaptured(ng20({ng20media::P3, Picture::Original, Off, 8}, colourplan::Kind::Mapped), 4.0, 3, 1920, 1080)},
                // NG21: the sound formats of films, series and broadcasts mixed down to the console's stereo without
                // clipping, and V7's options on them (dialogue enhancement, night mode, audio delay)
                {"audio-ac3", nullptr, 0, ng21(ng21media::AC3, 6, false, false, true)},
                {"audio-eac3-dialogue", nullptr, 0, ng21(ng21media::EAC3, 6, true, false, true)},
                {"audio-aac-night", nullptr, 0, ng21(ng21media::AAC51, 6, false, true, false)},
                {"audio-dts", nullptr, 0, ng21(ng21media::DTS, 6, false, false, true)},
                {"audio-truehd", nullptr, 0, ng21(ng21media::TRUEHD, 6, false, false, true)},
                {"audio-flac-71-both", nullptr, 0, ng21(ng21media::FLAC71, 8, true, true, false)},
                {"audio-opus", nullptr, 0, ng21(ng21media::OPUS, 6, false, false, true)},
                {"audio-mp2-broadcast", nullptr, 0, ng21(ng21media::MP2, 2, false, false, false)},
                {"audio-stereo-delay", nullptr, 0, ng21(ng21media::STEREO, 2, true, false, false, 100)},
                // 4K candidate (docs/ng28fix1r-4k/): the software decoder's speed on 4K, then 4K films as a viewer plays
                // them (halved to 1080p on the graphics processor): without processing (the primary aim: the film's
                // own rate), each also as NG28FIX1R played it (before: mpv's default frame dropping), DCI width (not
                // halved), HLG 50 (beyond the decoder: how it degrades), and with Picture Restoration and with 60 FPS
                {"software-4k", bench::software4k},
                {"play-4k-1600p", nullptr, 0, {m::K4_1600P, Picture::Original, Off, 40}},
                {"play-4k-1600p-before", nullptr, 0, ng28fix1rDrops({m::K4_1600P, Picture::Original, Off, 40})},
                {"play-4k-2160p24", nullptr, 0, {m::K4_2160P24, Picture::Original, Off, 30}},
                {"play-4k-2160p24-before", nullptr, 0, ng28fix1rDrops({m::K4_2160P24, Picture::Original, Off, 30})},
                {"play-4k-dci", nullptr, 0, {m::K4_DCI, Picture::Original, Off, 15}},
                {"play-4k-hlg-50", nullptr, 0, {m::K4_HLG_50, Picture::Original, Off, 15}},
                {"play-4k-1600p-restore", nullptr, 0, {m::K4_1600P, Picture::Restoration, Off, 40}},
                {"play-4k-1600p-60", nullptr, 0, {m::K4_1600P, Picture::Original, Fps60, 40}},
                // Endurance (R1 only): ten playbacks in a row, opened and closed as a viewer switching channels and
                // films would; the free memory of the first and the last is compared.
                {"endure-01", nullptr, 0, {m::FILM, Picture::Original, Fps60, FILM_SECONDS}},
                {"endure-02", nullptr, 0, {m::PITCH_1080, Picture::Restoration, Fps60, PLAY_SECONDS, false, 0, true}},
                {"endure-03", nullptr, 0, {m::FILM_23976, Picture::Restoration, Fps60, 27}},
                {"endure-04", nullptr, 0, {m::PITCH_720, Picture::Original, Fps60, PLAY_SECONDS, false, 0, true}},
                {"endure-05", nullptr, 0, {m::PITCH_50, Picture::Original, Off}},
                {"endure-06", nullptr, 0, {m::FILM, Picture::Restoration, Fps60, FILM_SECONDS}},
                {"endure-07", nullptr, 0, {m::MOTION_2997, Picture::Original, Fps60}},
                {"endure-08", nullptr, 0, {m::AV_HOLE, Picture::Original, Fps60, 22, false, 0, false, false, 0, true}},
                {"endure-09", nullptr, 0, {m::REF_30, Picture::Original, Fps60, 10}},
                {"endure-10", nullptr, 0, {m::PITCH_1080, Picture::Restoration, Fps60, PLAY_SECONDS, false, 0, true}},
                {"endure-11", nullptr, 0, {m::FILM, Picture::Original, Fps50, FILM_SECONDS}},   // NG26-FIX2: 50 FPS
        };
        // i18n-exempt-end
        return all;
    }

    std::vector<std::string> ids() {
        std::vector<std::string> out;
        for (const Step &s: steps()) {
            out.emplace_back(s.id);
        }
        return out;
    }

    bool endurance(const std::string &id) { return id.compare(0, 7, "endure-") == 0; }   // i18n-exempt: step IDs

    // NG26-FIX2: a historical comparison replays a behaviour the product no longer has (ng16(), ng17Way(), fix1Start(),
    // fix1Lights() above): its verdict describes that older engine, never the product
    bool historical(const Play &p) {
        return p.ng16Rules || p.ng17Scheduling || p.noWarmUp || p.noLightGuard || p.ng28fix1rFrameDrop;
    }

    const Step *stepNamed(const std::string &id) {
        for (const Step &s: steps()) {
            if (id == s.id) return &s;
        }
        return nullptr;
    }

    bool historical(const std::string &id) {
        const Step *s = stepNamed(id);
        return s != nullptr && historical(s->play);
    }

    // what a historical step replays, and the current step it is compared with (the same file and settings)
    const char *replays(const Play &p) {
        // i18n-exempt-begin: names in the report
        if (p.ng16Rules) return "NG16's motion rules (before NG17)";
        if (p.ng17Scheduling) return "NG17's GPU scheduling (before NG17-FIX1)";
        if (p.noWarmUp) return "NG17-FIX1's start without the GPU warm-up (before NG17-FIX2)";
        if (p.noLightGuard) return "NG17-FIX1's cut confirmation for lights (before NG17-FIX2)";
        if (p.ng28fix1rFrameDrop) return "NG28FIX1R's frame dropping for 4K (before the 4K candidate)";
        return "";
        // i18n-exempt-end
    }

    std::string comparedWith(const std::string &id) {
        const Step *h = stepNamed(id);
        if (h == nullptr || !historical(h->play)) return "";
        for (const Step &s: steps()) {
            const Play &p = s.play;
            if (!historical(p) && s.measure == nullptr && p.file != nullptr && strcmp(p.file, h->play.file) == 0
                && p.picture == h->play.picture && p.smooth == h->play.smooth && p.live == h->play.live
                && p.captureFrames == 0 && p.seconds == h->play.seconds) {
                return s.id;
            }
        }
        return "";
    }

    enum class Mode { Quick, Full, Endurance, Historical, FourK };

    // NG17-FIX3: how a run of the screen begins (always inside the journal's session)
    enum class Start { New, Resume, Retry };

    // the steps of a mode, in the table's order (one journal for all: a step done in one mode is done in all)
    std::vector<std::string> stepsOf(Mode mode) {
        // i18n-exempt-begin: diagnostic stage IDs
        // NG17-FIX2: the start of the demanding files and live, and the flashes; films, NG17's pictures.
        // NG17-FIX4: the before steps of every earlier phase run in Full only (NG17-FIX2's failed as designed on the
        // console twice, FIX2 and FIX3); the 29.97 -> 60 FPS capture brings the console's own made pictures, each
        // with its real picture, for a look on the PC
        static const std::vector<std::string> quick = {
                "system", "play-start-screen", "play-23976-screen", "play-gpu-screen", "play-gpu-live", "ref60-native",
                "ref60-interp", "ref60-quality", "ng17-water", "ng17-rain", "ng17-neon", "ng17-flashes",
                "ng17-quality", "play-50fps", "play-av-hole", "play-hls-fmp4", "audio", "capture-ref60",
            // NG18 Picture Restoration
            "gpu-restore", "play-dark-off", "play-restore-dark", "play-restore-film", "play-restore-live",
            "play-restore-60", "capture-restore",
            // NG18-FIX1
            "play-restore-60-water", "play-restore-clean-60", "capture-dark-off",
            // NG18-FIX2
            "capture-flashes", "capture-flashes-restore", "capture-neon",
            // NG18-FIX5
            "capture-gunfire", "capture-pitch",
            // NG19
            "play-sub-pgs", "play-sub-sup", "play-sub-sami", "play-sub-dvb", "play-sub-vobsub", "play-1080i",
            "play-sub-zerodur", "play-sub-cp1254", "play-sub-standby",   // NG22
            "play-sub-nokey",   // NG23
            "play-444", "play-av1",
            // NG19-FIX1: the decoder (about 6 minutes). Quick had none of these, and the extended mode's fall to
            // depth 1 (NG19's depth record, memory beside the GPU side) went unseen from NG11 to NG19's Full run
            "software", "standard", "depth-1", "depth-2", "depth-3", "depth-4", "play-5refs", "play-40mbps",
            // NG20: colour (and mpv's messages: every step counts them)
            "play-colour-hdr10", "play-colour-hdr10-nometa", "play-colour-hlg", "play-colour-hlg-50",
            "play-colour-p3", "play-colour-p3-screen", "play-colour-rgb",   // NG20-FIX2: play-colour-p3
            // NG20-FIX1: the colour conversion's pictures
            "capture-colour-hlg", "capture-colour-hdr10", "capture-colour-p3",
            // NG26-FIX2: the 50 FPS target and the subtitles turned on, off, switched (about 3.5 minutes)
            "play-50-23976", "play-50-24", "play-50-25", "play-50-live", "play-50-native", "play-50-restore",
            "play-sub-cycle", "play-sub-switch",
            // NG21: sound (about 2.5 minutes)
            "audio-ac3", "audio-eac3-dialogue", "audio-aac-night", "audio-dts", "audio-truehd", "audio-flac-71-both",
            "audio-opus", "audio-mp2-broadcast", "audio-stereo-delay"};
        // 4K candidate: the short console test of 4K (about 10 minutes): the decoder's speed (1080p as in NG28FIX1R's
        // reports, and 4K), the 4K films with their before, and 1080p playback as before (software HEVC, the GPU)
        static const std::vector<std::string> fourK = {
                "software", "software-4k", "play-4k-1600p", "play-4k-1600p-before", "play-4k-2160p24",
                "play-4k-2160p24-before", "play-4k-dci", "play-4k-hlg-50", "play-4k-1600p-restore", "play-4k-1600p-60",
                "play-film", "play-hevc10", "play-restore-film", "play-gpu-live"};
        // i18n-exempt-end
        std::vector<std::string> out;
        std::vector<std::string> references;   // NG26-FIX2: Historical: the current steps the comparisons are against
        if (mode == Mode::Historical) {
            for (const Step &s: steps()) {
                const std::string with = historical(s.play) ? comparedWith(s.id) : "";
                if (!with.empty()) references.push_back(with);
            }
        }
        for (const Step &s: steps()) {
            bool in;
            if (mode == Mode::Quick) in = std::find(quick.begin(), quick.end(), s.id) != quick.end() && !historical(s.play);
            else if (mode == Mode::FourK) in = std::find(fourK.begin(), fourK.end(), s.id) != fourK.end();
            else if (mode == Mode::Historical) in = historical(s.play)
                                                    || std::find(references.begin(), references.end(), s.id) != references.end();
            else in = endurance(s.id) == (mode == Mode::Endurance) && !historical(s.play);   // NG26-FIX2: Full: the product
            if (in) out.emplace_back(s.id);
        }
        return out;
    }

    // NG26-FIX2: the steps of a scope that tell about the current product, and the historical comparisons in it
    std::vector<std::string> currentOf(Mode mode) {
        std::vector<std::string> out;
        for (const std::string &id: stepsOf(mode)) {
            if (!historical(id)) out.push_back(id);
        }
        return out;
    }

    std::vector<std::string> historicalOf(Mode mode) {
        std::vector<std::string> out;
        for (const std::string &id: stepsOf(mode)) {
            if (historical(id)) out.push_back(id);
        }
        return out;
    }

    // what a step tells about (the report groups them so)
    // the report's groups, in order. NG19-FIX1: every name category() returns. NG18 added "picture-restoration" and
    // NG19 "subtitles" to category() but not to the report's list: 13 steps were missing from SUMMARY.txt and
    // results.json (results.txt had them). The report now also writes any step of an unlisted group under "other".
    // i18n-exempt-begin: category names of the report
    const char *const CATEGORIES[] = {"stability", "motion-quality", "motion-performance", "picture-quality",
                                      "picture-restoration", "hardware-efficiency", "live", "codecs", "subtitles",
                                      "colour", "audio", "endurance", "capture"};
    // i18n-exempt-end

    const char *category(const std::string &id) {
        // i18n-exempt-begin: category names of the report, step IDs
        auto starts = [&id](const char *p) { return id.compare(0, strlen(p), p) == 0; };
        if (endurance(id)) return "endurance";
        if (starts("capture-")) return "capture";
        // the GPU's pictures and vectors are compared with the processor's
        if (id == "gpu-draw" || id == "gpu-motion" || id == "motion-quality" || id == "ref60-quality"
            || id == "ng17-quality") return "motion-quality";
        if (id == "system" || starts("play-start-") || id == "play-av-hole") return "stability";
        if (starts("play-sub-")) return "subtitles";   // NG19
        if (starts("play-colour-")) return "colour";   // NG20
        if (starts("audio-")) return "audio";          // NG21 (the older "audio" step stays in "codecs")
        if (starts("play-live-") || id == "play-hls-fmp4" || id == "play-gpu-live" || id == "fix2-live-before") return "live";
        if (id == "play-film-all" || id == "play-50fps-clean" || id == "play-gpu-upscale") return "picture-quality";
        // NG18 Picture Restoration
        if (id == "gpu-restore" || id == "play-dark-off" || starts("play-restore-")) return "picture-restoration";
        if (id == "motion" || id == "software" || id == "play-gpu-software") return "hardware-efficiency";
        if (id == "software-4k" || starts("play-4k-")) return "codecs";   // 4K candidate
        if (id == "standard" || starts("depth-") || starts("play-50fps") || id == "play-5refs" || id == "play-40mbps"
            || starts("play-hevc") || id == "play-vp9" || id == "play-high10" || id == "audio"
            || id == "play-1080i" || id == "play-444" || id == "play-av1") return "codecs";
        return "motion-performance";
        // i18n-exempt-end
    }

    // NG17-FIX3: what a step's verdict rests on. A playback step is judged on the pictures that reached the screen in
    // time (performance), never on what they look like: its "passed" says nothing of picture quality.
    const char *judgedOn(const std::string &id, bool measured) {
        // i18n-exempt-begin: names in the report
        auto starts = [&id](const char *p) { return id.compare(0, strlen(p), p) == 0; };
        if (starts("capture-")) return "nothing (frames for a look on the PC)";
        if (id == "system") return "function";
        if (id == "motion-quality" || id == "ref60-quality" || id == "ng17-quality")
            return "picture: pixels against real in-between pictures, and the PC's hash";
        if (id == "gpu-restore")   // NG18
            return "function: whole restored pictures the same as the processor's twin (and their GPU cost)";
        if (id == "gpu-draw" || id == "gpu-motion" || id == "standard" || starts("depth-"))
            return "function: the same pixels as the processor or software decoder";
        if (starts("play-restore-"))
            return "performance: pictures in time, every source picture restored (not picture quality)";
        // NG19
        if (starts("play-sub-"))
            return "function and performance: subtitles drawn (picture layers, or text on screen), pictures in time";
        if (id == "play-1080i") return "function and performance: deinterlaced, pictures in time";
        if (const Step *s = stepNamed(id)) {   // NG26-FIX2
            if (s->play.passThrough)
                return "function and performance: nothing made for a source at or above the target, its own rate in time";
        }
        if (id == "play-444") return "function and performance: drawn (natively or converted), pictures in time";
        if (id == "play-av1") return "function: refused at once with a clear message";
        if (id == "play-colour-hlg-50")   // NG20
            return "function: drawn with its planned colours, no error blue, mpv's messages (pictures in time reported)";
        if (starts("play-colour-"))
            return "function and performance: drawn with its planned colours, no error blue, mpv's messages, pictures in time";
        if (starts("audio-"))   // NG21
            return "function and performance: V7's audio chain as planned and running (its meter), never over the "
                   "limit, stereo out, A/V in sync, pictures in time";
        if (!measured) {
            if (endurance(id)) return "stability: no crash, memory, timing";
            if (id == "play-av-hole") return "stability: A/V recovery";
            return "performance: pictures in time (not picture quality)";
        }
        return "performance: speed";
        // i18n-exempt-end
    }

    // one measuring step on its own thread; the screen goes on drawing (and serves the decoder's native calls)
    struct Worker {
        const Step *step = nullptr;
        bench::Context context;
        std::atomic<bool> cancel{false}, done{false};
        std::mutex mutex;
        std::vector<std::string> lines;   // not shown yet
        bench::Outcome outcome;
        pthread_t thread{};
        bool running = false;

        bool start(const Step *s, const std::string &dir) {
            step = s;
            cancel = false;
            done = false;
            context.dir = dir;
            context.scale = timeScale();
            context.cancel = &cancel;
            context.line = [this](const std::string &l) {
                std::lock_guard<std::mutex> g(mutex);
                lines.push_back(l);
            };
            pthread_attr_t attr;
            if (pthread_attr_init(&attr) != 0) {
                return false;
            }
            pthread_attr_setstacksize(&attr, WORKER_STACK);
            running = pthread_create(&thread, &attr, [](void *self) -> void * {
                auto &w = *static_cast<Worker *>(self);
                w.outcome = w.step->measure(w.context);
                w.done = true;
                return nullptr;
            }, this) == 0;
            pthread_attr_destroy(&attr);
            return running;
        }

        // The worker may wait for the main thread (the decoder is created and closed on it): serve it until it ends.
        void join() {
            if (!running) {
                return;
            }
#ifdef PS4IPTV_HWDEC_VALIDATED
            const double limit = clockx::monotonic() + JOIN_TIMEOUT;
#endif
            while (!done) {
#ifdef PS4IPTV_HWDEC_VALIDATED
                if (clockx::monotonic() >= limit) {
                    v7hw::fatal("console benchmark worker did not stop; retained resources until process exit");   // i18n-exempt: log text
                }
                v7hw::pump();
#endif
                SDL_Delay(2);
            }
            pthread_join(thread, nullptr);
            running = false;
        }
    };

    class ConsoleTestScreen : public Screen {
    public:
        explicit ConsoleTestScreen(App &a)
                : Screen(a), journal(fs::join(APP_DATA_DIR, JOURNAL), BUILD_CHECKPOINT_ID, ids()) {
            ui::background(this);
            screens::header(this, tr("ctest.title"), tr("ctest.sub"), screens::Section::Settings);
            for (size_t i = 0; i < steps().size(); i++) {
                auto *l = ui::label(this, "", ROW_TEXT, theme::SAFE_X + (float) (i / ROWS) * column(),
                                    TOP + (float) (i % ROWS) * ROW);
                l->setMaxWidth(column() - 24);
                l->setMaxLines(1);
                rows.push_back(l);
            }
            status = ui::label(this, "", theme::BODY, theme::SAFE_X, TOP + (float) ROWS * ROW + 16,
                               ui::Weight::SemiBold);
            status->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X);
            status->setMaxLines(2);
            // NG26-FIX2: the current product's progress and verdict (historical comparisons apart), and whether this
            // start of V7 can still test the cold start (play-start-screen: the first video processing since V7 started)
            verdictLine = ui::label(this, "", theme::LABEL, theme::SAFE_X, TOP + (float) ROWS * ROW + 86,
                                    ui::Weight::SemiBold);
            verdictLine->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X);
            verdictLine->setMaxLines(1);
            sessionLine = ui::label(this, "", theme::LABEL, theme::SAFE_X, TOP + (float) ROWS * ROW + 116);
            sessionLine->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X);
            sessionLine->setMaxLines(1);
            coldLine = ui::label(this, "", theme::LABEL, theme::SAFE_X, TOP + (float) ROWS * ROW + 146);
            coldLine->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X);
            coldLine->setMaxLines(1);
            idleHints = screens::hintBar(this, {{A::Confirm, tr("ctest.quick")}, {A::Options, tr("ctest.full")},
                                                {A::NextEpisode, tr("ctest.endurance")},
                                                {A::Download, tr("ctest.export")}, {A::TextDone, tr("ctest.export_logs")},
                                                {A::TextShift, tr("ctest.usb_test")}, {A::Restart, tr("ctest.retry")},
                                                {A::PreviousEpisode, tr("ctest.resume")},
                                                {A::OpenDetails, tr("ctest.historical")}, {A::Guide, tr("ctest.fourk")},
                                                {A::Back, tr("common.back")}});
            runHints = screens::hintBar(this, {{A::Back, tr("ctest.stop")}});
            video = new VideoTexture(app.playback().backend(), {theme::SCREEN_W, theme::SCREEN_H});
            video->setShowGate([this]() { return app.playback().pictureReady(); });   // NG20: colour plan
            video->setVisibility(Visibility::Hidden);
            add(video);
            caption = ui::label(this, "", theme::LABEL, theme::SAFE_X, 40, ui::Weight::SemiBold);
            caption->setMaxWidth(theme::SCREEN_W - 2 * theme::SAFE_X);
            caption->setVisibility(Visibility::Hidden);

            journal.load(true);
            if (hasSession()) mode = modeOf(journal.session().scope);
            preflight();
            refresh();
            showPreflight();
            findSavedReport();
            showSession();
        }

        ~ConsoleTestScreen() override {
            worker.cancel = true;
            worker.join();
            restore();
            // NG18-FIX3: the frames of a report still being made follow it even when this screen is gone
            if (capturesAfter && !exportedSession.empty()) {
                report::startCaptures(app.jobs(), APP_DATA_DIR, BUILD_CHECKPOINT_ID, exportedSession, captureDir());
            }
        }

        const char *name() const override { return "console-test"; }

        bool animating() const override { return running || exporting != nullptr || capturesAfter; }

        void handleInput(const InputEvent &e) override {
            if (e.repeat) {
                return;
            }
            if (running) {
                if (e.button == PadButton::Circle) {
                    stopping = true;
                    worker.cancel = true;
                    status->setText(tr("ctest.stopping"));
                }
                return;
            }
            const bool confirming = confirmNew;
            confirmNew = false;
            if (e.button == PadButton::Circle) {
                if (confirming) {
                    showIdle();   // the new session is not started
                    return;
                }
                app.pop();
            } else if (e.button == PadButton::Square) {
                exportOrRetry();
            } else if (e.button == PadButton::R2) {
                // NG18-FIX3: the report alone (results and logs): independent of the frame captures and their size
                if (exporting != nullptr) {
                    showExport();
                    return;
                }
                exportReport(false);
            } else if (e.button == PadButton::L2) {
                startUsbTest();
            } else if (e.button == PadButton::Triangle) {
                // the failed steps of THIS session again, in its scope (passes and crash guards stay)
                if (!hasSession()) {
                    status->setText(tr("ctest.no_session"));
                    return;
                }
                if (!journal.retry()) {
                    status->setText(tr("ctest.not_saved"));
                    return;
                }
                mode = modeOf(journal.session().scope);
                preflight();
                if (nextStep().empty()) {
                    status->setText(tr("ctest.nothing_to_retry", {journal.session().id}));
                    return;
                }
                say("session " + journal.session().id + ": failed, skipped, timed-out and interrupted steps requeued; "   // i18n-exempt: log text
                    "completed passes and crash guards kept");   // i18n-exempt: log text
                begin(Start::Retry);
            } else if (e.button == PadButton::L1) {
                // the rest of an interrupted or stopped session, in its scope
                if (!hasSession()) {
                    status->setText(tr("ctest.no_session"));
                    return;
                }
                mode = modeOf(journal.session().scope);
                preflight();
                if (journal.session().status == consoletest::SessionStatus::Completed || nextStep().empty()) {
                    status->setText(tr("ctest.nothing_to_resume", {journal.session().id}));
                    return;
                }
                begin(Start::Resume);
            } else if (e.button == PadButton::Cross || e.button == PadButton::Options || e.button == PadButton::R1
                       || e.button == PadButton::R3 || e.button == PadButton::Right) {
                const Mode wanted = e.button == PadButton::Cross ? Mode::Quick : e.button == PadButton::Options
                                    ? Mode::Full : e.button == PadButton::R1 ? Mode::Endurance
                                    : e.button == PadButton::Right ? Mode::FourK : Mode::Historical;
                // a new session always starts from nothing; with results on screen it needs a second press.
                // NG26-FIX2: so does a scope with the cold-start step when this start of V7 has processed a video
                // already (that step would end with its warning: the procedure is to start V7 again first)
                const bool results = journal.done() > 0, warm = coldStartIn(wanted) && !coldStartPossible();
                if ((results || warm) && !(confirming && pendingMode == wanted)) {
                    confirmNew = true;
                    pendingMode = wanted;
                    const consoletest::Session &old = journal.session();
                    std::string text = warm ? tr("ctest.confirm_warm", {scopeText(wanted)}) : "";
                    if (results) {
                        text += (text.empty() ? "" : " ") + tr("ctest.confirm_new", {scopeText(wanted), old.id.empty() ? tr("ctest.earlier_results") : tr("ctest.session_named", {old.id}),
                                                                                    old.report.empty() ? tr("ctest.report_will_be_kept")
                                                                                                       : old.report});
                    } else {
                        text += " " + tr("ctest.confirm_again");
                    }
                    status->setText(text);
                    app.requestRedraw();
                    return;
                }
                startNewSession(wanted);
            }
        }

        void tick(double now) override {
            pollExport();
            if (!running) {
                return;
            }
            if (worker.running) {
                drainLines();
                if (!worker.done && !timingOut && now >= workerDeadline) {
                    timingOut = true;
                    stopping = true;
                    worker.cancel = true;
                    end(*worker.step, State::TimedOut, "benchmark reached its time budget");   // i18n-exempt: log text
                    status->setText(tr("ctest.stopping"));
                }
                if (worker.done) {
                    worker.join();
                    drainLines();
                    if (!timingOut) endMeasure();
                }
                return;
            }
            if (playing != nullptr) {
                tickPlay(now);
                return;
            }
            const std::string id = stopping ? std::string() : nextStep();
            if (id.empty()) {
                finish();
                return;
            }
            for (const Step &s: steps()) {
                if (id == s.id) {
                    run(s, now);
                    return;
                }
            }
        }

    private:
        // in each of four columns (NG17-FIX3: 18 of 28 px; NG18: 20 of 25.2 px for 78 steps; NG18-FIX1: 21 of 24 px
        // for 81, the same height; NG18-FIX2: 84, all rows full; NG18-FIX5: 22 for 86 in the same height, the text
        // one pixel smaller as the rows: the same proportion; NG19: 24 for 94, again one pixel smaller; NG20: 25 for
        // 100, all rows full, and once more one pixel smaller; NG20-FIX1: 26 for 103, the text one pixel smaller;
        // NG20-FIX2: 104, all rows full)
        // NG26-FIX2: 137 steps: 28 rows in the same height (five columns still); the 4K candidate: 146, a sixth column
        static constexpr size_t ROWS = 28;
        // NG21: 113 steps: a fifth column (the rows and the text as NG20-FIX2's)
        static float column() {
            const size_t columns = std::max<size_t>(4, (steps().size() + ROWS - 1) / ROWS);
            return (theme::SCREEN_W - 2 * theme::SAFE_X) / (float) columns;
        }
        static constexpr float ROW = 504.0f / ROWS;
        static constexpr unsigned ROW_TEXT = theme::CAPTION - 6;
        static constexpr float TOP = 232;    // below the page title and its line (the rows began under them)

        consoletest::Journal journal;
        std::vector<ui::Label *> rows;
        ui::Label *status = nullptr, *caption = nullptr;
        ui::HintBar *idleHints = nullptr, *runHints = nullptr;
        VideoTexture *video = nullptr;
        std::string media;
        bench::media::Preflight mediaStatus;
        Mode mode = Mode::Full;
        double enduranceMemory = -1;   // MB of direct memory free while the first endurance step played
        // NG17-FIX3: the export that runs (on a worker) and the newest one that ended
        std::shared_ptr<report::ExportState> exporting;
        reportstore::Result lastReport;
        bool haveReport = false;
        // NG18-FIX3: what `exporting` is; the session's frame-capture ZIP (its own file, after the report)
        enum class Job { Report, Captures, Test } job = Job::Report;
        bool capturesAfter = false;        // the report's frames follow once the report is done
        bool retryCapturesAfter = false;   // Square: the frames' USB copy follows the report's
        reportstore::Result lastCaptures;
        bool haveCaptures = false;
        std::vector<std::string> testNotes;
        reportstore::Result testResult;    // the test's own result: the session's report state stays as it was
        bool haveTest = false;
        std::string exportedSession;   // the session the running export belongs to
        bool confirmNew = false;       // a new session waits for its second press
        Mode pendingMode = Mode::Quick;
        ui::Label *sessionLine = nullptr, *verdictLine = nullptr, *coldLine = nullptr;
        bool running = false, stopping = false, changed = false;
        bool timingOut = false;
        double workerDeadline = 0;
        bool hardwareRequested = false;
        bool freshProcessing = false;   // the step that plays is the first video processing since V7 started
        gpu::FramePool::Counts poolBefore;   // NG11: the frame pool's counts when the step that plays began
        bool screenKnownAtStart = false;     // NG12: the screen's refresh rate was measured before this video began
        Worker worker;
        const Step *playing = nullptr;
        double playStart = 0, firstFrame = -1, firstPosition = 0;
        // of the playback step that runs, from its first picture on
        enhance::Timings loops, renders;   // ms: main loop passes; mpv's render calls (upload and drawing together)
        RenderTiming lastRender;
        double lastTick = -1;
        unsigned long long stalls = 0;
        long long earlyDrops = -1;
        uint64_t earlySwaps = 0;
#ifdef PS4IPTV_HWDEC_VALIDATED
        v7hw::Presentation earlyPresentation;   // NG15: the swap counts after the first 5 s
#endif
        enhance::Stats earlyProcessing;   // NG13: the processing's counts after the first 5 s (the sustained part)
        double earlyPosition = 0;
        double earlyPositionAt = -1;   // NG28FIX1K2: when earlyPosition came from mpv
        sysinfo::FreeMemory memoryBefore;
        sublayers::Counters layersBefore;   // NG19: the subtitle planner's counts when the step began
        bool sidecarTried = false;
        int sidecarTrack = -1;
        bool standbyOn = false, standbyHidden = false;   // NG22: play-sub-standby's turn-on, and the state before it
        double standbyAt = 0;
        // NG26-FIX2: the subtitles' turns (play-sub-cycle), how long each turn-on took to show a line, the text
        // counted while they were off, and play-sub-switch's switch with the text on screen before it
        int cycleNext = 0;
        bool showPending = false;
        double showAsked = 0, textAtShow = 0, textAtOff = 0, textWhileOff = 0;
        std::vector<double> showDelays;
        bool switchDone = false;
        double textBeforeSwitch = 0;
        bool seekDone = false;   // NG23: play-sub-nokey's seek back, where from, the text on screen before it
        double seekFrom = 0, textBeforeSeek = 0;
        // NG19-FIX1: the step's subtitle file, read and converted before the video opens (as the player does it on a
        // worker: not on the drawing thread while pictures are measured)
        bool sidecarReady = false;
        extsubs::Loaded sidecarFile;
        // NG19-FIX1: what the verdict reads, taken before Playback::stop() (which ends the session: NG19 read the
        // subtitle seconds after it, always 0, and the player's error state after it, always none)
        struct PlayerEnd {
            PlaybackState state = PlaybackState::Idle;
            PlaybackError error = PlaybackError::None;
            std::string errorMessage;
            double subtitleSeconds = 0;
            std::vector<std::string> subtitleTexts;
            int subtitleTrack = 0;              // NG26-FIX2: the track selected at the end, and its codec
            std::string subtitleCodec;
            unsigned long long mpvMessages = 0;
            unsigned long rendererMisses = 0;   // NG20
            unsigned long earlierMisses = 0;    // NG20-FIX2: pictures from before the plan (not counted above)
            bool colourGpu = false;             // NG20-FIX1: the plan maps on the graphics processor
            colourbridge::Status colour;        // NG20-FIX1: the conversion (this file's session, still open)
            audiofx::Plan audioPlan;            // NG21: V7's audio chain as it was set, its meter, the delay
            Playback::AudioLevels audioLevels;
            int audioDelay = 0;
        } playerEnd;

        std::string nextStep() const {
            return journal.next(stepsOf(mode));
        }

        void preflight() {
            media.clear();
            mediaStatus = {};
#ifdef V7_UI_PREVIEW
            if (const char *dir = getenv("V7_TEST_MEDIA")) {   // the PC preview has no USB drive (i18n-exempt)
                media = std::string(dir) + "/";
                mediaStatus = bench::media::inspect(media);
                return;
            }
#endif
            for (const auto &r: localmedia::detectRoots()) {
                const std::string dir = fs::join(r.path, bench::media::FOLDER);
                if (!r.usb || !fs::isDir(dir)) continue;
                auto report = bench::media::inspect(dir);
                if (media.empty() || report.problems() < mediaStatus.problems()) {
                    media = dir + "/";
                    mediaStatus = std::move(report);
                }
            }
        }

        void showPreflight() {
            if (media.empty()) status->setText(tr("ctest.no_media", {bench::media::FOLDER}));
            else if (mediaStatus.problems()) {
                const auto &first = mediaStatus.missing.empty() ? mediaStatus.wrongSize.front() : mediaStatus.missing.front();
                status->setText(tr("ctest.missing", {std::to_string(mediaStatus.problems()), first}));
            } else status->setText(tr("ctest.ready"));
        }

        void say(const std::string &line) {
            LOG_I("ctest", "%s", line.c_str());
            std::string text;
            const std::string path = fs::join(APP_DATA_DIR, RESULTS);
            fs::readFile(path, text, 512 * 1024);
            if (text.size() > 400 * 1024) {
                text.erase(0, text.size() - 300 * 1024);
            }
            text += clockx::localTime() + "  " + line + "\n";
            fs::writeFileReplace(path, text);
        }

        void drainLines() {
            std::vector<std::string> l;
            {
                std::lock_guard<std::mutex> g(worker.mutex);
                l.swap(worker.lines);
            }
            for (const std::string &line: l) {
                say(std::string("  ") + worker.step->id + ": " + line);
            }
            if (!l.empty()) {
                status->setText(tr(("ctest." + std::string(worker.step->id)).c_str()) + ":  " + l.back());   // i18n-exempt: the key's first part
            }
        }

        void refresh() {
            for (size_t i = 0; i < rows.size(); i++) {
                const char *id = steps()[i].id;
                const State s = journal.state(id);
                const std::string detail = journal.detail(id);
                // i18n-exempt-begin: keys that are put together, and symbols
                // NG26-FIX2: a historical comparison keeps its state, marked as one and never in the warning colour
                // of the product's own results (it is not counted in the verdict)
                const bool old = historical(steps()[i].play);
                const std::string name = tr(("ctest." + std::string(id)).c_str());
                rows[i]->setText(std::string(s == State::Passed ? "\xE2\x9C\x93 " : s == State::Waiting ? (old ? "\xE2\x97\x8B " : "\xE2\x80\xA2 ")
                                             : s == State::Unsupported ? "\xE2\x80\x93 "
                                             : s == State::Running ? "\xE2\x96\xB6 " : old ? "\xE2\x97\x8B " : "! ")
                                 + (old ? tr("ctest.historical_row", {name}) : name) + ":  " + tr(("ctest.state."
                                 + std::string(consoletest::stateName(s))).c_str())
                                 + (detail.empty() ? "" : "  \xC2\xB7  " + detail));
                // i18n-exempt-end
                rows[i]->setColor(s == State::Passed ? theme::textPrimary() : !old && (s == State::Failed || s == State::Crashed
                                      || s == State::TimedOut || s == State::Interrupted || s == State::Warning)
                                      ? theme::warning() : theme::textSecondary());
            }
            showTally();
            idleHints->setVisibility(running ? Visibility::Hidden : Visibility::Visible);
            runHints->setVisibility(running && playing == nullptr ? Visibility::Visible : Visibility::Hidden);
            app.requestRedraw();
        }

        void begin(Start how) {
            running = true;
            stopping = false;
            timingOut = false;
            changed = true;
            app.setDiagnosticPlayback(true);
            // i18n-exempt-begin: log text
            say(diag::format("=== console test, V7 Player checkpoint %s (%s), firmware %s, %s", BUILD_CHECKPOINT_ID, BUILD_PACKAGE_VERSION,
                             sysinfo::firmwareVersion().c_str(), sysinfo::proConsole() ? "PS4 Pro" : "base PS4"));
            {
                // NG26-FIX2: the current product's steps of this scope; historical comparisons apart
                const consoletest::Tally cur = consoletest::tally(journal, currentOf(mode));
                const consoletest::Tally old = consoletest::tally(journal, historicalOf(mode));
                say(diag::format("current product: %d steps in this scope: %d passed, %d failed, %d crashed, %d skipped, "
                                 "%d to do; historical comparisons (never in the verdict): %d in this scope",
                                 cur.steps, cur.of(State::Passed), cur.of(State::Failed), cur.of(State::Crashed),
                                 cur.of(State::Skipped), cur.of(State::Waiting), old.steps));
            }
            say(mode == Mode::Quick ? "Scope: Quick" : mode == Mode::Full ? "Scope: Full (the current product, all but endurance)"
                : mode == Mode::Historical ? "Scope: Historical (older engines replayed on purpose, with the steps they "
                                             "are compared with; never part of the product's verdict)"
                : mode == Mode::FourK ? "Scope: 4K (the 4K candidate's short test: decoder speed, 4K films with their "
                                        "NG28FIX1R before, 1080p as before)"
                : "Scope: Endurance");
            say(std::string("Cold start (play-start-screen): ")
                + (coldStartPossible() ? "possible, no video processed since V7 started"
                                       : "NOT possible, a video was processed since V7 started (start V7 again to test it)"));
            say(std::string("Session ") + journal.session().id + ": " + (how == Start::New ? "NEW (no earlier result counts)"   // i18n-exempt: log text
                : how == Start::Resume ? "RESUMED (its finished steps are kept)" : "RETRY of its failed steps"));   // i18n-exempt: log text
            journal.setSessionStatus(consoletest::SessionStatus::Running);
            showSession();
            say(diag::format("Preflight: %s, %zu missing, %zu wrong size", media.empty() ? "no USB media folder" : media.c_str(),
                             mediaStatus.missing.size(), mediaStatus.wrongSize.size()));
            for (const auto &file: mediaStatus.missing) say("  missing: " + file);
            for (const auto &file: mediaStatus.wrongSize) say("  wrong size: " + file);
            // i18n-exempt-end
            refresh();
        }

        // the step draws on the graphics processor: as playback does whenever it smooths, or one of its own benches
        static bool smoothsOnGpu(const Play &p) {
            return p.file != nullptr && p.smooth != enhance::Smooth::Off && !p.processorOnly;
        }

        // ... or restores pictures there (NG18): the painter is open
        static bool usesGpu(const Play &p) {
            return smoothsOnGpu(p) || (p.file != nullptr && p.picture == enhance::Picture::Restoration);
        }

        static bool isGpu(const Step &s) {
            return usesGpu(s.play) || s.measure == bench::gpuDrawing || s.measure == bench::gpuMotion
                   || s.measure == bench::gpuRestore;
        }

        // Why a step of the graphics processor must not run: an earlier one closed V7 or never came back, or the
        // painter stopped itself for good. A failed or slow step is safe: the next ones show what playback does. "" = it may
        std::string gpuBlocked(const Step &s) const {
            for (const Step &o: steps()) {
                if (&o == &s) {
                    break;
                }
                const State before = journal.state(o.id);
                if (isGpu(o) && (before == State::Crashed || before == State::TimedOut)) {
                    return std::string(o.id) + ": " + consoletest::stateName(before);
                }
            }
            const gpu::PainterStats g = app.gpuDrawing();
            const gpu::RestoreStats r = app.gpuRestore();
            return usesGpu(s.play) && g.state == gpu::PainterState::Broken ? g.reason
                   : s.play.picture == enhance::Picture::Restoration && r.state == gpu::RestoreState::Broken ? r.reason
                   : std::string();
        }

        // NG25: a step that plays with one of Premium's features (src/app/edition.h): "" in Premium
        static std::string notInEdition(const Step &s) {
            using edition::Feature;
            const bool needs = (s.play.picture != enhance::Picture::Original && !edition::has(Feature::PictureRestoration))
                               || (s.play.smooth != enhance::Smooth::Off && !edition::has(Feature::MotionSmoothing))
                               || (s.play.dialogue && !edition::has(Feature::DialogueEnhancement))
                               || (s.play.night && !edition::has(Feature::NightMode));
            return needs ? std::string("not in this edition (") + edition::name() + ")" : std::string();   // i18n-exempt: log text
        }

        void run(const Step &s, double now) {
            const std::string absent = notInEdition(s);
            if (!absent.empty()) {
                end(s, State::Unsupported, absent);
                return;
            }
            if (isGpu(s)) {
                const std::string why = gpuBlocked(s);
                if (!why.empty()) {
                    end(s, State::Skipped, why);
                    return;
                }
            }
            // a smaller depth that failed or closed V7 makes a larger one pointless (and a risk)
            if (s.depth > 1 && s.depth <= hwdec::MAX_DEPTH) {
                for (const Step &o: steps()) {
                    const State before = journal.state(o.id);
                    if (o.depth >= 1 && o.depth < s.depth && before != State::Passed) {
                        end(s, State::Skipped, diag::format("depth %u: %s", o.depth, consoletest::stateName(before)));   // i18n-exempt: a file's contents
                        return;
                    }
                }
            }
            if (!journal.begin(s.id)) {   // not on disk: a crash could not be noticed
                status->setText(tr("ctest.not_saved"));
                say("the journal could not be written: stopped");   // i18n-exempt: log text
                running = false;
                restore();
                refresh();
                return;
            }
            say(std::string("--- ") + s.id);
            status->setText(tr(("ctest." + std::string(s.id)).c_str()) + " ...");   // i18n-exempt: the key\'s first part
            refresh();
            const bool pixelBenchmark = s.measure != nullptr && s.depth == 0
                                        && s.measure != bench::softwareSpeed;
            if (pixelBenchmark && !enhance::VideoSession::supported()) {
                end(s, State::Unsupported, "video processing requires AVX and saved YMM state");   // i18n-exempt: log text
            } else if (media.empty() && (s.play.file != nullptr || s.measure != nullptr)) {
                end(s, State::Skipped, "validation media folder unavailable");   // i18n-exempt: log text
            } else if (s.play.file != nullptr) {
                startPlay(s, now);
            } else if (s.measure == nullptr) {
                system(s);
            } else if (s.depth > 0 && (journal.state(STANDARD_STEP) == State::Crashed
                                       || !useDecoder(s.depth == STANDARD ? 1 : s.depth, s.depth != STANDARD, 1))) {
                end(s, State::Unsupported, "the hardware decoder is not available here");   // i18n-exempt: a file's contents
            } else if (worker.context.used = usedAsAsked(s.depth); !worker.start(&s, media)) {
                end(s, State::Failed, "no thread");   // i18n-exempt: a file's contents
            } else {
                workerDeadline = now + BENCH_TIMEOUT;
            }
        }

        void end(const Step &s, State state, const std::string &detail) {
            if (!journal.finish(s.id, state, detail)) {
                say("could not persist the final step result; stopped");   // i18n-exempt: log text
                restore();
                running = false;
                status->setText(tr("ctest.not_saved"));
                refresh();
                return;
            }
            say(std::string(s.id) + ": " + consoletest::stateName(state) + " - " + detail);
            refresh();
        }

        void system(const Step &s) {
            // i18n-exempt-begin: a file's contents
            const sysinfo::FreeMemory m = sysinfo::freeMemory();
            const std::string text = diag::format("%s, %s, main thread %s, AVX %s, screen %.2f Hz, free memory: direct "   // i18n-exempt: a file's contents
                                                  "%lld MB in one piece, flexible %lld MB (-1: not known)",
                                                  sysinfo::firmwareVersion().c_str(),
                                                  sysinfo::proConsole() ? "Pro" : "base", threads::describe().c_str(),
                                                  enhance::VideoSession::supported() ? "yes" : "NO",
                                                  enhance::Control::get().stats().screenHz, m.directMb, m.flexibleMb);
            // i18n-exempt-end
            end(s, enhance::VideoSession::supported() ? State::Passed : State::Failed, text);
        }

        // the hardware decoder as a step needs it, whatever the settings say (restore() puts them back)
        // floor: the extended mode's lowest depth (the depth steps test every depth: 1; playback steps: the player's)
        bool useDecoder(unsigned depth, bool extended, unsigned floor = hwdec::MIN_EXTENDED_DEPTH,
                        int references = hwdec::EXTENDED_MAX_DPB) {
            hwdec::Broker &hw = hwdec::Broker::get();
            hw.setExtended(extended);
            hw.setExtendedDepth(depth, references);
            hw.setExtendedFloor(floor);
            hw.setEnabled(true);
            return hw.usable();
        }

        // After every decode of every file (bench::Context::used): what the decoder really did. Without this check one
        // file could have used a smaller depth (memory was short) while the last one used the asked one.
        static std::function<std::string()> usedAsAsked(unsigned depth) {
            if (depth == 0) {
                return nullptr;
            }
            return [depth]() -> std::string {
                const hwdec::Status hw = hwdec::Broker::get().status();
                const bool extended = depth != STANDARD;
                if (hw.extended != extended) {
                    return hw.extended ? "it used the extended mode" : "it did not use the extended mode";   // i18n-exempt: a file's contents
                }
                const unsigned wanted = extended ? depth : 4;   // the standard mode has only this one
                return hw.pipeline == wanted ? std::string() : diag::format("only depth %u was possible", hw.pipeline);   // i18n-exempt: a file's contents
            };
        }

        void endMeasure() {
            const Step &s = *worker.step;
            const bench::Outcome o = worker.outcome;
            const hwdec::Status hw = hwdec::Broker::get().status();
            if (s.depth > 0) {
                // i18n-exempt-begin: log text
                say(diag::format("  decoder: depth %u, buffer %d, %d output pictures, %.1f MB direct memory at most, "   // i18n-exempt: log text
                                 "last code %d (0x%08x)", hw.pipeline, hw.dpb, hw.outputs, (double) hw.directBytes / 1e6,
                                 hw.lastFault, (unsigned) hw.lastFault));
                // i18n-exempt-end
            }
            State state = stopping && o.state != State::Passed ? State::Interrupted : o.state;
            std::string text = o.text;
            const bool ladder = s.depth >= 1 && s.depth <= hwdec::MAX_DEPTH;
            // NG19-FIX1: a file the decoder could only set up at a smaller depth (direct memory, -3006) is not tested at
            // this depth (bench::extendedPictures goes on with the others; with none of more than 4 references left the
            // step is "not supported"): no failure of the decoder, and no evidence against an earlier result. NG19
            // failed the step for it, and its depth-1 step had already replaced this console's proven depth 4 (NG8)
            // with 1: every later extended playback ran at depth 1 (play-5refs, play-40mbps failed). Since NG11 /
            // NG13-FIX1 the GPU side holds ~100 MB of direct memory; 1080p with 8 references no longer fits at depth 2
            // or more beside it.
            end(s, state, text);
            if (running && ladder && state == State::Passed) {
                saveDepth(s.depth, o);
            } else if (running && ladder && state == State::Failed && wrongPictures(o.text)) {
                lowerDepth(s.depth);
            }
        }

        // every step up to this depth passed (run() skips a depth otherwise). NG19-FIX1: a valid earlier result that
        // proved at least as much (this depth or more, for as many references) stays; a later run that could not reach
        // it (memory) does not take it away. Only wrong pictures at a depth lower it (lowerDepth).
        void saveDepth(unsigned depth, const bench::Outcome &o) {
            const unsigned before = provenNow();
            const int beforeRefs = provenRefsNow();
            if (before >= depth && beforeRefs >= o.references && before > 1) {
                // i18n-exempt-begin: log text
                say(diag::format("  depth %u right (%d pictures identical, up to %d references); depth %u for up to %d "   // i18n-exempt: log text
                                 "references stays proven from an earlier test", depth, o.pictures, o.references, before,
                                 beforeRefs));
                // i18n-exempt-end
                return;
            }
            hwdec::DepthRecord r;
            r.version = hwdec::DEPTH_TEST_VERSION;
            r.firmware = sysinfo::firmwareVersion();
            r.neo = sysinfo::proConsole();
            r.pictures = o.pictures;
            r.references = o.references;
            r.proven = depth;
            const bool saved = fs::writeFileAtomic(App::depthFile(), r.text());
            // i18n-exempt-begin: log text
            say(diag::format("  extended decoding may use depth %u from now on for streams with up to %d references (%d "   // i18n-exempt: log text
                             "pictures identical)%s", depth, o.references, o.pictures, saved ? "" : ", but this was NOT saved"));
            // i18n-exempt-end
        }

        // the decoder's own pictures were wrong (bench::difference), not its set-up, speed or mode
        static bool wrongPictures(const std::string &text) {
            return text.find(" differs (") != std::string::npos   // i18n-exempt: bench::difference's text
                   || text.find(" picture(s) instead of ") != std::string::npos;   // i18n-exempt: bench::difference's text
        }

        // NG19-FIX1: wrong pictures at a depth an earlier test had proven: that proof is void
        void lowerDepth(unsigned depth) {
            std::string text;
            fs::readFile(App::depthFile(), text, 4096);
            hwdec::DepthRecord r = hwdec::DepthRecord::parse(text);
            if (provenNow() < depth) {
                return;   // nothing proven at this depth
            }
            r.proven = depth > 1 ? depth - 1 : 1;
            const bool saved = fs::writeFileAtomic(App::depthFile(), r.text());
            // i18n-exempt-begin: log text
            say(diag::format("  extended decoding lowered to depth %u (depth %u failed)%s", r.proven, depth,   // i18n-exempt: log text
                             saved ? "" : ", but this was NOT saved"));
            // i18n-exempt-end
        }

        static unsigned provenNow() {
            std::string text;
            fs::readFile(App::depthFile(), text, 4096);
            return hwdec::provenDepth(hwdec::DepthRecord::parse(text), sysinfo::firmwareVersion(),
                                      sysinfo::proConsole());
        }

        static int provenRefsNow() {
            std::string text;
            fs::readFile(App::depthFile(), text, 4096);
            return hwdec::provenReferences(hwdec::DepthRecord::parse(text), sysinfo::firmwareVersion(),
                                           sysinfo::proConsole());
        }

        void startPlay(const Step &s, double now) {
            const std::string path = media + s.play.file;
            const std::string issue = mediaStatus.issue(s.play.file);
            if (!issue.empty()) {
                end(s, State::Skipped, issue);
                return;
            }
            if (!fs::exists(path)) {
                end(s, State::Skipped, std::string("missing: ") + s.play.file);   // i18n-exempt: a file's contents
                return;
            }
            if (s.play.gpuUpscale && !video->tryGpuUpscale(1280, 720)) {
                end(s, State::Unsupported, "precompiled GPU upscaler or 720p target unavailable");   // i18n-exempt: diagnostics
                return;
            }
            if (s.play.gpuUpscale) {
                say("  GPU upscale: four-color preflight verified. mpv 1280x720 RGBA, then Quilez on GLES. No per-frame readback.");   // i18n-exempt: log text
            }
            enhance::setNg17Rules(!s.play.ng16Rules);
            gpu::setFix1Scheduling(!s.play.ng17Scheduling);
            enhance::setFix2LightGuard(!s.play.noLightGuard);
            gpu::warmup::setEnabled(!s.play.noWarmUp);
            app.playback().setNg28Fix1rFrameDrop(s.play.ng28fix1rFrameDrop);   // 4K candidate: the before
            if (s.play.ng28fix1rFrameDrop) {
                say("  frame dropping: NG28FIX1R's (mpv's default for 4K too: before the 4K candidate)");   // i18n-exempt: log text
            }
            if (s.play.smooth != enhance::Smooth::Off) {
                say(std::string("  motion rules: ") + (s.play.ng16Rules ? "NG16 (before)" : "NG17")   // i18n-exempt: log text
                    + (s.play.ng17Scheduling ? "; GPU scheduling: NG17 (before NG17-FIX1)"   // i18n-exempt: log text
                                             : "; GPU scheduling: NG17-FIX1")   // i18n-exempt: log text
                    + (s.play.noLightGuard ? "; lights: NG17-FIX1 (before NG17-FIX2)"   // i18n-exempt: log text
                                           : "; lights: NG17-FIX2")   // i18n-exempt: log text
                    + (s.play.noWarmUp ? "; start: GPU checked on the video (before NG17-FIX2)"   // i18n-exempt: log text
                                       : "; start: NG17-FIX2 warm-up"));   // i18n-exempt: log text
            }
            freshProcessing = !enhance::processingPrepared();
            if (s.play.picture != enhance::Picture::Original || s.play.smooth != enhance::Smooth::Off) {
                say(std::string("  first video processing since V7 started: ")   // i18n-exempt: log text
                    + (freshProcessing ? "yes" : "no"));   // i18n-exempt: log text
            }
            poolBefore = gpu::FramePool::shared().counts();   // NG11: this step's frames
            if (s.play.captureFrames > 0 && s.play.colourCapture) {
                // NG20-FIX1: the colour conversion's capture, its buffers reserved now as well
                const bool armed = colourbridge::armCapture(s.play.captureFrom, s.play.captureFrom + 2,
                                                            s.play.captureWidth, s.play.captureHeight,
                                                            s.play.captureFrames);
                // i18n-exempt-begin: log text
                say(diag::format("  colour capture: %s, %d pictures of %dx%d from media %.1f s, each only described and "
                                 "converted (engineering only: this step is not judged on speed)",
                                 armed ? "armed" : "NO MEMORY", s.play.captureFrames, s.play.captureWidth,
                                 s.play.captureHeight, s.play.captureFrom));
                // i18n-exempt-end
            } else if (s.play.captureFrames > 0) {
                // NG17-FIX3: every buffer reserved now, before the video opens; nothing else is ever armed
                const size_t one = (size_t) s.play.captureWidth * s.play.captureHeight * 3 / 2;
                const bool armed = enhance::capture::arm(s.play.captureFrom, s.play.captureFrom + 2,
                                                         s.play.captureWidth, s.play.captureHeight,
                                                         one * (size_t) s.play.captureFrames);
                // i18n-exempt-begin: log text
                say(diag::format("  capture: %s, %d pictures of %dx%d from media %.1f s (engineering only: this step is "
                                 "not judged on speed)", armed ? "armed" : "NO MEMORY", s.play.captureFrames,
                                 s.play.captureWidth, s.play.captureHeight, s.play.captureFrom));
                // i18n-exempt-end
            }
            screenKnownAtStart = enhance::Control::get().stats().screenHz > 0;
            app.setDiagnosticPlayback(true, (int) s.play.picture, (int) s.play.smooth, s.play.live, usesGpu(s.play),
                                    true, s.play.broadcast, s.play.captureFrames > 0 && !s.play.colourCapture);
            const std::string file = s.play.file;
            // as playback: the extended mode allowed (used only where a stream needs it), at the proven depth
            hardwareRequested = !s.play.software && journal.count(State::Crashed) == 0
                                && useDecoder(provenNow(), true, hwdec::MIN_EXTENDED_DEPTH, provenRefsNow());
            Playback &pb = app.playback();
            pb.setHardwareDecoding(hardwareRequested);
            if (s.play.expect & EXPECT_AUDIO) {
                // NG21: this step's options, measured (setDiagnosticPlayback set none: the other steps play as before)
                audiofx::Options a;
                a.dialogue = s.play.dialogue;
                a.night = s.play.night;
                pb.setAudioOptions(a, s.play.audioDelay);
                pb.setAudioMeter(true);
            }
            video->resetFrameStats();
            video->setVisibility(Visibility::Visible);
            caption->setText(tr(("ctest." + std::string(s.id)).c_str()));   // i18n-exempt: the key's first part
            caption->setVisibility(Visibility::Visible);
            playing = &s;
            playStart = now;
            firstFrame = -1;
            earlyDrops = -1;
            earlyProcessing = enhance::Stats();
            earlySwaps = 0;
#ifdef PS4IPTV_HWDEC_VALIDATED
            earlyPresentation = {};
#endif
            loops = renders = enhance::Timings();
            lastRender = video->renderTiming();
            lastTick = -1;
            stalls = 0;
            memoryBefore = sysinfo::freeMemory();
            Playback::OpenOptions options;
            options.diagnostic = true;
            if (s.play.hlsStart > 0) {
                options.start = s.play.hlsStart;
                options.chooseTracks = [](const auto &tracks) {
                    return std::make_pair(tracks::chooseAudio(tracks, "tr"), 0);
                };
            }
            // NG19
            layersBefore = sublayers::counters();
            sidecarTried = false;
            sidecarTrack = -1;
            sidecarReady = s.play.sidecar != nullptr && loadSidecar(s);
            standbyOn = false;
            standbyHidden = false;
            cycleNext = 0;
            showPending = false;
            showAsked = textAtShow = textAtOff = textWhileOff = 0;
            showDelays.clear();
            switchDone = false;
            textBeforeSwitch = 0;
            seekDone = false;
            seekFrom = textBeforeSeek = 0;
            if (s.play.subtitle > 0 && s.play.subtitleOnAt >= 0) {
                const int sid = s.play.subtitle;   // NG22: off, hidden behind it
                options.chooseTracks = [](const auto &) { return std::make_pair(-1, 0); };
                options.chooseStandby = [sid](const auto &) { return sid; };
            } else if (s.play.subtitle > 0) {
                const int sid = s.play.subtitle;
                options.chooseTracks = [sid](const auto &) { return std::make_pair(-1, sid); };
            }
            pb.open(path, file == bench::media::HLS ? "HLS" : "Local", options);   // i18n-exempt: diagnostic source labels
            pb.probeSubtitleText((s.play.expect & EXPECT_TEXT) != 0);   // NG19-FIX1: after open() (it resets the probe)
            refresh();
        }

        void tickPlay(double now) {
            Playback &pb = app.playback();
            pb.setFramesRendered(video->getFramesRendered());
            pb.setRenderTiming(video->renderTiming());
            if (firstFrame < 0 && pb.started() && video->getFramesRendered() > 0) {
                firstFrame = now;
                firstPosition = playing->play.hlsStart > 0 ? pb.queryPosition() : pb.position();
            }
            if (firstFrame >= 0 && sidecarReady && !sidecarTried) {
                sidecarTried = true;
                addSidecar(*playing);
            }
            if (firstFrame >= 0 && playing->play.subtitleOnAt >= 0 && !standbyOn
                && pb.position() >= playing->play.subtitleOnAt) {
                // NG22: until now off for the player and the viewer: no track selected in its list, nothing on screen
                standbyOn = true;
                standbyHidden = tracks::selected(pb.trackList(), tracks::Kind::Subtitle) == nullptr
                                && pb.subtitleTextSeconds() == 0;
                standbyAt = pb.position();
                pb.selectSubtitleAsync(playing->play.subtitle);
                showPending = true;   // NG26-FIX2: the first turn-on: how long until a line shows
                showAsked = now;
                textAtShow = pb.subtitleTextSeconds();
            }
            if (firstFrame >= 0 && standbyOn && playing->play.cycle != nullptr && cycleNext < playing->play.cycleCount
                && pb.position() >= playing->play.cycle[cycleNext]) {
                // NG26-FIX2: off (hidden, kept selected), then on again: shown at once, nothing counted while off
                if (cycleNext % 2 == 0) {
                    textAtOff = pb.subtitleTextSeconds();
                    showPending = false;
                    pb.selectSubtitleAsync(0);
                } else {
                    textWhileOff += pb.subtitleTextSeconds() - textAtOff;
                    pb.selectSubtitleAsync(playing->play.subtitle);
                    showPending = true;
                    showAsked = now;
                    textAtShow = pb.subtitleTextSeconds();
                }
                cycleNext++;
            }
            if (showPending && pb.subtitleTextSeconds() > textAtShow) {
                showPending = false;
                showDelays.push_back(now - showAsked);
            }
            if (firstFrame >= 0 && standbyOn && playing->play.switchAt >= 0 && !switchDone
                && pb.position() >= playing->play.switchAt) {
                switchDone = true;   // NG26-FIX2: another text track of the file while subtitles show
                textBeforeSwitch = pb.subtitleTextSeconds();
                pb.selectSubtitleAsync(playing->play.switchTo);
            }
            if (firstFrame >= 0 && playing->play.seekAt >= 0 && !seekDone && pb.position() >= playing->play.seekAt) {
                seekDone = true;   // NG23
                seekFrom = pb.position();
                textBeforeSeek = pb.subtitleTextSeconds();
                pb.seekTo(playing->play.seekTo);
            }
            if (firstFrame >= 0) {   // two numbers read, nothing written: this must not disturb what it measures
                const RenderTiming render = video->renderTiming();
                if (lastTick >= 0) {
                    const double ms = (now - lastTick) * 1000;
                    loops.add(ms);
                    stalls += ms > STALL_MS;
                    if (render.frames == lastRender.frames + 1) {
                        renders.add(render.totalMs - lastRender.totalMs);
                    }
                }
                lastTick = now;
                lastRender = render;
                if (earlyDrops < 0 && now - firstFrame >= 5 * timeScale()) {
                    earlyDrops = pb.info().droppedFrames;
                    earlyPosition = pb.position();
                    earlyPositionAt = pb.positionTime();
                    earlyProcessing = enhance::Control::get().stats();
#ifdef PS4IPTV_HWDEC_VALIDATED
                    earlySwaps = v7hw::swappedPictures();
                    earlyPresentation = v7hw::presentationCounts(enhance::Control::get().stats().screenHz);
#endif
                }
            }
            const bool ended = pb.state() == PlaybackState::Idle || pb.state() == PlaybackState::Error
                               || pb.state() == PlaybackState::Ended;
            if (!stopping && !ended && (firstFrame < 0 ? now - playStart < START_TIMEOUT
                                                       : now - firstFrame < playing->play.seconds * timeScale())) {
                return;
            }
            const Step &s = *playing;
            const StreamInfo si = pb.info();
            const enhance::Stats e = enhance::Control::get().stats();
            const hwdec::Status hw = hwdec::Broker::get().status();
            const bool started = firstFrame >= 0 && pb.state() != PlaybackState::Error;
            const uint64_t rendered = video->getFramesRendered();
            const double seconds = started ? now - firstFrame : 0;
            const double positionAdvance = started ? std::max(0.0, si.position - firstPosition) : 0;
#ifdef PS4IPTV_HWDEC_VALIDATED
            const uint64_t swapped = v7hw::swappedPictures();
            say("  " + std::string(s.id) + ": " + v7hw::presentationSummary(e.screenHz));
            say("  " + std::string(s.id) + ": " + v7hw::presentationTiming(e.screenHz));
            say("  " + std::string(s.id) + ": " + v7hw::presentationRhythm(e.screenHz)
                + diag::format("; screen rate known when the video began: %s", screenKnownAtStart ? "yes" : "no"));   // i18n-exempt: log text
            say("  " + std::string(s.id) + ": " + loopwatch::current().summary());   // NG13-FIX2
            say("  " + std::string(s.id) + ": " + loopwatch::logWriterSummary());   // NG13-FIX3
            if (earlyDrops >= 0) {
                say(diag::format("  %s after the first %.1f s: %lld additional mpv drops, %llu new swaps over %.2f s media",   // i18n-exempt: log text
                                 s.id, 5 * timeScale(), std::max(0LL, si.droppedFrames - earlyDrops),
                                 (unsigned long long)(swapped - earlySwaps), std::max(0.0, si.position - earlyPosition)));
            }
#endif
            // i18n-exempt-begin: log text
            const double sourceFps = si.containerFps > 0 ? si.containerFps : e.sourceFps;
            const std::string decoder = si.ps4HardwareDecoder()
                    ? diag::format("hardware depth %u, native call avg %.2f ms, copy avg %.2f ms", hw.pipeline,
                                   hw.avgDecodeMs, hw.copyMs) : "software";
            say(diag::format("  %s: %.1f s, %s. %s %dx%d %s%s%s at %.2f fps, filter output %.2f fps. mpv dropped %lld, decoder dropped %lld",
                             s.id, seconds, decoder.c_str(), si.videoCodec.c_str(), si.width, si.height, si.pixelFormat.c_str(),
                             si.convertedForRenderer ? " (converted to yuv420p)" : "",
                             si.deinterlace == 0 ? "" : si.deinterlace == StreamInfo::DEINTERLACE_FIELDS ? " (deinterlaced per field)" : " (deinterlaced per frame)",
                             sourceFps, e.outputFps, si.droppedFrames, si.decoderDrops));
            if (si.ps4HardwareDecoder()) {
                say(diag::format("  %s: codec worker dispatch p95 %.2f ms decode, %.2f ms copy; worst native decode %.2f ms",
                                 s.id, hw.decodeDispatchP95Ms, hw.copyDispatchP95Ms, hw.maxDecodeMs));
            }
            const tracks::Track *selectedAudio = tracks::selected(pb.trackList(), tracks::Kind::Audio);
            const std::string audioLang = selectedAudio ? tracks::effectiveLanguage(*selectedAudio) : "";
            say(diag::format("  %s: first media position %.3f s, audio %s (%s), output %s %d Hz %d ch, clock advanced %s, "
                             "input %d ch; max A/V %.1f ms at media %.2f s, %u/%u/%u samples over 80/40/0 ms (last is total)",
                             s.id, started ? firstPosition : -1,
                             si.audioCodec.empty() ? "unavailable" : si.audioCodec.c_str(), audioLang.empty() ? "-" : audioLang.c_str(),
                             si.audioOutput.empty() ? "unavailable" : si.audioOutput.c_str(), si.outputRate, si.outputChannels,
                             si.audioClockAdvanced ? "yes" : "no", si.channels, si.maxAvSyncMs, si.maxAvSyncPosition,
                             si.avOver80Ms, si.avOver40Ms, si.avSyncSamples));
            say(diag::format("  %s: media clock advanced %.2f s, %llu successful render calls, filter input %llu, returned to mpv %llu",
                             s.id, positionAdvance, (unsigned long long) rendered, (unsigned long long) e.input,
                             (unsigned long long) e.output));   // i18n-exempt: log text
            // i18n-exempt-end
            {
                // i18n-exempt-begin: log text
                const sysinfo::FreeMemory m = sysinfo::freeMemory();
                say(diag::format("  %s ms: main loop p50 %.1f p95 %.1f p99 %.1f worst %.1f (%llu passes, %llu over %.0f), "   // i18n-exempt: log text
                                 "mpv render p50 %.1f p95 %.1f p99 %.1f worst %.1f (%llu calls)", s.id,
                                 loops.percentile(0.5), loops.percentile(0.95), loops.percentile(0.99), loops.worst(),
                                 (unsigned long long) loops.count(), stalls, STALL_MS, renders.percentile(0.5),
                                 renders.percentile(0.95), renders.percentile(0.99), renders.worst(),
                                 (unsigned long long) renders.count()));
                if (lastRender.quads) {
                    say(diag::format("  %s: final video quad CPU submission mean %.3f ms (%lu calls)",
                                     s.id, lastRender.quadTotalMs / lastRender.quads, lastRender.quads));
                }
                say(diag::format("  %s free memory in MB (before, while playing): direct (largest piece) %lld, %lld; "   // i18n-exempt: log text
                                 "flexible %lld, %lld (-1: not known)", s.id, memoryBefore.directMb, m.directMb,
                                 memoryBefore.flexibleMb, m.flexibleMb));
                // NG24: the libc heap now (sceLibcMspace figures), and what this step's subtitle pictures cost
                say(diag::format("  %s %s", s.id, subprobe::describe(subprobe::heap()).c_str()));   // i18n-exempt: log text
                const std::string drawing = subprobe::describe(subprobe::peek());
                if (!drawing.empty()) {
                    say(diag::format("  %s %s", s.id, drawing.c_str()));   // i18n-exempt: log text
                }
                // i18n-exempt-end
            }
            if (e.input > 0) {
                // i18n-exempt-begin: log text
                say(diag::format("  %s: motion worker produced %llu, filter returned %llu generated (%llu full quality) and %llu substitutes, "
                                 "of which %llu at cuts; %llu cuts, %llu still pairs (identical sources), quality %d, load "   // i18n-exempt: log text
                                 "%.0f %% of %d threads, queue %.1f (ready %.1f), %llu noticeable wait(s)", s.id,
                                 (unsigned long long) e.calculated, (unsigned long long) e.generated,
                                 (unsigned long long) e.generatedHigh,
                                 (unsigned long long) e.repeated,
                                 (unsigned long long) e.cutSubstitutes,
                                 (unsigned long long) e.cuts, (unsigned long long) e.stillPairs, (int) e.quality,
                                 e.load * 100, e.threads, e.queued, e.finished, (unsigned long long) e.waits));
                say(diag::format("  %s: NG17 %s rules: %llu pairs kept as one scene (the fine test saw a cut), %llu cuts, "   // i18n-exempt: log text
                                 "%llu source pictures shown at cuts, %llu elsewhere", s.id, s.play.ng16Rules ? "off (NG16)" : "on",
                                 (unsigned long long) e.keptScenes, (unsigned long long) e.cuts,
                                 (unsigned long long) e.cutSubstitutes, (unsigned long long) (e.repeated - e.cutSubstitutes)));
                say(diag::format("  %s ms: pair p50 %.1f p95 %.1f p99 %.1f, filters p50 %.1f p95 %.1f, mpv waited p95 %.1f "   // i18n-exempt: log text
                                 "worst %.1f", s.id, e.pair.percentile(0.5), e.pair.percentile(0.95),
                                 e.pair.percentile(0.99), e.filter.percentile(0.5), e.filter.percentile(0.95),
                                 e.wait.percentile(0.95), e.wait.worst()));
                if (s.play.smooth != enhance::Smooth::Off) {
                    say(diag::format("  %s: %d source groups ready before first output, average reconstruction %.1f ms per pair",
                                     s.id, e.startupBuffered, e.stepMs[enhance::STEP_PICTURE]));
                    // NG17-FIX1: where a pair's time goes (averages, wall time of its thread: the GPU's work and the
                    // waits for it are in the steps they belong to)
                    say(diag::format("  %s: NG17-FIX1 steps ms a pair: 1/16 %.1f, 1/8 %.1f, 1/4 %.1f, 1/2 %.1f, second "   // i18n-exempt: log text
                                     "pass %.1f, full size %.1f, vectors %.1f, 8x8 %.1f, picture %.1f", s.id,
                                     e.stepMs[enhance::STEP_WIDE], e.stepMs[enhance::STEP_NEARBY],
                                     e.stepMs[enhance::STEP_QUARTER], e.stepMs[enhance::STEP_HALF],
                                     e.stepMs[enhance::STEP_REVERSE], e.stepMs[enhance::STEP_REFINE],
                                     e.stepMs[enhance::STEP_VECTORS], e.stepMs[enhance::STEP_BLOCKS],
                                     e.stepMs[enhance::STEP_PICTURE]));
                    say(diag::format("  %s: display %.2f Hz (0 unknown), requested/active modes %d/%d, first generated phase p95 %.1f ms",
                                     s.id, e.screenHz, (int) e.wanted.smooth, (int) e.active.smooth, e.firstPhase.percentile(0.95)));
                }
                if (s.play.live) {
                    say(diag::format("  %s: live mode, peak buffer %d source frames, estimated lookahead %.1f ms, %llu deadline fallbacks",
                                     s.id, e.maxBuffered, e.delayMs, (unsigned long long)e.liveMisses));
                    // NG13: the sustained part (after the first 5 s) apart from the start
                    const enhance::Stats &b = earlyProcessing;
                    const bool sustained = earlyDrops >= 0;
                    const uint64_t made = sustained ? e.generated - b.generated : 0, high = sustained ? e.generatedHigh - b.generatedHigh : 0;
                    say(diag::format("  %s: NG13 live after the first 5 s: %llu of %llu made pictures at full quality (%.1f %%), "
                                     "%llu deadline misses (%llu in the first 5 s), %llu source pictures in place of made ones, "
                                     "%llu drawn by the GPU; load %.0f %% of %d threads; processing delay %.0f ms (lookahead)",
                                     s.id, (unsigned long long)high, (unsigned long long)made, made ? 100.0 * high / made : 0.0,
                                     (unsigned long long)(sustained ? e.liveMisses - b.liveMisses : 0), (unsigned long long)b.liveMisses,
                                     (unsigned long long)(sustained ? e.repeated - b.repeated : 0),
                                     (unsigned long long)(sustained ? e.generatedElsewhere - b.generatedElsewhere : 0),
                                     e.load * 100, e.threads, e.delayMs));
                }
                // i18n-exempt-end
            }
            const gpu::PainterStats drawing = app.gpuDrawing();   // before the next step opens it again
            const gpu::MotionStats searching = app.gpuMotion();
            if (usesGpu(s.play)) {
                // i18n-exempt-begin: log text
                say(diag::format("  %s: GPU drew %llu of %llu returned pictures (%llu in all, %llu compared with the "   // i18n-exempt: log text
                                 "processor's, all the same); %llu left to the processor, %llu not possible, %llu "
                                 "stopped; sources %llu copied, %llu reused%s%s", s.id,
                                 (unsigned long long) e.generatedElsewhere, (unsigned long long) e.generated,
                                 (unsigned long long) drawing.drawn, (unsigned long long) drawing.compared,
                                 (unsigned long long) drawing.busy, (unsigned long long) drawing.unsupported,
                                 (unsigned long long) drawing.stopped, (unsigned long long) drawing.copied,
                                 (unsigned long long) drawing.reused, drawing.reason.empty() ? "" : "; ",
                                 drawing.reason.c_str()));
                say(diag::format("  %s GPU ms: whole picture p50 %.2f p95 %.2f p99 %.2f worst %.2f; commands p50 %.2f "   // i18n-exempt: log text
                                 "p95 %.2f worst %.2f; copy in p95 %.2f; copy out p95 %.2f; NG17-FIX1 ends seen late "
                                 "p50 %.2f p95 %.2f, %llu pictures waited for a place p50 %.2f p95 %.2f worst %.2f; "
                                 "NG18-FIX4 the GPU's own clock p50 %.2f p95 %.2f (%llu)", s.id,
                                 drawing.whole.percentile(0.5), drawing.whole.percentile(0.95),
                                 drawing.whole.percentile(0.99), drawing.whole.worst(), drawing.work.percentile(0.5),
                                 drawing.work.percentile(0.95), drawing.work.worst(), drawing.upload.percentile(0.95),
                                 drawing.download.percentile(0.95), drawing.notice.percentile(0.5),
                                 drawing.notice.percentile(0.95), (unsigned long long) drawing.queued.count(),
                                 drawing.queued.percentile(0.5), drawing.queued.percentile(0.95), drawing.queued.worst(),
                                 drawing.gpu.percentile(0.5), drawing.gpu.percentile(0.95),
                                 (unsigned long long) drawing.gpu.count()));
                // NG11: the copies the frame pool saved (each about 3 MB at 1080p), and how often it had no slot
                const gpu::FramePool::Counts pool = gpu::FramePool::shared().counts();
                const int S = gpu::FramePool::SOURCE, O = gpu::FramePool::OUTPUT;
                say(diag::format("  %s NG11 copies: sources %llu read in place, %llu copied in (p50 %.2f ms); pictures "   // i18n-exempt: log text
                                 "%llu drawn into their frame, %llu copied out (p50 %.2f ms); frame pool %s: decoder "
                                 "frames %llu (%llu without a slot), processing frames %llu (%llu without), peak %d + %d "
                                 "of %d slots", s.id, (unsigned long long) drawing.inPlace,
                                 (unsigned long long) drawing.copied, drawing.upload.percentile(0.5),
                                 (unsigned long long) drawing.direct, (unsigned long long) drawing.download.count(),
                                 drawing.download.percentile(0.5), pool.mapped ? "on" : "off",
                                 (unsigned long long) (pool.taken[S] - poolBefore.taken[S]),
                                 (unsigned long long) (pool.refused[S] - poolBefore.refused[S]),
                                 (unsigned long long) (pool.taken[O] - poolBefore.taken[O]),
                                 (unsigned long long) (pool.refused[O] - poolBefore.refused[O]), pool.peak[S],
                                 pool.peak[O], pool.slots));
                say(diag::format("  %s: GPU searched %llu of %llu pairs (motion worker); %s", s.id,   // i18n-exempt: log text
                                 (unsigned long long) e.searchedElsewhere, (unsigned long long) e.searched,
                                 gpu::motionSummary(searching).c_str()));
                say("  " + std::string(s.id) + " " + gpu::motionStages(searching));
                const std::string warm = gpu::warmup::lastReport();
                const char *none = s.play.noWarmUp ? "NG17-FIX2 warm-up off (before)" : "NG17-FIX2 warm-up: not run";
                say("  " + std::string(s.id) + ": " + (warm.empty() ? std::string(none) : warm));
                // i18n-exempt-end
            }
            playerEnd = PlayerEnd();
            playerEnd.state = pb.state();
            playerEnd.error = pb.error();
            playerEnd.errorMessage = pb.errorMessage();
            playerEnd.subtitleSeconds = pb.subtitleTextSeconds();
            playerEnd.subtitleTexts = pb.subtitleTextsSeen();
            {
                const tracks::Track *sub = tracks::selected(pb.trackList(), tracks::Kind::Subtitle);   // NG26-FIX2
                playerEnd.subtitleTrack = sub != nullptr ? sub->id : 0;
                playerEnd.subtitleCodec = sub != nullptr ? sub->codec : "";
            }
            playerEnd.mpvMessages = pb.mpvLogMessages();
            playerEnd.rendererMisses = pb.rendererMisses();
            playerEnd.earlierMisses = pb.earlierPictureMisses();
            playerEnd.colourGpu = pb.colourOnGpu();
            playerEnd.colour = colourbridge::status();
            playerEnd.audioPlan = pb.audioPlan();
            playerEnd.audioLevels = pb.audioLevels();
            playerEnd.audioDelay = pb.audioDelayMs();
            pb.stop();
            enhance::setNg17Rules(true);
            gpu::setFix1Scheduling(true);
            enhance::setFix2LightGuard(true);
            gpu::warmup::setEnabled(true);
            pb.setNg28Fix1rFrameDrop(false);
            video->stopGpuUpscale();
            video->setVisibility(Visibility::Hidden);
            caption->setVisibility(Visibility::Hidden);
            playing = nullptr;
            bench::Played played;
            played.started = started;
            played.seconds = seconds;
            played.positionAdvance = positionAdvance;
            played.wanted = s.play.seconds * timeScale();
            played.rendered = rendered;
            played.screenHz = e.screenHz;
            played.smooth = (int) s.play.smooth;
#ifdef PS4IPTV_HWDEC_VALIDATED
            played.swapped = swapped;
            played.swapMeasured = true;
            played.longestGapMs = v7hw::longestSwapGapMs();
            if (earlyDrops >= 0) {
                // the sustained part: from the sixth second to the end
                const v7hw::Presentation now = v7hw::presentationCounts(e.screenHz), &b = earlyPresentation;
                played.sustainedSeconds = std::max(0.0, now.seconds - b.seconds);
                played.sustainedSwaps = now.presents - b.presents;
                for (int i = 0; i < 4; i++) played.sustainedGaps[i] = now.gaps[i] - b.gaps[i];
                played.rhythmSamples = now.rhythmSamples - b.rhythmSamples;
                played.offRhythm = now.offRhythm - b.offRhythm;
                played.sustainedDrops = std::max(0LL, si.droppedFrames - earlyDrops);
                // NG28FIX1K2: the film's pace, each position with the time it came; not where the step itself moves
                // the media clock or may hold it (a seek, another subtitle track, subtitles cycled, a hole in the
                // sound, a live stream)
                const bool steadyClock = s.play.seekAt < 0 && s.play.switchAt < 0 && s.play.cycle == nullptr
                                         && !s.play.avHole && !s.play.live;
                if (steadyClock && earlyPositionAt >= 0) {
                    played.sustainedAdvance = std::max(0.0, si.position - earlyPosition);
                    played.sustainedClock = std::max(0.0, pb.positionTime() - earlyPositionAt);
                }
                // i18n-exempt-begin: log text
                say(diag::format("  %s: NG15 sustained (after 5 s): %llu new pictures in %.2f s, gaps of 1/2/3/4+ refreshes "
                                 "%llu/%llu/%llu/%llu, %llu of %llu off rhythm (NG17-FIX1: %llu more held their own "
                                 "rate's refreshes), %lld mpv drops", s.id,
                                 (unsigned long long) played.sustainedSwaps, played.sustainedSeconds,
                                 (unsigned long long) played.sustainedGaps[0], (unsigned long long) played.sustainedGaps[1],
                                 (unsigned long long) played.sustainedGaps[2], (unsigned long long) played.sustainedGaps[3],
                                 (unsigned long long) played.offRhythm, (unsigned long long) played.rhythmSamples,
                                 (unsigned long long) (now.cadenceHolds - b.cadenceHolds), played.sustainedDrops));
                // i18n-exempt-end
            }
#endif
            played.askedGpu = smoothsOnGpu(s.play);
            played.drawnByGpu = (unsigned long long) e.generatedElsewhere;
            if (played.askedGpu && drawing.state != gpu::PainterState::Working) {
                played.gpuProblem = drawing.reason.empty() ? "it was not started" : drawing.reason;   // i18n-exempt: a file's contents
            }
            played.askedGpuMotion = played.askedGpu;
            played.searched = (unsigned long long) e.searched;
            played.searchedByGpu = (unsigned long long) e.searchedElsewhere;
            if (played.askedGpuMotion && searching.state != gpu::MotionState::Working) {
                played.gpuMotionProblem = std::string(gpu::motionStateName(searching.state))   // i18n-exempt: a file's contents
                                          + (searching.reason.empty() ? "" : ": " + searching.reason);
            }
            // NG19-FIX1: deinterlaced per field, every field is a picture of its own (50 a second for 1080i50 and 576i25):
            // the cadence is judged against that, the full motion of the broadcast, not the frame rate
            played.sourceFps = si.deinterlace == StreamInfo::DEINTERLACE_FIELDS && sourceFps > 0 ? 2 * sourceFps : sourceFps;
            played.dropped = si.droppedFrames + si.decoderDrops;
            played.hardware = si.ps4HardwareDecoder();
            // NG19-FIX1: software is the expected decoder where the hardware one does not apply to the stream: another
            // codec (MPEG-2 TV, HEVC, VP9), or H.264 the decoder refused for what the stream is (a profile such as
            // 4:4:4, interlaced coding, ...) or the mode it would need (hwdec::streamRulesOut). NG19 failed play-444,
            // play-1080i, play-sub-dvb and play-sub-vobsub for decoding as they must. A fault, a set-up failure or a
            // fall-back during playback still fails a step that asked for the hardware.
            if (!played.hardware && hardwareRequested) {
                if (si.videoCodec != "h264") {
                    played.softwareBecause = "not H.264 (" + (si.videoCodec.empty() ? std::string("no video") : si.videoCodec) + ")";   // i18n-exempt: a file's contents
                } else if (hwdec::streamRulesOut(hw.lastReason)) {
                    played.softwareBecause = hwdec::reasonText(hw.lastReason);
                }
            }
            played.hardwareRequired = hardwareRequested && played.softwareBecause.empty();
#ifdef PS4IPTV_HWDEC_VALIDATED
            played.audioRequired = std::any_of(pb.trackList().begin(), pb.trackList().end(),
                    [](const auto &t) { return t.kind == tracks::Kind::Audio; }) || s.play.hlsStart > 0;
#endif
            played.audioPlaying = !si.audioOutput.empty() && si.audioClockAdvanced && si.avSyncSamples >= 2;
            played.avOver80 = si.avOver80Ms;
            const auto requested = enhance::make(s.play.picture, s.play.smooth);
            played.askedSmooth = requested.smooth != enhance::Smooth::Off;
            if (s.play.passThrough) {
                // NG26-FIX2: the target asked, but the source needs nothing made: judged on its own rate (the judge's
                // target is the source's above MAX_SMOOTH_FPS), and below on nothing having been made
                played.askedSmooth = played.askedGpu = played.askedGpuMotion = false;
            }
            played.askedRestore = requested.restore;
            played.restored = (unsigned long long) e.restored;
            played.unrestored = (unsigned long long) e.unrestored;
            played.clean = (unsigned long long) e.clean;
            if (e.restore.count() > 0) {
                played.restoreP50 = e.restore.percentile(0.5);
                played.restoreP95 = e.restore.percentile(0.95);
            }
            if (played.askedRestore && app.gpuRestore().state == gpu::RestoreState::Broken) {
                played.restoreProblem = app.gpuRestore().reason;
            }
            played.running = e.running;
            played.idle = e.idle == enhance::Idle::None ? std::string() : diag::format("idle reason %d", (int) e.idle);   // i18n-exempt: a file's contents
            played.created = (unsigned long long) e.generated;
            played.missed = (unsigned long long) (e.repeated - e.cutSubstitutes);
            played.cutRepeats = (unsigned long long) e.cutSubstitutes;
            played.stillPairs = (unsigned long long) e.stillPairs;
            bench::Outcome o = bench::judge(played);
            if (s.play.passThrough && o.state == State::Passed) {
                // i18n-exempt-begin: diagnostics
                const bool kept = e.idle == enhance::Idle::AlreadySmooth || e.idle == enhance::Idle::Interlaced;
                if (e.generated != 0 || !kept) {
                    o = {State::Failed, diag::format("the target was applied to a source that needs nothing made: %llu "
                                                     "pictures made, idle reason %d; ", (unsigned long long) e.generated,
                                                     (int) e.idle) + o.text};
                } else {
                    o.text += diag::format("; pass-through: nothing made (%s), the source's own rate",
                                           e.idle == enhance::Idle::Interlaced ? "interlaced" : "already above 31 fps");
                }
                // i18n-exempt-end
            }
            if (s.play.live && o.state == State::Passed
                && (e.maxBuffered > enhance::LIVE_LOOKAHEAD || e.startupBuffered > 0)) {
                o = {State::Failed, "live smoothing exceeded its lookahead limit"};   // i18n-exempt: diagnostics
            }
            if (s.play.hlsStart > 0 && o.state == State::Passed) {
                if (std::fabs(firstPosition - s.play.hlsStart) > 0.75 || !pb.switchesByReopening()) {
                    o = {State::Failed, "fMP4 HLS did not resume at the requested position"};   // i18n-exempt: diagnostics
                } else if (audioLang != tracks::normalizeLanguage("tr")) {
                    o = {State::Failed, "fMP4 HLS did not select the Turkish rendition"};   // i18n-exempt: diagnostics
                }
            }
            if (s.play.inputChannels > 0 && o.state == State::Passed
                && (si.channels != s.play.inputChannels || si.outputChannels != 2 || !played.audioPlaying)) {
                o = {State::Failed, "PCM input, stereo output or playback clock was not confirmed"};   // i18n-exempt: diagnostics
            }
            // i18n-exempt-begin: diagnostics of the results file
            if (s.play.avHole) {
                // The file has 263 ms without sound: mpv must catch up (drops are expected). Judged: it went on, and the
                // A/V difference was over 40 ms for at most 2 s (8 samples of 250 ms).
                const bool kept = started && positionAdvance >= 0.9 * played.wanted;
                o = kept && si.avOver40Ms <= 8
                    ? bench::Outcome{State::Passed, diag::format("recovered: %u samples over 40 ms, max %.0f ms; %lld drops "   // i18n-exempt: diagnostics
                                                                "around the hole", si.avOver40Ms, si.maxAvSyncMs,
                                                                (long long) played.dropped)}
                    : bench::Outcome{State::Failed, diag::format("A/V not recovered: %u samples over 40 ms, max %.0f ms, "   // i18n-exempt: diagnostics
                                                                "%.1f of %.1f s played", si.avOver40Ms, si.maxAvSyncMs,
                                                                positionAdvance, played.wanted)};
            }
            if (o.state == State::Passed && std::string(s.id).compare(0, 11, "play-start-") == 0 && !freshProcessing) {   // i18n-exempt: step IDs
                o = {State::Warning, o.text + "; not the first video processing since V7 started: start V7 again and "   // i18n-exempt: diagnostics
                                              "run Quick first to test the start"};
            }
            if (endurance(s.id) && started) {
                const sysinfo::FreeMemory m = sysinfo::freeMemory();
                if (enduranceMemory < 0) {
                    enduranceMemory = (double) m.directMb;
                } else if (s.id == steps().back().id && o.state == State::Passed && m.directMb >= 0
                           && enduranceMemory - (double) m.directMb > 32) {
                    o = {State::Warning, diag::format("%s; free direct memory went from %.0f to %lld MB over the "   // i18n-exempt: diagnostics
                                                      "endurance run", o.text.c_str(), enduranceMemory, m.directMb)};
                }
            }
            // i18n-exempt-end
            if (s.play.expect != 0) {
                o = ng19Verdict(s, o, si, started);
            }
            if (s.play.captureFrames > 0) {
                o = s.play.colourCapture ? saveColourCapture(s, o) : saveCapture(s);
            }
            const bool timedOut = !ended && firstFrame < 0;
            end(s, stopping ? State::Interrupted : timedOut ? State::TimedOut : o.state, o.text);
        }

        // NG19: the step's subtitle file, loaded as the player loads one next to a video (checked, converted to UTF-8
        // into the subtitle cache when it is text). NG19-FIX1: before the video opens; the track is added and chosen
        // without waiting for mpv (addSidecar)
        bool loadSidecar(const Step &s) {
            // i18n-exempt-begin: log text and a folder
            extsubs::Candidate c;
            c.origin = extsubs::Origin::Sidecar;
            c.location = media + s.play.sidecar;
            std::string error;
            sidecarFile = extsubs::Loaded();
            if (!extsubs::load(c, std::string(APP_DATA_DIR) + "cache/subtitles", nullptr, CancelToken(), sidecarFile,
                               error)) {
                say(diag::format("  %s: subtitle file not loaded: %s", s.id, error.c_str()));
                return false;
            }
            say(diag::format("  %s: subtitle file %s, %s, %s, language '%s'", s.id, sidecarFile.format.c_str(),
                             sidecarFile.charset.c_str(), sidecarFile.converted ? "converted to UTF-8" : "as it is",
                             sidecarFile.lang.c_str()));
            // i18n-exempt-end
            return true;
        }

        void addSidecar(const Step &s) {
            const char *id = s.id;
            app.playback().addSubtitleFiles({{sidecarFile.path, sidecarFile.title, sidecarFile.lang}},
                                            [this, id](const std::vector<int> &ids) {
                sidecarTrack = ids.empty() ? -1 : ids[0];
                if (sidecarTrack > 0) {
                    app.playback().selectSubtitleAsync(sidecarTrack);
                }
                say(diag::format("  %s: subtitle track %d", id, sidecarTrack));   // i18n-exempt: log text
            });
        }

        static bool played_audio(const StreamInfo &si) {
            return !si.audioOutput.empty() && si.audioClockAdvanced && si.avSyncSamples >= 2;
        }

        // NG19: what the step had to see besides pictures in time; the performance verdict stays where it all holds
        bench::Outcome ng19Verdict(const Step &s, const bench::Outcome &o, const StreamInfo &si, bool started) {
            // i18n-exempt-begin: diagnostics of the results file
            Playback &pb = app.playback();
            const unsigned e = s.play.expect;
            const PlayerEnd &end = playerEnd;
            if (e & EXPECT_UNSUPPORTED) {
                const bool refused = end.state == PlaybackState::Error && end.error == PlaybackError::UnsupportedCodec;
                return refused ? bench::Outcome{State::Passed, "refused as unsupported: " + end.errorMessage}
                               : bench::Outcome{State::Failed, started ? "it played (a picture was drawn)"
                                                                       : "not refused as an unsupported codec"};
            }
            std::string facts;
            bool ok = true, fontFromFile = false;
            auto fact = [&facts](const std::string &f) { facts += (facts.empty() ? "" : "; ") + f; };
            if (e & EXPECT_LAYERS) {
                const sublayers::Counters now = sublayers::counters();
                const unsigned long long parts = now.parts - layersBefore.parts, refused = now.refused - layersBefore.refused;
                fact(diag::format("picture subtitles: %llu parts as %llu layers, %llu refused%s", parts,
                                  now.layers - layersBefore.layers, refused,
                                  pb.subtitlesDisabledByRenderer() ? ", turned off by the renderer" : ""));
                ok = ok && parts > 0 && refused == 0 && !pb.subtitlesDisabledByRenderer();
            }
            if (e & EXPECT_TEXT) {
                const int track = s.play.sidecar != nullptr ? sidecarTrack : s.play.subtitle;   // NG22: or in the film
                fact(diag::format("text subtitles on screen %.1f s (track %d)", end.subtitleSeconds, track));
                ok = ok && track > 0 && end.subtitleSeconds >= 2;
                if (s.play.subtitleOnAt >= 0) {
                    fact(standbyOn ? diag::format("subtitles off until %.1f s (track %d hidden: %s), then turned on",
                                                  standbyAt, track, standbyHidden ? "nothing shown or counted" : "NOT HIDDEN")
                                   : std::string("subtitles never turned on"));
                    ok = ok && standbyOn && standbyHidden;
                }
                if (!showDelays.empty()) {
                    // NG26-FIX2: how long a turn-on took to show its line (NG26-FIX1: the font read on the drawing thread)
                    double worst = 0;
                    std::string list;
                    for (double d: showDelays) {
                        worst = std::max(worst, d);
                        list += diag::format("%s%.2f", list.empty() ? "" : "/", d);
                    }
                    fact("a line shown " + list + " s after each turn-on");
                    if (s.play.cycle != nullptr) {
                        // the first turn-on and one for every second turn: each must show its line within a second
                        // (a line is due at each of them), nothing may be counted while they are off
                        const size_t ons = 1 + (size_t) s.play.cycleCount / 2;
                        fact(diag::format("turned off and on %d of %d times, %.2f s of text counted while off", cycleNext,
                                          s.play.cycleCount, textWhileOff));
                        ok = ok && cycleNext == s.play.cycleCount && showDelays.size() == ons && worst <= 1.0
                             && textWhileOff <= 0.5;
                    }
                } else if (s.play.cycle != nullptr) {
                    fact("no line ever shown after a turn-on");
                    ok = false;
                }
                if (s.play.switchAt >= 0) {
                    // NG26-FIX2: the other track selected and its lines on screen (2 s or more of them after it)
                    const double after = end.subtitleSeconds - textBeforeSwitch;
                    fact(switchDone ? diag::format("switched to track %d at %.1f s: track %d (%s) at the end, text on screen "
                                                   "%.1f s before the switch, %.1f s after it", s.play.switchTo,
                                                   s.play.switchAt, end.subtitleTrack, end.subtitleCodec.c_str(),
                                                   textBeforeSwitch, after)
                                    : std::string("the switch was never made"));
                    ok = ok && switchDone && end.subtitleTrack == s.play.switchTo && after >= 2 && textBeforeSwitch >= 2;
                }
                if (s.play.seekAt >= 0) {
                    // NG23: lines on screen after the seek back (2.5 s or more of them in the step's time)
                    const double after = end.subtitleSeconds - textBeforeSeek;
                    fact(seekDone ? diag::format("seek back from %.1f to %.1f s: text on screen %.1f s before it, "
                                                 "%.1f s after it", seekFrom, s.play.seekTo, textBeforeSeek, after)
                                  : std::string("the seek back was never made"));
                    ok = ok && seekDone && after >= 2;
                }
                // NG26-FIX2: where libass's font came from (the console's probe: subtitle_probe.h; nothing on the PC).
                // V7's subtitle font is kept in memory from the start: a file opened while a picture is drawn means the
                // copy was not there (or another font was asked for by path), a warning to read
                const subprobe::Stats faces = subprobe::peek();
                if (faces.keptFaces + faces.fileFaces > 0) {
                    fact(diag::format("subtitle font from memory %llu time(s) (worst %.1f ms), from files %llu (worst %.1f ms)",
                                      faces.keptFaces, faces.keptFaceMaxMs, faces.fileFaces, faces.fileFaceMaxMs));
                }
                fontFromFile = faces.fileFaces > 0;
                // NG19-FIX1: the decoded text itself (mpv's sub-text, UTF-8) against the file's own lines: a wrong code
                // page or a broken conversion shows as another text, not only as no text
                const std::vector<std::string> &cues = bench::samiCues();
                const bench::TextCheck t = bench::checkTexts(end.subtitleTexts, cues);
                fact(diag::format("subtitle text: %d of %zu lines exact, %d other", t.matched, cues.size(), t.other)
                     + (t.firstOther.empty() ? "" : " (first: \"" + t.firstOther + "\")"));
                ok = ok && t.matched == (int) cues.size() && t.other == 0;
            }
            if (e & (EXPECT_FIELDS | EXPECT_FRAMES)) {
                const int want = (e & EXPECT_FIELDS) ? StreamInfo::DEINTERLACE_FIELDS : StreamInfo::DEINTERLACE_FRAMES;
                fact(si.deinterlace == StreamInfo::DEINTERLACE_FIELDS ? "deinterlaced per field"
                     : si.deinterlace == StreamInfo::DEINTERLACE_FRAMES
                       ? (si.deinterlaceSteppedDown ? "deinterlaced per field, stepped down to per frame after drops"
                                                    : "deinterlaced per frame")
                       : "not deinterlaced");
                ok = ok && si.deinterlace == want;
            }
            if (e & EXPECT_DRAWN) {
                fact(!started ? "not drawn" : si.convertedForRenderer ? "drawn after conversion to 8-bit 4:2:0"
                                                                      : "drawn natively");
                ok = ok && started;
            }
            if (e & EXPECT_COLOUR) {
                // NG20: the picture's colour plan, the renderer's misses after it (mpv's error blue), mpv's messages
                static const char *const kinds[] = {"native", "picture format converted", "HDR10 peak", "colours converted",
                                                    "described as BT.709 SDR"};
                const int k = si.colourKind;
                fact(diag::format("colour: %s (%s), expected %s", si.colourSummary.c_str(),
                                  k >= 0 && k < 5 ? kinds[k] : "?", s.play.colour >= 0 && s.play.colour < 5 ? kinds[s.play.colour] : "?"));
                fact(diag::format("%lu renderer misses after the plan", end.rendererMisses)
                     + (end.earlierMisses > 0 ? diag::format(" (%lu more of a picture from before it)", end.earlierMisses)
                                              : std::string()));
                ok = ok && started && k == s.play.colour && end.rendererMisses == 0 && end.mpvMessages > 0;
                // NG20-FIX1: mapped on the graphics processor: every picture converted (none only described), the
                // processor's checks equal, its cost
                if (s.play.colour == (int) colourplan::Kind::Mapped && end.colourGpu) {
                    const colourbridge::Status &c = end.colour;
                    fact("colour conversion: " + colourbridge::summary(c));
                    ok = ok && c.converted > 0 && c.described == 0 && !c.slow && !c.broken
                         && c.gpu.checked >= colourgpu::Converter::CHECKS
                         && c.gpu.largestDifference <= colourgpu::Converter::MAX_DIFFERENCE;
                } else if (s.play.colour == (int) colourplan::Kind::Mapped) {
                    fact("colour conversion: not on the graphics processor"
                         + (end.colour.sessions > 0 ? " (last: " + colourbridge::summary(end.colour) + ")" : std::string()));
                }
            }
            if (e & EXPECT_AUDIO) {
                // NG21: the chain V7 set for the file's track (mpv accepted it), its meter's values (they come from the
                // running chain: a filter mpv dropped has none), the peak after the limiter, stereo out, the delay
                const audiofx::Plan &p = end.audioPlan;
                const Playback::AudioLevels &l = end.audioLevels;
                const bool wantChain = s.play.audioChannels > 2 || s.play.dialogue || s.play.night;
                fact(diag::format("sound: %d channels in, %d out (%s); V7 chain: %s%s%s%s", si.channels,
                                  si.outputChannels, si.audioCodec.c_str(),
                                  !p.active() ? "none (mpv's own path)" : p.downmix ? "mixed down, limiter" : "limiter",
                                  p.dialogue ? ", dialogue enhancement" : "", p.night ? ", night mode" : "",
                                  end.audioDelay != 0 ? diag::format(", delay %d ms", end.audioDelay).c_str() : ""));
                fact(l.known ? diag::format("output peak %.2f dBFS, RMS %.1f dBFS", l.peakDb, l.rmsDb)
                             : std::string("output meter not read"));
                if (l.preKnown) {
                    fact(diag::format("before the limiter: peak %.2f dBFS%s", l.prePeakDb,
                                      l.prePeakDb > 0 ? " (would have clipped)" : ""));
                }
                const double limitDb = 20 * std::log10(audiofx::LIMIT);
                ok = ok && started && played_audio(si) && si.channels == s.play.audioChannels && si.outputChannels == 2
                     && p.sourceChannels == s.play.audioChannels && p.active() == wantChain
                     && p.downmix == (s.play.audioChannels > 2) && p.dialogue == s.play.dialogue
                     && p.night == s.play.night && l.known && l.peakDb <= limitDb + 0.05
                     && end.audioDelay == s.play.audioDelay && (!wantChain || l.preKnown)
                     && (!s.play.loud || (l.preKnown && l.prePeakDb > 0));
            }
            fact(diag::format("%llu mpv log messages", end.mpvMessages));   // NG19-FIX1: do they reach the app here?
            if (!ok) {
                return {State::Failed, facts + "; " + o.text};
            }
            if (fontFromFile && (s.play.functionOnly || o.state == State::Passed)) {
                return {State::Warning, "the subtitle font was opened from its file while pictures were drawn; " + facts
                                        + "; " + o.text};
            }
            if (s.play.functionOnly) {
                return {State::Passed, facts + "; pictures in time not judged: " + o.text};
            }
            return {o.state, o.text + "; " + facts};
            // i18n-exempt-end
        }

        // NG17-FIX3: the capture step's pictures, on the console (capture/<session>-<step>.y4m and .txt) for the report
        bench::Outcome saveCapture(const Step &s) {
            // i18n-exempt-begin: file names and diagnostics
            const std::vector<enhance::capture::Frame> frames = enhance::capture::take();
            int counts[4] = {0, 0, 0, 0};   // NG18-FIX5: and the made pictures' own sources (PairSource)
            for (const auto &f: frames) counts[f.kind < 0 || f.kind > 3 ? 0 : f.kind]++;
            const std::string dir = fs::join(APP_DATA_DIR, "capture/");
            const std::string base = dir + journal.session().id + "-" + s.id;
            fs::ensureDir(dir);
            const bool saved = !frames.empty() && fs::writeFileReplace(base + ".y4m", enhance::capture::y4m(frames, 60))
                               && fs::writeFileReplace(base + ".txt", enhance::capture::index(frames));
            const std::string text = diag::format("captured %zu pictures (%d sources, %d made, %d substitutes, %d sources of "
                                                  "the made ones) from media %.2f to %.2f s%s; not judged on speed or "
                                                  "picture", frames.size(), counts[0], counts[1], counts[2], counts[3],
                                                  frames.empty() ? 0.0 : frames.front().time,
                                                  frames.empty() ? 0.0 : frames.back().time,
                                                  saved ? "" : ", NOT SAVED");
            say("  " + text);
            // NG18-FIX2: what this step shows must be there: its sources, and made pictures only where it smooths
            // (capture-restore and capture-dark-off smooth nothing: NG18-FIX1 warned on them for want of made ones).
            // NG18-FIX5: where it smooths, also the sources of its made pictures (the PC rebuilds them from those)
            const bool complete = counts[0] + counts[3] > 0
                                  && (s.play.smooth == enhance::Smooth::Off || (counts[1] > 0 && counts[3] > 0));
            return {saved && complete ? State::Passed : State::Warning, text};
            // i18n-exempt-end
        }

        // NG20-FIX1: a colour capture step's pictures (capture/<session>-<step>.y4m and .txt), each picture twice: as
        // NG20 drew it (only described, 8 bits) and converted. The step's colour checks (verdict) still count
        bench::Outcome saveColourCapture(const Step &s, const bench::Outcome &verdict) {
            // i18n-exempt-begin: file names and diagnostics
            const std::vector<colourbridge::Captured> frames = colourbridge::takeCapture();
            const std::string dir = fs::join(APP_DATA_DIR, "capture/");
            const std::string base = dir + journal.session().id + "-" + s.id;
            fs::ensureDir(dir);
            std::string y4m, index = "# NG20-FIX1 colour capture: picture, media time, rendition (described = as NG20 "
                                     "drew it, 8 bits; converted = NG20-FIX1)\n";
            if (!frames.empty()) {
                y4m = diag::format("YUV4MPEG2 W%d H%d F24:1 Ip A1:1 C420jpeg\n", frames[0].width, frames[0].height);
                for (size_t i = 0; i < frames.size(); i++) {
                    y4m += "FRAME\n";
                    y4m.append(reinterpret_cast<const char *>(frames[i].yuv.data()), frames[i].yuv.size());
                    index += diag::format("%zu %.6f %s\n", i, frames[i].time, frames[i].converted ? "converted" : "described");
                }
            }
            const bool saved = !frames.empty() && fs::writeFileReplace(base + ".y4m", y4m)
                               && fs::writeFileReplace(base + ".txt", index);
            const bool complete = frames.size() == (size_t) s.play.captureFrames * 2;
            const std::string text = diag::format("captured %zu colour pictures (%zu pairs) from media %.2f s%s; not "
                                                  "judged on speed", frames.size(), frames.size() / 2,
                                                  frames.empty() ? 0.0 : frames.front().time, saved ? "" : ", NOT SAVED");
            say("  " + text);
            if (verdict.state == State::Failed) {
                return {State::Failed, verdict.text + "; " + text};
            }
            return {saved && complete ? State::Passed : State::Warning, text + "; " + verdict.text};
            // i18n-exempt-end
        }

        // everything the test switched, back as the settings say
        void restore() {
            if (playing != nullptr) {
                app.playback().stop();
                playing = nullptr;
            }
            enhance::capture::disarm();
            colourbridge::takeCapture();   // NG20-FIX1: disarms
            enhance::setNg17Rules(true);
            gpu::setFix1Scheduling(true);
            enhance::setFix2LightGuard(true);
            gpu::warmup::setEnabled(true);
            app.playback().setNg28Fix1rFrameDrop(false);
            if (!changed) {
                return;
            }
            changed = false;
            const Settings &settings = app.settings().get();
            app.setDiagnosticPlayback(false);
            hwdec::Broker &hw = hwdec::Broker::get();
            hw.setExtended(settings.hwDecodeExtended);
            hw.setExtendedDepth(provenNow(), provenRefsNow());
            hw.setExtendedFloor(hwdec::MIN_EXTENDED_DEPTH);
            hw.setEnabled(settings.hwDecode);
            app.playback().setHardwareDecoding(hw.usable());
        }

        void finish() {
            running = false;
            restore();
            {
                // NG26-FIX2: the product's verdict on its own steps; historical comparisons reported apart
                const consoletest::Tally cur = consoletest::tally(journal, currentOf(mode));
                const consoletest::Tally old = consoletest::tally(journal, historicalOf(mode));
                // i18n-exempt-begin: log text
                say(diag::format("=== %s: current product %d steps: %d passed, %d warnings, %d failed, %d crashed, %d skipped, "
                                 "%d interrupted, %d timed out, %d unsupported, %d not tested; VERDICT (current product): %s",
                                 stopping ? "stopped" : "finished", cur.steps, cur.of(State::Passed), cur.of(State::Warning),
                                 cur.of(State::Failed), cur.of(State::Crashed), cur.of(State::Skipped),
                                 cur.of(State::Interrupted), cur.of(State::TimedOut), cur.of(State::Unsupported),
                                 cur.of(State::Waiting), consoletest::verdictName(consoletest::verdict(cur))));
                if (old.steps > 0) {
                    say(diag::format("=== historical comparisons (older engines, not counted above): %d steps: %d passed, "
                                     "%d warnings, %d failed, %d not run", old.steps, old.of(State::Passed),
                                     old.of(State::Warning), old.bad(), old.notRun()));
                }
                // i18n-exempt-end
            }
            journal.setSessionStatus(stopping ? consoletest::SessionStatus::Stopped : consoletest::SessionStatus::Completed);
            say("session " + journal.session().id + ": " + consoletest::sessionStatusName(journal.session().status));   // i18n-exempt: log text
            exportReport();
            refresh();
        }

        // --- NG17-FIX3: sessions and the report export ---

        static Mode modeOf(const std::string &scope) {
            // i18n-exempt-begin: ids
            return scope == "full" ? Mode::Full : scope == "endurance" ? Mode::Endurance
                   : scope == "historical" ? Mode::Historical : scope == "4k" ? Mode::FourK : Mode::Quick;
            // i18n-exempt-end
        }

        static const char *scopeId(Mode m) {
            // i18n-exempt-begin: ids
            return m == Mode::Full ? "full" : m == Mode::Endurance ? "endurance" : m == Mode::Historical ? "historical"
                   : m == Mode::FourK ? "4k" : "quick";
            // i18n-exempt-end
        }

        static std::string scopeText(Mode m) {
            return tr(m == Mode::Full ? "ctest.full" : m == Mode::Endurance ? "ctest.endurance"
                      : m == Mode::Historical ? "ctest.historical" : m == Mode::FourK ? "ctest.fourk" : "ctest.quick");
        }

        // NG26-FIX2: the cold start (play-start-screen) is only tested by the first video processing since V7 started
        static bool coldStartIn(Mode m) {
            const std::vector<std::string> list = stepsOf(m);
            return std::find(list.begin(), list.end(), "play-start-screen") != list.end();   // i18n-exempt: a step ID
        }

        static bool coldStartPossible() { return !enhance::processingPrepared(); }

        // the current product's counts of this session's scope, and its historical comparisons, on screen
        void showTally() {
            const consoletest::Tally cur = consoletest::tally(journal, currentOf(mode));
            const consoletest::Tally old = consoletest::tally(journal, historicalOf(mode));
            const int finished = cur.steps - cur.notRun() + cur.of(State::Skipped);
            std::string text;
            if (!hasSession()) {
                text = "";
            } else if (running) {
                text = tr("ctest.progress_line", {std::to_string(finished), std::to_string(cur.steps),
                                                  std::to_string(cur.bad()), std::to_string(cur.of(State::Warning))});
            } else {
                const consoletest::Verdict v = consoletest::verdict(cur);
                text = tr("ctest.verdict_line", {tr(("ctest.verdict." + std::string(consoletest::verdictName(v))).c_str()),   // i18n-exempt: a key
                                                 std::to_string(cur.of(State::Passed)), std::to_string(cur.of(State::Warning)),
                                                 std::to_string(cur.bad()), std::to_string(cur.notRun()),
                                                 std::to_string(cur.of(State::Unsupported))});
            }
            if (hasSession() && old.steps > 0) {
                text += "  \xC2\xB7  " + tr("ctest.historical_line", {std::to_string(old.steps - old.notRun() + old.of(State::Skipped)),   // i18n-exempt: a symbol
                                                                      std::to_string(old.steps), std::to_string(old.bad())});
            }
            verdictLine->setText(text);
            verdictLine->setColor(!running && hasSession() && cur.bad() > 0 ? theme::warning() : theme::textPrimary());
            coldLine->setText(running ? "" : tr(coldStartPossible() ? "ctest.cold_ready" : "ctest.cold_used"));
            coldLine->setColor(coldStartPossible() ? theme::textSecondary() : theme::warning());
        }

        bool hasSession() const { return !journal.session().id.empty(); }

        void startNewSession(Mode wanted) {
            // the session on screen keeps its own report: one is made of it first if it has results and none yet
            if (journal.done() > 0 && journal.session().report.empty() && exporting == nullptr) {
                say("session " + (hasSession() ? journal.session().id : std::string("(before sessions)"))   // i18n-exempt: log text
                    + ": report made before a new session starts");   // i18n-exempt: log text
                exportReport();
            }
            const std::string id = diag::format("S%04u-%s", exitflow::runNumber() % 10000, report::timeStamp().c_str());
            if (!journal.startSession(id, scopeId(wanted))) {
                status->setText(tr("ctest.not_saved"));
                return;
            }
            // the capture frames of earlier sessions are in their Captures ZIPs: one session's are kept, and (NG18-FIX3)
            // those of a session whose export is still to read them
            const std::string pending = (capturesAfter || (exporting != nullptr && job == Job::Captures)) ? exportedSession + "-" : "";
            for (const fs::Entry &e: fs::listDir(captureDir())) {
                if (!e.dir && e.name.compare(0, id.size() + 1, id + "-") != 0
                    && (pending.size() <= 1 || e.name.compare(0, pending.size(), pending) != 0)
                    && (e.name.size() > 4 && (e.name.compare(e.name.size() - 4, 4, ".y4m") == 0 || e.name.compare(e.name.size() - 4, 4, ".txt") == 0))) {   // i18n-exempt: file types
                    fs::removeFile(captureDir() + e.name);
                }
            }
            mode = wanted;
            preflight();
            refresh();
            begin(Start::New);
        }

        // the session, its state and its report, under the rows
        void showSession() {
            const consoletest::Session &s = journal.session();
            if (s.id.empty()) {
                sessionLine->setText(tr("ctest.session_none"));
                return;
            }
            std::string state = tr(("ctest.session." + std::string(consoletest::sessionStatusName(s.status))).c_str());   // i18n-exempt: a key
            sessionLine->setText(tr("ctest.session_line", {s.id, scopeText(modeOf(s.scope)), state,
                                                           s.report.empty() ? tr("ctest.no_report") : s.report + " (" + s.reportState + ")"}));
        }

        // what the screen says while idle: the newest export's state, else whether the media are ready
        void showIdle() {
            if (exporting != nullptr || haveReport || haveTest) {
                showExport();
            } else {
                showPreflight();
            }
            refresh();
        }

        void showExport() {
            if (job == Job::Test && (exporting != nullptr || haveTest)) {
                showTest();
                return;
            }
            const bool capturesNow = exporting != nullptr && job == Job::Captures;
            const reportstore::Result r = exporting != nullptr && !capturesNow ? exporting->get() : lastReport;
            const report::Phase phase = exporting != nullptr && !capturesNow ? exporting->now() : report::Phase::Done;
            const std::string kb = std::to_string((r.bytes + 1023) / 1024);
            const std::string ftp = report::ftpFolder(APP_DATA_DIR);
            if (phase == report::Phase::Making) {
                status->setText(tr("ctest.export_making"));
            } else if (!r.local) {
                status->setText(tr("ctest.export_local_failed", {r.localError}));
            } else if (phase == report::Phase::Local || r.usb == reportstore::Usb::Copying) {
                status->setText(tr("ctest.export_copying", {r.name, kb}));
            } else if (r.usb == reportstore::Usb::Synced) {
                const std::string where = fs::shownPath(r.usbPath) + " (" + kb + " KB)";   // i18n-exempt: a size
                if (capturesNow || capturesAfter || retryCapturesAfter) {
                    status->setText(tr("ctest.export_captures_copying", {where}));
                } else if (haveCaptures && lastCaptures.local && lastCaptures.name.find(exportedSession) != std::string::npos
                           && lastCaptures.usb != reportstore::Usb::Synced) {
                    status->setText(tr("ctest.export_captures_failed", {where, lastCaptures.usbReason.empty() ? reportstore::usbName(lastCaptures.usb) : lastCaptures.usbReason,
                                                                        lastCaptures.name, ftp}));
                } else if (haveCaptures && lastCaptures.usb == reportstore::Usb::Synced
                           && lastCaptures.name.find(exportedSession) != std::string::npos) {
                    status->setText(tr("ctest.export_all_synced", {where, std::to_string((lastCaptures.bytes + 1048575) / 1048576)}));
                } else {
                    status->setText(tr("ctest.export_synced", {fs::shownPath(r.usbPath), kb}));
                }
            } else if (r.usb == reportstore::Usb::NoDrive) {
                status->setText(tr("ctest.export_no_drive", {r.name, ftp}));
            } else {
                status->setText(tr("ctest.export_usb_failed", {r.name, r.usbReason.empty() ? reportstore::usbName(r.usb) : r.usbReason, ftp}));
            }
        }

        // NG18-FIX3: the USB export test's state
        void showTest() {
            const std::vector<std::string> notes = exporting != nullptr ? exporting->getNotes() : testNotes;
            if (exporting != nullptr) {
                status->setText(tr("ctest.usb_test_running", {notes.empty() ? std::string() : notes.back()}));
                return;
            }
            const std::string result = notes.empty() ? std::string() : notes.back();
            if (result.compare(0, 16, "result: PASSED: ") == 0) {   // i18n-exempt: reportstore's note
                status->setText(tr("ctest.usb_test_passed", {result.substr(16)}));
            } else if (testResult.usb == reportstore::Usb::NoDrive) {
                status->setText(tr("ctest.usb_test_no_drive"));
            } else {
                status->setText(tr("ctest.usb_test_failed", {result.compare(0, 16, "result: FAILED: ") == 0 ? result.substr(16) : result}));   // i18n-exempt: reportstore's note
            }
        }

        // NG18-FIX3: L2, the standalone USB export test (app/diagnostics_export.h startTest); no playback
        void startUsbTest() {
            if (exporting != nullptr || capturesAfter) {
                showExport();
                return;
            }
            say("USB export test started (a small and a 136 MB test file, copied as a report is)");   // i18n-exempt: log text
            job = Job::Test;
            haveTest = false;
            testNotes.clear();
            exporting = report::startTest(app.jobs(), APP_DATA_DIR, BUILD_CHECKPOINT_ID);
            showExport();
            app.requestRedraw();
        }

        static std::string captureDir() {
            return fs::join(APP_DATA_DIR, "capture/");   // i18n-exempt: a folder name
        }

        bool sessionHasCaptures(const std::string &session) const {
            for (const fs::Entry &e: fs::listDir(captureDir())) {
                if (!e.dir && !session.empty() && e.name.compare(0, session.size() + 1, session + "-") == 0) return true;
            }
            return false;
        }

        void startCaptures() {
            capturesAfter = false;
            job = Job::Captures;
            exporting = report::startCaptures(app.jobs(), APP_DATA_DIR, BUILD_CHECKPOINT_ID, exportedSession, captureDir());
        }

        void pollExport() {
            if (exporting == nullptr) return;
            showExport();
            if (exporting->now() != report::Phase::Done) {
                // the console's copy is in the journal as soon as it exists: V7 closed during the USB copy, the next
                // start finds it and Square copies it (findSavedReport)
                if (job == Job::Report && exporting->now() >= report::Phase::Local) {
                    const reportstore::Result r = exporting->get();
                    if (r.local && r.name != journal.session().report && exportedSession == journal.session().id
                        && r.name.find(exportedSession) != std::string::npos) {
                        journal.setSessionReport(r.name, reportstore::usbName(reportstore::Usb::NotTried));
                        showSession();
                    }
                }
                app.requestRedraw();
                return;
            }
            const Job was = job;
            const reportstore::Result r = exporting->get();
            const std::vector<std::string> notes = exporting->getNotes();
            exporting = nullptr;
            if (was == Job::Test) {
                testNotes = notes;
                testResult = r;
                haveTest = true;
                say("USB export test: " + std::string(notes.empty() ? "no result" : notes.back()));   // i18n-exempt: log text
                showExport();
                app.requestRedraw();
                return;
            }
            if (was == Job::Captures) {
                if (r.local || !r.name.empty()) {
                    lastCaptures = r;
                    haveCaptures = true;
                    say("frame captures " + report::describe(r));   // i18n-exempt: log text
                }
                job = Job::Report;
                showExport();
                app.requestRedraw();
                return;
            }
            lastReport = r;
            haveReport = true;
            say("report " + report::describe(lastReport));   // i18n-exempt: log text
            if (lastReport.local && lastReport.name.find(exportedSession) != std::string::npos && exportedSession == journal.session().id) {
                journal.setSessionReport(lastReport.name, reportstore::usbName(lastReport.usb));
            }
            // NG18-FIX3: the frames follow the report, as their own file (also when the report's USB copy failed: the
            // console keeps both)
            if (capturesAfter) {
                startCaptures();
            } else if (retryCapturesAfter) {
                retryCapturesAfter = false;
                job = Job::Captures;
                exporting = report::retryCopy(app.jobs(), lastCaptures);
            }
            showSession();
            showExport();
            app.requestRedraw();
        }

        // NG17-FIX3: the session's report saved on the console but not (known to be) on a USB drive: Square copies it
        void findSavedReport() {
            const consoletest::Session &s = journal.session();
            const std::string dir = report::reportsDir(APP_DATA_DIR);
            // NG18-FIX3: the frames of this session kept on the console, not known to be on a drive
            if (!s.id.empty()) {
                for (const std::string &name: reportstore::listLocal(dir)) {
                    if (reportstore::isCaptures(name) && name.find(s.id) != std::string::npos) {
                        if (loadSaved(name, lastCaptures)) haveCaptures = true;
                        break;
                    }
                }
            }
            std::string name = s.report;
            if (name.empty() && s.id.empty() && journal.done() == 0) {
                // NG18-FIX3: nothing of this build yet (a new build): the newest report kept on the console (any build's)
                for (const std::string &n: reportstore::listLocal(dir)) {
                    if (!reportstore::isCaptures(n)) {
                        name = n;
                        break;
                    }
                }
            } else if (name.empty() || s.reportState == reportstore::usbName(reportstore::Usb::Synced)) {
                return;
            }
            if (name.empty()) return;
            reportstore::Result r;
            if (!loadSaved(name, r)) return;
            lastReport = r;
            haveReport = true;
            exportedSession = s.id;
            say("report " + r.name + " is on the console, not known to be on a USB drive: Square copies it");   // i18n-exempt: log text
        }

        // a report kept on the console (NG18-FIX3: it was read whole with a 64 MB limit and hashed here, on the main
        // thread; now only its size: the USB copy on the worker reads it and takes its SHA-256)
        bool loadSaved(const std::string &name, reportstore::Result &r) {
            r = reportstore::Result();
            r.name = name;
            r.localPath = report::reportsDir(APP_DATA_DIR) + name;
            const int64_t bytes = fs::fileSize(r.localPath);
            if (bytes < 0) {
                say("report " + name + " is not on the console");   // i18n-exempt: log text
                return false;
            }
            r.local = true;
            r.bytes = (size_t) bytes;
            r.usb = reportstore::Usb::NotTried;
            return true;
        }

        // Square: the USB copy of the newest report again when only that failed; otherwise a new report
        void exportOrRetry() {
            if (exporting != nullptr || capturesAfter) {
                showExport();
                return;
            }
            const std::string session = journal.session().id;
            const bool reportFailed = haveReport && lastReport.local && lastReport.usb != reportstore::Usb::Synced
                                      && lastReport.name.find(session) != std::string::npos;
            const bool capturesFailed = haveCaptures && lastCaptures.local && lastCaptures.usb != reportstore::Usb::Synced
                                        && !session.empty() && lastCaptures.name.find(session) != std::string::npos;
            if (reportFailed || capturesFailed) {
                exportedSession = session;
                job = reportFailed ? Job::Report : Job::Captures;
                retryCapturesAfter = reportFailed && capturesFailed;
                say((reportFailed ? "report " + lastReport.name : "frame captures " + lastCaptures.name)   // i18n-exempt: log text
                    + ": USB copy tried again");   // i18n-exempt: log text
                exporting = report::retryCopy(app.jobs(), reportFailed ? lastReport : lastCaptures);
                showExport();
                return;
            }
            exportReport();
        }

        // One file with this build's runs and logs (app/diagnostics_export.h): kept in V7's data and, with a USB drive,
        // written there and read back. false: not on a USB drive (exported says why).
        static std::string jsonEscape(const std::string &text) {
            std::string escaped;
            for (char ch: text) {
                if (ch == '"' || ch == '\\') escaped += '\\';
                if ((unsigned char) ch >= 0x20) escaped += ch;
            }
            return escaped;
        }

        bool exportReport(bool withCaptures = true) {
            using report::File;
            if (exporting != nullptr || capturesAfter) return false;   // one at a time; its state is on screen
            // i18n-exempt-begin: the report's contents
            // the host names of the user's sources: masked wherever they stand alone, not only inside URLs
            std::vector<std::string> hosts;
            for (const iptv::Profile &p: app.profiles().profiles()) {
                for (const std::string *address: {&p.server, &p.playlistUrl}) {
                    const std::string h = report::hostOf(*address);
                    if (!h.empty()) hosts.push_back(h);
                }
            }
            std::string summary, json = "{\n \"build\": \"" BUILD_CHECKPOINT_ID "\",\n \"version\": \"" BUILD_PACKAGE_VERSION "\",\n";
            summary += diag::format("V7 Player validation report\nbuild %s (%s), firmware %s, %s, written %s\nmedia: %s, %zu "
                                    "missing, %zu wrong size\nsession %s (%s, %s)\n\n", BUILD_CHECKPOINT_ID, BUILD_PACKAGE_VERSION,
                                    sysinfo::firmwareVersion().c_str(), sysinfo::proConsole() ? "PS4 Pro" : "base PS4",
                                    clockx::localTime().c_str(), media.empty() ? "no USB media folder" : bench::media::FOLDER,
                                    mediaStatus.missing.size(), mediaStatus.wrongSize.size(),
                                    journal.session().id.empty() ? "-" : journal.session().id.c_str(),
                                    journal.session().scope.empty() ? "-" : journal.session().scope.c_str(),
                                    consoletest::sessionStatusName(journal.session().status));
            json += diag::format(" \"session\": \"%s\",\n \"scope\": \"%s\",\n \"session_status\": \"%s\",\n",
                                 journal.session().id.c_str(), journal.session().scope.c_str(),
                                 consoletest::sessionStatusName(journal.session().status));
            json += diag::format(" \"firmware\": \"%s\",\n \"console\": \"%s\",\n \"media_ok\": %s,\n",
                                 sysinfo::firmwareVersion().c_str(), sysinfo::proConsole() ? "pro" : "base",
                                 !media.empty() && mediaStatus.problems() == 0 ? "true" : "false");
            const State order[] = {State::Passed, State::Warning, State::Failed, State::Crashed, State::TimedOut,
                                   State::Interrupted, State::Skipped, State::Unsupported, State::Waiting};
            // NG26-FIX2: the current product's steps of this session's scope give its counts and its verdict; the
            // historical comparisons (older engines replayed on purpose) are counted and listed apart, with their own
            // results and criteria, and never in the verdict
            const Mode scope = hasSession() ? modeOf(journal.session().scope) : mode;
            const std::vector<std::string> inScope = stepsOf(scope);
            const consoletest::Tally cur = consoletest::tally(journal, currentOf(scope));
            const consoletest::Tally old = consoletest::tally(journal, historicalOf(scope));
            std::vector<std::string> allOld;
            for (const Step &st: steps()) {
                if (historical(st.play)) allOld.push_back(st.id);
            }
            const consoletest::Tally oldAll = consoletest::tally(journal, allOld);
            const consoletest::Verdict verdict = consoletest::verdict(cur);
            auto totalsText = [&order](const consoletest::Tally &t) {
                std::string out;
                for (State st: order) {
                    out += diag::format(" %s %d,", st == State::Waiting ? "not tested" : consoletest::stateName(st), t.of(st));
                }
                if (!out.empty()) out.pop_back();
                return out;
            };
            auto totalsJson = [&order](const consoletest::Tally &t) {
                std::string out = diag::format("{\"steps\": %d", t.steps);
                for (State st: order) {
                    out += diag::format(", \"%s\": %d", st == State::Waiting ? "not tested" : consoletest::stateName(st), t.of(st));
                }
                return out + "}";
            };
            summary += diag::format("VERDICT (current product, %s scope): %s\n", journal.session().scope.empty() ? "-"
                                    : journal.session().scope.c_str(), consoletest::verdictName(verdict));
            summary += diag::format("Totals (current product, %d steps of this scope):", cur.steps) + totalsText(cur) + "\n";
            summary += diag::format("Historical comparisons (older engines replayed on purpose; NEVER counted in the "
                                    "totals or the verdict above): %d in this scope:", old.steps) + totalsText(old) + "\n";
            summary += diag::format("(Historical comparisons run in their own scope, R3; all %d of them, whatever scope "
                                    "ran them, are listed in the last section with their own results and criteria.)\n",
                                    oldAll.steps);
            json += diag::format(" \"verdict\": \"%s\",\n \"verdict_counts\": \"current product steps of this scope only; "
                                 "historical comparisons never\",\n \"totals\": {\"current\": %s, \"historical\": %s},\n",
                                 consoletest::verdictName(verdict), totalsJson(cur).c_str(), totalsJson(old).c_str());
            summary += "(Steps of other scopes count as not tested and are not in the verdict: Endurance runs with R1. "
                       "Playback steps are judged on the new "
                       "pictures that reached the screen's swaps, not on HDMI scanout: what a viewer sees still needs a "
                       "look. NG17-FIX1: off rhythm counts a picture held 3/4 refresh or more beyond its timestamps unless "
                       "it was held exactly the refreshes its own rate needs on this screen, e.g. 1 or 2 for 50 fps at "
                       "59.94 Hz; those are listed apart. Drops and the first 5 seconds count as before.)\n";
            summary += "(NG17-FIX3: each step's \"judged on\" says what its verdict rests on. A passed playback step "
                       "means its pictures came in time, never that they looked right: picture quality has its own steps "
                       "(motion-quality) and the capture steps' frames, looked at on the PC.)\n";
            json += " \"steps\": [\n";
            bool firstJson = true;
            auto listed = [](const char *c) {
                return std::any_of(std::begin(CATEGORIES), std::end(CATEGORIES),
                                   [c](const char *k) { return strcmp(k, c) == 0; });
            };
            std::vector<const char *> groups(std::begin(CATEGORIES), std::end(CATEGORIES));
            groups.push_back("other");
            for (const char *c: groups) {
                const bool other = strcmp(c, "other") == 0;
                bool any = false;
                for (const Step &st: steps()) {
                    const char *own = category(st.id);
                    if (historical(st.play)) continue;   // NG26-FIX2: their own section below
                    if (other ? listed(own) : strcmp(own, c) != 0) continue;
                    if (!any) {
                        summary += std::string("\n== ") + c + "\n";
                        any = true;
                    }
                    const State state = journal.state(st.id);
                    const std::string stateText = state == State::Waiting ? "not tested" : consoletest::stateName(state);
                    std::string detail = report::maskForReport(journal.detail(st.id), hosts);
                    const char *judged = judgedOn(st.id, st.measure != nullptr);
                    const bool here = std::find(inScope.begin(), inScope.end(), st.id) != inScope.end();
                    // NG20-FIX1: the detail outside diag::format (2048 bytes): NG20's SUMMARY.txt cut play-colour-p3-screen's
                    summary += diag::format("  %-22s %-12s ", st.id, stateText.c_str()) + detail + " [judged on " + judged
                               + "]" + (here ? "" : " (not in this scope)") + "\n";
                    // NG20-FIX1: the detail outside diag::format as well (a long one would have cut the JSON)
                    json += diag::format("%s  {\"id\": \"%s\", \"kind\": \"current\", \"counts_toward_verdict\": %s, "
                                         "\"in_scope\": %s, \"category\": \"%s\", \"judged_on\": \"%s\", \"state\": \"%s\", "
                                         "\"detail\": \"", firstJson ? "" : ",\n", st.id, here ? "true" : "false",
                                         here ? "true" : "false", own, judged, stateText.c_str())
                            + jsonEscape(detail) + "\"}";
                    firstJson = false;
                }
            }
            // NG26-FIX2: the historical comparisons, each with its own result, criteria, what it replays and the
            // current step it is compared with (that step's result beside it)
            summary += "\n== historical comparisons (older engines replayed on purpose; NOT the current product, NEVER "
                       "counted in the totals or the verdict)\n";
            for (const Step &st: steps()) {
                if (!historical(st.play)) continue;
                const State state = journal.state(st.id);
                const std::string stateText = state == State::Waiting ? "not tested" : consoletest::stateName(state);
                const std::string detail = report::maskForReport(journal.detail(st.id), hosts);
                const char *judged = judgedOn(st.id, st.measure != nullptr);
                const std::string with = comparedWith(st.id);
                const State withState = with.empty() ? State::Waiting : journal.state(with);
                const std::string withText = withState == State::Waiting ? "not tested" : consoletest::stateName(withState);
                const bool here = std::find(inScope.begin(), inScope.end(), st.id) != inScope.end();
                summary += diag::format("  %-22s %-12s ", st.id, stateText.c_str()) + detail + " [judged on " + judged
                           + "; replays " + replays(st.play) + "; compared with " + (with.empty() ? "-" : with) + ": "
                           + withText + "]" + (here ? "" : " (not in this scope: R3 runs it)") + "\n";
                json += diag::format("%s  {\"id\": \"%s\", \"kind\": \"historical\", \"counts_toward_verdict\": false, "
                                     "\"in_scope\": %s, \"category\": \"historical\", \"original_category\": \"%s\", "
                                     "\"judged_on\": \"%s\", \"replays\": \"%s\", \"compared_with\": \"%s\", "
                                     "\"compared_with_state\": \"%s\", \"state\": \"%s\", \"detail\": \"",
                                     firstJson ? "" : ",\n", st.id, here ? "true" : "false", category(st.id), judged,
                                     replays(st.play), with.c_str(), withText.c_str(), stateText.c_str())
                        + jsonEscape(detail) + "\"}";
                firstJson = false;
            }
            json += "\n ]\n}\n";
            const gpu::PainterStats g = app.gpuDrawing();
            const Settings &set = app.settings().get();
            std::string config = diag::format("picture %d, motion target %s, language %s; automatic: hardware decoding "
                                              "%s, GPU drawing %s%s\nscreen %.2f Hz, %s\nGPU drawing state %d%s%s\n",
                                              set.pictureRestoration,
                                              enhance::smoothId(enhance::clampSmooth(set.motionSmoothing)), set.language.c_str(),
                                              set.hwDecode ? "on" : "off (crash guard)",
                                              set.gpuDrawing ? "on" : "off (crash guard)",
                                              set.hwDecodeExtended ? "" : ", extended mode off (crash guard)",
                                              enhance::Control::get().stats().screenHz, threads::describe().c_str(),
                                              (int) g.state, g.reason.empty() ? "" : ": ", g.reason.c_str());
            // i18n-exempt-end
            // i18n-exempt-begin: names in the report
            std::vector<File> files = {{"SUMMARY.txt", summary}, {"results.json", json},
                                       {"config.txt", report::maskForReport(config, hosts)}};
            // NG17-FIX3: this session's captured frames. NG18-FIX3: only their index (.txt) here; the pixels go in their
            // own ZIP after the report (report::startCaptures), so the report stays small whatever was captured
            const std::string mine = journal.session().id + "-";
            for (const fs::Entry &e: fs::listDir(captureDir())) {
                std::string data;
                if (!e.dir && mine.size() > 1 && e.name.compare(0, mine.size(), mine) == 0 && e.name.size() > 4
                    && e.name.compare(e.name.size() - 4, 4, ".txt") == 0 && fs::readFile(captureDir() + e.name, data, 1u << 20)) {
                    files.push_back({"capture/" + e.name, std::move(data)});
                }
            }
            // i18n-exempt-end
            exportedSession = journal.session().id;
            job = Job::Report;
            haveTest = false;
            capturesAfter = withCaptures && sessionHasCaptures(exportedSession);
            if (!withCaptures) say("report without the frame captures (R2)");   // i18n-exempt: log text
            exporting = report::start(app.jobs(), APP_DATA_DIR, BUILD_CHECKPOINT_ID, "Validation-Report",   // i18n-exempt: a file name part
                                      exportedSession, std::move(files), true, hosts);
            showExport();
            app.requestRedraw();
            return true;
        }
    };
}

namespace screens {
    Screen *makeConsoleTest(App &app) { return new ConsoleTestScreen(app); }
}
