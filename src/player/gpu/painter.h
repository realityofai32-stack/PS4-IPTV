// The last step of motion smoothing on the graphics processor (paint.cl). It draws exactly the pixels that the
// processor's code draws, or nothing: then the calling thread draws the picture itself.
//
//   Checking   The first pictures are drawn by both and compared byte for byte. Only the processor's are shown.
//   Working    The graphics processor's are shown. One of every RECHECK is compared as before.
//   Slow       They took longer than is useful. Not used again until the next open(): nothing is wrong with it.
//   Broken     A wrong pixel, a refused command, or work that did not end. Nothing is sent any more. After work that did
//              not end its memory is kept until the app ends, because the graphics processor may still use it.
//
// The app's own drawing uses the same queue. So a picture is sent in SLICES, the next one when the last is done, and
// only a few pictures at a time. When those would take too long, the calling thread drew its picture itself (NG17;
// NG17-FIX1 waits for its turn instead, see below).
//
// A source picture is copied once for all pictures made from it (Image::key). Any number of threads may call paint().
//
// NG11: with a FramePool (setFramePool) sources that lie in it are read where they are (no copy in), and a picture whose
// frame lies in it is drawn straight into that frame (no copy out), except the ones it compares.
//
// NG9: it also searches the motion between two pictures (motion.cl, painter_motion.cpp), when setMotionSearch(true)
// came before open(): exactly the vectors of PairMotion's own search, or none. Its states follow those of the drawing
// (MotionState), with its own checks. The sources it copies are the ones the drawing uses afterwards.
//
// NG17-FIX1: a picture or a pair that finds no place (for a picture: also NG17's limit, LONGEST_WAIT of work before
// it) waits for one, in the order they came (it was given to the processor before: on the console's demanding scenes that work starved the threads that feed the graphics
// processor, which then idled while more work fell back, until playback broke down). The processor still draws and
// searches what the graphics processor cannot (Slow, Broken, a size it does not do, a seek). A thread that waits for
// the graphics processor's work, and sends it the next, runs at the app's default priority meanwhile
// (threads::Prompt). setFix1Scheduling(false) brings NG17's way back, for the Validation's before steps only.
//
// NG18: it also restores source pictures (restore.cl, painter_restore.cpp; enhance::Restorer): one picture in, its
// restored picture out, in turn with the drawing (the same places and waiting line). Its states are its own
// (RestoreState): the first RESTORE_CHECKS pictures, and one of every RESTORE_RECHECK, have some of their rows compared
// with the processor's twin (restoration.cpp) before they are shown; a wrong pixel ends it for this run of the app.
// The processor never restores whole pictures itself (far too slow): without the graphics processor nothing is.
//
// NG18-FIX2: restoration has its own turn: it takes any free place, without the drawing's line and LONGEST_WAIT (an
// estimate made of drawing pictures: busy x their average), and the drawing's estimate counts only drawing pictures.
// The single feeder thread restores every source before its pairs can be searched and drawn, so its waiting held up
// everything after it (the NG18-FIX1 console run: restoration waited p50 14 / p95 28 ms at 24 -> 60 fps, the 24 fps
// budget ran out). It is sent in slices again, each waited for (NG18-FIX1 sent one ~8 ms block that the drawing's
// slices and the motion search's chunks queued behind): the fine stage in RESTORE_SLICES row slices, then the coarse
// stage in one. The graphics processor's clock is kept per stage.
//
// NG18-FIX4: the drawing's estimate (LONGEST_WAIT) is made of the graphics processor's own clock for a picture once its
// rate is known (stamps around each slice, as the restoration's), not of the time from sending to seeing the end: that
// time also held the restoration and motion search work queued before it (the NG18-FIX2 console run: 15.8 ms for ~5 ms
// of drawing), so no more than two pictures were drawn at once, 184 waited for a place up to 41 ms, and 24 -> 60 fps
// restored film dropped 16 pictures. While restoration is on, drawing pictures leave it one place (only the feeder
// restores, one picture at a time), so it never waits behind them. TOO_SLOW judges a picture's own time: its whole time
// without the work of others queued before its slices.

