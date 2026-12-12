// What the video processing does with each picture.
//
//   Settings   what the user asked for (Original = nothing: mpv's filter chain is empty then)
//   Control    shared between the app (settings, dropped frames, statistics) and the filter (session.h). It lives as
//              long as the app: mpv creates the filter again after every seek.
//   instants() when pictures are shown between two source pictures
//
// NG15: one fixed configuration. Motion smoothing always runs at PLAYBACK_QUALITY and at the cadence asked for: it never
// steps down to a cheaper quality or a lower rate (NG5-NG13's ladder is gone). What it could not make in time is
// counted (Stats: substitutes, live misses, mpv's waits and drops) and reported, never hidden. Above 720p it needs the
// graphics processor (NG13-FIX3 / NG14-FIX3 console runs: the processor alone cannot keep 1080p film at the screen's
// rate); without it the video plays at its own cadence and says why (Idle::NeedsGpu).
//
// Motion smoothing counts as generated only what PairMotion::render() made. Everything else is a repeat.

#ifndef PS4IPTV_PLAYER_ENHANCE_PIPELINE_H
#define PS4IPTV_PLAYER_ENHANCE_PIPELINE_H

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include "motion.h"
#include "restoration.h"

namespace enhance {

    // NG26-FIX2: the user's interpolation target, in the order the settings show it. NG15-NG26's third choice, Match
    // Screen (the measured refresh rate), is gone: the PS4 sends 59.94 Hz to the TV whatever the panel can show (a
    // 100/120/144 Hz TV or monitor does not raise it), so it always equalled 60 FPS, and V7 never asks for another
    // output rate. Saved Match Screen choices became 60 FPS (storage/settings_store.cpp).
    enum class Smooth {
        Off,       // the source's own cadence
        Fixed50,   // 50 pictures a second: twice PAL's 25, the even cadence of 25 fps TV and film
        Fixed60    // 60 pictures a second, on the console's own output timing (59.94 Hz: 60000/1001)
    };

    constexpr double FIXED_60_HZ = 60000.0 / 1001.0;
    constexpr double FIXED_50_HZ = 50.0;

    // NG26-FIX2: the rate a target makes pictures at, on a screen measured at screenHz (0 = not known yet):
    //   60 FPS: 60000/1001, the console's own "60 Hz" output timing (59.94 Hz; RefreshMeter reads every 60 Hz output
    //           as that, and NG15's 60 FPS and Match Screen both used it on the console);
    //   50 FPS: 50 (shown on a 59.94 Hz output for one or two refreshes each: its cadence, not a fault);
    //   never more than a known output shows (a 50 Hz output gets 50 for 60 FPS): pictures nobody sees are not made.
    // Off: 0. Sources above MAX_SMOOTH_FPS are never smoothed whatever the target (they keep their own rate).
    double targetHz(Smooth mode, double screenHz);

    // NG15: the one quality of motion smoothing. High: the console keeps it at 0 drops on 1080p film at 59.94 with the
    // graphics processor (NG13-FIX3 play-gpu-screen, play-gpu-live); Low saves 0.05 dB of nothing visible.
    constexpr Quality PLAYBACK_QUALITY = Quality::High;

    // NG15: largest picture smoothed without the graphics processor (720p: play-live-720 kept 0 drops at full quality
    // on the processor alone; 1080p film did not, at any quality).
    constexpr long MAX_PROCESSOR_PIXELS = 1280L * 720L;

    struct Settings {
        bool restore = false;   // NG18 Picture Restoration
        Smooth smooth = Smooth::Off;
        bool live = false;
        // Not a user's choice since NG18 (Picture Sports is gone): the broadcast rule of motion reconstruction for a
        // stream that is not live (live streams always have it). Only Validation steps NG7-NG17 played with Sports.
        bool sports = false;

        bool any() const { return restore || smooth != Smooth::Off; }
    };

    // NG18: what restores a picture (the GPU painter). Only the feeder thread calls restore().
    struct RestoreJob {
        Image from, out;                 // the decoded picture (its key set), and the frame for the result
        restoration::Strength strength;
        double *waited = nullptr;        // adds the seconds this thread only waited for the graphics processor
        double *work = nullptr;          // adds the seconds from sending its commands until their end was seen
    };

    class Restorer {
    public:
        virtual ~Restorer() = default;

        // true: out holds the restored picture. false: nothing usable was made (stopped, or restoration is off);
        // usable() then says whether it may work again.
        virtual bool restore(const RestoreJob &job, const Stop *stop) = 0;

        virtual bool usable() const = 0;   // it restores (checking or working)
    };

    struct Rung {
        Settings settings;
        Quality quality = PLAYBACK_QUALITY;   // of the smoothing
    };