#ifndef PS4IPTV_PLAYER_GPU_PAINTER_H
#define PS4IPTV_PLAYER_GPU_PAINTER_H

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "../enhance/motion.h"
#include "../enhance/pipeline.h"
#include "device.h"
#include "frame_pool.h"
#include "motion_plan.h"
#include "pm4.h"

namespace gpu {

    enum class PainterState { Closed, Checking, Working, Slow, Broken };

    // NG17-FIX1's scheduling (see above). On in playback; off only for the Validation's before steps (no setting).
    void setFix1Scheduling(bool on);

    bool fix1Scheduling();

    struct PainterStats {
        PainterState state = PainterState::Closed;
        std::string reason;            // Slow, Broken, or why it could not be opened
        uint64_t drawn = 0;            // pictures of the graphics processor that were shown
        uint64_t compared = 0;         // ... that were compared with the processor's, all bytes equal
        uint64_t busy = 0;             // left to the processor: too much to do already
        uint64_t unsupported = 0;      // ... a size or kind it does not draw
        uint64_t stopped = 0;          // given up for a seek or the end
        uint64_t copied = 0, reused = 0;   // source pictures copied to it / already there
        uint64_t inPlace = 0;              // NG11: ... read where they are (frames of the pool): copies not made
        uint64_t direct = 0;               // NG11: pictures drawn straight into their frame: copies out not made
        enhance::Timings whole, work, upload, download;   // ms: a whole picture, the commands of one (from sending to
                                                          // seeing their end, all slices), and the copies
        // NG17-FIX1, ms a picture: waited for a place (only pictures that waited, also those a stop ended), and the end of its slices seen late
        // (each slice: from the last look that saw it running to the look that saw its end; the whole picture's sum)
        enhance::Timings queued, notice;
        enhance::Timings gpu;          // NG18-FIX4: ms of the graphics processor's own clock a picture (its rate known)
    };

    // NG18 restoration: Off = not open; Broken = a wrong pixel, a refused command, or work that did not end
    enum class RestoreState { Off, Checking, Working, Broken };

    const char *restoreStateName(RestoreState s);

    struct RestoreStats {
        RestoreState state = RestoreState::Off;
        std::string reason;
        uint64_t restored = 0;          // pictures restored and shown
        uint64_t compared = 0;          // ... of them whose sample rows were compared with the processor's (all equal)
        uint64_t unsupported = 0;       // a size or kind it does not restore
        uint64_t stopped = 0;           // given up for a seek or the end
        uint64_t inPlace = 0, copied = 0;   // sources read where they are (pool) / copied in
        uint64_t direct = 0;            // results written straight into their frame (no copy out)
        enhance::Timings work, whole, queued;   // ms: the commands (sent until done), the whole call, waited for a place
        enhance::Timings gpu;           // NG18-FIX1: ms of the graphics processor's own clock (once its rate is known)
        enhance::Timings gpuFine, gpuCoarse;   // NG18-FIX2: ... of the fine stage (all its slices) and the coarse one
    };

    // the motion search: Off = not asked for (setMotionSearch), not open, or no memory; else as PainterState
    enum class MotionState { Off, Checking, Working, Slow, Broken };

    const char *motionStateName(MotionState s);

    struct MotionStats {
        MotionState state = MotionState::Off;
        std::string reason;            // Off, Slow or Broken
        uint64_t used = 0;             // pairs whose vectors came from the graphics processor
        uint64_t compared = 0;         // pairs it searched while the processor did as well: every vector and cost equal
        // NG25: pairs started on the graphics processor, the periodic re-checks among them (one in MOTION_RECHECK,
        // counted by start: deterministic) and those of them compared equal (part of `compared`)
        uint64_t started = 0, rechecks = 0, rechecked = 0;
        uint64_t busy = 0;             // left to the processor: all its places in use, or no source picture free
        uint64_t unsupported = 0;      // ... a size or kind it does not search
        uint64_t stopped = 0;          // given up for a seek or the end
        uint64_t submissions = 0, dispatches = 0;
        // ms per pair. all = in flight (the graphics processor's work by its own clock: `gpu`, and `queue`: the rest of
        // the time a submission was out, waiting behind other work and until its end was seen) + copies + the
        // processor's part while nothing was in flight + `rest` (submitting, locks). `processor` is all of the
        // processor's part, some of it while a submission was in flight (two at a time).
        enhance::Timings whole, gpu, queue, copies, processor, rest;
        // NG17-FIX1, ms a pair: waited for a place (only pairs that waited, also those a stop ended), and ends of its submissions seen late (the
        // sum of each one's time between the last look that saw it running and the look that saw its end): part of
        // `queue`, the rest of which is waiting behind other work
        enhance::Timings queued, notice;
        // the graphics processor's work in all measured pairs (ms), by stage and by program
        double stageMs[motionplan::STAGES] = {};
        double kernelMs[motionplan::KERNELS] = {};
        uint64_t kernelDispatches[motionplan::KERNELS] = {};
        uint64_t measured = 0;         // pairs with times of the graphics processor's clock
        double clockHz = 0;            // that clock's rate, measured against the processor's (0 = not yet)
        double roundTripMs = 0;        // an empty submission, sent until its end was seen: p50 (measureClock)
    };

    // a line for the log: what it did, and its times (ms per pair)
    std::string motionSummary(const MotionStats &s);

    // a line for the log: the graphics processor's work per measured pair, by stage and by program
    std::string motionStages(const MotionStats &s);

    class Painter : public enhance::PictureMaker, public enhance::Restorer {
    public:
        static constexpr int SLICES = 4;
        static constexpr int CHECKS = 24;            // compared before one is shown
        static constexpr uint64_t RECHECK = 240;
        static constexpr int JOBS = 4;               // pictures at a time
        static constexpr int FRAMES = 8;             // source pictures it remembers (five pairs at once read six)
        static constexpr double TIMEOUT = 1.0;       // seconds for one slice, and at least ...
        static constexpr int TIMEOUT_LOOKS = 500;    // ... so often looked at: the clock may jump (rest mode)
        // a picture expected to wait longer does not start: NG17 (and setFix1Scheduling(false)) drew it on the
        // processor, NG17-FIX1 waits until the work before it is less
        static constexpr double LONGEST_WAIT = 0.020;
        static constexpr double TOO_SLOW = 0.030;    // average seconds for a whole picture

        explicit Painter(Device &device) : device(device) {}

        ~Painter() override;

        // NG11: before open(). The pool is enabled while this one is open. nullptr (the default): copies as before.
        void setFramePool(FramePool *p) { pool = p; }

        FramePool *framePool() const { return pool; }

        // NG13-FIX1: what openMotion() maps for the largest pictures (0: no plan): part of the frame pool's budget
        static size_t motionMemoryBytes();

        // Memory, the program and the driver's functions. Nothing is sent before the first paint().
        // Again after close(), or after Slow. Not after Broken.
        bool open(std::string &error);

        // Waits for running pictures, then gives the memory back (unless work never ended).
        // false: something is kept (then it stays off: Broken).
        bool close();

        PainterStats stats() const;

        // a picture the drawing and the motion search can copy: 8-bit 4:2:0 of the size w x h, whole words in a row
        static bool frameable(const enhance::Image &image, int w, int h);

        Made paint(const enhance::PaintJob &job, const enhance::Stop *stop, int &token) override;

        void checked(const enhance::PaintJob &job, int token, bool complete) override;