    // One source picture's share of the work, known when the last of its pictures is taken (statistics only).
    struct Sample {
        double interval = 0;   // seconds to the next source picture
        double waited = 0;     // seconds mpv waited for it
        double work = 0;       // seconds of one thread
        int threads = 1;       // that share such work
        bool missedDeadline = false;

        // 1 = the threads are busy all the time
        double load() const { return interval > 0 && threads > 0 ? work / (interval * threads) : 0; }

        // a wait worth counting: over 15 % of a source picture's time, never less than 2 ms
        static bool noticeable(double waited, double interval);
    };

    // The times of one kind of work: a histogram with steps of 10 %, so no memory is needed while it runs.
    class Timings {
    public:
        void add(double ms);

        uint64_t count() const { return n; }

        double mean() const { return n > 0 ? total / (double) n : 0; }

        double worst() const { return most; }

        // the time that this share (0..1) of them stayed within; at most 10 % too high, never above the worst
        double percentile(double share) const;

    private:
        static constexpr int BINS = 112;       // 0.02 ms .. about 800 ms
        uint32_t bins[BINS] = {};
        uint64_t n = 0;
        double total = 0, most = 0;
    };

    enum class Idle {          // why motion smoothing (or everything) does nothing at the moment
        None,
        Format,                // not 8-bit 4:2:0, or larger than 1080p
        Interlaced,
        AlreadySmooth,         // more than 31 pictures a second
        NeedsGpu,              // larger than 720p and the graphics processor cannot draw (MAX_PROCESSOR_PIXELS)
        Memory,
        Unavailable,           // mpv refused the filter, or the processor cannot run it
        Large,                 // NG28: larger than 1920x1088: the graphics processor did not halve it (colour_plan.h)
        Paused                 // the user's comparison shows the original
    };

    struct Stats {
        bool running = false;  // the filter exists and sees pictures
        Settings wanted, active;
        Quality quality = PLAYBACK_QUALITY;
        Idle idle = Idle::None;
        bool bypass = false;
        double sourceFps = 0, outputFps = 0, screenHz = 0;   // outputFps: handed to mpv, not what the screen shows
        uint64_t input = 0, output = 0;
        uint64_t calculated = 0;     // finished by motion compensation, including queued output
        uint64_t generated = 0;      // motion-compensated frames returned to the filter graph
        uint64_t generatedHigh = 0;  // those made at full interpolation quality
        uint64_t generatedElsewhere = 0;   // those whose pixels a PictureMaker drew (the graphics processor)
        uint64_t searched = 0;             // pairs whose motion was searched (to the end)
        uint64_t searchedElsewhere = 0;    // ... whose vectors its MotionMaker found (NG9)
        uint64_t repeated = 0;       // returned source frames used in place of an interpolated frame
        uint64_t cutSubstitutes = 0; // deliberate copies at scene changes, part of repeated
        uint64_t cuts = 0;
        // NG15: pairs whose two source pictures are the same (a still scene, animation drawn on twos): the pictures
        // between them are rightly the same picture again. Not a failure of the smoothing, unlike a substitute.
        uint64_t stillPairs = 0;
        // NG17: pairs the fine cut test took for a cut that the test at 1/16 size kept as one scene (water, fire,
        // flashes, flickering lights): made pictures instead of repeated ones
        uint64_t keptScenes = 0;
        int threads = 0;             // for the pairs (one more feeds them)
        double load = 0;             // average of the last pictures, 1 = all threads are always busy
        double queued = 0, finished = 0;   // average of the last pictures: sets of pictures (one per source picture)
                                           // still in the queue when one was taken, and how many of them were ready
        double delayMs = 0;          // how far a picture waits behind the newest one that was read ahead
        uint64_t waits = 0;          // source pictures mpv had to wait for noticeably
        uint64_t drops = 0;          // frames mpv dropped while the processing ran
        uint64_t liveMisses = 0;    // source groups that used original pixels to meet a deadline
        // NG28-FIX1: film pictures not finished when they were due (pull_clock.h): the nearer source picture was shown
        // in their place (part of repeated), so mpv did not have to drop pictures to catch up
        uint64_t lateReplaced = 0;
        // NG28-FIX1: drops by mpv within DROP_AFTER_WAIT s of a noticeable wait for the processing (the rest of
        // `drops` came without one: the decoder, the network or the presentation)
        uint64_t dropsAfterWait = 0;
        int startupBuffered = 0;    // source groups ready before the first output
        int maxBuffered = 0;       // source pictures kept ahead by this filter
        Timings pair, wait, filter;  // ms: a whole pair on one thread, mpv's waits, a picture's preparation
                                     // (restoration and small copies)
        // NG18 Picture Restoration: source pictures restored / shown without it while it was wanted (no graphics
        // processor, no memory: then the whole stream stays without), the GPU's ms a picture, and the last strength
        uint64_t restored = 0, unrestored = 0;
        // NG18-FIX1: source pictures that measured clean (nothing to correct): shown exactly as decoded, as restoration
        // asks, with no work for the graphics processor. Neither restored nor shown without it.
        uint64_t clean = 0;
        Timings restore;
        restoration::Strength strength;
        restoration::Defects defects;
        Timings firstPhase;        // ms to the first successfully reconstructed frame of a pair
        double stepMs[STEPS] = {};   // average of every step of a pair
    };