        // ---- NG18 restoration (painter_restore.cpp)
        static constexpr int RESTORE_CHECKS = 6;
        static constexpr uint64_t RESTORE_RECHECK = 240;
        // NG18-FIX1: the stages of one submission (painter_restore.cpp). NG18-FIX2: the fine stage in RESTORE_SLICES
        // submissions of rows, the coarse one (grids and application) in one more; a compared picture's application
        // in its own
        enum : unsigned { RESTORE_FINE = 1, RESTORE_GRIDS = 2, RESTORE_APPLY = 4 };
        static constexpr int RESTORE_SLICES = 2;
        static constexpr int RESTORE_ARGUMENT_SLOTS = 8;      // dispatches in one submission (at most 3)
        static constexpr size_t RESTORE_CODE_AT = 32 * 1024;   // in the program memory, after the drawing's program

        bool restore(const enhance::RestoreJob &job, const enhance::Stop *stop) override;

        bool usable() const override;

        RestoreStats restoreStats() const;

        // ---- the motion search (painter_motion.cpp)
        static constexpr int MOTION_JOBS = 2;            // pairs at a time
        static constexpr int MOTION_CHECKS = 8;          // pairs compared before its vectors are used
        static constexpr uint64_t MOTION_RECHECK = 120;
        static constexpr double CHUNK_SECONDS = 0.002;   // the graphics processor's work in one submission (estimated)
        static constexpr int MAX_DISPATCHES = 192;       // in one submission
        static constexpr int MAX_RUNS = 16;              // runs of one program in one submission
        // average seconds of the graphics processor's work per pair: 24 to 30 pairs a second then take 60 to 75 % of
        // it, beside the drawing
        static constexpr double MOTION_TOO_SLOW = 0.025;
        static constexpr double MOTION_TOO_LATE = 0.120; // ... average seconds of a whole pair

        // Before open(): whether it searches motion as well. Off by default.
        void setMotionSearch(bool on) { motionWanted.store(on); }

        // Before open(): when it is Slow (seconds a pair: the graphics processor's work, all of it). Tests.
        void setMotionLimits(double gpuSeconds, double wholeSeconds) {
            tooSlow = gpuSeconds;
            tooLate = wholeSeconds;
        }

        enhance::MotionMaker *motion() override { return motionWanted.load() ? &motionMaker : nullptr; }

        bool drawing() const override;

        // NG17-FIX2: the drawing or the motion search still compares its first pictures or pairs (warm_up.h)
        bool checking() const;

        MotionStats motionStats() const;

        // The rate of the graphics processor's clock, from two empty submissions `seconds` apart (the console test,
        // before it measures; the player learns it from its own submissions). Needs the motion search open.
        bool measureClock(double seconds, std::string &error);

    private:
        using Layout = FrameLayout;    // of one picture in the shared memory (and in a slot of the pool)

        struct Frame {
            uint64_t key = 0;
            uint64_t lastUse = 0;
            int users = 0;
            bool ready = false;
        };

        static constexpr size_t COMMAND_BYTES = 8 * 1024, ARGUMENT_SLOT = 256,
                ARGUMENT_BYTES = Painter::RESTORE_ARGUMENT_SLOTS * ARGUMENT_SLOT,   // NG18: 3 (the drawing's)
                LABEL_BYTES = 256, JOB_BYTES = 16 * 1024, CODE_BYTES = 64 * 1024;

        Device &device;
        FramePool *pool = nullptr;     // NG11
        bool poolEnabled = false;      // ... by this one's open(), until its close()
        mutable std::mutex mutex;      // everything below. Never held while copying or waiting for work
        std::condition_variable changed;
        PainterStats s;
        bool hung = false;             // work of this one never ended: its memory stays
        Memory control, shared;        // the program, commands, arguments and labels; pictures and vectors
        size_t frameBytes = 0, blockBytes = 0;
        Frame frames[FRAMES];
        bool used[JOBS] = {};
        bool restorePlace[JOBS] = {};  // NG18-FIX2: ... by a restoration (not in the drawing's estimate)
        int running = 0;               // calls of paint() (until checked()) that use the memory
        // NG25: pictures started (not finished): one in every RECHECK is compared. Counting finished ones at a start
        // skipped or doubled a re-check when two finished, or none, between two starts.
        uint64_t clock = 0, made = 0;
        uint32_t serial = 0;
        double average = 0.005;        // seconds of work for a picture, moving average
        double gpuAverage = 0;         // NG18-FIX4: ... of the graphics processor's own clock (0: not known yet)
        // NG17-FIX1: pictures and pairs waiting for a place, by the number they drew (the smallest goes first)
        uint64_t tickets = 0;
        std::vector<uint64_t> drawWaiting, motionWaiting, restoreWaiting;