    class Control {
    public:
        static Control &get();

        // from the app
        void setSettings(const Settings &wanted);

        void setBypass(bool original);   // quick comparison: pictures pass through untouched

        void setScreenHz(double hz);     // 0 = not known

        void newVideo();                 // the counters start again

        // dropped by mpv since the last call; now: monotonic seconds (NG28-FIX1: drops soon after a wait are told apart)
        void addDropped(int frames, double now = -1);

        static constexpr double DROP_AFTER_WAIT = 1.0;   // seconds (the player asks for mpv's drops about every 0.5 s)

        // NG28-FIX1, from the filter: mpv waited noticeably for a picture at `when` (monotonic seconds)
        void noteWait(double when) { lastWait.store(when); }

        // Draws the pictures of motion smoothing if it can. It must live as long as the app. nullptr: nothing does
        void setMaker(PictureMaker *maker) { pictureMaker.store(maker); }

        // NG15: a maker is set and still draws (not stopped by its own guards): MAX_PROCESSOR_PIXELS
        bool makerDraws() const {
            PictureMaker *m = pictureMaker.load();
            return m != nullptr && m->drawing();
        }

        PictureMaker *maker() const { return pictureMaker.load(); }

        // NG18: restores pictures (the painter) while it is set; nullptr: nothing does (then nothing is restored)
        void setRestorer(Restorer *r) { pictureRestorer.store(r); }

        Restorer *restorer() const { return pictureRestorer.load(); }

        // NG11: makes a frame with the properties of `like` (the filter's frame) for a w x h picture in memory the
        // graphics processor uses where it is; kind: gpu::FramePool::Kind. nullptr: not possible now (then the filter
        // makes it, as before). Set by the app; it must live as long as the app.
        using FrameFactory = void *(*)(void *like, int width, int height, int kind);

        void setFrameFactory(FrameFactory f) { frameFactory.store(f); }

        FrameFactory factory() const { return frameFactory.load(); }

        Stats stats() const;

        // from the filter
        uint64_t beginSession(Idle idle, int threads);
        void endSession(uint64_t session);

        Rung active(bool &bypass, double &screenHz);

        // the statistics of one source picture's work
        void report(const Sample &sample, uint64_t session = 0);

        // a pair that was made (its time, and that of every step)
        void pairDone(double ms, const double *stepSeconds, uint64_t session, double firstPhaseMs = 0);

        template<typename F>
        void update(F f) {
            std::lock_guard<std::mutex> l(mutex);
            f(s);
        }

        template<typename F>
        void updateForSession(uint64_t session, F f) {
            std::lock_guard<std::mutex> l(mutex);
            if (session == currentSession) {
                f(s);
            }
        }

    private:
        mutable std::mutex mutex;
        Stats s;
        uint64_t pairs = 0;
        uint64_t currentSession = 0;
        std::atomic<PictureMaker *> pictureMaker{nullptr};
        std::atomic<Restorer *> pictureRestorer{nullptr};
        std::atomic<FrameFactory> frameFactory{nullptr};
        std::atomic<double> lastWait{-1e9};
    };

    struct Instant {
        double time = 0;
        double phase = 0;      // 0 = the first picture itself
    };

    constexpr double MAX_SMOOTH_FPS = 31, MAX_GAP = 0.2;   // seconds between two pictures of one stretch

    // The pictures to show from `first` up to (not including) `second`. hz = the screen's measured rate (0: not known
    // yet); the pictures are made at targetHz(mode, hz). grid = the next free moment of that rate (NaN: starts at
    // `first`), kept between calls.
    std::vector<Instant> instants(double first, double second, Smooth mode, double hz, double &grid, double sourceHz = 0);

    // the pace of the pictures: the average of the last intervals, 0 until there are 8 regular ones
    class Cadence {
    public:
        // false: a gap (seek, missing timestamps, longer than MAX_GAP or backwards): what came before does not count
        bool add(double pts, double maxGap = MAX_GAP);

        void reset();

        double fps() const;

    private:
        double last = 0, intervals[16] = {};
        bool started = false;
        int count = 0, next = 0;
    };
}

#endif // PS4IPTV_PLAYER_ENHANCE_PIPELINE_H