        // NG17-FIX1: with the mutex held (l), until this one's turn has come and `free()` (a place) is true: true. False
        // when stop is set or usable() is false meanwhile. queued: seconds it waited.
        template<typename Usable, typename Free>
        bool waitTurn(std::unique_lock<std::mutex> &l, std::vector<uint64_t> &line, const enhance::Stop *stop,
                      Usable usable, Free free, double &queued);
        double wholeAverage = 0;
        int wholeCount = 0;
        std::mutex sending;            // one thread at a time gives commands to the driver

        // frames 0 .. FRAMES - 1 are its own; FRAMES + n is slot n of the pool (NG11: a source read where it is)
        uint8_t *frameData(int i) const {
            return i >= FRAMES ? pool->data(i - FRAMES) : shared.data + (size_t) i * frameBytes;
        }

        uint8_t *outData(int job) const { return shared.data + (size_t) (FRAMES + job) * frameBytes; }

        uint8_t *blockData(int job) const {
            return shared.data + (size_t) (FRAMES + JOBS) * frameBytes + (size_t) job * blockBytes;
        }

        uint8_t *jobData(int job) const { return control.data + CODE_BYTES + (size_t) job * JOB_BYTES; }

        int takeFrame(const enhance::Image &image, const Layout &layout);   // -1: none is free

        // notice: adds the seconds its end went unseen (NG17-FIX1)
        // NG18-FIX4 ticks: adds the graphics processor's clock for the slice (both stamps written)
        bool sendSlice(int job, const enhance::PaintJob &p, const Layout &layout, int from, int to, uint8_t *out,
                       int slice, double &notice, uint64_t &ticks, std::string &error);

        void fail(PainterState state, const std::string &reason);   // without the mutex

        // what one call of paint() uses. Given back at its end, also by an exception.
        struct Hold {
            Painter &painter;
            int job, frame[2] = {-1, -1};
            bool keepJob = false;      // until checked()

            Hold(Painter &painter, int job) : painter(painter), job(job) {}

            Hold(const Hold &) = delete;

            void releaseFrames();

            ~Hold();
        };

        void releaseJob(int job);

        static void copyIn(const enhance::Image &image, const Layout &layout, uint8_t *to);

        // ---- NG18 restoration
        RestoreStats rs;               // with `mutex`
        uint64_t restoreMade = 0;      // NG25: restorations started, for the re-checks (as `made`)

        // in the job's label memory: the clock at start and end (NG18-FIX4: also a drawing slice's; a place has one user)
        static constexpr size_t RESTORE_STAMPS_AT = 64;

        // the stages (RESTORE_FINE ...) in one submission, waited for (the fine stage: its row slice `slice`); ticks:
        // adds the graphics processor's clock
        bool sendRestore(int job, const enhance::RestoreJob &r, const Layout &layout, int from, uint8_t *out,
                         unsigned stages, int slice, uint64_t &ticks, double &notice, std::string &error);

        // NG18-FIX2: places in use by drawing pictures (the drawing's estimate), with the mutex
        int drawingBusy() const {
            int n = 0;
            for (int i = 0; i < JOBS; i++) n += used[i] && !restorePlace[i];
            return n;
        }

        int placesBusy() const {
            int n = 0;
            for (bool u: used) n += u;
            return n;
        }

        // NG18-FIX4: may one more drawing picture start (with the mutex)? NG17's limit on the graphics processor's own
        // estimate (the time to its end before), and a place left for the restoration while it restores (one began
        // less than RESTORING_SPAN ago: the feeder restores every source, 24 to 60 a second)
        static constexpr double RESTORING_SPAN = 0.5;
        double restoredAt = -1;        // device seconds a restoration last took a place
        bool drawingAdmitted() const {
            const int busy = drawingBusy();
            const bool restoring = restoredAt >= 0 && device.seconds() - restoredAt < RESTORING_SPAN;
            const double each = gpuAverage > 0 ? gpuAverage : average;
            return placesBusy() < JOBS && (!restoring || busy < JOBS - 1) && (busy == 0 || busy * each <= LONGEST_WAIT);
        }

        // NG18-FIX1: the coarse stage's three grids (cells, colours, corrections) of the largest picture, in the job's
        // block memory
        static size_t restoreGridBytes();

        void restoreFail(const std::string &reason);   // without the mutex: Broken for this run of the app

        // ---- the motion search
        class Motion : public enhance::MotionMaker {
        public:
            explicit Motion(Painter &painter) : painter(painter) {}

            Found estimate(Job &job, const enhance::Stop *stop, int &token) override {
                return painter.estimate(job, stop, token);
            }

            void checked(const Job &job, int token, bool same, const std::string &difference) override {
                painter.motionChecked(job, token, same, difference);
            }

        private:
            Painter &painter;
        };

        // one place for a pair: its memory and what the processor keeps of it
        struct Place {
            std::vector<motionplan::Op> before, after, work;
            std::vector<enhance::Vector> last, small;     // read back between the two halves
            std::vector<uint32_t> words;                   // one direction's words, read in one go
            int width = 0, height = 0;                     // NG10: the size of its last pair
            uint32_t epoch = 0;                            // ... and the mark of its handed on words
        };

        // one submission: some of Place::work
        struct Chunk {
            size_t first = 0, end = 0;   // of Place::work
            int buffer = 0;              // of the place's two areas
            uint64_t context = 0;        // the address every program reads
            uint32_t label = 0;
            int stamps = 0;              // written: the start, and the end of each run of one program
            size_t runEnd[MAX_RUNS] = {}; // of Place::work: where each run ends
            const uint32_t *words = nullptr;
            size_t size = 0;
            uint8_t *stampData = nullptr;
            uint32_t *labelData = nullptr;
            double sent = 0, seen = 0;   // seconds
            uint64_t endTicks = 0;       // the graphics processor's clock at its end
        };

        struct Measure {             // one pair
            uint64_t ticks = 0;          // the graphics processor's work: from the start to the end of submissions
            uint64_t stageTicks[motionplan::STAGES] = {};
            uint64_t kernelTicks[motionplan::KERNELS] = {};
            uint64_t kernelDispatches[motionplan::KERNELS] = {};
            double waited = 0, processor = 0;   // seconds: until each end was seen; commands and the choice
            double hidden = 0;           // seconds of `processor` while a submission was in flight
            double flight = 0, lastSeen = 0;   // seconds with a submission out (sent .. seen, overlaps counted once)
            double notice = 0;           // NG17-FIX1: seconds ends went unseen (from the last look that saw it running)
            int submissions = 0, dispatches = 0;
            bool unclocked = false;      // a submission without its clock stamps
        };

        static constexpr size_t MOTION_CODE_BYTES = 128 * 1024, MOTION_COMMAND_BYTES = 64 * 1024,
                MOTION_ARGUMENT_SLOT = 128, MOTION_STAMP_BYTES = 4 * 1024, MOTION_LABEL_BYTES = 256;

        Motion motionMaker{*this};
        std::atomic<bool> motionWanted{false};
        MotionStats ms;                // with `mutex`, like everything below
        Memory motionMemory;           // the program, and for each place its commands and the search's own memory
        size_t placeBytes = 0, placeSharedBytes = 0, placeFastBytes = 0;   // of one place
        bool motionUsed[MOTION_JOBS] = {};
        Place places[MOTION_JOBS];
        uint64_t motionDone = 0;       // NG25: pairs started, for the re-checks (as `made`)
        // NG25: a periodic re-check's token carries this bit (its place may be used again before checked())
        static constexpr int PERIODIC_TOKEN = 1 << 16;
        double unitUs[motionplan::KERNELS] = {};   // estimated work: per group for bulk programs, else per dispatch
        double clockAt = -1;           // the first end of work seen (seconds, ticks): the clock's rate since then
        uint64_t ticksAt = 0;
        double hz = 0;
        double motionGpuAverage = 0, motionWholeAverage = 0;   // seconds per pair, moving averages
        double tooSlow = MOTION_TOO_SLOW, tooLate = MOTION_TOO_LATE;
        int motionAveraged = 0;

        uint8_t *placeData(int place) const { return motionMemory.data + MOTION_CODE_BYTES + (size_t) place * placeBytes; }

        uint8_t *placeShared(int place) const;   // its part of `shared`: what the processor reads

        static size_t sharedBytesWithMotion(size_t pictureBytes);

        bool openMotion(std::string &error);   // with the mutex held

        enhance::MotionMaker::Found estimate(enhance::MotionMaker::Job &job, const enhance::Stop *stop, int &token);

        void motionChecked(const enhance::MotionMaker::Job &job, int token, bool same, const std::string &difference);

        void motionFail(MotionState state, const std::string &reason);   // without the mutex

        bool motionUsable() const;   // with the mutex held

        // Sends ops (split and grouped into submissions) and waits for them. false: error, or stopped (error empty).
        // Nothing of them runs any more when it returns, except after work that did not end (device.stuck).
        bool runMotion(int place, const std::vector<motionplan::Op> &ops, uint64_t context, const enhance::Stop *stop,
                       Measure &m, std::string &error);

        double estimateUs(const motionplan::Op &op, const double *unit) const;

        bool buildChunk(int place, Chunk &c, const std::vector<motionplan::Op> &work, std::string &error);

        bool sendChunk(Chunk &c, std::string &error);

        bool waitChunk(Chunk &c, const std::vector<motionplan::Op> &work, Measure &m, std::string &error);

        void learnClock(double seen, uint64_t ticks);   // with the mutex held (NG18-FIX4: also by the drawing)

        struct MotionHold {            // what one call of estimate() uses, given back at its end
            Painter &painter;
            int place, frame[2] = {-1, -1};

            MotionHold(Painter &painter, int place) : painter(painter), place(place) {}

            MotionHold(const MotionHold &) = delete;

            ~MotionHold();
        };
    };

    template<typename Usable, typename Free>
    bool Painter::waitTurn(std::unique_lock<std::mutex> &l, std::vector<uint64_t> &line, const enhance::Stop *stop,
                           Usable usable, Free free, double &queued) {
        const uint64_t mine = ++tickets;
        line.push_back(mine);
        const double start = device.seconds();
        bool ok = true;
        for (;;) {
            if ((stop != nullptr && stop->load(std::memory_order_relaxed)) || !usable()) {
                ok = false;
                break;
            }
            if (*std::min_element(line.begin(), line.end()) == mine && free()) {
                break;
            }
            // the end of a place notifies; a stop or a failure without the mutex is seen within a few ms. (system_clock:
            // steady_clock is the process's processor time on the console, as in session.cpp)
            changed.wait_until(l, std::chrono::system_clock::now() + std::chrono::milliseconds(2));
        }
        line.erase(std::find(line.begin(), line.end(), mine));
        queued = device.seconds() - start;
        changed.notify_all();   // the next in line may go (or see that this one left)
        return ok;
    }
}

#endif // PS4IPTV_PLAYER_GPU_PAINTER_H
